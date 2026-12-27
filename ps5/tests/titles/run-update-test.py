#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - Game Update (frontend/UpdateServices.cpp) from a server of this test's own.
#
#   ps5/tests/titles/run-update-test.py WORK --host cemu-guest-host --rpx cemu-guest-test.rpx
#
# The server has an update for a made-up test title (make-test-titles.py) as Nintendo's has them: signed under
# certificates made here, contents in hashed blocks with their .h3 files, a ticket with the title key. It drops
# connections, damages files or has none, as each case asks. What was installed is compared by cemu-guest-host
# with what Cemu's own reader (FSTVolume) finds in the same package.
import argparse
import hashlib
import http.server
import importlib.util
import os
import random
import shutil
import struct
import subprocess
import sys
import threading
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from cryptography.hazmat.primitives import hashes
from cryptography.hazmat.primitives.asymmetric import padding, rsa

here = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("titles", here / "make-test-titles.py")
T = importlib.util.module_from_spec(spec)
spec.loader.exec_module(T)
root = here.parents[2]
failures = []


def check(ok, what):
    print(("  ok   " if ok else "  FAILED ") + what)
    if not ok:
        failures.append(what)


def sha1(b):
    return hashlib.sha1(b).digest()


class Key:
    def __init__(self, bits):
        self.key = rsa.generate_private_key(public_exponent=65537, key_size=bits)
        self.n = self.key.public_key().public_numbers().n.to_bytes(bits // 8, "big")

    def sign(self, data):
        return self.key.sign(data, padding.PKCS1v15(), hashes.SHA256())

    def certificate(self, by, issuer, name):
        body = issuer.ljust(64, b"\0") + struct.pack(">I", 1) + name.ljust(64, b"\0") + bytes(4) + self.n + b"\0\1\0\1" + bytes(52)
        return struct.pack(">I", 0x10003 if len(by.n) == 512 else 0x10004) + by.sign(body) + bytes(60) + body


def hashed(key, plain):
    size = 0xFC00
    plain += bytes(-len(plain) % size)
    parts = [plain[i:i + size] for i in range(0, len(plain), size)]

    def level(below):
        return [sha1(b"".join(below[i:i + 16]).ljust(320, b"\0")) for i in range(0, len(below), 16)]
    h0 = [sha1(p) for p in parts]
    h1 = level(h0)
    h2 = level(h1)
    out = []
    for i, p in enumerate(parts):
        table = b"".join(b"".join(h[k * 16:k * 16 + 16]).ljust(320, b"\0") for h, k in ((h0, i // 16), (h1, i // 256), (h2, i // 4096)))
        out.append(T.aes_cbc(key, bytes(16), table.ljust(0x400, b"\0")) + T.aes_cbc(key, h0[i][:16], p))
    return b"".join(out), b"".join(level(h2))


def package(files, title_id, version, ckey, title_key, signer, chain):
    """{name on the server: bytes}: content 0 the list of files, 1 raw (code, meta), 2 hashed (content)."""
    clusters = [b"", bytearray(), bytearray()]
    tree = {}
    for path, data in files.items():
        node = tree
        *folders, name = path.split("/")
        for f in folders:
            node = node.setdefault(f, {})
        node[name] = data
    names = bytearray()
    entries = []

    def put(kind, name, a, b, cluster):
        entries.append([kind << 24 | len(names), a, b, cluster])
        names.extend(name.encode() + b"\0")

    def walk(node, parent, cluster):
        for name, value in node.items():
            if isinstance(value, dict):
                index = len(entries)
                put(1, name, parent, 0, 0)
                walk(value, index, (2 if name == "content" else 1) if parent == 0 else cluster)
                entries[index][2] = len(entries)
            else:
                c = clusters[cluster]
                c.extend(bytes(-len(c) % 32))
                put(0, name, len(c) // 32, len(value), cluster)
                c.extend(value)
    put(1, "", 0, 0, 0)
    walk(tree, 0, 1)
    entries[0][2] = len(entries)
    fst = struct.pack(">III", 0x46535400, 32, 3).ljust(32, b"\0")
    fst += b"".join(bytes(0x14) + bytes([2 if i == 2 else 1 if i else 0]) + bytes(11) for i in range(3))
    fst += b"".join(struct.pack(">IIIHH", e[0], e[1], e[2], 0x400, e[3]) for e in entries) + bytes(names)
    fst += bytes(-len(fst) % 0x8000)
    raw = bytes(clusters[1]) + bytes(-len(clusters[1]) % 0x8000)
    blocks, h3 = hashed(title_key, bytes(clusters[2]))
    out = {"00000010": T.aes_cbc(title_key, bytes(16), fst), "0000000a": T.aes_cbc(title_key, b"\0\1" + bytes(14), raw), "0000000b": blocks, "0000000b.h3": h3}
    contents = [(0x10, 0x2001, len(fst), sha1(fst)), (0xA, 0x2001, len(raw), sha1(raw)), (0xB, 0x2003, len(blocks), sha1(h3))]
    listed = b"".join(struct.pack(">IHHQ", c[0], i, c[1], c[2]) + c[3].ljust(32, b"\0") for i, c in enumerate(contents))
    groups = (struct.pack(">HH", 0, 3) + hashlib.sha256(listed).digest()).ljust(64 * 36, b"\0")
    body = b"Root-CA1-CP1".ljust(0x4C, b"\0") + struct.pack(">Q", title_id)
    body = body.ljust(0x9C, b"\0") + struct.pack(">HH", version, 3) + bytes(4) + hashlib.sha256(groups).digest()
    out["tmd"] = struct.pack(">I", 0x10004) + signer.sign(body) + bytes(60) + body + groups + listed + chain
    ticket = bytearray(0x350)
    ticket[0x1BC] = 1
    ticket[0x1BF:0x1CF] = T.aes_cbc(ckey, struct.pack(">Q", title_id) + bytes(8), title_key)
    ticket[0x1DC:0x1E4] = struct.pack(">Q", title_id)
    ticket[0x1E6:0x1E8] = struct.pack(">H", version)
    out["cetk"] = bytes(ticket)
    return out


def serve(files, drop=0):
    """The files; with `drop` each connection ends after that many bytes of one."""
    class Handler(http.server.BaseHTTPRequestHandler):
        protocol_version = "HTTP/1.1"

        def log_message(self, *_):
            pass

        def do_GET(self):
            data = files.get(self.path.strip("/"))
            if data is None:
                self.send_response(404)
                self.send_header("Content-Length", "4")
                self.end_headers()
                self.wfile.write(b"none")
                return
            at = int(self.headers.get("Range", "bytes=0-")[6:-1])
            self.send_response(206 if at else 200)
            self.send_header("Content-Length", str(len(data) - at))
            self.end_headers()
            rest = data[at:]
            try:
                self.wfile.write(rest[:drop] if drop else rest)
            except OSError:
                pass
            if drop and len(rest) > drop:
                self.close_connection = True
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    return server


def main():
    p = argparse.ArgumentParser()
    p.add_argument("work")
    p.add_argument("--host", required=True)
    p.add_argument("--rpx", required=True)
    a = p.parse_args()
    work = Path(a.work).resolve()
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    rpx = Path(a.rpx).read_bytes()
    ckey = T.common_key(root)
    base, update = 0x00050000FFCE5900, 0x0005000EFFCE5900
    name = "Cemu Test Update"
    T.write_folder(work / "games/base", T.title_files(rpx, base, 0, "base", name, 9, "cemu-guest-test.rpx"))
    old = T.title_files(rpx, update, 16, "update", name, 9, "cemu-guest-test.rpx")
    old["content/only-old.txt"] = b"old"
    new = T.title_files(rpx, update, 208, "update", name, 9, "cemu-guest-test.rpx")
    new["content/large.bin"] = random.Random(5).randbytes(20_000_000)
    new["content/a/b/deep.bin"] = random.Random(6).randbytes(123_457)
    new["content/a/none.bin"] = b""
    authority, signer, ca = Key(4096), Key(2048), Key(2048)
    chain = signer.certificate(ca, b"Root-CA1", b"CP1") + ca.certificate(authority, b"Root", b"CA1")
    made = package(new, update, 208, ckey, bytes(range(7, 23)), signer, chain)
    stored = work / "package"
    stored.mkdir()
    for file, data in made.items():
        (stored / {"tmd": "title.tmd", "cetk": "title.tik"}.get(file, file if file.endswith(".h3") else file + ".app")).write_bytes(data)
    env = dict(os.environ, CEMU_TEST_UPDATE_CA=hashlib.sha256(ca.n + b"\0\1\0\1").hexdigest())
    env.pop("http_proxy", None)
    env["no_proxy"] = "127.0.0.1"

    def run(case, files, answer="yes", installed=None, drop=0, compare=True):
        folder = work / case
        place = folder / "mlc01/usr/title/0005000e/ffce5900"
        folder.mkdir()
        if installed:
            T.write_folder(place, installed)
        server = serve({f"{update:016x}/{k}": v for k, v in files.items()}, drop)
        env_here = dict(env, CEMU_TEST_UPDATE_SERVER=f"http://127.0.0.1:{server.server_port}/")
        r = subprocess.run([a.host, "--rpx", a.rpx, "--games", str(work / "games"), "--work", str(folder),
                            "--update", f"{base:016x}:{answer}" + (f":{stored}" if compare else "")],
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, env=env_here, timeout=240)
        server.shutdown()
        (work / f"{case}.txt").write_text(r.stdout)
        clean = not (folder / "mlc01/usr/update_download").exists()
        return r.returncode, r.stdout, place, clean

    whole = f"{len(new)} files as Cemu reads them"
    kept = lambda place: {str(f.relative_to(place)): f.read_bytes() for f in place.rglob("*") if f.is_file()} == old
    damaged = dict(made)
    block = bytearray(made["0000000b"])
    block[150 * 0x10000 + 0x800] ^= 1
    damaged["0000000b"] = bytes(block)
    unsigned = dict(made, tmd=made["tmd"][:0x1DD] + b"\xd1" + made["tmd"][0x1DE:])
    cases = {
        "first": lambda: run("first", made),
        "over": lambda: run("over", made, installed=old),
        "drops": lambda: run("drops", made, installed=old, drop=3_000_000),
        "newest": lambda: run("newest", made, installed=new, compare=False),
        "none": lambda: run("none", {}, compare=False),
        "no": lambda: run("no", made, "no", old, compare=False),
        "cancel": lambda: run("cancel", made, "cancel", old, compare=False),
        "damaged": lambda: run("damaged", damaged, installed=old, compare=False),
        "unsigned": lambda: run("unsigned", unsigned, installed=old, compare=False),
    }
    with ThreadPoolExecutor(2) as pool:
        r = {k: f.result() for k, f in {k: pool.submit(v) for k, v in cases.items()}.items()}
    for case, before in (("first", "none0"), ("over", "v16"), ("drops", "v16")):
        code, out, place, clean = r[case]
        check(code == 0 and f"offered v208 over {before}" in out and "finished: Update v208 is installed." in out and "Cemu has v208" in out, f"{case}: v208 is installed")
        check(whole in out and len([f for f in place.rglob("*") if f.is_file()]) == len(new), f"{case}: its files, no others, as Cemu's own reader has them")
        check(clean, f"{case}: nothing is left behind")
    check("finished: The newest update (v208) is installed already." in r["newest"][1], "the newest is installed: nothing is offered")
    check("finished: There is no update for this game." in r["none"][1] and "Cemu has none" in r["none"][1], "the server has none")
    for case, said in (("no", "finished: Cancelled."), ("cancel", "finished: Cancelled. Nothing was changed."),
                       ("damaged", "failed: The update was not installed: a file arrived damaged. Nothing was changed."),
                       ("unsigned", "failed: The server's answer can't be used: it is not signed by Nintendo.")):
        code, out, place, clean = r[case]
        check(code == 0 and said in out and "Cemu has v16" in out and kept(place) and clean, f"{case}: the older update is as it was")
    print(f"update test: {'FAILED (' + str(len(failures)) + ')' if failures else 'all passed'}")
    if not failures:
        shutil.rmtree(work)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
