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
# Each time a loading screen must hold the boot picture the right way up and the title's name in letters under it; after
# it the boot picture must fill the whole screen, with sizes between the two on the way; and it must be gone over the
# title's own pictures, by way of a mixture of both. The title's start-up sound must be heard meanwhile.
import argparse
import importlib.util
import math
import re
import shutil
import struct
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


def filled(path):
    """whether the boot picture fills the screen"""
    picture = Image.open(path).convert("RGB")
    return all(near(picture.getpixel(at), color) for at, color in (((20, 20), WHITE), ((1900, 20), ORANGE), ((20, 1060), BLUE), ((1900, 1060), BLUE)))


def way(shown):
    """What is wrong with the way into the title, or nothing"""
    screens = [n for n, path in enumerate(shown) if not look(path)]
    if not screens:
        return f"no whole loading screen; the last picture: {look(shown[-1])}"
    whole = [n for n, path in enumerate(shown) if filled(path)]
    if not whole or whole[0] < screens[-1]:
        return "the boot picture never fills the screen after it"
    corner = lambda n: Image.open(shown[n]).convert("RGB").getpixel((1900, 20))
    dim = [n for n in range(screens[-1] + 1, whole[0]) if not near(corner(n), corner(screens[-1])) and not near(corner(n), ORANGE)]
    if not dim:
        return "it does not grow: nothing between the loading screen and the whole picture"
    after = [corner(n) for n in range(whole[-1] + 1, len(shown))]
    if not after or near(after[-1], ORANGE):
        return "the title's own picture never comes"
    if near(after[0], after[-1]):
        return "no mixture of the boot picture and the title's"
    return ""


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
    # its start-up sound: a second of 500 Hz, big-endian, after four bytes of flags and the sample it repeats from
    tone = b"".join(struct.pack(">hh", *(2 * (int(12000 * math.sin(2 * math.pi * 500 * i / 48000)),))) for i in range(48000))
    (game / "meta/bootSound.btsnd").write_bytes(struct.pack(">II", 2, 0) + tone)
    failed = 0
    for start in ("first", "second"):
        log = work / f"{start}.log"
        with open(log, "w") as out:
            code = subprocess.run([a.host.resolve(), "--rpx", a.rpx.resolve(), "--output", "1920x1080", "--games", work / "games",
                                   "--play", "6", "--work", work / "cemu", "--loading-out", work / start],
                                  stdout=out, stderr=subprocess.STDOUT, timeout=120).returncode
        shown = sorted(work.glob(f"{start}-*.png"), key=lambda p: int(p.stem.split("-")[-1]))
        wrong = f"status {code}" if code else way(shown) if shown else "no loading screen"
        failed += bool(wrong)
        ports = [tuple(map(int, m)) for m in re.findall(r"audio port \d+ closed: (\d+) frames, (\d+) waves", log.read_text(errors="replace"))]
        # the first to close is the start-up sound's (the other is the title's own): heard until two seconds after the
        # screen, 500 waves for each second of it
        heard = len(ports) == 2 and ports[0][0] > 96000 and 0.9 < ports[0][1] / (ports[0][0] / 48000 * 500) < 1.05
        failed += not heard
        print(f"loading screen: {start} start's sound: {ports}: {'passed' if heard else 'FAILED'}")
        print(f"loading screen: {start} start: {len(shown)} pictures: {wrong + ': FAILED' if wrong else 'passed'} ({log})")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
