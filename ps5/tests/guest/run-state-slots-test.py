#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
#
# Cemu-PS5 - the In-Game Menu's save states (frontend/StateSlots.h) of a title in the game list, as the menu makes them:
# saved while paused, with a picture and the time; loaded in the same run and by a new process; replaced; deleted;
# refused when a file is damaged or from another version. What states have in common is stored once (shared<N>.pack), and
# goes with the last state that needs it. A game is started from a state, with the Community Patches the state was made
# with, whatever the player has chosen since, and the player's choice is back afterwards. The title is the graphics
# program, which counts its pictures in the picture (lower left): after a load it must stand near where it was saved.
#
#   run-state-slots-test.py WORK --titles FOLDER --host cemu-guest-host
import argparse
import importlib.util
import pathlib
import re
import shutil
import struct
import subprocess
import sys
import time

from PIL import Image, ImageChops, ImageStat

here = pathlib.Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("settings_live", here / "run-settings-live.py")
live = importlib.util.module_from_spec(spec)
spec.loader.exec_module(live)
INFO_PART = 8
# A patch whose second category depends on the first: Tall has T1 and T2 alone, Wide W1 and W2.
PRESETS = "[Default]\n$shape = 1\n$width = 640\n$height = 360\n\n" + "".join(f"[Preset]\nname = {name}\ncategory = {category}\n{rest}\n\n" for category, name, rest in (
    ("Size", "W1", "condition = $shape == 1\n$width = 640\n$height = 360"), ("Size", "W2", "condition = $shape == 1\n$width = 960\n$height = 540"),
    ("Size", "T1", "condition = $shape == 2\n$width = 1920\n$height = 1080"), ("Size", "T2", "condition = $shape == 2\n$width = 2560\n$height = 1440"),
    ("Shape", "Wide", "$shape = 1"), ("Shape", "Tall", "$shape = 2")))


def counted(file):
    """the program's own number of the picture: eight squares, the highest bit first"""
    image = Image.open(file).convert("L")
    w, h = image.size
    return sum(1 << (7 - bit) for bit in range(8) if image.getpixel(((40 + bit * 22) * w // 1280, 678 * h // 720)) > 128)


def info(state):
    """what stands first in a state: the time, the picture's size and its pixels"""
    data = state.read_bytes()
    part, _, size = struct.unpack_from("<IIQ", data, 16)
    assert part == INFO_PART
    _, made, w, h, count = struct.unpack_from("<IQiiI", data, 32)
    return made, (w, h), Image.frombytes("RGB", (w, h), data[56:56 + count])


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("work", type=pathlib.Path)
    parser.add_argument("--titles", required=True, type=pathlib.Path)
    parser.add_argument("--host", required=True, type=pathlib.Path)
    options = parser.parse_args()
    work = options.work.resolve()
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    live.title(work / "games/a", (options.titles / "cemu-gfx-test.rpx").read_bytes(), "base", "cemu-gfx-test.rpx", "scene=3d frames=20000")
    failures = 0

    def check(right, what):
        nonlocal failures
        failures += not right
        print(f"state slots: {what}: {'ok' if right else 'FAILED'}")

    settings = work / "settings.xml" # the test host starts with new settings: the player's are kept here from run to run

    def run(name, *lines, more=()):
        if settings.exists():
            more = (*more, "--settings", settings)
        script = work / f"{name}.txt"
        script.write_text("".join(f"{i * 0.4 + 0.5:.1f} {line}\n" for i, line in enumerate((*lines, "end"))))
        done = subprocess.run([options.host.resolve(), "--title-test", "--games", work / "games", "--work", work / "cemu", "--play", "60", "--script", script, *more],
                              capture_output=True, text=True, errors="replace", timeout=100)
        shutil.copy(work / "cemu/config/settings.xml", settings)
        (work / f"{name}.log").write_text(done.stdout + done.stderr)
        if done.returncode and "--play-state" not in more:
            print((done.stdout + done.stderr)[-1500:])
        return done.returncode == 0, re.findall(r"^play: (.*)$", done.stdout, re.M)

    def slot(n):
        return next((work / "cemu").rglob(f"saveStates/*/slot{n}.state"), None)

    def packs():
        return sorted((work / "cemu").rglob("saveStates/*/shared*.pack"))

    def near(a, b, most=60):
        return (counted(work / b) - counted(work / a)) % 256 <= most

    start = int(time.time())
    ok, says = run("first", f"shot {work}/a.png", "save 1", "press 0", "press 0", "press 0", f"shot {work}/b.png", "save 2", "load 1", f"shot {work}/c.png", "delete 3!")
    check(ok, "saved twice, went back to the first, and an empty slot is not deleted")
    check(all(text in says for text in ("Slot 1 saved.", "Slot 2 saved.", "Slot 1 loaded.")), "each says so")
    check(near("a.png", "c.png") and not near("b.png", "c.png"), f"the picture after going back ({[counted(work / f'{n}.png') for n in 'abc']})")
    made, size, picture = info(slot(1))
    check(start <= made <= time.time() and size == (480, 270), f"the state has its time and a picture of {size[0]}x{size[1]}")
    whole = Image.open(work / "a.png").convert("RGB").resize(size)
    difference = sum(ImageStat.Stat(ImageChops.difference(picture, whole)).mean) / 3
    check(difference < 12, f"the picture is the game's (off by {difference:.1f} of 255 on average)")
    check(not list((work / "cemu").rglob("*.new")), "no unfinished file is left")
    first, second = packs()[0].stat().st_size, sum(file.stat().st_size for file in packs()[1:])
    # (with nothing shared it is as large as the first; what the scene changes in between is a fifth to a quarter of that)
    check(second < first / 2, f"the second state stores only what the first has not ({first} bytes, then {second})")

    ok, says = run("again", "load 2", f"shot {work}/d.png", "save 1", "delete 2")
    check(ok and near("b.png", "d.png"), f"a new process goes on from the second ({counted(work / 'd.png')})")
    check(slot(2) is None and slot(1) is not None and info(slot(1))[0] >= made, "one replaced, one deleted")

    ok, _ = run("start", f"shot {work}/f.png", more=("--play-state", "1"))
    check(ok and near("d.png", "f.png"), f"the game starts from a state ({counted(work / 'f.png')})")

    patches = work / "packs"
    live.pack(patches / "size", "Resolution", """[TextureRedefine]
width = 1280
height = 720
formats = 0x01a,0x41a
overwriteWidth = $width
overwriteHeight = $height""", PRESETS)
    live.pack(patches / "second", "Second", "")
    given = ("--graphic-pack-folder", patches)
    ok, says = run("patched", f"shot {work}/g.png", "save 3", more=(*given, "--play-patch", "Resolution=on;Resolution=Shape/Tall;Resolution=Size/T2"))
    check(ok and "patch Resolution on T2 Tall" in says, "a state made with a patch and presets of it")
    ok, says = run("other", "load 3", more=(*given, "--play-patch", "Resolution=Shape/Wide;Resolution=Size/W2;Second=on"))
    check(ok and {"patch Resolution on W2 Wide", "patch Second on"} <= set(says) and any("starts again" in text for text in says), "with other patches, loading it starts the game again")
    ok, says = run("restarted", f"shot {work}/h.png", more=(*given, "--play-state", "3"))
    check(ok and near("g.png", "h.png") and [text for text in says if text.startswith("patch")] == ["patch Resolution on T2 Tall", "patch Second off", "patch Resolution on W2 Wide", "patch Second on"],
          "it starts with the state's patches and presets, and the player's own are back after it")
    ok, says = run("own", more=given)
    check(ok and {"patch Resolution on W2 Wide", "patch Second on"} <= set(says), "the player's own are still what is saved")
    ok, says = run("gone", more=("--play-state", "3"))
    check(not ok and any("not there any more" in text for text in says), "without the patch in the list the game says so")
    run("tidy", "delete 3")

    good = slot(1).read_bytes()
    damaged = bytearray(good)
    damaged[len(good) // 2] ^= 1
    slot(1).write_bytes(damaged)
    slot(1).with_name("slot2.state").write_bytes(good[:len(good) // 2])
    slot(1).with_name("slot3.state").write_bytes(good[:8] + struct.pack("<I", 999) + good[12:])
    ok, says = run("bad", "load 1!", "load 2!", "load 3!", f"shot {work}/e.png")
    check(ok, "a damaged one, half of one and another version's are refused, and the game goes on")
    print("\n".join("state slots:   " + text for text in says if text.startswith("Not")))
    slot(1).write_bytes(good)
    for n in (2, 3):
        slot(n).unlink()
    pack = packs()[0]
    whole = pack.read_bytes()
    damaged = bytearray(whole)
    damaged[len(whole) // 2] ^= 1
    pack.write_bytes(damaged)
    ok, _ = run("bad-pack", "load 1!", f"shot {work}/i.png")
    check(ok, "a state whose shared file is damaged is refused, and the game goes on")
    pack.unlink()
    ok, says = run("no-pack", f"shot {work}/j.png", more=("--play-state", "1"))
    check(not ok and any("NOT loaded" in text for text in says) and (work / "j.png").exists(), "without its shared file the game starts from the beginning")
    pack.write_bytes(whole)
    ok, _ = run("last", "load 1", "delete 1")
    check(ok and not packs(), "the shared files go with the last state")
    print(f"state slots: {'FAILED' if failures else 'all passed'}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
