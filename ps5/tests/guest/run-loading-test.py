#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 loading screen test - the screen a game's stored shaders load behind, in the running emulator.
#
#   run-loading-test.py WORK --rpx cemu-gfx-test.rpx --host cemu-guest-host
#
# The graphics test program is made a title with a boot picture (orange above, blue below, a white corner at the top
# left) and played twice (cemu-guest-host --play, --loading-out): the second start finds stored shaders and pipelines.
# Each time the last loading screen before the title's first picture must hold the boot picture the right way up, and
# the title's name in letters under it.
import argparse
import importlib.util
import shutil
import subprocess
import sys
from pathlib import Path

from PIL import Image

HERE = Path(__file__).resolve().parent
ORANGE, BLUE, WHITE = (230, 120, 20), (20, 60, 160), (240, 240, 240)


def near(pixel, color):
    return all(abs(a - b) <= 6 for a, b in zip(pixel, color))


def look(path):
    """What is wrong with a loading screen (1920x1080), or nothing. WiiUInGame.cpp places it."""
    picture = Image.open(path).convert("RGB")
    if picture.size != (1920, 1080):
        return f"its size is {picture.size}"
    for what, at, color in (("the white corner", (560, 150), WHITE), ("the picture's top", (1300, 150), ORANGE),
                            ("the picture's bottom", (960, 600), BLUE)):
        if not near(picture.getpixel(at), color):
            return f"{what} is {picture.getpixel(at)}, not {color}"
    name = picture.crop((600, 700, 1320, 760)).convert("L")
    low, high = name.getextrema()
    return "" if high - low > 90 else f"no name under the picture ({low} to {high})"


def main():
    ap = argparse.ArgumentParser(description="Cemu-PS5 loading screen test")
    ap.add_argument("work", type=Path)
    ap.add_argument("--rpx", type=Path, required=True)
    ap.add_argument("--host", type=Path, required=True)
    a = ap.parse_args()
    spec = importlib.util.spec_from_file_location("live", HERE / "run-settings-live.py")
    live = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(live)

    work = a.work.resolve()
    shutil.rmtree(work, ignore_errors=True)
    game = work / "games/title"
    live.title(game, a.rpx.read_bytes(), "base", "cemu-gfx-test.rpx", "scene=3d frames=2000")
    boot = Image.new("RGB", (1280, 720), BLUE)
    boot.paste(ORANGE, (0, 0, 1280, 240))
    boot.paste(WHITE, (0, 0, 200, 120))
    boot.save(game / "meta/bootTvTex.tga")  # Pillow stores the last line first, as the console's files do
    failed = 0
    for start in ("first", "second"):
        log = work / f"{start}.log"
        with open(log, "w") as out:
            code = subprocess.run([a.host.resolve(), "--rpx", a.rpx.resolve(), "--output", "1920x1080", "--games", work / "games",
                                   "--play", "1", "--work", work / "cemu", "--loading-out", work / start],
                                  stdout=out, stderr=subprocess.STDOUT, timeout=120).returncode
        shown = sorted(work.glob(f"{start}-*.png"), key=lambda p: int(p.stem.split("-")[-1]))
        wrong = f"status {code}" if code else look(shown[-1]) if shown else "no loading screen"
        failed += bool(wrong)
        print(f"loading screen: {start} start: {len(shown)} pictures: {wrong + ': FAILED' if wrong else 'passed'} ({log})")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
