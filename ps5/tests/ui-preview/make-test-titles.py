#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - made-up test titles for the launcher's PC preview.
#
#   ps5/tests/ui-preview/make-test-titles.py OUT_FOLDER [COUNT]
#
# Writes COUNT (default 30) folders shaped like an extracted title's meta/ folder:
#   <OUT>/test-title-NN/meta/meta.xml        the fields Cemu's ParsedMetaXml reads
#   <OUT>/test-title-NN/meta/iconTex.tga     128x128, 32-bit, uncompressed (as the console's)
#   <OUT>/test-title-NN/meta/bootTvTex.tga   1280x720, 24-bit, RLE (a decoder path of its own)
#   <OUT>/test-title-NN/preview.ini          what iosu::pdm and GameInfo2 would say (play time, last
#                                            played, update, DLC): the preview's stand-in for them
# Every name, code, ID and picture is invented: "Test Title NN", "Test Publisher X", abstract shapes.
# Title IDs are 00050000FFxxxx00, a range no released title uses. Some titles have no icon and some
# no boot picture, so the placeholders can be seen.
import math
import random
import sys
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont

PUBLISHERS = ["Test Publisher A", "Test Publisher B", "Test Publisher C", "Sample Studio"]
REGIONS = [4, 2, 1, 7, 6]  # EUR, USA, JPN, all, USA/EUR (CafeConsoleRegion bits)
NO_ICON = {5, 11, 19}
NO_BOOT = {2, 5, 8, 14, 19, 23}
LONG_NAME = {7: "Test Title 07: A Much Longer Name to Show How Text Is Cut",
             2: "Test Title™ 02: Signs® of© a Name № 2²", 3: "テストタイトル 03 ★ 冒険Ⅱ"}


def font(size):
    for candidate in ("/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf", "/usr/share/fonts/TTF/DejaVuSans-Bold.ttf"):
        if Path(candidate).is_file():
            return ImageFont.truetype(candidate, size)
    return ImageFont.load_default()


def hsv(h, s, v):
    i = int(h * 6) % 6
    f = h * 6 - int(h * 6)
    p, q, t = v * (1 - s), v * (1 - f * s), v * (1 - (1 - f) * s)
    r, g, b = [(v, t, p), (q, v, p), (p, v, t), (p, q, v), (t, p, v), (v, p, q)][i]
    return int(r * 255), int(g * 255), int(b * 255)


def picture(seed, w, h, number):
    rng = random.Random(seed)
    hue = rng.random()
    img = Image.new("RGB", (w, h))
    px = img.load()
    top, bottom = hsv(hue, 0.55, 0.95), hsv((hue + 0.08) % 1, 0.75, 0.55)
    for y in range(h):
        t = y / max(1, h - 1)
        row = tuple(int(top[k] * (1 - t) + bottom[k] * t) for k in range(3))
        for x in range(w):
            px[x, y] = row
    draw = ImageDraw.Draw(img, "RGBA")
    scale = w / 128
    for _ in range(7):
        cx, cy = rng.random() * w, rng.random() * h
        r = (0.15 + rng.random() * 0.35) * min(w, h)
        colour = hsv((hue + rng.uniform(-0.15, 0.15)) % 1, 0.4 + rng.random() * 0.5, 0.6 + rng.random() * 0.4)
        if rng.random() < 0.5:
            draw.ellipse([cx - r, cy - r, cx + r, cy + r], fill=colour + (120,))
        else:
            draw.rounded_rectangle([cx - r, cy - r * 0.6, cx + r, cy + r * 0.6], radius=int(r * 0.3), fill=colour + (110,))
    # A horizon line of hills, so it reads as "a picture".
    for i in range(3):
        base = h * (0.62 + 0.1 * i)
        colour = hsv((hue + 0.5 + 0.05 * i) % 1, 0.35, 0.35 + 0.12 * i)
        points = [(0, h)]
        for x in range(0, w + 1, max(1, w // 32)):
            points.append((x, base - math.sin(x / w * math.pi * (2 + i) + seed) * h * 0.06))
        points.append((w, h))
        draw.polygon(points, fill=colour + (200,))
    label = f"{number:02d}"
    f = font(int(46 * scale) if w < 400 else int(180 * w / 1280))
    box = draw.textbbox((0, 0), label, font=f)
    draw.text(((w - (box[2] - box[0])) / 2 - box[0], (h - (box[3] - box[1])) * 0.36 - box[1]), label, font=f,
              fill=(255, 255, 255, 235), stroke_width=max(1, int(2 * scale)), stroke_fill=(0, 0, 0, 90))
    return img


def main():
    out = Path(sys.argv[1])
    count = int(sys.argv[2]) if len(sys.argv) > 2 else 30
    out.mkdir(parents=True, exist_ok=True)
    for n in range(1, count + 1):
        folder = out / f"test-title-{n:02d}"
        meta = folder / "meta"
        meta.mkdir(parents=True, exist_ok=True)
        title_id = 0x00050000FF000000 + (n << 8)
        name = LONG_NAME.get(n, f"Test Title {n:02d}")
        publisher = PUBLISHERS[n % len(PUBLISHERS)]
        region = REGIONS[n % len(REGIONS)]
        version = [0, 16, 32, 48, 64][n % 5]
        (meta / "meta.xml").write_text(f"""<?xml version="1.0" encoding="utf-8"?>
<menu type="complex" access="777">
  <title_version type="unsignedInt" length="4">{version}</title_version>
  <product_code type="string" length="32">WUP-P-T{n:03d}</product_code>
  <content_platform type="string" length="32">WUP</content_platform>
  <company_code type="string" length="8">00TT</company_code>
  <title_id type="hexBinary" length="8">{title_id:016X}</title_id>
  <region type="hexBinary" length="4">{region:08d}</region>
  <longname_en type="string" length="512">{name}</longname_en>
  <shortname_en type="string" length="512">Test Title {n:02d}</shortname_en>
  <publisher_en type="string" length="256">{publisher}</publisher_en>
  <ext_dev_urcc type="unsignedInt" length="4">{int(n % 4 != 1)}</ext_dev_urcc>
  <drc_use type="unsignedInt" length="4">{int(n % 4 != 2)}</drc_use>
</menu>
""")
        if n not in NO_ICON:
            picture(n * 7919, 128, 128, n).convert("RGBA").save(meta / "iconTex.tga", compression=None)
        else:
            (meta / "iconTex.tga").unlink(missing_ok=True)
        if n not in NO_BOOT:
            picture(n * 7919, 1280, 720, n).save(meta / "bootTvTex.tga", compression="tga_rle")
        else:
            (meta / "bootTvTex.tga").unlink(missing_ok=True)
        rng = random.Random(n)
        minutes = 0 if n % 6 == 0 else rng.randint(20, 9000)
        last = "" if minutes == 0 else f"2026-{rng.randint(1, 12):02d}-{rng.randint(1, 28):02d}"
        update = [0, 0, 208, 80, 0][n % 5]
        (folder / "preview.ini").write_text(
            f"minutes={minutes}\nlast={last}\nupdate={update}\ndlc={1 if n % 4 == 1 else 0}\nformat={[1, 2, 3, 4, 1][n % 5]}\n")
    print(f"{count} test titles in {out}")


if __name__ == "__main__":
    main()
