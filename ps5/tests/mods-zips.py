#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
"""The ZIP files ps5/tests/mods_test.cpp adds: packed the ways mods are, and damaged ones."""
import struct
import sys
import zipfile
from pathlib import Path

out = Path(sys.argv[1])
out.mkdir(parents=True, exist_ok=True)


def pack(name, files, method=zipfile.ZIP_DEFLATED):
    with zipfile.ZipFile(out / name, "w", method) as z:
        for path, data in files.items():
            z.writestr(path, data)


with zipfile.ZipFile(out / "Flat Mod.zip", "w", zipfile.ZIP_DEFLATED) as z:
    z.writestr("content/", b"")
    z.writestr("content/Text/hello.txt", b"h" * 3000)
    z.writestr("content/raw.bin", b"raw", zipfile.ZIP_STORED)
    z.writestr("readme.txt", b"read me")
    z.comment = b"PK\x05\x06 a comment that looks like an end record" + b"." * 40
pack("card.zip", {"wiiu/sdcafiine/0005000010AABB00/Deep/content/d.bin": b"d", "wiiu/sdcafiine/0005000010AABB00/Other One/content/o.bin": b"o"})
info = "Back\\content\\b\\s.bin"
pack("backslash.zip", {"Back/content/b/s.bin": b"bs"})
data = (out / "backslash.zip").read_bytes().replace(b"Back/content/b/s.bin", info.encode())
(out / "backslash.zip").unlink()
(out / "backslash.ZIP").write_bytes(data)
pack("macos.zip", {"Mac/content/m.bin": b"m", "__MACOSX/Mac/content/._m.bin": b"x", "Mac/content/.DS_Store": b"x"})
pack("large.zip", {"content/zeros.bin": bytes(40_000_000)})
with zipfile.ZipFile(out / "zip64.zip", "w") as z:
    with z.open("content/six.bin", "w", force_zip64=True) as f:
        f.write(b"sixty-four")
# the sizes and the place in the list only in the ZIP64 field, and a ZIP64 end record
raw = bytearray((out / "zip64.zip").read_bytes())
end = raw.rindex(b"PK\x05\x06")
at = struct.unpack_from("<I", raw, end + 16)[0]
entry = bytearray(raw[at:end])
size, packed = struct.unpack_from("<I", entry, 24)[0], struct.unpack_from("<I", entry, 20)[0]
name = struct.unpack_from("<H", entry, 28)[0]
field = struct.pack("<HHQQQ", 1, 24, size, packed, 0)
struct.pack_into("<II", entry, 20, 0xFFFFFFFF, 0xFFFFFFFF)
struct.pack_into("<H", entry, 30, len(field))
struct.pack_into("<I", entry, 42, 0xFFFFFFFF)
entry = entry[:46 + name] + field
record = struct.pack("<IQHHIIQQQQ", 0x06064B50, 44, 45, 45, 0, 0, 1, 1, len(entry), at)
locator = struct.pack("<IIQI", 0x07064B50, 0, at + len(entry), 1)
tail = struct.pack("<IHHHHIIH", 0x06054B50, 0, 0, 0xFFFF, 0xFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0)
(out / "zip64.zip").write_bytes(bytes(raw[:at]) + bytes(entry) + record + locator + tail)
pack("escape.zip", {"content/fine.bin": b"f", "content/../../../evil.bin": b"e", "../content/evil.bin": b"e"})
pack("broken.zip", {"content/b.bin": bytes(range(256)) * 40}, zipfile.ZIP_STORED)
raw = bytearray((out / "broken.zip").read_bytes())
raw[500] ^= 1
(out / "broken.zip").write_bytes(raw)
(out / "cut.zip").write_bytes((out / "large.zip").read_bytes()[:20000])
pack("password.zip", {"Locked/content/m.bin": b"m"})
raw = bytearray((out / "password.zip").read_bytes())
for mark, place in ((b"PK\x03\x04", 6), (b"PK\x01\x02", 8)):
    at = 0
    while (at := raw.find(mark, at)) >= 0:
        raw[at + place] |= 1
        at += 4
(out / "password.zip").write_bytes(raw)
(out / "text.zip").write_text("this is no archive at all, whatever its name says it is")
(out / "seven.7z").write_bytes(b"7z\xbc\xaf\x27\x1c" + bytes(100))
pack("lzma.zip", {"content/l.bin": b"l" * 1000}, zipfile.ZIP_LZMA)
pack("twins.zip", {"a/Mod/content/1.bin": b"1", "b/Mod/content/2.bin": b"2"})
