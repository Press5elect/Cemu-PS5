#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
"""Cemu-PS5 - save states (src/Cafe/SaveState) of a program that draws: guest/gfx, whose picture 60 is the same in every run.

Each scene runs once without a state, once while states are made, once more and back to its first state, and from each of the
states in a process of its own. Every one of them must show the same picture 60, to the byte. "kept" shows, in every picture,
what the GPU has drawn in the first one alone, and "query" waits for the GPU in the middle of a picture, where a state can then be made.

"larger" does so with a community patch that doubles the size of the pictures, and such a state is refused without it.

A state made again as soon as one is loaded, before the program has run, must have the same textures in it, bit for bit.

Usage: run-state-picture-test.py WORK --rpx cemu-gfx-test.rpx --host CEMU_GUEST_HOST [--jobs N]
"""
import argparse
import concurrent.futures
import os
import pathlib
import re
import shutil
import struct
import subprocess
import sys

# llvmpipe's half floats need an instruction (AVX512-FP16) that it also makes for processors without it
os.environ.setdefault("GALLIUM_OVERRIDE_CPU_CAPS", "avx")

PICTURE = 60
SCENES = {"3d": "scene=3d", "query": "scene=3d query=1", "gamepad": "scene=2d drc=2", "depth": "scene=depth", "readback": "scene=2d readback=1", "copy": "scene=2d copy=1",
          "kept": "scene=2d kept=1 volume=1", "target": "scene=3d target=3", "larger": "scene=2d kept=1"}
PACK = pathlib.Path(__file__).resolve().parent / "gfx-pack" # a community patch that doubles the size of what the GPU draws
PICTURES_PART = 7


def pictures_of(state):
    """the part of a state that has what the GPU has drawn"""
    data = state.read_bytes() if state.exists() else b""
    at = 16
    while at < len(data):
        part, _, size = struct.unpack_from("<IIQ", data, at)
        if part == PICTURES_PART:
            return data[at + 16:at + 16 + size]
        at += 16 + size
    return b""


def moment(pictures):
    """how much the GPU had done to its textures: a count that starts such a part"""
    return struct.unpack_from("<Q", pictures)[0] if len(pictures) >= 8 else 0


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

    def run(scene, name, *arguments, picture=PICTURE, larger=None):
        """the program's exit code, the picture and what the host said"""
        base = (options.work / f"{scene}-{name}").resolve()
        command = [options.host.resolve(), "--rpx", options.rpx.resolve(), "--mode", "multicore", "--args", f"{SCENES[scene]} frames=90", "--capture", str(picture),
                   "--capture-out", f"{base}.ppm", "--work", base, "--timeout", "50", *map(str, arguments)]
        if scene == "larger" if larger is None else larger:
            command += ["--graphic-pack-folder", PACK]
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

    def states(name):
        """a folder of its own for each run's states: those of one folder share files, and one Cemu PS5 looks after them"""
        folder = (options.work / name).resolve()
        folder.mkdir(exist_ok=True)
        return folder / "state"

    with concurrent.futures.ThreadPoolExecutor(options.jobs) as pool:
        first = {}
        for scene in SCENES:
            first[scene] = (pool.submit(run, scene, "plain"),
                            pool.submit(run, scene, "saving", "--state-save", states(f"{scene}-states"), "--state-every", 300, "--state-count", 3),
                            pool.submit(run, scene, "back", "--state-save", states(f"{scene}-states-back"), "--state-every", 300, "--state-count", 2, "--state-back"))
        later = {}
        for scene, (plain, saving, back) in first.items():
            status, reference, output = plain.result()
            checks += 1
            if status or not reference:
                failures.append(scene)
                print(f"FAILED {scene}: exit code {status}, {len(reference)} bytes of picture: {output[-600:]}")
                continue
            check(f"{scene}, while states are made", saving.result(), {reference})
            check(f"{scene}, back to the first state", back.result(), {reference}, "back to the first\n")
            for number, pictures in re.findall(r"state (\d+): made after (\d+) pictures", saving.result()[2]):
                if int(pictures) < PICTURE - 1: # the state's program counts on; the host counts from the loading
                    state, again = states(f"{scene}-states").with_suffix(f".{number}"), states(f"{scene}-again-{number}")
                    later[scene, number, pictures] = pool.submit(run, scene, f"from-{number}", "--state-load", state, "--state-save", again, "--state-every", 0,
                                                                          picture=PICTURE - int(pictures)), {reference}, state, again.with_suffix(".1")
        # with the patch and without it, a state of the other is refused
        for scene, larger in (("larger", False), ("kept", True)):
            checks += 1
            status, _, output = run(scene, "refused", "--state-load", states(f"{scene}-states").with_suffix(".1"), "--state-refused", larger=larger)
            if status or "not loaded: other Community Patches were on" not in output:
                failures.append(f"{scene} refused")
                print(f"FAILED {scene}, {'with' if larger else 'without'} the patch: exit code {status}: {output[-600:]}")
        for (scene, number, pictures), (future, allowed, state, state_again) in later.items():
            loads += 1
            check(f"{scene}, from state {number} after {pictures} pictures", future.result(), allowed, "state: loaded")
            checks += 1
            kept, again = pictures_of(state), pictures_of(state_again)
            # Making a state lets the program go on for a millisecond when it cannot be stopped there, or when the GPU is not at rest in 100 ms.
            # On a busy machine that can add up to a picture: then the two are of two moments and say nothing. It is made again then.
            for _ in range(5):
                if len(again) < 1000 or moment(again) <= moment(kept):
                    break
                print(f"{scene}, state {number}: the program had gone on before the state was made again; once more")
                status, _, output = run(scene, f"once-more-{number}", "--state-load", state, "--state-save", state_again.with_suffix(""), "--state-every", 0, picture=PICTURE - int(pictures))
                if status:
                    print(f"FAILED {scene}, state {number}: exit code {status}: {output[-600:]}")
                    break
                again = pictures_of(state_again)
            if len(kept) < 1000 or kept != again:
                failures.append(f"{scene} {number} again")
                print(f"FAILED {scene}, state {number}: {len(kept)} bytes of textures, {len(again)} in the state made again after loading, {'the same' if kept == again else 'not the same'}")
    if loads < len(SCENES):
        failures.append("loads")
        print(f"FAILED: only {loads} states were made before picture {PICTURE}")
    print(f"save states of a program that draws: {checks} checks, {len(failures)} failed; {loads} states loaded in a new process")
    if not failures:
        shutil.rmtree(options.work)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
