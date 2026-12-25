#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
"""Cemu-PS5 - the logo: a dark tile with one blue outline and "Cemu" over "PS5" in white, and the wide
banner in the same style, "Cemu-PS5" on one line with "by Press5elect" under it.

    make-logo-art.py

The letters are the shapes of the wordmark (ps5/art/cemu-ps5-logo.png), cut out by their distance from
its near-white background and drawn white; the square logo leaves the hyphen out. The tiles and the outlines are drawn
larger and brought down with Lanczos.

Writes:
  ps5/art/cemu-button.png   512x512, the logo on the launcher's Home
  ps5/sce_sys/icon0.png     the same picture, the home-screen icon
  ps5/art/cemu-banner.png   1920x640, About and the splash
"""
import sys
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw

PS5 = Path(__file__).resolve().parent.parent
SIZE = 512
DRAWN = 2048  # the layout below is in units of 1/1024 of the side
BLUE = (0x0A, 0x9B, 0xE8)
TOP, BOTTOM = (0x1D, 0x26, 0x30), (0x0C, 0x11, 0x17)
# the words' boxes in the wordmark, clear of the hyphen between them
CEMU, PS5_WORD = (262, 226, 1185, 441), (1258, 226, 1915, 441)
WORD, BYLINE = (262, 226, 1915, 441), (700, 452, 1480, 562)  # "Cemu-PS5"; "by Press5elect"
BANNER = (1920, 640)
HYPHEN_END = (1258, 318, 1265, 362)  # the hyphen's tip reaches into the second box


def units(value):
    return round(value * DRAWN / 1024)


def letters(wordmark, box, ink, blank=None):
    """The word's coverage: 0 on the background, 255 where the letter is solid."""
    red, green, blue = wordmark.split()
    darkest = ImageChops.darker(ImageChops.darker(red, green), blue)
    cover = darkest.point([round(255 * min(1.0, max(0.0, (255 - v - 22) / (ink - 22)))) for v in range(256)])
    if blank:
        cover.paste(0, blank)
    cover = cover.crop(box)
    return cover.crop(cover.getbbox())


def dark_tile(width, height):
    tile = Image.new("RGB", (1, height))
    for y in range(height):
        t = y / (height - 1)
        tile.putpixel((0, y), tuple(round(a + (b - a) * t) for a, b in zip(TOP, BOTTOM)))
    return tile.resize((width, height))


def banner(wordmark):
    scale = 3
    width, height = BANNER[0] * scale, BANNER[1] * scale
    tile = dark_tile(width, height)
    inset = 44 * scale
    ImageDraw.Draw(tile).rounded_rectangle((inset, inset, width - inset - 1, height - inset - 1), radius=112 * scale,
                                           outline=BLUE, width=24 * scale)
    for cover, shown, middle, ink in ((letters(wordmark, WORD, 120), 1240, 284, (255, 255, 255)),
                                      (letters(wordmark, BYLINE, 100), 500, 452, (0xB4, 0xC0, 0xCA))):
        w = shown * scale
        cover = cover.resize((w, round(cover.height * w / cover.width)), Image.LANCZOS)
        tile.paste(ink, ((width - w) // 2, middle * scale - cover.height // 2), cover)
    return tile.resize(BANNER, Image.LANCZOS)


def main():
    wordmark = Image.open(PS5 / "art/cemu-ps5-logo.png").convert("RGB")
    tile = dark_tile(DRAWN, DRAWN)
    ImageDraw.Draw(tile).rounded_rectangle((units(90), units(90), units(934) - 1, units(934) - 1), radius=units(190),
                                           outline=BLUE, width=units(44))
    for cover, width, top in ((letters(wordmark, CEMU, 185), 590, 350),
                              (letters(wordmark, PS5_WORD, 200, HYPHEN_END), 450, 526)):
        w = units(width)
        cover = cover.resize((w, round(cover.height * w / cover.width)), Image.LANCZOS)
        tile.paste((255, 255, 255), ((DRAWN - w) // 2, units(top)), cover)
    logo = tile.resize((SIZE, SIZE), Image.LANCZOS)
    for name in ("art/cemu-button.png", "sce_sys/icon0.png"):
        logo.save(PS5 / name, optimize=True)
    banner(wordmark).save(PS5 / "art/cemu-banner.png", optimize=True)
    print(f"art/cemu-button.png and sce_sys/icon0.png: {SIZE}x{SIZE}; art/cemu-banner.png: {BANNER[0]}x{BANNER[1]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
