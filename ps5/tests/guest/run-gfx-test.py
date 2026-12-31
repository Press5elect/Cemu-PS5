#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 graphics test - runs the graphics test program (gfx/) on Cemu's VulkanRenderer on the PC and
# compares the pictures.
#
#   run-gfx-test.py WORK --rpx cemu-gfx-test.rpx --host cemu-guest-host [--host OTHER] [--update]
#   run-gfx-test.py --compare REFERENCE PICTURE [--tolerance N] [--share PERCENT]
#
# The first form runs both scenes (scene=2d, scene=3d) on every host given (the pc-core and pc-ps5abi
# presets' cemu-guest-host), in the multi-core recompiler (the CPU mode Cemu's Auto picks), and takes TV
# picture 60 (the program's frame 59) of each. Every picture must be the reference picture
# (expected/gfx-2d.png, gfx-3d.png) pixel for pixel, and the hosts' pictures each other's. The PC's
# Vulkan driver is whatever the loader finds (VK_ICD_FILENAMES picks one; Mesa's lavapipe made the
# references, which are therefore lavapipe's pictures). --update writes the first host's pictures as the
# references instead of comparing with them. Then the 3d scene runs CYCLES times (default 3) in one process
# on each host, each run on a renderer of its own (a game, back to the library, the next game: RISKS
# R14), and every run's picture must be the first's; and once more with an error thrown on the GPU thread
# at the first run's picture 30 (--fault-at): that run must be stopped and its renderer deleted, and the
# runs after it must give the reference picture. Then twice in one process for each other way a first
# run can end (cemu-guest-host --first-run): an error inside a surface copy a guest core waits for
# (copy-fault), the title stopped 0, 100 and 400 ms after its launch while it may still be starting
# (stop-after), a renderer deleted before its surface was made (renderer-fault), and an executable Cemu
# cannot load (damaged-rpx, a file of fixed junk bytes made here); each must end as expected, and run 2
# must give the reference picture. Every run has a time limit: a hang fails the test. Exit status 0 when
# every comparison passed.
#
# Then the GamePad's screen on the TV (the In-Game Menu's Screen, Cemu's toggle screen), on every host: the
# 2d scene with its GamePad picture every frame (drc=1), every second frame (drc=2) and never (drc=0),
# with cemu-guest-host --show-gamepad, and what the TV was given at swap 60 read back from the swapchain
# (--shown): drc=1 must be expected/gfx-gamepad-on-tv.png, drc=2 expected/gfx-gamepad-held-on-tv.png (the
# GamePad picture of frame 58 held, as the Wii U's scan buffer holds it), drc=0 the TV's own picture
# (expected/gfx-2d.png: the TV's stays while the game sends no GamePad picture), and no TV image may go
# out black. Without --show-gamepad and with drc=1 the TV must show gfx-2d.png (the GamePad picture changes
# nothing on the TV). Last, drc=1 with the GamePad's screen and a pause: the image shown while paused must
# be a GamePad picture (its three squares and its green field; which frame it is depends on when the pause
# came), and swap 60 still gfx-gamepad-on-tv.png. --gamepad-only runs this part alone (with the next).
#
# Then Cemu's graphic packs, on every host: the test's own resolution pack (gfx-pack/render-2x, "default =
# true") loaded from a Graphic Pack Folder (--graphic-pack-folder): turned off in settings.xml, the TV
# picture must be gfx-2d.png; on by default, and with the "off" of an old test build, the TV picture is rendered at 2560x1440 (the host says so) and what the TV shows at
# swap 60 must be expected/gfx-pack-2x.png.
#
# Then a depth buffer the scene reads as a texture (scene=depth), and one read by a draw that writes it (loop=1),
# on every host: expected/gfx-depth.png and gfx-depth-loop.png, made with Cemu's own way (the feedback loop layout
# for every depth buffer, no compression on the console), with Khronos' validation layer silent when it is installed;
# only the second may give the compression up. The same of the colour buffer (scene=2d with target=1 to 3:
# expected/gfx-target-N.png). And the stored pipelines: at a second start each is the very one the
# scene asks for, those with other vertex offsets too.
#
# Then draws into one colour buffer whose clip is all of it, nothing and parts of it (clipped_draws).
#
# Then everything above the Wii U's own memory (more_memory), as with a community patch for more of it.
#
# Then a uniform block the GPU changes between draws (rewritten_blocks), with each way new data gets into the buffer.
#
# Then occlusion queries whose result memory goes to other objects in every picture (late_answers).
#
# Then sixty render passes into one colour buffer and textures the CPU gets back (passes_and_readbacks;
# expected/gfx-passes.png).
#
# Then a texture of two signed 16-bit channels (signed_texture).
#
# Then the FSR1 upscale filter (needs NumPy): what a larger TV shows against AMD's definition, worked out here.
#
# The reference pictures are lavapipe's of the version in expected/lavapipe.txt; the version found here is
# printed beside it (another one may rasterize or blend differently: a difference is then the driver's).
#
# The second form compares one picture with a reference (a console's capture, from the front end's
# Debug > Graphics Test Program, with the PC's reference). Another GPU rasterizes and blends with its own
# rounding, so the console's picture is close, not equal: it passes when at most PERCENT of the pixels
# (default 0.5) differ by more than N (default 8, of 255) in a channel. Both forms print the number of
# differing pixels and the largest difference.
# Needs Python's Pillow (PIL). This is a test tool: nothing here is part of a release.
import argparse
import os
import re
import shutil
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

try:
    from PIL import Image, ImageChops
except ImportError:
    sys.exit("run-gfx-test.py: needs Pillow (python3 -m pip install pillow)")

HERE = Path(__file__).resolve().parent
SCENES = ("2d", "3d")
HAVE_LAYER = any((Path(d) / "vulkan/explicit_layer.d/VkLayer_khronos_validation.json").exists() for d in ("/usr/share", "/usr/local/share", "/etc"))
PICTURE = 60   # the TV picture taken, counted from 1: frame 59
FRAMES = 90    # the program's frames (it then exits)


def load(path):
    return Image.open(path).convert("RGB")


def difference(a, b, tolerance=0):
    """(pixels differing by more than tolerance in a channel, largest difference, pixels) or None if sizes differ"""
    if a.size != b.size:
        return None
    diff = ImageChops.difference(a, b)
    largest = max(high for _, high in diff.getextrema())
    # a pixel differs when any channel's difference is above the tolerance
    channels = [c.point(lambda v: 255 if v > tolerance else 0) for c in diff.split()]
    mask = ImageChops.lighter(ImageChops.lighter(channels[0], channels[1]), channels[2])
    differing = mask.histogram()[255]
    return differing, largest, a.size[0] * a.size[1]


def describe(result):
    if result is None:
        return "different sizes"
    differing, largest, pixels = result
    return f"{differing} of {pixels} pixels differ (largest difference {largest})"


def driver_version():
    """Mesa's Vulkan drivers' package version (lavapipe is one of them), as far as it can be read"""
    try:
        out = subprocess.run(["dpkg-query", "-W", "-f", "${Version}", "mesa-vulkan-drivers"], capture_output=True, text=True, timeout=10)
        if out.returncode == 0 and out.stdout.strip():
            return f"Mesa {out.stdout.strip()}"
    except (OSError, subprocess.SubprocessError):
        pass
    return "not known"


def reference_driver(expected):
    path = expected / "lavapipe.txt"
    return path.read_text().strip() if path.exists() else "not recorded (expected/lavapipe.txt)"


def run_host(host, rpx, scene, work):
    work.mkdir(parents=True, exist_ok=True)
    ppm = work / f"gfx-{scene}.ppm"
    if ppm.exists():
        ppm.unlink()
    log = work / f"gfx-{scene}.log"
    cmd = [str(host), "--rpx", str(rpx), "--mode", "multicore", "--args", f"scene={scene} frames={FRAMES}",
           "--capture", str(PICTURE), "--capture-out", str(ppm), "--work", str(work / f"cemu-{scene}"), "--timeout", "120"]
    with open(log, "w") as out:
        try:
            status = subprocess.run(cmd, stdout=out, stderr=subprocess.STDOUT, timeout=180).returncode
        except subprocess.TimeoutExpired:
            status = "a HANG (killed at the time limit)"
    if status != 0 or not ppm.exists():
        print(f"gfx: {host.parent.parent.name} {scene}: the run FAILED (status {status}; {log})")
        return None
    if not perf_lines(log.read_text(errors="replace")):
        print(f"gfx: {host.parent.parent.name} {scene}: the perf lines are missing or make no sense ({log})")
        return None
    png = work / f"gfx-{scene}.png"
    load(ppm).save(png)
    ppm.unlink()
    return png


def perf_lines(text):
    """The boot log's two perf lines (diag/PerfStats.h): pictures and submissions counted, the GPU thread's time whole."""
    pictures = re.search(r"perf: ([\d.]+) pictures a second .* p50 ([\d.]+) p95 ([\d.]+) p99 ([\d.]+) longest ([\d.]+) ms", text)
    waits = re.search(r"perf: the GPU thread is busy (\d+)%(?:, waiting for (.*?))?(?:; the GPU is busy \d+%)?; ([\d.]+) submits a picture; .* cores are busy (\d+) / (\d+) / (\d+)%", text)
    if not pictures or not waits:
        return False
    rate, p50, p95, p99, longest = map(float, pictures.groups())
    # a percentile is the top of its 0.1 ms bin, so it can be 0.1 above the longest
    shares = int(waits[1]) + sum(int(n) for n in re.findall(r"(\d+)%", waits[2] or ""))
    return rate > 0 and 0 < p50 <= p95 <= p99 < longest + 0.15 and 95 <= shares <= 105 and float(waits[3]) >= 1


def run_tag(fault_at, first_run):
    if fault_at:
        return "fault"
    if not first_run:
        return "cycles"
    kind, _, arg = first_run.partition(":")
    return f"first-{kind}" + (f"-{arg}" if kind == "stop-after" else "")


def run_cycles(host, rpx, cycles, work, fault_at=0, reference=None, first_run=None):
    """CYCLES runs of the 3d scene in one process; with fault_at, the first run's GPU thread throws at that
    TV picture and the title must be stopped, then the others must draw (and equal the reference); with
    first_run, the first run ends that way (cemu-guest-host --first-run) and must say it ended as expected."""
    work.mkdir(parents=True, exist_ok=True)
    tag = run_tag(fault_at, first_run)
    log = work / f"gfx-{tag}.log"
    cmd = [str(host), "--rpx", str(rpx), "--mode", "multicore", "--args", f"scene=3d frames={FRAMES}", "--capture", str(PICTURE),
           "--capture-out", str(work / f"{tag}.ppm"), "--cycles", str(cycles), "--work", str(work / f"cemu-{tag}"), "--timeout", "120"]
    if fault_at:
        cmd += ["--fault-at", str(fault_at)]
    if first_run:
        cmd += ["--first-run", first_run]
    if not fault_at and not first_run:
        cmd += ["--waiting-at", "400"]
    with open(log, "w") as out:
        try:
            status = subprocess.run(cmd, stdout=out, stderr=subprocess.STDOUT, timeout=120 + 60 * cycles).returncode
        except subprocess.TimeoutExpired:
            status = "a HANG (killed at the time limit)"
    text = open(log, errors="replace").read().splitlines()
    lines = [l.strip() for l in text if ": picture is" in l]
    same = sum(1 for l in lines if ": picture is run" in l)
    memory = lines[-1].split("resident memory ", 1)[1] if lines else "not measured"
    compared = cycles - (1 if fault_at or first_run else 0)
    ok = status == 0 and same == compared
    note = f"{same} of {compared} runs gave the same picture"
    if status != 0:
        note = f"status {status}; {note}"
    if not fault_at and not first_run:
        # nothing the program before registered in the controller library is there for the next one
        told = [l.split("gfx: controllers: ", 1)[1].strip() for l in text if "gfx: controllers: " in l]
        clean = len(told) == cycles and all(l.startswith("0 ") for l in told)
        # and the boot log's report on a title that waits names its threads and its files
        waits = [l for l in text if l.startswith("cemu-guest-host: waiting: ")]
        reported = sum("PPC threads (" in l for l in waits) == cycles and any("waits in " in l for l in waits) and any("the last " in l for l in waits)
        ok = ok and clean and reported
        note += (f"; controller callbacks left by the run before: {'none' if clean else told}"
                 f"; the report on a waiting title {'written' if reported else 'NOT written'}")
    if first_run:
        ended = [l.split("cemu-guest-host: ", 1)[1] for l in text if l.startswith("cemu-guest-host: run 1 (")]
        expected = bool(ended) and ended[0].endswith(": as expected")
        ok = ok and expected
        note = f"{ended[0] if ended else 'run 1 said NOTHING about how it ended'}; then {note}"
    if fault_at:
        stopped = any("the GPU thread stopped on the fault" in l and "the title was stopped" in l and "renderer deleted" in l for l in text)
        ok = ok and stopped
        note = (f"run 1 {'stopped' if stopped else 'did NOT stop'} at the fault at picture {fault_at}, renderer deleted; "
                f"then {note}")
    if fault_at or first_run:
        after = work / f"{tag}.2.ppm"
        if reference is not None and after.exists():
            result = difference(load(reference), load(after))
            same_ref = result is not None and result[0] == 0
            ok = ok and same_ref
            note += f"; run 2 against the reference: {describe(result)}"
    for ppm in work.glob(f"{tag}*.ppm"):
        ppm.unlink()
    return ok, f"{note}; after the last, resident memory {memory} ({log})"


SHOWN = 60  # the swap whose TV image is read back (the program's frame 59)


def run_queries(host, rpx, work, reference):
    """Three runs in one process of a program that uses occlusion queries and ends with one still open, as a game
    stopped in the middle does: each run's queries must all come back and each picture be the reference's (the
    one left open was waited for by the next run: a freeze or a crash), and the log must say it was dropped."""
    work.mkdir(parents=True, exist_ok=True)
    log, out = work / "gfx-queries.log", work / "queries.ppm"
    cmd = [str(host), "--rpx", str(rpx), "--mode", "multicore", "--args", "scene=3d frames=90 query=1", "--capture", str(PICTURE),
           "--capture-out", str(out), "--cycles", "3", "--work", str(work / "cemu-queries"), "--timeout", "60"]
    with open(log, "w") as f:
        try:
            status = subprocess.run(cmd, stdout=f, stderr=subprocess.STDOUT, timeout=240).returncode
        except subprocess.TimeoutExpired:
            status = "a HANG (killed at the time limit)"
    text = open(log, errors="replace").read()
    whole = text.count("gfx: queries: 90 of 90 frames' counts came back")
    same = text.count(": picture is run 1's")
    cemu_log = work / "cemu-queries" / "log.txt"
    dropped = len(re.findall(r"left unfinished by the game and dropped: [1-9]\d* occlusion queries", open(cemu_log, errors="replace").read())) if cemu_log.exists() else 0
    result = difference(load(reference), load(out)) if out.exists() else None
    ok = status == 0 and whole == 3 and same == 3 and dropped == 3 and result is not None and result[0] == 0
    for ppm in work.glob("queries*.ppm"):
        ppm.unlink()
    return ok, (f"status {status}; {whole} of 3 runs got every query's count, {same} of 3 the same picture; the open query dropped "
                f"after {dropped} of 3; run 1 against the reference: {describe(result)} ({log})")


def depth_buffers(host, rpx, work, expected):
    """scene=depth, and with loop=1: the reference pictures, nothing from the validation layer (with synchronization
    validation for the first: it has no rule for a loop's own store), and which of the two made a texture leave the
    layout the driver compresses. VUID-vkCmdDraw-None-09002 is left out: the layer (1.3.275,
    descriptor_validator.cpp) calls a depth buffer written by its layout alone, whether the pass stores it or not;
    what is written is what synchronization validation goes by.
    The loop's picture gets three tries: in a feedback loop Cemu's barrier (sync_inputTexturesChanged) orders a pixel
    with itself only, the scene also reads the depth of other places, and lavapipe draws in tiles, so that about one
    run in 15 reads a tile too early. RADV takes no notice of that limit
    and waits for all of the draw. Everything but the picture must be right each time"""
    work.mkdir(parents=True, exist_ok=True)
    failed = 0
    for name, args, loops in (("depth", "scene=depth", 0), ("depth-loop", "scene=depth loop=1", 1)):
        for left in (2, 1, 0) if loops else (0,):
            folder, out, log = work / f"cemu-{name}", work / f"{name}.ppm", work / f"{name}.log"
            out.unlink(missing_ok=True)
            env = dict(os.environ)
            if HAVE_LAYER:
                env["VK_INSTANCE_LAYERS"] = "VK_LAYER_KHRONOS_validation"
                if not loops:
                    env["VK_LAYER_ENABLES"] = "VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT"
            with open(log, "w") as f:
                try:
                    status = subprocess.run([str(host), "--rpx", str(rpx), "--mode", "multicore", "--args", f"{args} frames={FRAMES}", "--capture", str(PICTURE),
                                             "--capture-out", str(out), "--work", str(folder), "--timeout", "120"], stdout=f, stderr=subprocess.STDOUT, env=env, timeout=180).returncode
                except subprocess.TimeoutExpired:
                    status = "a HANG (killed at the time limit)"
            messages = [line for line in log.read_text(errors="replace").splitlines() if ("VUID-" in line and "VUID-vkCmdDraw-None-09002" not in line) or "SYNC-HAZARD" in line]
            moved = (folder / "log.txt").read_text(errors="replace").count("is read by a draw that writes it") if (folder / "log.txt").exists() else -1
            result = difference(load(expected / f"gfx-{name}.png"), load(out)) if out.exists() else None
            ok = status == 0 and result is not None and result[0] == 0 and not messages and moved == loops
            if left and status == 0 and result is not None and result[0] != 0 and not messages and moved == loops:
                print(f"gfx: {name}: {describe(result)}: once more ({left} left)")
                continue
            failed += 0 if ok else 1
            print(f"gfx: {name}: status {status}, against the reference: {describe(result)}, {moved} depth buffers uncompressed (wanted {loops}), "
                  f"{len(messages) if HAVE_LAYER else 'no'} validation {'messages' if HAVE_LAYER else 'layer'}: {'passed' if ok else 'FAILED'} ({log})")
            break
    return failed


def color_buffers(host, rpx, work, expected):
    """scene=2d with target=1 to 3: the colour buffer read as a texture by a draw that writes it, as another format, and
    as its sRGB twin in a pass of its own. The reference pictures are of Cemu with every texture in the feedback loop
    layout. Only the first may make a texture leave the layout the driver compresses. Its picture gets three tries,
    and VUID-vkCmdPipelineBarrier-None-07889 is left out, Cemu's own barrier in a loop (as depth_buffers says)"""
    work.mkdir(parents=True, exist_ok=True)

    def run(n, left):
        folder, out, log = work / f"cemu-target-{n}", work / f"target-{n}.ppm", work / f"target-{n}.log"
        out.unlink(missing_ok=True)
        env = dict(os.environ, **({"VK_INSTANCE_LAYERS": "VK_LAYER_KHRONOS_validation"} if HAVE_LAYER else {}))
        with open(log, "w") as f:
            try:
                status = subprocess.run([str(host), "--rpx", str(rpx), "--mode", "multicore", "--args", f"scene=2d target={n} frames={FRAMES}", "--capture", str(PICTURE),
                                         "--capture-out", str(out), "--work", str(folder), "--timeout", "120"], stdout=f, stderr=subprocess.STDOUT, env=env, timeout=180).returncode
            except subprocess.TimeoutExpired:
                status = "a HANG (killed at the time limit)"
        messages = [line for line in log.read_text(errors="replace").splitlines() if "VUID-" in line and "VUID-vkCmdPipelineBarrier-None-07889" not in line]
        moved = (folder / "log.txt").read_text(errors="replace").count("uncompressed until its next clear or copy") if (folder / "log.txt").exists() else -1
        result = difference(load(expected / f"gfx-target-{n}.png"), load(out)) if out.exists() else None
        rest = status == 0 and result is not None and not messages and moved == (n == 1)
        if left and rest and result[0] != 0:
            print(f"gfx: target={n}: {describe(result)}: once more ({left} left)")
            return run(n, left - 1)
        ok = rest and result[0] == 0
        print(f"gfx: target={n}: status {status}, against the reference: {describe(result)}, {moved} colour buffers uncompressed (wanted {int(n == 1)}), "
              f"{len(messages) if HAVE_LAYER else 'no'} validation {'messages' if HAVE_LAYER else 'layer'}: {'passed' if ok else 'FAILED'} ({log})")
        return 0 if ok else 1

    return sum(run(n, 2 if n == 1 else 0) for n in (1, 2, 3))


def passes_and_readbacks(host, rpx, work, expected):
    """passes=60: sixty render passes into one colour buffer, which wait for nothing but the buffers' own order (the log's
    "[gpu]" line of picture 1200). left=1: a texture the CPU gets back goes to the GPU before the next draw, not five
    later; left=2: one drawn into again soon is noticed once, and the CPU still has the last colour. The reference picture
    is of Cemu with a full wait before every pass. The validation layer checks the synchronization in the shorter runs."""
    work.mkdir(parents=True, exist_ok=True)
    failed = 0
    for n, frames in ((1, 1205), (1, FRAMES), (2, FRAMES)):
        name = f"passes-left-{n}-{frames}"
        folder, out, log = work / f"cemu-{name}", work / f"{name}.ppm", work / f"{name}.log"
        out.unlink(missing_ok=True)
        env = dict(os.environ)
        if HAVE_LAYER and frames == FRAMES:
            env.update(VK_INSTANCE_LAYERS="VK_LAYER_KHRONOS_validation", VK_LAYER_ENABLES="VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT")
        with open(log, "w") as f:
            try:
                status = subprocess.run([str(host), "--rpx", str(rpx), "--mode", "multicore", "--args", f"scene=2d passes=60 left={n} frames={frames}", "--capture", str(PICTURE),
                                         "--capture-out", str(out), "--work", str(folder), "--timeout", "240"], stdout=f, stderr=subprocess.STDOUT, env=env, timeout=300).returncode
            except subprocess.TimeoutExpired:
                status = "a HANG (killed at the time limit)"
        text = log.read_text(errors="replace")
        cemu = (folder / "log.txt").read_text(errors="replace") if (folder / "log.txt").exists() else ""
        messages = [line for line in text.splitlines() if "VUID-" in line or "SYNC-HAZARD" in line]
        result = difference(load(expected / "gfx-passes.png"), load(out)) if out.exists() else None
        right = f"the last colour in {frames} of {frames} pictures" in text
        again = cemu.count("is drawn into again after it was read back")
        ok = status == 0 and result is not None and result[0] == 0 and not messages and right and again == int(n == 2)
        if frames > FRAMES:
            on = re.search(r"(\d+)x another pass into the same ones", cemu)
            ok = ok and on is not None and int(on[1]) >= 59 and "read back, 0 draws later" in cemu
        failed += not ok
        print(f"gfx: passes=60 left={n}, {frames} pictures: status {status}, against the reference: {describe(result)}, the CPU's texture {'right' if right else 'WRONG'}, "
              f"noticed as drawn into again {again} times (wanted {int(n == 2)}), {len(messages)} validation messages: {'passed' if ok else 'FAILED'} ({log})")
    return failed


def color_buffer_returns(host, rpx, work):
    """scene=2d with target=4: a draw reads the colour buffer it writes in the first ten pictures only, and nothing clears
    the buffer. It has to leave the layout the driver compresses once and be back in it later, and the picture is that of
    target=5, which never reads it."""
    work.mkdir(parents=True, exist_ok=True)
    runs = {}
    for n in (4, 5):
        folder, out, log = work / f"cemu-target-{n}", work / f"target-{n}.ppm", work / f"target-{n}.log"
        out.unlink(missing_ok=True)
        env = dict(os.environ, **({"VK_INSTANCE_LAYERS": "VK_LAYER_KHRONOS_validation"} if HAVE_LAYER else {}))
        with open(log, "w") as f:
            runs[n] = subprocess.Popen([str(host), "--rpx", str(rpx), "--mode", "multicore", "--args", f"scene=2d target={n} frames={FRAMES}", "--capture", str(PICTURE),
                                        "--capture-out", str(out), "--work", str(folder), "--timeout", "120"], stdout=f, stderr=subprocess.STDOUT, env=env)
    failed = 0
    for n, process in runs.items():
        try:
            status = process.wait(timeout=180)
        except subprocess.TimeoutExpired:
            process.kill()
            status = "a HANG (killed at the time limit)"
        text = (work / f"cemu-target-{n}" / "log.txt").read_text(errors="replace")
        moved, back = text.count("is read by a draw that writes it"), text.count("is compressed again")
        messages = [line for line in (work / f"target-{n}.log").read_text(errors="replace").splitlines() if "VUID-" in line and "VUID-vkCmdPipelineBarrier-None-07889" not in line]
        ok = status == 0 and not messages and moved == back == int(n == 4)
        failed += not ok
        print(f"gfx: target={n}: status {status}, uncompressed {moved} times and compressed again {back} times (wanted {int(n == 4)}), "
              f"{len(messages) if HAVE_LAYER else 'no'} validation {'messages' if HAVE_LAYER else 'layer'}: {'passed' if ok else 'FAILED'}")
    pictures = [work / f"target-{n}.ppm" for n in (4, 5)]
    result = difference(load(pictures[0]), load(pictures[1])) if all(p.exists() for p in pictures) else None
    ok = result is not None and result[0] == 0
    print(f"gfx: target=4 against target=5: {describe(result)}: {'passed' if ok else 'FAILED'}")
    return failed + (not ok)


def volume_copies(host, rpx, work):
    """volume=1: GX2CopySurface into the slices of a 3D texture and into a 1D one that nothing used before (an assertion of
    Cemu's stopped it there), then both drawn: five squares, each the color its copy had"""
    work.mkdir(parents=True, exist_ok=True)
    out, log = work / "volume.ppm", work / "volume.log"
    out.unlink(missing_ok=True)
    with open(log, "w") as f:
        status = subprocess.run([str(host), "--rpx", str(rpx), "--mode", "multicore", "--args", "scene=2d volume=1 frames=30", "--capture", "20",
                                 "--capture-out", str(out), "--work", str(work / "cemu-volume"), "--timeout", "60"], stdout=f, stderr=subprocess.STDOUT, timeout=90).returncode
    wanted = [(255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 0), (0, 255, 255)]
    found = []
    if out.exists():
        picture = load(out)
        found = [picture.getpixel((56 + 96 * i, 56)) for i in range(5)]
    ok = status == 0 and found == wanted
    print(f"gfx: copies into a 3D and a 1D texture: status {status}, colors {found}: {'passed' if ok else 'FAILED'} ({log})")
    return 0 if ok else 1


def streamed_levels(host, rpx, work):
    """levels=1: textures without a base level, and levels that are filled after the first draw (gfx_main.c, levels_*). A
    picture before frame 12, the one after it (what GX2Invalidate named is there at once) and a later one"""
    work.mkdir(parents=True, exist_ok=True)
    red, green, blue, yellow, white = (255, 0, 0), (0, 255, 0), (0, 0, 255), (255, 255, 0), (255, 255, 255)
    # the fourth has no word from the game: at 14 it may be either
    wanted = {10: [green, blue, blue, blue], 14: [green, white, yellow, None], 60: [green, white, yellow, yellow]}
    failed = 0
    runs = {}
    env = dict(os.environ, **({"VK_INSTANCE_LAYERS": "VK_LAYER_KHRONOS_validation"} if HAVE_LAYER else {}))
    for picture in wanted:
        out, log = work / f"levels-{picture}.ppm", work / f"levels-{picture}.log"
        out.unlink(missing_ok=True)
        with open(log, "w") as f:
            runs[picture] = subprocess.Popen([str(host), "--rpx", str(rpx), "--mode", "multicore", "--args", "scene=2d levels=1 frames=70", "--capture", str(picture),
                                              "--capture-out", str(out), "--work", str(work / f"cemu-levels-{picture}"), "--timeout", "60"], stdout=f, stderr=subprocess.STDOUT, env=env)
    for picture, colors in wanted.items():
        status = runs[picture].wait(timeout=90)
        out = work / f"levels-{picture}.ppm"
        found = [load(out).getpixel((80 + 144 * i, 80)) for i in range(4)] if out.exists() else []
        messages = [line for line in (work / f"levels-{picture}.log").read_text(errors="replace").splitlines() if "VUID-" in line]
        ok = status == 0 and len(found) == 4 and all(w is None or w == f for w, f in zip(colors, found)) and not messages
        failed += not ok
        print(f"gfx: streamed textures, picture {picture}: status {status}, colors {found}, "
              f"{len(messages) if HAVE_LAYER else 'no'} validation {'messages' if HAVE_LAYER else 'layer'}: {'passed' if ok else 'FAILED'}")
    return failed


def moved_textures(host, rpx, work):
    """moved=1: textures whose levels the GPU copied to memory that the CPU wrote as well, before or after (gfx_main.c,
    moved_*). From frame 12 on the newer of the two is shown: green, in the base level and in the next one"""
    work.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, **({"VK_INSTANCE_LAYERS": "VK_LAYER_KHRONOS_validation"} if HAVE_LAYER else {}))
    failed = 0
    runs = {}
    for picture in (14, 40):
        out, log = work / f"moved-{picture}.ppm", work / f"moved-{picture}.log"
        out.unlink(missing_ok=True)
        with open(log, "w") as f:
            runs[picture] = subprocess.Popen([str(host), "--rpx", str(rpx), "--mode", "multicore", "--args", "scene=2d moved=1 frames=50", "--capture", str(picture),
                                              "--capture-out", str(out), "--work", str(work / f"cemu-moved-{picture}"), "--timeout", "60"], stdout=f, stderr=subprocess.STDOUT, env=env)
    for picture, run in runs.items():
        status = run.wait(timeout=90)
        out = work / f"moved-{picture}.ppm"
        # (the fourth has one level)
        cells = [(i, level) for i in range(5) for level in range(2) if (i, level) != (3, 1)]
        wrong = [cell for cell in cells if load(out).getpixel((80 + 144 * cell[0], 80 + 144 * cell[1])) != (0, 255, 0)] if out.exists() else cells
        messages = [line for line in (work / f"moved-{picture}.log").read_text(errors="replace").splitlines() if "VUID-" in line]
        ok = status == 0 and not wrong and not messages
        failed += not ok
        print(f"gfx: moved textures, picture {picture}: status {status}, old data in (texture, level) {wrong}, "
              f"{len(messages) if HAVE_LAYER else 'no'} validation {'messages' if HAVE_LAYER else 'layer'}: {'passed' if ok else 'FAILED'}")
    return failed


def even_time(host, rpx, work):
    """pace=1 on a display of 59.94 pictures a second (CEMU_TEST_DISPLAY): the game's vsync is not held up by the GPU thread's
    wait for the display. How even the steps are depends on the PC, so the vsync's delay is what is looked at"""
    work.mkdir(parents=True, exist_ok=True)
    out, log = work / "pace.ppm", work / "pace.log"
    with open(log, "w") as f:
        status = subprocess.run([str(host), "--rpx", str(rpx), "--mode", "multicore", "--args", "scene=2d pace=1 frames=660", "--capture", "20", "--capture-out", str(out),
                                 "--work", str(work / "cemu-pace"), "--timeout", "60"], stdout=f, stderr=subprocess.STDOUT, env=dict(os.environ, CEMU_TEST_DISPLAY="1"), timeout=90).returncode
    text = log.read_text(errors="replace")
    steps = re.search(r"gfx: pace: (.*)", text)
    late = re.search(r"its vsync came late by p50 ([0-9.]+)", text)
    ok = status == 0 and steps is not None and late is not None and float(late[1]) < 4.0
    print(f"gfx: even time: status {status}, the vsync late by {late[1] if late else '?'} ms (half of them), {steps[1] if steps else 'no steps'}: {'passed' if ok else 'FAILED'}")
    return 0 if ok else 1


def layered_textures(host, rpx, work):
    """arrays=1: textures of many layers and levels, of every kind (gfx_main.c, arrays_*), loaded all at once by several
    threads. The same pictures as slice by slice (CEMU_TEST_TEXTURES_BY_SLICE), before and after they are written anew"""
    work.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, **({"VK_INSTANCE_LAYERS": "VK_LAYER_KHRONOS_validation"} if HAVE_LAYER else {}))
    failed = 0
    for picture in (5, 20):
        runs = []
        for way in ("once", "slice"):
            out, log = work / f"arrays-{way}-{picture}.ppm", work / f"arrays-{way}-{picture}.log"
            out.unlink(missing_ok=True)
            with open(log, "w") as f:
                runs.append((out, log, subprocess.Popen(
                    [str(host), "--rpx", str(rpx), "--mode", "multicore", "--args", "scene=2d arrays=1 frames=30", "--capture", str(picture), "--capture-out", str(out),
                     "--work", str(work / f"cemu-arrays-{way}-{picture}"), "--timeout", "80"], stdout=f, stderr=subprocess.STDOUT,
                    env=dict(env, **{"CEMU_TEST_TEXTURES_BY_SLICE" if way == "slice" else "CEMU_TEST_CHECK_SLICES": "1"}))))
        status = [process.wait(timeout=100) for _, _, process in runs]
        same = all(out.exists() for out, _, _ in runs) and runs[0][0].read_bytes() == runs[1][0].read_bytes()
        colors = len(set(load(runs[0][0]).getdata())) if same else 0
        messages = [line for _, log, _ in runs for line in log.read_text(errors="replace").splitlines() if "VUID-" in line]
        ok = status == [0, 0] and same and colors > 1000 and not messages
        failed += not ok
        print(f"gfx: textures of many layers, picture {picture}: status {status}, {'the same' if same else 'NOT the same'} as slice by slice, {colors} colors, "
              f"{len(messages) if HAVE_LAYER else 'no'} validation {'messages' if HAVE_LAYER else 'layer'}: {'passed' if ok else 'FAILED'}")
    return failed


def signed_texture(host, rpx, work):
    """signed=1: a texture of two 16-bit signed channels has its texels (gfx_main.c, signed_*), below zero shown as zero"""
    work.mkdir(parents=True, exist_ok=True)
    out, log = work / "signed.ppm", work / "signed.log"
    out.unlink(missing_ok=True)
    env = dict(os.environ, **({"VK_INSTANCE_LAYERS": "VK_LAYER_KHRONOS_validation"} if HAVE_LAYER else {}))
    with open(log, "w") as f:
        status = subprocess.run([str(host), "--rpx", str(rpx), "--mode", "multicore", "--args", "scene=2d signed=1 frames=30", "--capture", "20", "--capture-out", str(out),
                                 "--work", str(work / "cemu-signed"), "--timeout", "60"], stdout=f, stderr=subprocess.STDOUT, env=env, timeout=90).returncode
    found = [load(out).getpixel((x, 80)) for x in (40, 120)] if out.exists() else []
    text = log.read_text(errors="replace")
    wrong = [line for line in text.splitlines() if "VUID-" in line or "Unsupported color texture format" in line]
    ok = status == 0 and len(found) == 2 and not wrong and all(abs(w - f) <= 1 for want, got in zip([(128, 255, 0), (0, 64, 0)], found) for w, f in zip(want, got))
    print(f"gfx: a texture of two signed 16-bit channels: status {status}, colors {found}: {'passed' if ok else 'FAILED'} ({log})")
    return 0 if ok else 1


def run_stored(host, rpx, work):
    """each scene twice with a shader cache, as a game's: at the second start its stored pipelines are made before
    it draws, and each must be the very one the scene then asks for (ShaderCacheStatsPS5.h), or a game compiles
    it again. The depth-tested scene, the one with rectangles, whose geometry shader is made for each, and the one
    that draws with one vertex shader and two vertex layouts, whose second goes to a file of its own"""
    ok, texts = True, []
    for scene in ("3d", "defaults", "depth"):
        folder = work / f"stored-{scene}"
        shutil.rmtree(folder, ignore_errors=True)
        asked = []
        for run in (1, 2):
            subprocess.run([str(host), "--rpx", str(rpx), "--mode", "multicore", "--args", f"scene={scene} frames=20", "--keep-shaders", "--work", str(folder),
                            "--capture", "10", "--capture-out", str(work / f"stored-{scene}.ppm"),
                            "--timeout", "100"], stdout=subprocess.DEVNULL, stderr=subprocess.STDOUT, timeout=160)
            log = folder / "log.txt"
            found = re.findall(r"the pipelines the game asked for: (\d+) as stored, (\d+) not in the stored ones; stored but made differently: "
                               r"(\d+) by the vertex offsets, (\d+) by the rectangle shader, (\d+) by other state", log.read_text(errors="replace") if log.exists() else "")
            asked.append([sum(int(f[i]) for f in found) for i in range(5)])
        first, second = asked
        offsets = re.findall(r"stored pipelines: \d+, and (\d+) with other vertex offsets", (folder / "log.txt").read_text(errors="replace"))
        ok = ok and offsets == ["2" if scene == "depth" else "0"] and first[1] > 0 and first[0] == 0 and second == [first[1], 0, 0, 0, 0]
        texts.append(f"{scene}: {first[1]} stored, then {second[0]} as stored, {second[1]} new, {sum(second[2:])} made differently, {'/'.join(offsets)} with other vertex offsets")
    return ok, "; ".join(texts)


def run_shown(host, rpx, work, tag, drc, show_gamepad, pause=False, extra=(), env=None):
    """the 2d scene with drc=N; what the TV was given at swap SHOWN (and while paused): (status, shown png,
    paused png or None, black images, log)"""
    work.mkdir(parents=True, exist_ok=True)
    shown, paused, log = work / f"{tag}.ppm", work / f"{tag}-paused.ppm", work / f"{tag}.log"
    for f in (shown, paused):
        if f.exists():
            f.unlink()
    cmd = [str(host), "--rpx", str(rpx), "--mode", "multicore", "--args", f"scene=2d frames={FRAMES} drc={drc}", "--shown", str(SHOWN),
           "--shown-out", str(shown), "--work", str(work / f"cemu-{tag}"), "--timeout", "120"]
    if show_gamepad:
        cmd.append("--show-gamepad")
    if pause:
        cmd += ["--shown-paused-out", str(paused), "--pause-at", "400", "--pause-for", "1500"]
    cmd += list(extra)
    with open(log, "w") as out:
        try:
            status = subprocess.run(cmd, stdout=out, stderr=subprocess.STDOUT, timeout=180, env=env).returncode
        except subprocess.TimeoutExpired:
            status = "a HANG (killed at the time limit)"
    black = None
    for line in open(log, errors="replace"):
        if "cemu-guest-host: shown: " in line and " of them black" in line:
            black = int(line.split(" of them black")[0].rsplit(", ", 1)[1])
    pngs = []
    for f in (shown, paused):
        if f.exists():
            png = f.with_suffix(".png")
            load(f).save(png)
            f.unlink()
            pngs.append(png)
        else:
            pngs.append(None)
    return status, pngs[0], pngs[1], black, log


def looks_like_gamepad(png):
    """the test program's GamePad picture (gfx_main.c scene_drc), whatever its frame: its red, green and blue
    squares at the top left and its green field, as the TV shows it (854x480 scaled to the TV's 1280x720)"""
    im = load(png)
    sx, sy = im.size[0] / 854.0, im.size[1] / 480.0
    def near(xy, rgb, tol=40):
        px = im.getpixel((int(xy[0] * sx), int(xy[1] * sy)))
        return all(abs(a - b) <= tol for a, b in zip(px, rgb))
    return (near((68, 68), (242, 38, 51)) and near((172, 68), (51, 242, 77)) and near((276, 68), (64, 89, 255))
            and near((400, 300), (10, 77, 41)))


def gamepad_screen(host, rpx, work, expected, update):
    """the GamePad's screen on the TV: returns the number of failures"""
    name = host.parent.parent.name
    failed = 0
    cases = [("gamepad-every-frame", 1, True, "gfx-gamepad-on-tv.png"),
             ("gamepad-every-second-frame", 2, True, "gfx-gamepad-held-on-tv.png"),
             ("gamepad-never", 0, True, "gfx-2d.png"),
             ("tv-with-gamepad-drawn", 1, False, "gfx-2d.png")]
    for tag, drc, show, ref_name in cases:
        status, png, _, black, log = run_shown(host, rpx, work, tag, drc, show)
        reference = expected / ref_name
        if status != 0 or png is None:
            print(f"gfx: {name} {tag}: the run FAILED (status {status}; {log})")
            failed += 1
            continue
        if update and ref_name.startswith("gfx-gamepad"):
            load(png).save(reference, optimize=True)
            print(f"gfx: {name} {tag}: written as the reference {reference}")
            continue
        result = difference(load(reference), load(png)) if reference.exists() else None
        ok = result is not None and result[0] == 0 and black == 0
        failed += 0 if ok else 1
        print(f"gfx: {name} {tag} (drc={drc}, {'the GamePad' if show else 'the TV'}'s screen on the TV): swap {SHOWN} as shown against "
              f"{ref_name}: {describe(result) if reference.exists() else 'NO REFERENCE'}; {black} TV images black: {'passed' if ok else 'FAILED'} ({png})")
    status, png, paused, black, log = run_shown(host, rpx, work, "gamepad-paused", 1, True, pause=True)
    reference = expected / "gfx-gamepad-on-tv.png"
    if status != 0 or png is None or paused is None:
        print(f"gfx: {name} gamepad-paused: the run FAILED (status {status}; {log})")
        return failed + 1
    result = difference(load(reference), load(png))
    gp = looks_like_gamepad(paused)
    ok = result is not None and result[0] == 0 and black == 0 and gp
    failed += 0 if ok else 1
    print(f"gfx: {name} gamepad-paused: the image shown while paused {'is' if gp else 'is NOT'} a GamePad picture ({paused}); "
          f"swap {SHOWN} against gfx-gamepad-on-tv.png: {describe(result)}; {black} TV images black: {'passed' if ok else 'FAILED'}")
    return failed + menu_on_gamepad(host, rpx, work)


def menu_on_gamepad(host, rpx, work):
    """what a real GamePad is given around the In-Game Menu: the game's pictures for it, the TV's while the menu is up
    (the menu is drawn on those), then the game's again. Returns the number of failures."""
    work.mkdir(parents=True, exist_ok=True)
    for old in work.glob("given-*.ppm"):
        old.unlink()
    status, _, _, _, log = run_shown(host, rpx, work, "gamepad-menu", 1, False, pause=True, env=os.environ | {"CEMU_TEST_PAD_OUT": str(work / "given")})
    given = sorted(work.glob("given-*.ppm"), key=lambda f: int(f.stem.split("-")[-1]))
    order = "".join("G" if looks_like_gamepad(f) else "t" for f in given)
    ok = status == 0 and re.fullmatch("G+t+G+", order) is not None
    print(f"gfx: {host.parent.parent.name} gamepad-menu: a real GamePad gets {order or 'nothing'} (G: its own picture, t: the TV's): {'passed' if ok else f'FAILED (status {status}; {log})'}")
    return 0 if ok else 1


def graphic_packs(host, rpx, work, expected, update):
    """Cemu's graphic packs from a Graphic Pack Folder (ps5/tests/guest/gfx-pack, a resolution pack of the
    test's own that says default = true). On by default: the TV picture is rendered at 2560x1440 and shown at
    the TV's size. Turned off in settings.xml: the 2D scene's reference. Turned off in a settings.xml of a test
    build with the header_logo setting, which wrote that for every default-on pack: on
    (frontend/LauncherConfig.cpp). Returns the number of failures."""
    name = host.parent.parent.name
    folder = HERE / "gfx-pack"
    work.mkdir(parents=True, exist_ok=True)
    disabled = f'<GraphicPack><Entry filename="{folder / "render-2x" / "rules.txt"}" disabled="true"/></GraphicPack>'
    settings = {"pack-off": f"<content>{disabled}<Launcher><animated_logo>1</animated_logo></Launcher></content>",
                "pack-old": f"<content>{disabled}<Launcher><header_logo>0</header_logo></Launcher></content>"}
    failed = 0
    for tag, on, ref_name, loaded, size in (("pack-default", True, "gfx-pack-2x.png", "1 loaded, 1 on", "rendered at 2560x1440"),
                                             ("pack-off", False, "gfx-2d.png", "1 loaded, 0 on", "rendered at 1280x720"),
                                             ("pack-old", True, "gfx-pack-2x.png", "1 loaded, 1 on", "rendered at 2560x1440")):
        extra = ["--graphic-pack-folder", str(folder)]
        if tag in settings:
            xml = work / f"{tag}.xml"
            xml.write_text('<?xml version="1.0" encoding="UTF-8"?>\n' + settings[tag])
            extra += ["--settings", str(xml)]
        status, png, _, black, log = run_shown(host, rpx, work, tag, 0, False, extra=extra)
        text = open(log, errors="replace").read()
        reference = expected / ref_name
        if status != 0 or png is None:
            print(f"gfx: {name} {tag}: the run FAILED (status {status}; {log})")
            failed += 1
            continue
        if update and tag == "pack-default":
            load(png).save(reference, optimize=True)
            print(f"gfx: {name} {tag}: written as the reference {reference}")
            continue
        result = difference(load(reference), load(png)) if reference.exists() else None
        said = f"graphic packs: {loaded}" in text and size in text
        ok = result is not None and result[0] == 0 and black == 0 and said
        failed += 0 if ok else 1
        print(f"gfx: {name} graphic {tag}: {loaded if said else 'NOT ' + loaded}, {size if said else 'NOT ' + size}; swap {SHOWN} "
              f"against {ref_name}: {describe(result) if reference.exists() else 'NO REFERENCE'}; {black} TV images black: {'passed' if ok else 'FAILED'}")
    return failed


def between_games(host, rpx, work):
    """Three games in one process with a pack that has presets, a code patch, an output shader and a replaced file
    (ps5/tests/guest/gfx-pack-games), another preset chosen after the first: each game must be rendered at the
    preset it was started with, run the patch once, and leave no file of the pack behind. Cemu made a pack active
    once a process: the second game ran unpatched at the first one's size."""
    name = host.parent.parent.name
    work.mkdir(parents=True, exist_ok=True)
    log = work / "between-games.log"
    cmd = [str(host), "--rpx", str(rpx), "--mode", "multicore", "--args", "scene=3d frames=60", "--cycles", "3", "--work", str(work / "cemu-between"),
           "--graphic-pack-folder", str(HERE / "gfx-pack-games"), "--next-preset", "1920x1080", "--timeout", "60", "--shown", "20",
           "--shown-out", str(work / "between.ppm")]
    with open(log, "w") as f:
        try:
            status = subprocess.run(cmd, stdout=f, stderr=subprocess.STDOUT, timeout=240).returncode
        except subprocess.TimeoutExpired:
            status = "a HANG (killed at the time limit)"
    text = open(log, errors="replace").read()
    # the output shader swaps red and blue: the scene's background says so
    plain = load(HERE / "expected" / "gfx-3d.png").getpixel((640, 12))
    shown = load(work / "between.ppm").getpixel((640, 12)) if (work / "between.ppm").exists() else (0, 0, 0)
    swapped = plain[0] != plain[2] and all(abs(a - b) <= 2 for a, b in zip(shown, plain[::-1]))
    (work / "between.ppm").unlink(missing_ok=True)
    sizes = re.findall(r"the TV picture is 1280x720, rendered at (\d+x\d+)", text)
    patched = re.findall(r"the pack's patch ran, height (\d+)", text)
    files = text.count("a pack's file there before the title's end, not there after it")
    ok = (status == 0 and sizes == ["2560x1440", "1920x1080", "1920x1080"] and patched == ["1440", "1080", "1080"] and files == 3 and swapped)
    print(f"gfx: {name} a pack in three games of one process, another preset after the first: status {status}; rendered at {', '.join(sizes)}; "
          f"its patch ran with {', '.join(patched)}; its file taken back {files} of 3 times; its output shader {'seen' if swapped else f'NOT seen ({shown}, plain {plain})'}: {'passed' if ok else f'FAILED ({log})'}")
    return 0 if ok else 1


def mods(host, rpx, work):
    """A file two mods and a graphic pack replace, read by the running game: without mods the pack's, with them the
    one of the mod that is higher in the list; one that is off changes nothing (frontend/ModServices.cpp).
    Returns the number of failures."""
    name = host.parent.parent.name
    cemu = work / "cemu-mods"
    work.mkdir(parents=True, exist_ok=True)

    def read(tag):
        log = work / f"mods-{tag}.log"
        cmd = [str(host), "--rpx", str(rpx), "--mode", "multicore", "--args", "scene=2d frames=30", "--work", str(cemu), "--graphic-pack-folder",
               str(HERE / "gfx-pack-games"), "--timeout", "60", "--capture", "20", "--capture-out",
               str(work / f"mods-{tag}.ppm"), "--read", "/vol/content/pack-file.txt"]
        with open(log, "w") as f:
            subprocess.run(cmd, stdout=f, stderr=subprocess.STDOUT, timeout=240)
        found = re.search(r"title ([0-9a-f]{16}) read /vol/content/pack-file.txt: (.*?)\s*; not there after", open(log, errors="replace").read(), re.S)
        return found.groups() if found else ("", f"nothing ({log})")

    title, plain = read("none")
    folder = cemu / "mods" / title.upper()
    for mod in ("First", "Second", "Third"):
        (folder / mod / "content").mkdir(parents=True, exist_ok=True)
        (folder / mod / "content" / "Pack-File.txt").write_text(f"of {mod}")
    (folder / "mods.txt").write_text("off Third\non Second\non First\n")
    results = [plain, read("order")[1]]
    (folder / "mods.txt").write_text("off Third\noff Second\noff First\n")
    results.append(read("off")[1])
    ok = title != "" and results == ["Cemu-PS5: a file only the test pack has", "of Second", "Cemu-PS5: a file only the test pack has"]
    print(f"gfx: {name} a file two mods and a pack replace, read by the game without mods, with them and with them off: {results}: {'passed' if ok else 'FAILED'}")
    return 0 if ok else 1


def overlay(host, rpx, work):
    """Cemu's overlay at the top left of a 1280x720 and of a 3840x2160 TV picture: its box must take the same
    share of both (WindowSystemPS5.cpp, OutputScale). Returns the number of failures."""
    name = host.parent.parent.name
    boxes = []
    for tag, scale, extra in (("overlay-720", 1, []), ("overlay-2160", 3, ["--output", "3840x2160"])):
        status, png, _, _, log = run_shown(host, rpx, work, tag, 0, False, extra=["--overlay", *extra])
        if status != 0 or png is None:
            print(f"gfx: {name} {tag}: the run FAILED (status {status}; {log})")
            return 1
        im = load(png)
        back, x = im.getpixel((2, 2)), 14 * scale
        rows = [y for y in range(im.size[1] // 4) if max(abs(a - b) for a, b in zip(im.getpixel((x, y)), back)) > 4]
        boxes.append((rows[0], rows[-1]) if rows else (0, 0))
    small, large = boxes
    ok = small[1] > small[0] and all(abs(l - 3 * s) <= 6 for s, l in zip(small, large))
    print(f"gfx: {name} overlay: rows {small[0]} to {small[1]} of 720, {large[0]} to {large[1]} of 2160: {'passed' if ok else 'FAILED'}")
    return 0 if ok else 1


def fsr1(picture, size):
    """AMD's FidelityFX Super Resolution 1.0 as ffx_fsr1.h defines it, worked out here in its two passes: EASU to
    `size`, then RCAS at 0.2 stops; 0 to 255, not rounded"""
    import numpy as np
    src = np.asarray(picture, dtype=np.float32) / 255
    rows, columns = src.shape[:2]
    out = np.empty((size[1], size[0], 3), np.float32)
    near0 = 1 / 65536

    def band(y0, y1):
        ppy = (np.arange(y0, y1, dtype=np.float32) + 0.5) * rows / size[1] - 0.5
        ppx = (np.arange(size[0], dtype=np.float32) + 0.5) * columns / size[0] - 0.5
        fy, fx = np.floor(ppy + 1 / 1024).astype(int), np.floor(ppx + 1 / 1024).astype(int)  # a pixel on one of the source's
        py, px = (ppy - fy)[:, None], (ppx - fx)[None, :]
        places = {"b": (0, -1), "c": (1, -1), "e": (-1, 0), "f": (0, 0), "g": (1, 0), "h": (2, 0),
                  "i": (-1, 1), "j": (0, 1), "k": (1, 1), "l": (2, 1), "n": (0, 2), "o": (1, 2)}
        tap = {name: src[np.clip(fy + y, 0, rows - 1)][:, np.clip(fx + x, 0, columns - 1)] for name, (x, y) in places.items()}
        luma = {name: t[..., 2] * 0.5 + t[..., 0] * 0.5 + t[..., 1] for name, t in tap.items()}
        dx = dy = length = 0
        for weight, cross in (((1 - px) * (1 - py), "befgj"), (px * (1 - py), "cfghk"), ((1 - px) * py, "fijkn"), (px * py, "gjklo")):
            up, left, centre, right, down = (luma[n] for n in cross)
            for low, high, axis in ((left, right, 0), (up, down, 1)):
                along = high - low
                straight = np.clip(np.abs(along) / np.maximum(np.maximum(np.abs(high - centre), np.abs(centre - low)), near0), 0, 1)
                length = length + straight * straight * weight
                if axis == 0:
                    dx = dx + along * weight
                else:
                    dy = dy + along * weight
        square = dx * dx + dy * dy
        flat = square < 1 / 32768
        scale = np.where(flat, 1, 1 / np.sqrt(np.maximum(square, 1 / 32768)))
        dx, dy = np.where(flat, 1, dx) * scale, dy * scale
        length = (length * 0.5) ** 2
        stretch = (dx * dx + dy * dy) / np.maximum(np.maximum(np.abs(dx), np.abs(dy)), near0)
        lenx, leny = 1 + (stretch - 1) * length, 1 - 0.5 * length
        lobe = 0.5 + (0.21 - 0.5) * length
        colour = weights = 0
        for name, (x, y) in places.items():
            ox, oy = x - px, y - py
            d2 = np.minimum(((ox * dx + oy * dy) * lenx) ** 2 + ((oy * dx - ox * dy) * leny) ** 2, 1 / lobe)
            w = (25 / 16 * (0.4 * d2 - 1) ** 2 - 9 / 16) * (lobe * d2 - 1) ** 2
            colour = colour + tap[name] * w[..., None]
            weights = weights + w
        four = np.stack([tap[n] for n in "fgjk"])
        out[y0:y1] = np.clip(colour / weights[..., None], four.min(0), four.max(0))

    for y in range(0, size[1], 120):
        band(y, min(y + 120, size[1]))
    e = np.pad(out, ((1, 1), (1, 1), (0, 0)), mode="edge")
    ring = np.stack([e[:-2, 1:-1], e[1:-1, :-2], e[1:-1, 2:], e[2:, 1:-1]])
    low, high = ring.min(0), ring.max(0)
    with np.errstate(divide="ignore", invalid="ignore"):
        to_black = np.where(high > 0, -np.minimum(low, out) / (4 * high), -1)
        to_white = np.where(low < 1, (1 - np.maximum(high, out)) / (4 * low - 4), -1)
    lobe = np.clip(np.maximum(to_black, to_white).max(-1), -(0.25 - 1 / 16), 0)[..., None] * 2 ** -0.2
    return np.clip((lobe * ring.sum(0) + out) / (4 * lobe + 1), 0, 1) * 255


def upscale_filter(host, rpx, work, expected, largest=True):
    """Graphics > Upscale filter, FSR1: the 1280x720 picture on a 1920x1080 and a 3840x2160 TV against fsr1()
    above, within a code and a half but for one pixel in 100000 (the one shader does what AMD's two passes do); at the picture's own size
    the filter is not used. 3840x2160 with `largest` only: it takes a software driver half a minute. Returns
    the number of failures."""
    import numpy as np
    name = host.parent.parent.name
    work.mkdir(parents=True, exist_ok=True)
    xml = work / "fsr1.xml"
    xml.write_text('<?xml version="1.0" encoding="UTF-8"?>\n<content><Graphic><UpscaleFilter>4</UpscaleFilter></Graphic></content>')
    source = load(expected / "gfx-2d.png")
    failed, definition = 0, "AMD's definition"
    for size in ((1280, 720), (1920, 1080)) + (((3840, 2160),) if largest else ()):
        tag = f"fsr1-{size[1]}"
        status, png, _, black, log = run_shown(host, rpx, work, tag, 0, False, extra=["--settings", str(xml), "--output", f"{size[0]}x{size[1]}"])
        if status != 0 or png is None:
            print(f"gfx: {name} {tag}: the run FAILED (status {status}; {log})")
            failed += 1
            continue
        used = "Upscale filter: FSR1" in open(work / f"cemu-{tag}" / "log.txt", errors="replace").read()
        scaled = size != source.size
        wanted = fsr1(source, size) if scaled else np.asarray(source, dtype=np.float32)
        shown = np.asarray(load(png), dtype=np.float32)
        off = np.abs(shown - wanted).max(-1) if shown.shape == wanted.shape else np.full((1, 1), 255.0)
        # EASU takes an edge's direction from a gradient above 1/32768 only: a pixel right at it may go either way
        far = float(np.partition(off.ravel(), -1 - (off.size // 100000 if scaled else 0))[-1 - (off.size // 100000 if scaled else 0)])
        ok = far <= (1.5 if scaled else 0) and used == scaled and black == 0
        failed += 0 if ok else 1
        print(f"gfx: {name} upscale filter FSR1 at {size[0]}x{size[1]}: {'used' if used else 'not used'}, at most {far:.2f} of 255 from "
              f"{definition if scaled else 'the picture'}: {'passed' if ok else 'FAILED'}")
    return failed


def layout_places(layout, right, bottom, percent, size, main, second):
    """where the two screens belong: written apart from vulkan/ScreenLayout.h, to a pixel or two"""
    W, H = size

    def fit(x, y, w, h, shape):
        k = min(w / shape[0], h / shape[1])
        return x + (w - shape[0] * k) / 2, y + (h - shape[1] * k) / 2, shape[0] * k, shape[1] * k

    p = percent / 100
    if layout == 1:
        return fit(0 if right else W * p, 0, W * (1 - p), H, main), fit(W * (1 - p) if right else 0, 0, W * p, H, second)
    if layout == 2:
        return fit(0, 0 if bottom else H * p, W, H * (1 - p), main), fit(0, H * (1 - p) if bottom else 0, W, H * p, second)
    gap, (_, _, w, h) = H / 36, fit(0, 0, W * p, H / 2, second)
    return (0, 0, W, H), (W - gap - w if right else gap, H - gap - h if bottom else gap, w, h)


def screen_layouts(host, rpx, work, expected):
    """Graphics > Screen Layout: both screens on the TV picture, each in its place and against its own
    one-screen reference; the rest black. Returns the number of failures."""
    from PIL import ImageChops, ImageDraw, ImageStat
    name = host.parent.parent.name
    work.mkdir(parents=True, exist_ok=True)
    tv, pad = load(expected / "gfx-2d.png"), load(expected / "gfx-gamepad-on-tv.png")
    held = load(expected / "gfx-gamepad-held-on-tv.png")
    # tag, layout, corner, percent, output, drc, the GamePad's screen is the main one, paused too, touch
    cases = [("side-1080", 1, 3, 33, (1920, 1080), 1, False, False, None),
             ("side-left-2160", 1, 0, 25, (3840, 2160), 1, False, False, None),
             ("side-even-1440", 1, 3, 50, (2560, 1440), 1, False, False, None),
             ("top-bottom-1080", 2, 2, 40, (1920, 1080), 1, False, False, None),
             ("top-bottom-2160", 2, 1, 50, (3840, 2160), 1, False, False, None),
             ("corner-1080", 3, 3, 33, (1920, 1080), 1, False, True, None),
             ("corner-2160", 3, 0, 20, (3840, 2160), 1, False, False, (0.25, 0.75)),
             ("corner-held-1080", 3, 1, 33, (1920, 1080), 2, False, False, None),
             ("side-swapped-1080", 1, 3, 33, (1920, 1080), 1, True, False, (0.5, 0.5)),
             ("no-gamepad-1080", 1, 3, 33, (1920, 1080), 0, False, False, None)]
    failed = 0
    for tag, layout, corner, percent, size, drc, swapped, pause, touch in cases:
        xml = work / f"{tag}.xml"
        xml.write_text('<?xml version="1.0" encoding="UTF-8"?>\n<content><Display><ScreenLayout>%d</ScreenLayout><SecondScreenPosition>%d'
                       '</SecondScreenPosition><SecondScreenSize>%d</SecondScreenSize></Display></content>' % (layout, corner, percent))
        extra = ["--settings", str(xml), "--output", f"{size[0]}x{size[1]}"]
        if touch:
            extra += ["--touch", f"{touch[0]},{touch[1]}"]
        status, png, paused, black, log = run_shown(host, rpx, work, f"layout-{tag}", drc, swapped, pause=pause, extra=extra)
        if status != 0 or png is None or (pause and paused is None):
            print(f"gfx: {name} layout {tag}: the run FAILED (status {status}; {log})")
            failed += 1
            continue
        im = load(png)
        gamepad = held if drc == 2 else pad
        if drc == 0:
            places = [((0, 0, *size), tv)]
        else:
            shapes = [(1280, 720), (854, 480)]
            main, second = layout_places(layout, corner & 1, corner & 2, percent, size, *(shapes[::-1] if swapped else shapes))
            places = [(main, gamepad if swapped else tv), (second, tv if swapped else gamepad)]
        # a corner's picture hides that part of the main one: the same part is hidden in the reference
        problems, rest = [], im.copy()
        for i, (rect, reference) in enumerate(places):
            x, y, w, h = rect
            box = (round(x), round(y), round(x + w), round(y + h))
            part, want = im.crop(box).resize((96, 54), 4), reference.resize((96, 54), 4)
            hide = [r for r, _ in places[i + 1:]] if layout == 3 else []
            if touch and reference is pad:
                cx, cy = x + touch[0] * w, y + touch[1] * h
                r = 26 * size[1] / 1080
                if min(im.getpixel((round(cx), round(cy)))) < 225:
                    problems.append("no touch cursor")
                hide.append((cx - r, cy - r, 2 * r, 2 * r))
            for hx, hy, hw, hh in hide:
                fill = [(hx - x) * 96 / w - 1, (hy - y) * 54 / h - 1, (hx + hw - x) * 96 / w + 1, (hy + hh - y) * 54 / h + 1]
                for picture in (part, want):
                    ImageDraw.Draw(picture).rectangle(fill, fill=0)
            error = max(ImageStat.Stat(ImageChops.difference(part, want)).rms)
            if error > 6:
                problems.append(f"screen {i + 1} differs (rms {error:.1f})")
            ImageDraw.Draw(rest).rectangle((x - 2, y - 2, x + w + 2, y + h + 2), fill=0)
        if max(high for _, high in rest.getextrema()) > 0:
            problems.append("something is drawn outside the two screens")
        if tag == "side-even-1440":  # the TV's screen at its own size: every pixel
            exact = difference(tv, im.crop((0, 360, 1280, 1080)))
            if exact is None or exact[0] != 0:
                problems.append(f"the TV's screen at 1:1: {describe(exact)}")
        if pause:
            still = load(paused)
            x, y, w, h = places[1][0]
            green = still.getpixel((round(x + w * 0.95), round(y + h * 0.5)))
            if not green[1] > green[0] + 20 or sum(still.getpixel((size[0] // 3, size[1] // 3))) == 0:
                problems.append("the paused picture lacks a screen")
        if black:
            problems.append(f"{black} TV images black")
        failed += 1 if problems else 0
        print(f"gfx: {name} layout {tag}: {'; '.join(problems) + ': FAILED' if problems else 'both screens in place: passed'} ({png})")
    return failed


def clipped_draws(host, rpx, work):
    """strips=1: draws into one colour buffer clipped to all of it, none of it, two thirds and one third. Cemu takes the clip
    as the buffer's height; from the empty one it made a texture without a height, which ends a title in the console's
    driver. Three stripes, no such texture, and nothing from the validation layer"""
    work.mkdir(parents=True, exist_ok=True)
    out, log = work / "strips.ppm", work / "strips.log"
    out.unlink(missing_ok=True)
    env = dict(os.environ, **({"VK_INSTANCE_LAYERS": "VK_LAYER_KHRONOS_validation"} if HAVE_LAYER else {}))
    with open(log, "w") as f:
        status = subprocess.run([str(host), "--rpx", str(rpx), "--mode", "multicore", "--args", "scene=2d strips=1 frames=30", "--capture", "20",
                                 "--capture-out", str(out), "--work", str(work / "cemu-strips"), "--timeout", "60"], stdout=f, stderr=subprocess.STDOUT, env=env, timeout=90).returncode
    wanted = [(0, 0, 255), (0, 255, 0), (255, 0, 0)]
    found = []
    if out.exists():
        picture = load(out)
        found = [picture.getpixel((176, 48 + 64 * i)) for i in range(3)]
    cemu = (work / "cemu-strips" / "log.txt").read_text(errors="replace")
    flat = len(re.findall(r"\[copy\] image: .*-> VkFormat \d+ 320x1 ", cemu))
    messages = [line for line in log.read_text(errors="replace").splitlines() if "VUID-" in line]
    ok = status == 0 and found == wanted and not flat and not messages
    print(f"gfx: draws clipped to nothing and to parts: status {status}, stripes {found}, {flat} textures without a height, {len(messages)} validation messages: {'passed' if ok else 'FAILED'} ({log})")
    return 0 if ok else 1


def late_answers(host, rpx, work):
    """answers=1 to 3: no square may get another's count or an earlier picture's, whenever the program reads it, and
    those read a picture later must come (some may be late even then: the driver here draws on the CPU). Those read
    after the GPU's timestamp (answers=1) must all be there, given the time this driver needs."""""
    work.mkdir(parents=True, exist_ok=True)

    def run(how):
        log, out = work / f"answers-{how}.log", work / f"answers-{how}.ppm"
        cmd = [str(host), "--rpx", str(rpx), "--mode", "multicore", "--args", f"scene=2d frames=90 answers={how}", "--capture", str(PICTURE),
               "--capture-out", str(out), "--work", str(work / f"cemu-{how}"), "--timeout", "60"]
        with open(log, "w") as f:
            try:
                status = subprocess.run(cmd, stdout=f, stderr=subprocess.STDOUT, timeout=120, env={**os.environ, "CEMU_TEST_ANSWER_WAIT_US": "1000000"}).returncode
            except subprocess.TimeoutExpired:
                status = "a HANG (killed at the time limit)"
        out.unlink(missing_ok=True)
        found = re.search(r"gfx: answers: (\d+) right, (\d+) later, (\d+) wrong", open(log, errors="replace").read())
        right, later, wrong = map(int, found.groups()) if found else (0, 0, -1)
        ok = status == 0 and wrong == 0 and (how != 3 or right > 0) and (how != 1 or (right > 0 and later == 0))
        return ok, f"answers={how}: status {status}, {right} right, {later} later, {wrong} wrong"

    with ThreadPoolExecutor(3) as pool:
        results = list(pool.map(run, (1, 2, 3)))
    ok = all(r[0] for r in results)
    print(f"gfx: occlusion queries whose memory is another object's in the next picture: {'; '.join(r[1] for r in results)}: "
          f"{'passed' if ok else 'FAILED'}")
    return 0 if ok else 1


def rewritten_blocks(host, rpx, work):
    """rewrite=1: sixteen squares from one uniform block that changes between the draws, with no wait. Each has its own
    place and colour whichever way the new data takes (BufferUses.h: written by the CPU, copied ahead of the command
    buffer, copied between the draws, as Cemu does), and all pictures are the same. draws=300 has new uniforms for half
    its draws and vertices that stay: the data must not go between the draws there. Nothing from the validation layer"""
    work.mkdir(parents=True, exist_ok=True)
    layer = {"VK_INSTANCE_LAYERS": "VK_LAYER_KHRONOS_validation", "VK_LAYER_ENABLES": "VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT"} if HAVE_LAYER else {}
    failed = 0
    for scene, args in (("rewrite", "scene=2d rewrite=1 frames=200"), ("draws", "draws=300 frames=200")):
        runs = {}
        for way in ("", "ahead", "between"):
            out, log = work / f"{scene}-{way}.ppm", work / f"{scene}-{way}.log"
            out.unlink(missing_ok=True)
            env = dict(os.environ, **layer, **({"CEMU_TEST_UPLOADS": way} if way else {}))
            with open(log, "w") as f:
                runs[way] = subprocess.Popen([str(host), "--rpx", str(rpx), "--mode", "multicore", "--args", args, "--capture", "20", "--capture-out", str(out),
                                              "--work", str(work / f"cemu-{scene}-{way}"), "--timeout", "100"], stdout=f, stderr=subprocess.STDOUT, env=env)
        ended = {way: run.wait() for way, run in runs.items()}
        pictures = {way: load(work / f"{scene}-{way}.ppm") for way in runs if (work / f"{scene}-{way}.ppm").exists()}
        same = len(pictures) == 3 and all(p.tobytes() == pictures["between"].tobytes() for p in pictures.values())
        text = {way: (work / f"{scene}-{way}.log").read_text(errors="replace") for way in runs}
        messages = sum(len(re.findall(r"VUID-|SYNC-HAZARD", t)) for t in text.values())
        counts = {way: [tuple(float(n) for n in m) for m in re.findall(r"uniforms new: ([\d.]+) written, ([\d.]+) copied ahead, ([\d.]+) between", t)] for way, t in text.items()}
        ok = not any(ended.values()) and same and not messages and all(counts.values())
        if ok and scene == "rewrite":
            # each square's brightest texel is its tint, green to red from left to right
            squares = [pictures[""].crop((int((0.1 + 0.115 * i) * 640) + 1, 74, int((0.1 + 0.115 * i) * 640) + 31, 98)).getextrema() for i in range(16)]
            ok = all(abs(s[0][1] - i * 17) <= 17 and abs(s[1][1] - (255 - i * 17)) <= 17 for i, s in enumerate(squares))
            ok = ok and counts[""][-1][2] > 10
        elif ok:
            ok = counts[""][-1][2] < 1 and counts["ahead"][-1][2] < 1 and counts["between"][-1][2] > 30
        print(f"gfx: new uniforms, {scene}: status {list(ended.values())}, pictures {'the same' if same else 'DIFFERENT'}, a picture's new data (written, ahead, between) "
              f"{', '.join(f'{way or chr(45)}: {c[-1] if c else None}' for way, c in counts.items())}, {messages} validation messages: {'passed' if ok else 'FAILED'} ({work})")
        failed += not ok
    return failed


def more_memory(host, rpx, work):
    """high=1 with a graphic pack that gives the title main memory up to 0xA0000000: every buffer, target and texture is above
    the 1 GiB that a Wii U has, among them textures without a base level (levels=1). The same pictures as from below it"""
    work.mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, **({"VK_INSTANCE_LAYERS": "VK_LAYER_KHRONOS_validation"} if HAVE_LAYER else {}))
    failed = 0
    for scene in ("strips=1", "levels=1"):
        runs = {}
        for where in ("", " high=1"):
            name = (scene + where).replace(" ", "-").replace("=1", "")
            (work / f"{name}.ppm").unlink(missing_ok=True)
            with open(work / f"{name}.log", "w") as f:
                runs[name] = subprocess.Popen([str(host), "--rpx", str(rpx), "--mode", "multicore", "--args", f"scene=2d {scene}{where} frames=70", "--capture", "60",
                                               "--capture-out", str(work / f"{name}.ppm"), "--work", str(work / f"cemu-{name}"), "--graphic-pack-folder",
                                               str(HERE / "gfx-pack-memory"), "--timeout", "80"], stdout=f, stderr=subprocess.STDOUT, env=env)
        ended = [run.wait() for run in runs.values()]
        pictures = [load(work / f"{name}.ppm").tobytes() for name in runs if (work / f"{name}.ppm").exists()]
        messages = sum((work / f"{name}.log").read_text(errors="replace").count("VUID-") for name in runs)
        ok = not any(ended) and len(pictures) == 2 and pictures[0] == pictures[1] and not messages
        print(f"gfx: more memory than a Wii U's, {scene}: status {ended}, {len(pictures)} pictures, {'the same' if len(set(pictures)) == 1 else 'DIFFERENT'}, "
              f"{messages} validation messages: {'passed' if ok else 'FAILED'} ({work})")
        failed += not ok
    return failed


def main():
    ap = argparse.ArgumentParser(description="Cemu-PS5 graphics test")
    ap.add_argument("work", nargs="?")
    ap.add_argument("--rpx")
    ap.add_argument("--host", action="append", default=[])
    ap.add_argument("--expected", default=str(HERE / "expected"))
    ap.add_argument("--update", action="store_true")
    ap.add_argument("--compare", nargs=2, metavar=("REFERENCE", "PICTURE"))
    ap.add_argument("--tolerance", type=int, default=8)
    ap.add_argument("--share", type=float, default=0.5)
    ap.add_argument("--cycles", type=int, default=3)
    ap.add_argument("--gamepad-only", action="store_true")
    a = ap.parse_args()

    if a.compare:
        result = difference(load(a.compare[0]), load(a.compare[1]), a.tolerance)
        ok = result is not None and result[0] * 100.0 <= a.share * result[2]
        print(f"gfx: {a.compare[1]} against {a.compare[0]}: {describe(result)} by more than {a.tolerance}: "
              f"{'passed' if ok else 'FAILED'} (at most {a.share}% may)")
        return 0 if ok else 1

    if not a.work or not a.rpx or not a.host:
        ap.error("WORK, --rpx and --host are needed")
    work = Path(a.work)
    expected = Path(a.expected)
    failed = 0
    here, made = driver_version(), reference_driver(expected)
    print(f"gfx: Vulkan driver here: {here} ({os.environ.get('VK_ICD_FILENAMES', 'VK_ICD_FILENAMES not set: the loader picks')}); "
          f"the references were made with {made}{'' if made.startswith(here + ' ') else ' (ANOTHER version: a difference may be the driver)'}")
    if a.gamepad_only:
        for i, host in enumerate(a.host):
            failed += gamepad_screen(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-gamepad", expected, a.update and i == 0)
            failed += graphic_packs(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-packs", expected, a.update and i == 0)
            failed += between_games(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-packs")
            failed += mods(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-packs")
            failed += overlay(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-packs")
            failed += upscale_filter(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-fsr1", expected, i == 0)
            failed += screen_layouts(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-layouts", expected)
        print("gfx: all passed" if failed == 0 else f"gfx: {failed} FAILED")
        return 0 if failed == 0 else 1
    for scene in SCENES:
        pictures = []
        for i, host in enumerate(a.host):
            host = Path(host).resolve()
            name = host.parent.parent.name  # the build folder: pc-core, pc-ps5abi
            png = run_host(host, Path(a.rpx).resolve(), scene, work / f"{i}-{name}")
            if png is None:
                failed += 1
                continue
            pictures.append((name, png))
            reference = expected / f"gfx-{scene}.png"
            if a.update and i == 0:
                expected.mkdir(parents=True, exist_ok=True)
                load(png).save(reference, optimize=True)
                (expected / "lavapipe.txt").write_text(f"{driver_version()} (lavapipe)\n")
                print(f"gfx: {name} {scene}: written as the reference {reference}")
                continue
            if not reference.exists():
                print(f"gfx: {name} {scene}: no reference picture {reference} (--update writes it)")
                failed += 1
                continue
            result = difference(load(reference), load(png))
            ok = result is not None and result[0] == 0
            failed += 0 if ok else 1
            print(f"gfx: {name} {scene}: picture {PICTURE} against the reference: {describe(result)}: {'same' if ok else 'DIFFERENT'} ({png})")
        for (n0, p0), (n1, p1) in zip(pictures, pictures[1:]):
            result = difference(load(p0), load(p1))
            ok = result is not None and result[0] == 0
            failed += 0 if ok else 1
            print(f"gfx: {scene}: {n0} against {n1}: {describe(result)}: {'same' if ok else 'DIFFERENT'}")
    if a.cycles > 1:
        damaged = work / "damaged.rpx"
        # an executable Cemu cannot load: fixed junk (no ELF or RPX header), the same every run
        damaged.write_bytes(bytes((i * 151 + 7) % 251 for i in range(8192)))
        for i, host in enumerate(a.host):
            host = Path(host).resolve()
            name = host.parent.parent.name
            ok, text = run_cycles(host, Path(a.rpx).resolve(), a.cycles, work / f"{i}-{name}")
            failed += 0 if ok else 1
            print(f"gfx: {name} 3d in one process: {text}: {'passed' if ok else 'FAILED'}")
            ok, text = run_queries(host, Path(a.rpx).resolve(), work / f"{i}-{name}", expected / "gfx-3d.png")
            failed += 0 if ok else 1
            print(f"gfx: {name} 3d with occlusion queries, one left open at the end: {text}: {'passed' if ok else 'FAILED'}")
            # an error on the GPU thread: the title stopped, the renderer deleted, the next runs draw
            ok, text = run_cycles(host, Path(a.rpx).resolve(), 3, work / f"{i}-{name}", fault_at=30,
                                  reference=expected / "gfx-3d.png")
            failed += 0 if ok else 1
            print(f"gfx: {name} 3d after a GPU-thread error: {text}: {'passed' if ok else 'FAILED'}")
            # the other ways a game can end before or as it starts: the next game must still draw
            for first_run in ("copy-fault", "starts-title", "stop-after:0", "stop-after:100", "stop-after:400", "renderer-fault",
                              f"damaged-rpx:{damaged.resolve()}"):
                ok, text = run_cycles(host, Path(a.rpx).resolve(), 2, work / f"{i}-{name}", first_run=first_run,
                                      reference=expected / "gfx-3d.png")
                failed += 0 if ok else 1
                print(f"gfx: {name} 3d after a first run ending by {first_run.split(':')[0] if first_run.startswith('damaged') else first_run}: "
                      f"{text}: {'passed' if ok else 'FAILED'}")
    for i, host in enumerate(a.host):
        ok, text = run_stored(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-stored")
        failed += 0 if ok else 1
        print(f"gfx: stored pipelines: {text}: {'passed' if ok else 'FAILED'}")
        failed += volume_copies(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-volume")
        failed += streamed_levels(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-levels")
        failed += moved_textures(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-moved")
        failed += even_time(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-pace")
        failed += layered_textures(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-arrays")
        failed += signed_texture(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-signed")
        failed += more_memory(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-memory")
        failed += rewritten_blocks(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-uniforms")
        failed += late_answers(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-answers")
        failed += clipped_draws(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-strips")
        failed += depth_buffers(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-depth", expected)
        failed += color_buffers(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-color", expected)
        failed += passes_and_readbacks(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-passes", expected)
        failed += color_buffer_returns(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-color")
        failed += gamepad_screen(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-gamepad", expected, a.update and i == 0)
        failed += graphic_packs(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-packs", expected, a.update and i == 0)
        failed += between_games(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-packs")
        failed += mods(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-packs")
        failed += overlay(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-packs")
        failed += upscale_filter(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-fsr1", expected, i == 0)
        failed += screen_layouts(Path(host).resolve(), Path(a.rpx).resolve(), work / f"{i}-layouts", expected)
    print("gfx: all passed" if failed == 0 else f"gfx: {failed} FAILED")
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
