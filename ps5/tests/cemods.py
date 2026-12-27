#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
"""Cemu-PS5 - .cemod packages for the tests: pack() writes one (guest/run-cemod-test.py puts the test game's mods in
them), and run as a program it makes the good and the broken ones cemod_test.cpp reads, with programs of a few bytes,
and "cases.txt": a package's name, a tab, and what its refusal has to say (nothing: it is good).

    cemods.py OUTPUT_FOLDER"""
import copy
import hashlib
import json
import pathlib
import struct
import subprocess
import sys
import tempfile
import warnings
import zipfile
import zlib

GAME = "0005000010aabb00"


def openssl(*args):
    return subprocess.run(["openssl", *args], check=True, capture_output=True).stdout


def sign(entries):
    """The entries with a new key's signature over them: the SHA-256 of every name, size and content's SHA-256."""
    with tempfile.TemporaryDirectory() as folder:
        key, digest = pathlib.Path(folder) / "key", pathlib.Path(folder) / "digest"
        openssl("genpkey", "-algorithm", "ed25519", "-out", str(key))
        entries = {**entries, "public_key.ed25519": openssl("pkey", "-in", str(key), "-pubout", "-outform", "DER")[-32:]}
        text = b"".join(struct.pack(">I", len(n)) + n.encode() + struct.pack(">Q", len(d)) + hashlib.sha256(d).digest() for n, d in sorted(entries.items()))
        digest.write_bytes(hashlib.sha256(text).digest())
        return {**entries, "signature.ed25519": openssl("pkeyutl", "-sign", "-rawin", "-inkey", str(key), "-in", str(digest))}


def pack(path, manifest, payload, signed=False, extra=None, kind=zipfile.ZIP_DEFLATED):
    name = "plugin.wps" if manifest.get("payload", {}).get("format") == "wups" else "mod.elf"
    entries = {"manifest.json": manifest if isinstance(manifest, bytes) else json.dumps(manifest).encode(), name: payload}
    if signed:
        entries = sign(entries)
    entries.update(extra or {})
    with zipfile.ZipFile(path, "w", kind) as archive:
        for entry, data in entries.items():
            if data is not None:
                archive.writestr(entry, data)


def manifest(mod, title=GAME, kind="plugin", **more):
    """kind: plugin (WUPS), trusted or isolated"""
    out = {"package_version": 2, "api_version": 2, "mod_id": mod, "title_ids": [title], "requested_permissions": [],
           "execution_mode": "isolated" if kind == "isolated" else "trusted_native",
           "payload": {"format": "wups", "path": "plugin.wps"} if kind == "plugin" else {"format": "cemod_elf", "path": "mod.elf"}}
    if kind == "isolated":
        out.update(entrypoint="cemod_init", memory={"code_bytes": 65536, "private_bytes": 65536, "stack_bytes": 65536},
                   cpu={"instructions_per_frame": 100000, "time_us_per_frame": 1000})
    out.update(more)
    return out


def elf(kind, sections, programs):
    """A PowerPC ELF; a section is (name, type, flags, address, data, link, info, entry size), a program header (section, flags)"""
    names, offsets = b"\0", []
    head = 52 + 32 * len(programs)
    body = b""
    sections = [*sections, (".shstrtab", 3, 0, 0, b"", 0, 0, 0)]
    for s in sections:
        offsets.append(len(names))
        names += s[0].encode() + b"\0"
    table = struct.pack(">10I", *[0] * 10)
    places = []
    for i, (_, stype, flags, address, data, link, info, entry) in enumerate(sections):
        data = names if i == len(sections) - 1 else data
        body += b"\0" * (-(head + len(body)) % 4)
        places.append((head + len(body), address, len(data)))
        table += struct.pack(">10I", offsets[i], stype, flags, address, head + len(body), len(data), link, info, 4, entry)
        body += data
    body += b"\0" * (-(head + len(body)) % 4)
    out = b"\x7fELF\1\2\1" + bytes(9) + struct.pack(">HHIIIIIHHHHHH", kind, 20, 1, 0, 52 if programs else 0, head + len(body), 0, 52, 32, len(programs), 40, len(sections) + 1, len(sections))
    for section, flags in programs:
        place, address, size = places[section]
        out += struct.pack(">8I", 1, place, address, address, size, size, flags, 4)
    return out + body + table


def trusted(magic=0x434D4231, relocation=1):
    code = struct.pack(">4I", 0x38600001, 0x4E800020, 0, 0)
    table = struct.pack(">IHHI6I", magic, 1, 24, 1, 0x12345678, 0x02000000, 0x60000000, 0xFFFFFFFF, 0, 0)
    return elf(3, [(".text", 1, 6, 0, code, 0, 0, 0), (".cemod.bootstrap", 1, 2, 0x100, table, 0, 0, 0), (".dynsym", 11, 2, 0x200, bytes(16), 4, 0, 16),
                   (".dynstr", 3, 2, 0x300, b"\0", 0, 0, 0), (".rela.dyn", 4, 2, 0x400, struct.pack(">IIi", 0x11C, relocation, 0), 3, 0, 12)],
               [(0, 5), (1, 4)])


def isolated():
    names = b"\0"
    symbols = bytes(16)
    for i, name in enumerate(("cemod_init", "cemod_tick", "cemod_event", "cemod_shutdown")):
        symbols += struct.pack(">IIIBBH", len(names), 0x02000000 + 4 * i, 4, 0x12, 0, 1)
        names += name.encode() + b"\0"
    return elf(2, [(".text", 1, 6, 0x02000000, struct.pack(">4I", *[0x4E800020] * 4), 0, 0, 0), (".symtab", 2, 0, 0, symbols, 3, 1, 16), (".strtab", 3, 0, 0, names, 0, 0, 0)], [(0, 5)])


def plugin(meta=b"name=Small Plugin\0author=Somebody\0version=1.2\0description=Does nothing\0wups=0.9.1\0", hook=(17, 0x02000000), corrupt=False):
    """A plugin of one function, laid out as Cafe's own programs are: the CRCs and the file's information come last."""
    text = struct.pack(">I", 0x4E800020)
    sections = [(".text", 1, 6, 0x02000000, text, 0, 0, 0), (".wups.meta", 1, 3, 0x10000000, meta, 0, 0, 0), (".wups.hooks", 1, 3, 0x10001000, struct.pack(">II", *hook), 0, 0, 0),
                (".symtab", 2, 2, 0xC0000000, bytes(16), 5, 0, 16), (".strtab", 3, 2, 0xC0001000, b"\0", 0, 0, 0)]
    names = b"\0"
    offsets = []
    for name in [s[0] for s in sections] + [".shstrtab"]:
        offsets.append(len(names))
        names += name.encode() + b"\0"
    sections.append((".shstrtab", 3, 2, 0xC0002000, names, 0, 0, 0))
    information = struct.pack(">6I", 0xCAFE0402, 0x1000, 32, 0x2000, 4096, 0x3000) + struct.pack(">I", 4) + bytes(0x60 - 28)
    crcs = b"".join(struct.pack(">I", zlib.crc32(d)) for d in [b"", *(s[4] for s in sections), b""]) + struct.pack(">I", zlib.crc32(information))
    if corrupt:
        crcs = crcs[:4] + b"\1\2\3\4" + crcs[8:]
    sections += [("", 0x80000003, 0, 0, crcs, 0, 0, 4), ("", 0x80000004, 0, 0, information, 0, 0, 0)]
    offsets += [0, 0]
    table, body, place = bytes(40), b"", 0x40 + 40 * (len(sections) + 1)
    for offset, (_, stype, flags, address, data, link, info, entry) in zip(offsets, sections):
        body += b"\0" * (-(place + len(body)) % 4)
        table += struct.pack(">10I", offset, stype, flags, address, place + len(body), len(data), link, info, 4 if stype != 1 else 32 if flags & 4 else 4, entry)
        body += data
    head = b"\x7fELF\1\2\1\xca\xfePL" + bytes(5) + struct.pack(">HHIIIIIHHHHHH", 0xFE01, 20, 1, 0x02000000, 0, 0x40, 0, 52, 0, 0, 40, len(sections) + 1, 6)
    return head + bytes(0x40 - len(head)) + table + body


def main():
    out = pathlib.Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    cases = []

    def case(name, wanted, contents, payload, **more):
        pack(out / f"{name}.cemod", contents, payload, **more)
        cases.append(f"{name}\t{wanted}")

    everything = {"native_memory": True, "function_patching": True, "filesystem": {"read": True, "write": False}, "network": True}
    small, elf_mod, sandbox = plugin(), trusted(), isolated()
    case("good-plugin", "", manifest("plugin.small", permissions=everything), small)
    case("good-plugin-rebuilt", "", manifest("plugin.small", permissions=everything), plugin(meta=b"name=Small Plugin\0wups=0.9.1\0version=1.3\0"))
    case("good-plugin-more", "", manifest("plugin.small", permissions=everything, requested_permissions=["inject"]), small)
    case("good-trusted", "", manifest("trusted.small", kind="trusted", requested_permissions=["read", "write"]), elf_mod)
    case("good-isolated", "", manifest("isolated.small", kind="isolated", requested_permissions=["read"]), sandbox)
    case("good-signed", "", manifest("signed.small", requested_permissions=["clipboard", "capture"]), small, signed=True)
    case("good-stored", "", manifest("stored.small"), small, kind=zipfile.ZIP_STORED)
    case("other-title", "", manifest("other.small", title="0005000010aabc00"), small)

    case("signature-of-another", "signature verification failed", manifest("a"), small, signed=True, extra={"manifest.json": json.dumps(manifest("b")).encode()})
    case("signature-without-key", "both be present", manifest("a"), small, extra={"signature.ed25519": bytes(64)})
    case("signature-short", "invalid size", manifest("a"), small, extra={"signature.ed25519": bytes(63), "public_key.ed25519": bytes(32)})
    case("no-manifest", "manifest.json", manifest("a"), small, extra={"manifest.json": None})
    case("no-payload", "exactly one of", manifest("a"), small, extra={"plugin.wps": None})
    case("two-payloads", "exactly one of", manifest("a"), small, extra={"mod.elf": elf_mod})
    case("wrong-payload", "does not match", manifest("a"), small, extra={"plugin.wps": None, "mod.elf": elf_mod})
    case("unknown-entry", "unknown mandatory entry", manifest("a"), small, extra={"readme.txt": b"hello"})
    case("path-up", "unsafe entry name", manifest("a"), small, extra={"../mod.elf": b"x"})
    case("path-absolute", "unsafe entry name", manifest("a"), small, extra={"/mod.elf": b"x"})
    case("same-name-twice", "duplicate", manifest("a"), small, extra={"PLUGIN.WPS": small})
    case("bomb", "expansion limit", manifest("a"), small + bytes(64 << 20))
    case("ui-files", "require package_version 4", manifest("a"), small, extra={"ui/index.html": b"x"})

    def changed(kind, payload, name, wanted, change):
        contents = copy.deepcopy(manifest("a", kind=kind))
        change(contents)
        case(name, wanted, contents, payload)

    changed("plugin", small, "version-9", "", lambda m: m.update(package_version=9))
    changed("plugin", small, "api-1", "", lambda m: m.update(api_version=1))
    changed("plugin", small, "title-none", "title_ids", lambda m: m.update(title_ids=[]))
    changed("plugin", small, "title-word", "title_ids", lambda m: m.update(title_ids=["a game"]))
    changed("plugin", small, "title-many", "title_ids", lambda m: m.update(title_ids=[f"{i:016x}" for i in range(1, 70)]))
    changed("plugin", small, "id-path", "mod_id", lambda m: m.update(mod_id="../a"))
    changed("plugin", small, "id-long", "mod_id", lambda m: m.update(mod_id="a" * 4000))
    changed("plugin", small, "permission-unknown", "requested_permissions", lambda m: m.update(requested_permissions=["everything"]))
    changed("plugin", small, "permission-twice", "requested_permissions", lambda m: m.update(requested_permissions=["read", "read"]))
    changed("plugin", small, "native-unknown", "", lambda m: m.update(permissions={"root": True}))
    changed("plugin", small, "plugin-isolated", "trusted_native", lambda m: m.update(execution_mode="isolated"))
    changed("trusted", elf_mod, "memory-huge", "", lambda m: m.update(package_version=3, memory={"mem2_expansion_bytes": 1 << 30}))
    changed("isolated", sandbox, "cpu-endless", "", lambda m: m["cpu"].update(instructions_per_frame=1 << 30))
    changed("isolated", sandbox, "stack-none", "", lambda m: m["memory"].update(stack_bytes=0))
    for name in ("manifest-cut", "manifest-deep", "manifest-binary", "manifest-number"):
        text = {"manifest-cut": json.dumps(manifest("a")).encode()[:-9], "manifest-deep": b"[" * 100000, "manifest-binary": bytes(range(256)), "manifest-number": b"1"}[name]
        pack(out / f"{name}.cemod", manifest("a"), small, extra={"manifest.json": text}, kind=zipfile.ZIP_STORED)
        cases.append(f"{name}\tmanifest" if name != "manifest-number" else f"{name}\t")
    case("elf-magic", "CMB1", manifest("a", kind="trusted"), trusted(magic=1))
    case("elf-relocation", "unsupported relocation", manifest("a", kind="trusted"), trusted(relocation=99))
    case("elf-cut", "", manifest("a", kind="trusted"), elf_mod[:200])
    case("elf-of-pc", "PPC ELF", manifest("a", kind="trusted"), elf_mod[:18] + b"\0\3" + elf_mod[20:])
    case("plugin-crc", "CRC", manifest("a"), plugin(corrupt=True))
    case("plugin-abi", "unsupported WUPS ABI", manifest("a"), plugin(meta=b"name=x\0wups=9.9.9\0"))
    case("plugin-hook", ".wups.hooks", manifest("a"), plugin(hook=(17, 0x03000000)))
    case("plugin-no-name", ".wups.meta", manifest("a"), plugin(meta=b"wups=0.9.1\0"))
    (out / "not-a-zip.cemod").write_bytes(b"hello")
    (out / "empty.cemod").write_bytes(b"")
    cases += ["not-a-zip\tZIP", "empty\tinvalid size"]
    good = (out / "good-plugin.cemod").read_bytes()
    (out / "cut.cemod").write_bytes(good[:len(good) // 2])
    cases.append("cut\tZIP")
    refused = {"version-9", "api-1", "native-unknown", "memory-huge", "cpu-endless", "stack-none", "manifest-number", "elf-cut"}
    text = "".join(f"{line}{'refused' if line.split(chr(9))[0] in refused else ''}\n" for line in cases)
    (out / "cases.txt").write_text(text)


if __name__ == "__main__":
    warnings.simplefilter("ignore")
    main()
