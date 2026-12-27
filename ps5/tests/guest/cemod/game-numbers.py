#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
"""Cemu-PS5 - what trusted.c has to know of the test game: the compiler's options with the program's number (the CRC
patches name it by, as Cemu's RPLLoader works it out), a function's address and its first instruction.

    game-numbers.py game.rpx ADDRESS"""
import struct
import sys
import zlib

rpx = open(sys.argv[1], "rb").read()
address = int(sys.argv[2], 16)
offset, = struct.unpack_from(">I", rpx, 32)
size, count, names = struct.unpack_from(">HHH", rpx, 46)
sections = [struct.unpack_from(">10I", rpx, offset + i * size) for i in range(count)]


def first(kind):
    return next((i for i, s in enumerate(sections) if s[1] == kind and i != names), -1)


crc = zlib.crc32(b"\x7fRPX")
crc = zlib.crc32(struct.pack("<iiii", count, max((i for i, s in enumerate(sections) if s[1] == 2), default=-1), first(3), names), crc)
first_instruction = None
for name, kind, flags, virtual, at, stored, _, _, align, _ in sections:
    data = b"" if kind == 8 else rpx[at:at + stored]
    raw = stored
    if flags & 0x08000000 and kind != 8:
        raw, = struct.unpack_from(">I", data)
        data = zlib.decompress(data[4:])
    crc = zlib.crc32(struct.pack("<IIIIII", name, kind, flags, virtual, raw, align), crc)
    crc = zlib.crc32(data, crc)
    if flags & 4 and virtual <= address < virtual + raw:
        first_instruction, = struct.unpack_from(">I", data, address - virtual)
print(f"-DGAME_MODULE={crc:#x} -DGAME_TARGET={address:#x} -DGAME_EXPECTED={first_instruction:#x}")
