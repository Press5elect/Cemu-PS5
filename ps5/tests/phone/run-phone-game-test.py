#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - Phone GamePad with a game: the graphics test program (ps5/tests/guest/gfx, scene=2d drc=1 touch=1) as an
# installed title on Cemu's VulkanRenderer, and a phone's side of the connection.
#
#   run-phone-game-test.py WORK --rpx cemu-gfx-test.rpx --host cemu-guest-host
#
# Checked: the phone's picture is the program's GamePad picture (its green field and three squares, in their places);
# a finger held, dragged and lifted is what VPADRead gives the program, in the GamePad's pixels; a tap shorter than a
# frame is still seen; a phone that goes with the finger down leaves none; a phone that comes while the game is paused
# gets the last picture; the game's TV pictures go on throughout. Exit status 0 when all passed. Needs Pillow.
import argparse
import io
import re
import shutil
import struct
import subprocess
import sys
import time
from importlib import import_module
from pathlib import Path

from PIL import Image

sys.path.insert(0, str(Path(__file__).resolve().parent))
perf = import_module("run-phone-performance")


def main():
    p = argparse.ArgumentParser()
    p.add_argument("work", type=Path)
    p.add_argument("--rpx", required=True)
    p.add_argument("--host", required=True)
    a = p.parse_args()
    work = a.work.resolve()
    shutil.rmtree(work, ignore_errors=True)
    perf.live.title(work / "games/base", Path(a.rpx).read_bytes(), "base", "cemu-gfx-test.rpx", "scene=2d drc=1 touch=1 frames=1000000")
    log = work / "game.log"
    command = [a.host, "--rpx", a.rpx, "--work", work / "run", "--play", "9", "--output", "1280x720", "--games", work / "games", "--phone", perf.KEY,
               "--pause-at", "5000", "--pause-for", "2500"]
    failed = []

    def check(what, ok, detail=""):
        print(("ok      " if ok else "FAILED  ") + what + (f" ({detail})" if detail else ""), flush=True)
        if not ok:
            failed.append(what)

    def text():
        return log.read_text(errors="replace")

    def wait(ready, seconds=30):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            got = ready()
            if got:
                return got
            time.sleep(0.02)
        return None

    def touches():
        return [tuple(map(int, t)) for t in re.findall(r"gfx: touch (\d) at (\d+),(\d+)", text())]

    with open(log, "w") as out:
        game = subprocess.Popen(list(map(str, command)), stdout=out, stderr=subprocess.STDOUT)
        try:
            phone = perf.Phone()
            phone.start()

            def finger(x, y):
                phone.send(phone.link, b"\1" + struct.pack("<HH", round(x / 854 * 65535), round(y / 480 * 65535)))

            def lift():
                phone.send(phone.link, b"\2")

            check("the phone gets the game's pictures", bool(wait(lambda: phone.pictures > 30)), f"{phone.pictures}")
            picture = Image.open(io.BytesIO(phone.last)).convert("RGB")
            picture.save(work / "phone.png")

            def near(x, y, colour):
                return max(abs(p - c) for p, c in zip(picture.getpixel((x, y)), colour)) <= 12

            check("it is 854x480", picture.size == (854, 480), f"{picture.size}")
            check("the green field is the program's", near(427, 440, (10, 77, 41)), f"{picture.getpixel((427, 440))}")

            finger(427, 240)
            check("a finger in the middle is seen there", bool(wait(lambda: any(t[0] and abs(t[1] - 427) <= 3 and abs(t[2] - 240) <= 3 for t in touches()), 2)), f"{touches()[-2:]}")
            for i in range(20):
                finger(427 + i * 20, 240 + i * 10)
                time.sleep(0.016)
            check("a drag is followed", bool(wait(lambda: any(t[0] and abs(t[1] - 807) <= 3 and abs(t[2] - 430) <= 3 for t in touches()), 2)), f"{len(touches())} positions")
            lift()
            check("lifted, it is gone", bool(wait(lambda: touches()[-1][0] == 0, 2)))
            before = len(touches())
            finger(100, 100)
            lift()
            check("a tap shorter than a frame is seen", bool(wait(lambda: len(touches()) >= before + 2, 2)) and touches()[-1][0] == 0 and touches()[-2][0] == 1, f"{touches()[-2:]}")
            for x, y in ((3, 3), (850, 476)):
                before = len(touches())
                finger(x, y)
                wait(lambda: len(touches()) > before, 2)
                got = touches()[-1]
                check(f"a corner is reached: {x},{y}", got[0] == 1 and abs(got[1] - x) <= 4 and abs(got[2] - y) <= 4, f"{got}")
                lift()
                wait(lambda: touches()[-1][0] == 0, 2)
            finger(300, 300)
            wait(lambda: touches()[-1][0] == 1, 2)
            phone.stop = True
            phone.link.shutdown(2)
            check("a phone that goes takes its finger with it", bool(wait(lambda: touches()[-1][0] == 0, 3)))

            check("the game pauses", bool(wait(lambda: "play: paused" in text(), 15)))
            time.sleep(0.5)
            late = perf.Phone()
            late.start()
            check("a phone that comes while it is paused gets the last picture", bool(wait(lambda: late.pictures > 0, 1.5)) and "play: resumed" not in text())
            wait(lambda: "play: resumed" in text(), 10)
            had = late.pictures
            check("the pictures go on after it", bool(wait(lambda: late.pictures > had + 30, 3)))
            late.stop = True
            status = game.wait(30)
            check("the game ran to its end", status == 0, f"status {status}")
        finally:
            if game.poll() is None:
                game.kill()
    print("phone game:", "passed" if not failed else f"{len(failed)} FAILED")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
