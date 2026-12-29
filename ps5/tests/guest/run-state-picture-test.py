#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
"""Cemu-PS5 - save states (src/Cafe/SaveState) of a program that draws: guest/gfx, whose picture 60 is the same in every run.

Each scene runs once without a state, once while states are made, once more and back to its first state, and from each of the
states in a process of its own. Every one of them must show the same picture 60, to the byte. The scenes draw everything anew
in each picture, so this says nothing about a texture that was drawn once and is kept (08-save-states.md, stage 3).

A program that waits for the GPU in the middle of a picture (query) can have its state made there. What was drawn of that one
picture is not in the state: the picture is not shown and not counted here, so its 60th is then picture 61 of the plain run.

Usage: run-state-picture-test.py WORK --rpx cemu-gfx-test.rpx --host CEMU_GUEST_HOST [--jobs N]
"""
import argparse
import concurrent.futures
import pathlib
import re
import shutil
import subprocess
import sys

PICTURE = 60
SCENES = {"3d": "scene=3d", "query": "scene=3d query=1", "gamepad": "scene=2d drc=2", "depth": "scene=depth", "readback": "scene=2d readback=1", "copy": "scene=2d copy=1"}
WAITS_IN_PICTURE = {"query"}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("work", type=pathlib.Path)
    parser.add_argument("--rpx", required=True, type=pathlib.Path)
    parser.add_argument("--host", required=True, type=pathlib.Path)
    parser.add_argument("--jobs", type=int, default=3)
    options = parser.parse_args()
    shutil.rmtree(options.work, ignore_errors=True)
    options.work.mkdir(parents=True)
    failures, checks, loads = [], 0, 0

    def run(scene, name, *arguments, picture=PICTURE):
        """the program's exit code, the picture and what the host said"""
        base = (options.work / f"{scene}-{name}").resolve()
        command = [options.host.resolve(), "--rpx", options.rpx.resolve(), "--mode", "multicore", "--args", f"{SCENES[scene]} frames=90", "--capture", str(picture),
                   "--capture-out", f"{base}.ppm", "--work", base, "--timeout", "50", *map(str, arguments)]
        done = subprocess.run(command, capture_output=True, text=True, errors="replace", timeout=100)
        shutil.rmtree(base, ignore_errors=True)
        shown = pathlib.Path(f"{base}.ppm")
        return done.returncode, shown.read_bytes() if shown.exists() else b"", done.stdout + done.stderr

    def check(name, result, references, says=""):
        nonlocal checks
        checks += 1
        status, picture, output = result
        problem = f"exit code {status}" if status else "another picture" if picture not in references else f"without \"{says}\"" if not re.search(says, output) else ""
        if problem:
            failures.append(name)
            print(f"FAILED {name}: {problem}: {output[-600:]}")

    with concurrent.futures.ThreadPoolExecutor(options.jobs) as pool:
        first = {}
        for scene in SCENES:
            state = (options.work / f"{scene}.state").resolve()
            first[scene] = (pool.submit(run, scene, "plain"),
                            pool.submit(run, scene, "saving", "--state-save", state, "--state-every", 300, "--state-count", 3),
                            pool.submit(run, scene, "back", "--state-save", f"{state}-back", "--state-every", 300, "--state-count", 2, "--state-back"),
                            pool.submit(run, scene, "next", picture=PICTURE + 1) if scene in WAITS_IN_PICTURE else None)
        later = {}
        for scene, (plain, saving, back, next_picture) in first.items():
            status, reference, output = plain.result()
            checks += 1
            if status or not reference:
                failures.append(scene)
                print(f"FAILED {scene}: exit code {status}, {len(reference)} bytes of picture: {output[-600:]}")
                continue
            check(f"{scene}, while states are made", saving.result(), {reference})
            allowed = {reference} | ({next_picture.result()[1]} if scene in WAITS_IN_PICTURE else set())
            check(f"{scene}, back to the first state", back.result(), allowed, "back to the first\n")
            for number, pictures in re.findall(r"state (\d+): made after (\d+) pictures", saving.result()[2]):
                if int(pictures) < PICTURE - 1: # the state's program counts on; the host counts from the loading
                    state = (options.work / f"{scene}.state.{number}").resolve()
                    later[scene, number, pictures] = pool.submit(run, scene, f"from-{number}", "--state-load", state, picture=PICTURE - int(pictures)), allowed
        for (scene, number, pictures), (future, allowed) in later.items():
            loads += 1
            check(f"{scene}, from state {number} after {pictures} pictures", future.result(), allowed, "state: loaded")
    if loads < len(SCENES):
        failures.append("loads")
        print(f"FAILED: only {loads} states were made before picture {PICTURE}")
    print(f"save states of a program that draws: {checks} checks, {len(failures)} failed; {loads} states loaded in a new process")
    if not failures:
        shutil.rmtree(options.work)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
