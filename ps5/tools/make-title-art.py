#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Press5elect
# SPDX-License-Identifier: GPL-3.0-or-later
# Additional terms (GPL-3.0 section 7(b)): keep the attributions "Cemu-PS5 by Press5elect" and
# "Crux2 by Press5elect"; see ps5/notices/NOTICE.
"""Cemu-PS5 - the title's two pictures in the console's menu:

  ps5/sce_sys/pic0.dds   behind the title when it is selected (3840x2160)
  ps5/sce_sys/pic1.dds   while the title loads (3840x2160)

    make-title-art.py [--out DIR] [--preview DIR]     (--preview: also as PNG files)

The logo's own look (make-logo-art.py): its dark ground, its blue outline and "Cemu PS5" in the
wordmark's letters (ps5/art/cemu-ps5-logo.png), on a soft light in the outline's blue. How the ground is
lit and where things stand are Crux2's (ps5/tools/make-title-art.py), and so is the compression, which is
PS5_RetroArch's tools/make-title-art.py (Copyright (C) 2026 Mihawk-99, GPL-3.0-or-later): a DX10 header
and BC7_UNORM, as the console's launcher reads it. Needs numpy and Pillow.
"""
import argparse
import importlib.util
import struct
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw, ImageFilter

PS5 = Path(__file__).resolve().parent.parent
WIDTH, HEIGHT = 3840, 2160
BACKGROUND_TOP, BACKGROUND_BOTTOM = np.array([29.0, 38.0, 48.0]), np.array([12.0, 17.0, 23.0])
LIGHT = np.array([10.0, 104.0, 160.0])

spec = importlib.util.spec_from_file_location("make_logo_art", PS5 / "tools/make-logo-art.py")
logo = importlib.util.module_from_spec(spec)
spec.loader.exec_module(logo)


def background(width: int, height: int, light_x: float, light_y: float, light_radius: float) -> np.ndarray:
    """A gradient from top to bottom, a soft light at (light_x, light_y), a darker rim."""
    y = np.linspace(0.0, 1.0, height)[:, None, None]
    img = BACKGROUND_TOP * (1.0 - y) + BACKGROUND_BOTTOM * y
    img = np.broadcast_to(img, (height, width, 3)).copy()

    yy, xx = np.mgrid[0:height, 0:width].astype(np.float32)
    distance = np.sqrt((xx - light_x) ** 2 + (yy - light_y) ** 2) / light_radius
    glow = np.exp(-distance * distance * 1.6)[..., None]
    img += (LIGHT - img) * glow * 0.38

    # rings of light around it, faint
    rings = (np.cos(distance * 9.0) * 0.5 + 0.5) ** 6 * np.exp(-distance * 1.1)
    img += LIGHT * rings[..., None] * 0.035

    # the rim
    rim = ((xx / width - 0.5) ** 2 + (yy / height - 0.5) ** 2) * 1.5
    img *= (1.0 - np.clip(rim, 0.0, 0.55))[..., None]

    # Half a step of noise, so the slow gradient is dithered and shows no bands. (No more than
    # that: noise does not compress, and the title folder has to stay easy to send.)
    rng = np.random.default_rng(1994)
    img += rng.uniform(-0.5, 0.5, size=(height, width, 1))
    return np.clip(img, 0.0, 255.0)


def draw(centre_x, centre_y, width, byline):
    """The outlined name, its middle at the given place; the byline under the name while the title loads."""
    ground = background(WIDTH, HEIGHT, WIDTH * centre_x, HEIGHT * centre_y, HEIGHT * 0.95)
    canvas = Image.fromarray(np.round(ground).astype(np.uint8), "RGB")
    wordmark = Image.open(PS5 / "art/cemu-ps5-logo.png").convert("RGB")
    scale = 2
    height = round(width * (0.36 if byline else 0.31))
    mark = Image.new("L", (width * scale, height * scale), 0)
    ImageDraw.Draw(mark).rounded_rectangle((0, 0, width * scale - 1, height * scale - 1), radius=round(width * 0.075) * scale,
                                           outline=255, width=round(width * 0.0165) * scale)
    outline = mark.resize((width, height), Image.LANCZOS)

    # "Cemu" and "PS5" at the wordmark's own sizes, a space where its hyphen was
    words = [logo.letters(wordmark, logo.CEMU, 120), logo.letters(wordmark, logo.PS5_WORD, 120, logo.HYPHEN_END)]
    size = width * 0.74 / (words[0].width + words[1].width + 75)
    words = [w.resize((round(w.width * size), round(w.height * size)), Image.LANCZOS) for w in words]
    gap = round(75 * size)
    letters = Image.new("L", (width, height), 0)
    x = (width - words[0].width - gap - words[1].width) // 2
    middle = round(height * (0.43 if byline else 0.5))
    for word in words:
        letters.paste(word, (x, middle - word.height // 2))
        x += word.width + gap
    small = Image.new("L", (width, height), 0)
    if byline:
        line = logo.letters(wordmark, logo.BYLINE, 100)
        w = round(width * 0.27)
        line = line.resize((w, round(line.height * w / line.width)), Image.LANCZOS)
        small.paste(line, ((width - w) // 2, round(height * 0.72) - line.height // 2))

    left, top = round(WIDTH * centre_x - width / 2), round(HEIGHT * centre_y - height / 2)
    shadow = Image.new("L", canvas.size, 0)
    for cover in (outline, letters):
        shadow.paste(140, (left + 12, top + 24), cover)
    canvas.paste((4, 7, 10), (0, 0), shadow.filter(ImageFilter.GaussianBlur(20)))
    for cover, ink in ((outline, logo.BLUE), (letters, (255, 255, 255)), (small, (0xB4, 0xC0, 0xCA))):
        canvas.paste(ink, (left, top), cover)
    return canvas


# ---- BC7 mode 6 and the DDS header (PS5_RetroArch's tools/make-title-art.py) ----------------------
# One subset, RGBA endpoints of 7 bits and a p-bit, 4-bit indices.
WEIGHTS = np.array([0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64], dtype=np.int64)


def quantise(e: np.ndarray) -> np.ndarray:
    """Endpoint colours to the 7 stored bits (the p-bit is 1, for alpha 255)."""
    return np.clip(np.round((e - 1.0) / 2.0), 0, 127).astype(np.int64)


def palette(q0: np.ndarray, q1: np.ndarray) -> np.ndarray:
    """The 16 colours two quantised endpoints give, (blocks, 16, 3)."""
    e0, e1 = (q0 * 2 + 1)[:, None, :], (q1 * 2 + 1)[:, None, :]
    w = WEIGHTS[None, :, None]
    return ((64 - w) * e0 + w * e1 + 32) >> 6


def choose(px: np.ndarray, q0: np.ndarray, q1: np.ndarray):
    """Each pixel's best index for these endpoints, and the block's error."""
    pal = palette(q0, q1)
    err = ((px[:, :, None, :] - pal[:, None, :, :]) ** 2).sum(-1)
    idx = err.argmin(-1)
    return idx, np.take_along_axis(err, idx[..., None], -1)[..., 0].sum(-1)


def encode_blocks(px: np.ndarray) -> bytes:
    """BC7 mode 6 for blocks of 16 RGB pixels (blocks, 16, 3), alpha 255."""
    pf = px.astype(np.float64)
    mean = pf.mean(1)
    cen = pf - mean[:, None, :]
    cov = np.einsum('nki,nkj->nij', cen, cen)
    axis = np.ones((len(px), 3)) / np.sqrt(3.0)
    for _ in range(8):
        axis = np.einsum('nij,nj->ni', cov, axis)
        norm = np.sqrt((axis * axis).sum(1, keepdims=True))
        axis = np.where(norm > 1e-9, axis / np.maximum(norm, 1e-9), 1.0 / np.sqrt(3.0))
    proj = np.einsum('nki,ni->nk', cen, axis)
    q0 = quantise(mean + proj.min(1, keepdims=True) * axis)
    q1 = quantise(mean + proj.max(1, keepdims=True) * axis)
    idx, err = choose(px, q0, q1)
    # One least-squares refit of the endpoints to the chosen indices
    w = WEIGHTS[idx].astype(np.float64) / 64.0
    a, b, c = ((1 - w) ** 2).sum(1), ((1 - w) * w).sum(1), (w * w).sum(1)
    d0 = ((1 - w)[..., None] * pf).sum(1)
    d1 = (w[..., None] * pf).sum(1)
    det = a * c - b * b
    ok = det > 1e-9
    safe = np.where(ok, det, 1.0)[:, None]
    r0 = quantise(np.where(ok[:, None], (c[:, None] * d0 - b[:, None] * d1) / safe, mean))
    r1 = quantise(np.where(ok[:, None], (a[:, None] * d1 - b[:, None] * d0) / safe, mean))
    idx2, err2 = choose(px, r0, r1)
    better = (err2 < err)[:, None]
    q0, q1 = np.where(better, r0, q0), np.where(better, r1, q1)
    idx = np.where(better, idx2, idx)
    # The first pixel's index is stored in 3 bits: swap the ends if it needs 4
    swap = idx[:, 0] >= 8
    q0, q1 = np.where(swap[:, None], q1, q0), np.where(swap[:, None], q0, q1)
    idx = np.where(swap[:, None], 15 - idx, idx)

    lo = np.full(len(px), 1 << 6, dtype=np.uint64)   # mode 6
    hi = np.zeros(len(px), dtype=np.uint64)
    pos = 7

    def put(value: np.ndarray, bits: int):
        nonlocal pos
        for bit in range(bits):
            v = ((value >> bit) & 1).astype(np.uint64)
            if pos < 64:
                lo[:] |= v << np.uint64(pos)
            else:
                hi[:] |= v << np.uint64(pos - 64)
            pos += 1

    for ch in range(3):
        put(q0[:, ch], 7)
        put(q1[:, ch], 7)
    alpha = np.full(len(px), 127, dtype=np.int64)
    put(alpha, 7)
    put(alpha, 7)
    one = np.ones(len(px), dtype=np.int64)
    put(one, 1)   # P0
    put(one, 1)   # P1
    put(idx[:, 0], 3)
    for i in range(1, 16):
        put(idx[:, i], 4)
    out = np.empty(len(px) * 2, dtype="<u8")
    out[0::2], out[1::2] = lo, hi
    return out.tobytes()


def bc7(img: np.ndarray) -> bytes:
    """The picture as BC7 blocks, row of blocks by row of blocks."""
    rgb = np.clip(np.round(img), 0, 255).astype(np.int64)
    by, bx = HEIGHT // 4, WIDTH // 4
    blocks = rgb.reshape(by, 4, bx, 4, 3).transpose(0, 2, 1, 3, 4).reshape(by * bx, 16, 3)
    step = bx * 16
    return b"".join(encode_blocks(blocks[i:i + step]) for i in range(0, len(blocks), step))


def dds_header() -> bytes:
    """The DDS header of the launcher art the console has shown: DX10, BC7_UNORM
    (98), 2D, one level, straight alpha."""
    DDSD_CAPS, DDSD_HEIGHT, DDSD_WIDTH, DDSD_PIXELFORMAT = 0x1, 0x2, 0x4, 0x1000
    DDSD_MIPMAPCOUNT, DDSD_LINEARSIZE = 0x20000, 0x80000
    flags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PIXELFORMAT | DDSD_MIPMAPCOUNT | DDSD_LINEARSIZE
    linear = WIDTH * HEIGHT               # BC7: 16 bytes a 4x4 block, one byte a pixel
    header = struct.pack("<4sIIIIIII", b"DDS ", 124, flags, HEIGHT, WIDTH, linear, 1, 1)
    header += b"\0" * 44                  # reserved
    header += struct.pack("<II4sIIIII", 32, 0x4, b"DX10", 0, 0, 0, 0, 0)
    header += struct.pack("<IIIII", 0x1000, 0, 0, 0, 0)   # caps: texture
    header += struct.pack("<IIIII", 98, 3, 0, 1, 1)       # BC7_UNORM, TEXTURE2D, array 1, straight alpha
    assert len(header) == 148
    return header


def decode_mode6(data: bytes) -> np.ndarray:
    """The picture back from the blocks above (mode 6 only): the check on the encoder."""
    words = np.frombuffer(data, dtype="<u8")
    lo, hi = words[0::2], words[1::2]

    def bits(position: int, count: int) -> np.ndarray:
        out = np.zeros(len(lo), dtype=np.int64)
        for bit in range(count):
            p = position + bit
            v = ((lo >> np.uint64(p)) if p < 64 else (hi >> np.uint64(p - 64))) & np.uint64(1)
            out |= v.astype(np.int64) << bit
        return out

    assert (bits(0, 7) == 64).all(), "a block is not mode 6"
    position = 7
    ends = np.zeros((len(lo), 2, 3), dtype=np.int64)
    for ch in range(3):
        for end in range(2):
            ends[:, end, ch] = bits(position, 7)
            position += 7
    position += 14 + 2  # alpha endpoints, the two p-bits (both 1)
    indices = np.zeros((len(lo), 16), dtype=np.int64)
    indices[:, 0] = bits(position, 3)
    position += 3
    for i in range(1, 16):
        indices[:, i] = bits(position, 4)
        position += 4
    pal = palette(ends[:, 0], ends[:, 1])
    px = np.take_along_axis(pal, indices[..., None].repeat(3, -1), 1)
    by, bx = HEIGHT // 4, WIDTH // 4
    return px.reshape(by, bx, 4, 4, 3).transpose(0, 2, 1, 3, 4).reshape(HEIGHT, WIDTH, 3)


def main() -> int:
    parser = argparse.ArgumentParser(description="Draw the title's pictures for the console's menu.")
    parser.add_argument("--out", type=Path, default=PS5 / "sce_sys")
    parser.add_argument("--preview", type=Path)
    args = parser.parse_args()
    for folder in (args.out, args.preview):
        if folder:
            folder.mkdir(parents=True, exist_ok=True)
    # Selected: the console writes the title's name and its buttons over the lower left, so the name stands
    # to the right and nothing else is written.
    for name, picture in (("pic0", draw(0.70, 0.36, 1750, False)), ("pic1", draw(0.5, 0.46, 2200, True))):
        img = np.asarray(picture, dtype=np.float64)
        if args.preview:
            picture.save(args.preview / f"{name}.png")
        blocks = bc7(img)
        (args.out / f"{name}.dds").write_bytes(dds_header() + blocks)
        error = decode_mode6(blocks).astype(np.float64) - img
        psnr = 10.0 * np.log10(255.0 * 255.0 / max(float((error ** 2).mean()), 1e-9))
        print(f"{name}.dds: {148 + len(blocks)} bytes, {psnr:.1f} dB against the drawing")
        if psnr < 38.0:
            print(f"{name}: the compressed picture is too far from the drawing", file=sys.stderr)
            return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
