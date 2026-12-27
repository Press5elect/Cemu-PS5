#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
"""Cemu's renderer on a PC build of the port's graphics driver, with the driver's threaded recording off and on.

No AMD GPU is needed: the driver runs over Mesa's drm shim (libamdgpu_noop_drm_shim.so), which records and
executes nothing. So there is no picture, but there is what the GPU would have been told.

  driver-recording.py check HOST RPX WORK   the graphics test's scenes, their command streams compared
                                            (RADV_DEBUG=dumpibs): the same commands and registers, and a memory
                                            address that differs must stand for the same other address everywhere
  driver-recording.py time HOST RPX WORK    9000 draws a picture, three runs each, one after the other: the
                                            GPU thread's working time a picture, the thread alone on a core

HOST is cemu-guest-host, RPX cemu-gfx-test.rpx. The environment names the driver as for any Vulkan program:
VK_ICD_FILENAMES, LD_PRELOAD (the drm shim, and one that answers DRM_IOCTL_PRIME_HANDLE_TO_FD), AMDGPU_GPU_ID.
"""
import os
import re
import statistics
import subprocess
import sys
import time

SCENES = {"3d": "scene=3d frames=30", "2d": "scene=2d frames=30", "capture": "scene=capture frames=30", "draws": "draws=300 frames=20"}
NOT_THE_DRIVERS = re.compile(r"cemu-guest-host|gfx: |DRM_SHIM|audio:")


def start(host, rpx, work, name, threaded, args, extra):
    environment = dict(os.environ, RADV_THREADED_RECORDING=str(int(threaded)), **extra)
    folder = os.path.join(work, f"{name}-{int(threaded)}")
    os.makedirs(folder, exist_ok=True)
    out = open(os.path.join(folder, "out.txt"), "w+", errors="replace")
    return out, subprocess.Popen([host, "--rpx", rpx, "--mode", "multicore", "--args", args, "--capture", "15", "--capture-out",
                                  os.path.join(folder, "picture.ppm"), "--work", folder, "--timeout", "90"],
                                 env=environment, stdout=out, stderr=subprocess.STDOUT)


def text_of(out, process):
    if process.wait() != 0:
        sys.exit(f"{out.name}: the run failed")
    out.seek(0)
    return out.read()


def stream(text):
    text = re.sub(r"\x1b\[[0-9;]*m", "", text)
    return [line for line in text[text.index("IB begin"):].split("\n") if not NOT_THE_DRIVERS.search(line)]


def check(host, rpx, work):
    failed = False
    for name, args in SCENES.items():
        runs = [start(host, rpx, work, name, threaded, args, {"RADV_DEBUG": "dumpibs", "CEMU_TEST_NO_EARLY_SUBMITS": "1"}) for threaded in (False, True)]
        direct, threaded = (stream(text_of(*run)) for run in runs)
        draws = sum(1 for line in direct if re.match(r"[0-9a-f]{8} DRAW_", line))
        wrong, address = [], {}
        if len(direct) != len(threaded):
            wrong.append(f"{len(direct)} lines, threaded {len(threaded)}")
        number = re.compile(r"(?:0x)?\b(?:0x)?([0-9a-f]{8,16})\b")
        for a, b in zip(direct, threaded):
            if a == b:
                continue
            x, y = number.findall(a), number.findall(b)
            field = number.sub("", a)
            # only a word shown as an address, a program's place or raw data (the addresses in it) may differ
            if field != number.sub("", b) or len(x) != len(y) or not re.search(r"ADDR|PGM_LO|^\s*$", field):
                wrong.append(f"{a.strip()} | {b.strip()}")
                continue
            for p, q in zip(x, y):
                if address.setdefault((field, p), q) != q:
                    wrong.append(f"{field.strip()} {p}: {address[(field, p)]} and {q}")
        ok = not wrong and draws > 0
        failed |= not ok
        print(f"{name}: {len(direct)} lines, {draws} draws: {'the same commands' if ok else 'FAILED'}")
        for line in wrong[:5]:
            print("   ", line)
    return failed


def pin(process):
    """The GPU thread alone on the last processor, as on the console; everything else on the others."""
    last, done = os.cpu_count() - 1, set()
    while process.poll() is None:
        try:
            for task in os.listdir(f"/proc/{process.pid}/task"):
                with open(f"/proc/{process.pid}/task/{task}/comm") as f:
                    name = f.read().strip()
                if (task, name) not in done:
                    done.add((task, name))
                    os.sched_setaffinity(int(task), {last} if name == "LatteThread" else set(range(last)))
        except OSError:
            pass
        time.sleep(0.2)


def measure(host, rpx, work):
    busy = {False: [], True: []}
    for _ in range(3):
        for threaded in busy:
            out, process = start(host, rpx, work, "time", threaded, "draws=9000 frames=200", {})
            pin(process)
            text = text_of(out, process)
            rate = float(re.search(r"perf: ([\d.]+) pictures", text)[1])
            busy[threaded].append(10 * float(re.search(r"GPU thread is busy (\d+)%", text)[1]) / rate)
    for threaded, times in busy.items():
        print(f"threaded recording {'on ' if threaded else 'off'}: {statistics.median(times):.2f} ms a picture ({', '.join(f'{t:.1f}' for t in times)})")
    return False


if __name__ == "__main__":
    if len(sys.argv) != 5 or sys.argv[1] not in ("check", "time"):
        sys.exit(__doc__)
    sys.exit((check if sys.argv[1] == "check" else measure)(*sys.argv[2:]))
