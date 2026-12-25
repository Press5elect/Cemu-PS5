#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - test titles in every format Cemu mounts, built around the guest test program.
#
#   ps5/tests/titles/make-test-titles.py OUT --rpx cemu-guest-test.rpx --zarchive ZARCHIVE_TOOL
#
# Every title is the homebrew test program of ps5/tests/guest with a made-up title ID, name and
# content; nothing in them comes from a game, and they are never packaged or committed (OUT is a
# scratch folder). OUT must be missing, empty, or a folder this script made before (it holds the
# stamp .cemu-test-titles): it is emptied first, and any other folder is refused unless --force is
# given. OUT gets:
#   games/                        the game folder to scan (Cemu's GamePaths)
#     folder/                       extracted: code, content, meta (base, update and DLC)
#     folder-capitals/              extracted with Code, Content and Meta
#     archive.wua                   a Wii U archive (Cemu's ZArchive) with a base, its update and DLC
#     nus-base/ nus-update/ nus-dlc/  NUS: title.tmd, title.tik and encrypted .app files
#     disc.wud                      a disc image: SI and GM partitions, the partition table encrypted
#                                   with a made-up disc key in keys.txt
#     disc.wux                      the same kind of image, compressed (WUX's sector table)
#     no-key.wud                    a disc whose key is not in keys.txt (listed as left out)
#   mlc01/usr/title/0005000e/...  an update installed in the MLC for the WUD's base title
#   keys.txt                      the made-up disc key (one line); copy it as the data folder's keys.txt
#   titles.json                   what each title is, what its run must show
#
# Formats as Cemu reads them (src/Cafe/Filesystem/FST/FST.cpp, WUD/wud.cpp, Cemu/ncrypto/ncrypto.cpp):
# an FST with a cluster table, raw (unhashed) clusters, each one AES-128-CBC stream whose IV is its
# index; title keys in a ticket, encrypted with the Wii U common key and the title ID as IV. The common
# key is read from Cemu's own source (ncrypto.cpp) at the time this runs, as the built emulator has it;
# it is not copied into this repository. Disc and title keys are random bytes from a fixed seed. Real
# discs and updates use hashed clusters (H0 to H3); these use raw clusters, which Cemu also reads, so
# the hashed path is the owner's own files' to test (TESTING.md section 5.5a).
import argparse
import hashlib
import json
import random
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

from cryptography.hazmat.primitives.ciphers import Cipher, algorithms, modes

SECTOR = 0x8000
OFFSET_FACTOR = 0x20
PROGRAM = "cemu-guest-test.rpx"
BASE = 0x00050000FFCE5000  # a range no released title uses
GROUP = 0xFFCE  # the group id every test title shares (GameInfo2 groups base, update and DLC by title ID)


def aes_cbc(key, iv, data, encrypt=True):
    assert len(data) % 16 == 0
    c = Cipher(algorithms.AES(key), modes.CBC(iv))
    op = c.encryptor() if encrypt else c.decryptor()
    return op.update(data) + op.finalize()


def common_key(root):
    """The Wii U common key as Cemu's source has it (ETicketParser::GetTitleKey)."""
    text = (root / "src/Cemu/ncrypto/ncrypto.cpp").read_text()
    m = re.search(r"commonKey\[16\]\s*=\s*\{([^}]*)\}", text)
    if not m:
        sys.exit("make-test-titles: the common key was not found in src/Cemu/ncrypto/ncrypto.cpp")
    return bytes(int(v, 16) for v in m.group(1).replace(" ", "").split(","))


def pad(data, n):
    return data + b"\0" * (-len(data) % n)


# ---------------------------------------------------------------- a title's files


def region_xml(title_id, version, kind, name, n):
    return f"""<?xml version="1.0" encoding="utf-8"?>
<menu type="complex" access="777">
  <title_version type="unsignedInt" length="4">{version}</title_version>
  <product_code type="string" length="32">WUP-P-CE5{n}</product_code>
  <content_platform type="string" length="32">WUP</content_platform>
  <company_code type="string" length="8">00TT</company_code>
  <title_id type="hexBinary" length="8">{title_id:016X}</title_id>
  <group_id type="hexBinary" length="4">0000{GROUP:04X}</group_id>
  <region type="hexBinary" length="4">00000007</region>
  <longname_en type="string" length="512">{name}{"" if kind == "base" else " (" + kind + ")"}</longname_en>
  <shortname_en type="string" length="512">{name}</shortname_en>
  <publisher_en type="string" length="256">Test Publisher A</publisher_en>
</menu>
"""


def icon_tga(seed):
    """A 128x128 32-bit uncompressed TGA of abstract shapes (made up)."""
    rng = random.Random(seed)
    hue = [rng.randint(40, 220) for _ in range(3)]
    pixels = bytearray()
    for y in range(128):
        for x in range(128):
            stripe = ((x // 16) + (y // 16)) % 2
            r, g, b = [(c + stripe * 30 + y // 4) % 256 for c in hue]
            pixels += bytes((b, g, r, 255))
    header = struct.pack("<BBBHHBHHHHBB", 0, 0, 2, 0, 0, 0, 0, 0, 128, 128, 32, 8)
    return header + bytes(pixels)


def title_files(rpx, title_id, version, kind, name, n, argstr):
    """{path inside the title: bytes} for a base, an update or a DLC."""
    app_type = {"base": 0x80000000, "update": 0x0800001B, "dlc": 0x0800000E}[kind]
    files = {
        "code/app.xml": f"""<?xml version="1.0" encoding="utf-8"?>
<app type="complex" access="777">
  <version type="unsignedInt" length="4">16</version>
  <os_version type="hexBinary" length="8">000500101000400A</os_version>
  <title_id type="hexBinary" length="8">{title_id:016X}</title_id>
  <title_version type="hexBinary" length="2">{version:04X}</title_version>
  <sdk_version type="unsignedInt" length="4">21204</sdk_version>
  <app_type type="hexBinary" length="4">{app_type:08X}</app_type>
  <group_id type="hexBinary" length="4">0000{GROUP:04X}</group_id>
</app>
""".encode(),
        "code/cos.xml": f"""<?xml version="1.0" encoding="utf-8"?>
<app type="complex" access="777">
  <version type="unsignedInt" length="4">1</version>
  <argstr type="string" length="4096">{argstr}</argstr>
</app>
""".encode(),
        "meta/meta.xml": region_xml(title_id, version, kind, name, n).encode(),
    }
    if kind != "dlc":
        files["code/" + PROGRAM] = rpx
        files["meta/iconTex.tga"] = icon_tga(title_id & 0xFFFFFFFF)
    if kind == "base":
        files["content/cemu-test/base.txt"] = b"cemu-test base\n"
        files["content/cemu-test/version.txt"] = b"base\n"
        # listed by the game in the order of the names, whatever order they are made in
        for name in ("Wor_1", "Video_Common_1", "SndStream_Common", "Gen_Common", "Video_Common_0", "data", "Mip0_1", "zz", "AA"):
            files[f"content/cemu-test/order/{name}.bin"] = b"x"
    elif kind == "update":
        files["content/cemu-test/version.txt"] = b"update\n"
    else:
        files["content/cemu-test/dlc.txt"] = b"cemu-test dlc\n"
    return files


def write_folder(folder, files, capitals=False):
    for path, data in files.items():
        if capitals:
            top, rest = path.split("/", 1)
            path = top.capitalize() + "/" + rest
        target = folder / path
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data)


# ---------------------------------------------------------------- FST (Cemu's FSTVolume)


def build_fst(files, data_cluster, cluster_count, cluster_offsets, title_id):
    """The FST for `files` placed in one data cluster; returns (fst bytes, cluster plaintext)."""
    # the tree, depth first, sorted (the console's own order is by name)
    tree = {}
    for path in sorted(files):
        node = tree
        parts = path.split("/")
        for part in parts[:-1]:
            node = node.setdefault(part, {})
        node[parts[-1]] = files[path]
    entries = []  # [type, name, parent/offset, end/size]
    names = bytearray(b"\0")
    data = bytearray()

    def name_offset(name):
        off = len(names)
        names.extend(name.encode() + b"\0")
        return off

    def walk(node, parent_index):
        for name in sorted(node, key=lambda k: (isinstance(node[k], dict), k.upper())):
            value = node[name]
            if isinstance(value, dict):
                index = len(entries)
                entries.append([1, name_offset(name), parent_index, 0, 0])
                walk(value, index)
                entries[index][3] = len(entries)
            else:
                while len(data) % OFFSET_FACTOR:
                    data.append(0)
                entries.append([0, name_offset(name), len(data) // OFFSET_FACTOR, len(value), data_cluster])
                data.extend(value)

    entries.append([1, 0, 0, 0, 0])
    walk(tree, 0)
    entries[0][3] = len(entries)
    out = bytearray(struct.pack(">IIIB3xIIII", 0x46535400, OFFSET_FACTOR, cluster_count, 0, 0, 0, 0, 0))
    for i in range(cluster_count):
        offset, size = cluster_offsets[i]
        out += struct.pack(">IIQIB11x", offset, size, title_id, 0x400, 0)
    for kind, name, a, b, cluster in entries:
        out += struct.pack(">IIIHH", (kind << 24) | name, a, b, 0x400 if kind == 0 else 0, cluster)
    out += names
    return bytes(out), bytes(data)


def encrypt_cluster(key, index, plain):
    iv = bytes([(index >> 8) & 0xFF, index & 0xFF]) + b"\0" * 14
    return aes_cbc(key, iv, pad(plain, SECTOR))


# ---------------------------------------------------------------- NUS (title.tmd, title.tik, .app)


def ticket(ckey, title_id, version, title_key):
    t = bytearray(0x350)
    struct.pack_into(">I", t, 0, 0x00010004)
    t[0x1BC] = 0  # ticket format version 0: no extension header
    iv = struct.pack(">Q", title_id) + b"\0" * 8
    t[0x1BF:0x1CF] = aes_cbc(ckey, iv, title_key)
    struct.pack_into(">IIIII", t, 0x1D0, 0, title_id & 0xFFFFFFFF, 0, title_id >> 32, title_id & 0xFFFFFFFF)
    struct.pack_into(">H", t, 0x1E6, version)
    return bytes(t)


def tmd(title_id, version, contents):
    head = bytearray(0xB04)
    struct.pack_into(">I", head, 0, 0x00010004)
    head[0x180] = 1
    struct.pack_into(">II", head, 0x18C, title_id >> 32, title_id & 0xFFFFFFFF)
    struct.pack_into(">I", head, 0x194, 0x100)
    struct.pack_into(">H", head, 0x198, GROUP)
    struct.pack_into(">HH", head, 0x1DC, version, len(contents))
    body = bytearray()
    for index, (content_id, plain) in enumerate(contents):
        size = len(plain)
        digest = hashlib.sha256(plain).digest()
        body += struct.pack(">IHHII", content_id, index, 0x0001, size >> 32, size & 0xFFFFFFFF) + digest
    return bytes(head + body)


def write_nus(folder, ckey, title_id, version, files, title_key):
    folder.mkdir(parents=True, exist_ok=True)
    fst, data = build_fst(files, 1, 2, [(0, 0), (0, 0)], title_id)
    fst_plain = pad(fst, SECTOR)
    data_plain = pad(data, SECTOR)
    (folder / "00000000.app").write_bytes(aes_cbc(title_key, b"\0" * 16, fst_plain))
    (folder / "00000001.app").write_bytes(encrypt_cluster(title_key, 1, data_plain))
    (folder / "title.tmd").write_bytes(tmd(title_id, version, [(0, fst_plain), (1, data_plain)]))
    (folder / "title.tik").write_bytes(ticket(ckey, title_id, version, title_key))
    (folder / "title.cert").write_bytes(b"\0" * 0x400)


# ---------------------------------------------------------------- WUD and WUX


def partition(key, title_id, files, header_fields):
    """A partition: its header sector, the FST at sector 1, the data from sector 2 (raw clusters)."""
    fst_probe, data = build_fst(files, 1, 2, [(1, 1), (2, 1)], title_id)
    data_sectors = len(pad(data, SECTOR)) // SECTOR
    fst, data = build_fst(files, 1, 2, [(1, 1), (2, data_sectors)], title_id)
    assert len(fst) <= SECTOR
    hdr = bytearray(SECTOR)
    fst_hash, fst_enc = header_fields
    struct.pack_into(">IIIIIII", hdr, 0, 0xCC93A4F5, SECTOR, 0, 0, 0, len(fst), 1)
    hdr[0x24] = fst_hash
    hdr[0x25] = fst_enc
    return bytes(hdr) + aes_cbc(key, b"\0" * 16, pad(fst, SECTOR)) + encrypt_cluster(key, 1, data)


def write_wud(path, ckey, disc_key, title_id, version, files, title_key):
    gm_index = 1
    si_files = {f"{gm_index:02x}/title.tik": ticket(ckey, title_id, version, title_key),
                f"{gm_index:02x}/title.tmd": tmd(title_id, version, [])}
    si = partition(disc_key, 0, si_files, (0, 1))
    gm = partition(title_key, title_id, files, (0, 2))  # raw FST and clusters (real discs: hashed, type 1)
    si_sector = 4
    gm_sector = si_sector + len(si) // SECTOR
    table = bytearray(SECTOR)
    entries = [(b"SI", si_sector), (f"GM{title_id:016X}".encode(), gm_sector)]
    for i, (name, sector) in enumerate(entries):
        struct.pack_into(">31sBI", table, 0x800 + i * 0x80, name, 1, sector)
    struct.pack_into(">II20sI", table, 0, 0xCCA6E67B, SECTOR, hashlib.sha1(table[0x800:]).digest(), len(entries))
    image = bytearray(SECTOR * 4)
    image[0:10] = b"WUP-P-CE5T"
    struct.pack_into(">I", image, SECTOR * 2, 0xCC549EB9)
    image[SECTOR * 3:SECTOR * 4] = aes_cbc(disc_key, b"\0" * 16, bytes(table))
    image += si + gm
    path.write_bytes(bytes(image))
    return bytes(image)


def write_wux(path, image):
    """WUX (wud.cpp): a header, a table of sector indices, then each distinct sector once."""
    sectors = [image[i:i + SECTOR] for i in range(0, len(image), SECTOR)]
    unique, index = {}, []
    for s in sectors:
        index.append(unique.setdefault(s, len(unique)))
    header = struct.pack("<4sIIIQI4x", b"WUX0", 0x1099D02E, SECTOR, 0, len(image), 0)
    table = struct.pack(f"<{len(index)}I", *index)
    start = len(header) + len(table)
    start += -start % SECTOR
    out = bytearray(header + table)
    out += b"\0" * (start - len(out))
    for s in sorted(unique, key=unique.get):
        out += s
    path.write_bytes(bytes(out))


# ---------------------------------------------------------------- the set


STAMP = ".cemu-test-titles"


def refusal(out, force):
    """Why OUT is not emptied, or "" when it may be: a folder this script did not make is left alone."""
    if not out.exists() and not out.is_symlink():
        return ""
    if out.is_symlink() or not out.is_dir():
        return f"{out} is not a folder; give a new or empty folder"
    if force or (out / STAMP).is_file() or not any(out.iterdir()):
        return ""
    return f"{out} holds files this script did not make (no {STAMP}); give a new or empty folder, or --force to empty it"


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("out")
    parser.add_argument("--rpx", required=True)
    parser.add_argument("--zarchive", required=True, help="Cemu's zarchive tool (dependencies/ZArchive, target zarchiveTool)")
    parser.add_argument("--force", action="store_true", help="empty OUT even when this script did not make it")
    args = parser.parse_args()
    root = Path(__file__).resolve().parents[3]
    out = Path(args.out)
    problem = refusal(out, args.force)
    if problem:
        sys.exit(f"make-test-titles: {problem}")
    if out.exists():
        shutil.rmtree(out)
    games = out / "games"
    games.mkdir(parents=True)
    (out / STAMP).write_text("made by ps5/tests/titles/make-test-titles.py; the folder is emptied when it runs again\n")
    rpx = Path(args.rpx).read_bytes()
    ckey = common_key(root)
    rng = random.Random(0xCE5)
    key = lambda: bytes(rng.randrange(256) for _ in range(16))
    disc_key = key()
    other_disc_key = key()
    manifest = []

    def ids(n):
        low = (BASE & 0xFFFFFFFF) + n * 0x100
        return 0x0005000000000000 | low, 0x0005000E00000000 | low, 0x0005000C00000000 | low

    def args_for(update, aoc):
        a = f"{PROGRAM} clock=0 system=1"
        if update:
            a += " update=1"
        if aoc:
            a += f" aoc={aoc:016x}"
        return a

    def add(n, fmt, name, base, update=None, aoc=None, where="", listed=True, why=""):
        manifest.append({"n": n, "format": fmt, "name": name, "base": f"{base:016x}",
                         "update": f"{update:016x}" if update else "", "aoc": f"{aoc:016x}" if aoc else "",
                         "path": where, "listed": listed, "why": why})

    # 1: extracted, with an extracted update and DLC beside it
    b, u, d = ids(1)
    name = "Cemu Test Folder"
    write_folder(games / "folder" / "base", title_files(rpx, b, 0, "base", name, 1, args_for(False, d)))
    write_folder(games / "folder" / "update", title_files(rpx, u, 16, "update", name, 1, args_for(True, d)))
    write_folder(games / "folder" / "dlc", title_files(rpx, d, 0, "dlc", name, 1, args_for(True, d)))
    add(1, "Folder", name, b, u, d, "games/folder")
    # 2: extracted with Code, Content and Meta
    b, _, _ = ids(2)
    name = "Cemu Test Capitals"
    write_folder(games / "folder-capitals", title_files(rpx, b, 0, "base", name, 2, args_for(False, None)), capitals=True)
    add(2, "Folder", name, b, where="games/folder-capitals")
    # 3: WUA with base, update and DLC
    b, u, d = ids(3)
    name = "Cemu Test Archive"
    stage = out / "wua-stage"
    write_folder(stage / f"{b:016x}_v0", title_files(rpx, b, 0, "base", name, 3, args_for(False, d)))
    write_folder(stage / f"{u:016x}_v16", title_files(rpx, u, 16, "update", name, 3, args_for(True, d)))
    write_folder(stage / f"{d:016x}_v0", title_files(rpx, d, 0, "dlc", name, 3, args_for(True, d)))
    subprocess.run([args.zarchive, str(stage), str(games / "archive.wua")], check=True, stdout=subprocess.DEVNULL)
    shutil.rmtree(stage)
    add(3, "WUA", name, b, u, d, "games/archive.wua")
    # 4: NUS with update and DLC
    b, u, d = ids(4)
    name = "Cemu Test NUS"
    write_nus(games / "nus-base", ckey, b, 0, title_files(rpx, b, 0, "base", name, 4, args_for(False, d)), key())
    write_nus(games / "nus-update", ckey, u, 16, title_files(rpx, u, 16, "update", name, 4, args_for(True, d)), key())
    write_nus(games / "nus-dlc", ckey, d, 0, title_files(rpx, d, 0, "dlc", name, 4, args_for(True, d)), key())
    add(4, "NUS", name, b, u, d, "games/nus-base")
    # 5: WUD, with its update installed in the MLC (as Cemu's Install game title, update or DLC leaves it)
    b, u, _ = ids(5)
    name = "Cemu Test Disc"
    write_wud(games / "disc.wud", ckey, disc_key, b, 0, title_files(rpx, b, 0, "base", name, 5, args_for(False, None)), key())
    write_folder(out / "mlc01/usr/title" / f"{u >> 32:08x}" / f"{u & 0xFFFFFFFF:08x}",
                 title_files(rpx, u, 16, "update", name, 5, args_for(True, None)))
    add(5, "WUD", name, b, u, None, "games/disc.wud")
    # 6: WUX
    b, _, _ = ids(6)
    name = "Cemu Test Compressed Disc"
    image = write_wud(out / "wux-stage.wud", ckey, disc_key, b, 0, title_files(rpx, b, 0, "base", name, 6, args_for(False, None)), key())
    write_wux(games / "disc.wux", image)
    (out / "wux-stage.wud").unlink()
    add(6, "WUX", name, b, where="games/disc.wux")
    # 7: a disc whose key is not in keys.txt: found and left out
    b, _, _ = ids(7)
    write_wud(games / "no-key.wud", ckey, other_disc_key, b, 0, title_files(rpx, b, 0, "base", "Cemu Test No Key", 7, args_for(False, None)), key())
    add(7, "WUD", "Cemu Test No Key", b, where="games/no-key.wud", listed=False, why="keys.txt has no key for this disc")

    (out / "keys.txt").write_text(f"# made-up disc key of the Cemu-PS5 test titles (ps5/tests/titles)\n{disc_key.hex()}\n")
    (out / "titles.json").write_text(json.dumps(manifest, indent=2) + "\n")
    print(f"make-test-titles: {len(manifest)} titles in {out}")


if __name__ == "__main__":
    main()
