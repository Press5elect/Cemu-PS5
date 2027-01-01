#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - the Wii U's sockets (nsysnetPS5.inl) as a game uses them, on 127.0.0.1: net/net_main.c in the interpreter and the
# recompiler.
#   run-net-test.py WORK --rpx cemu-net-test.rpx --host cemu-guest-host
import argparse
import os
import shutil
import subprocess
import sys

parser = argparse.ArgumentParser()
parser.add_argument("work")
parser.add_argument("--rpx", required=True)
parser.add_argument("--host", required=True)
args = parser.parse_args()
ok = True
for mode in ("interpreter", "multicore"):
    work = os.path.join(os.path.abspath(args.work), mode)
    shutil.rmtree(work, ignore_errors=True)
    os.makedirs(work)
    result = subprocess.run([args.host, "--rpx", args.rpx, "--mode", mode, "--work", work, "--out", os.path.join(work, "out.txt"), "--timeout", "60"], capture_output=True, text=True, errors="replace")
    lines = [l for l in (result.stdout + result.stderr).splitlines() if l.startswith("cemu-guest-test: ")]
    print("\n".join(lines))
    good = result.returncode == 0 and bool(lines) and "end checks" in lines[-1] and " failed 0 " in lines[-1]
    print(f"{mode}: {'ok' if good else 'FAILED'}")
    ok &= good
print("net test:", "passed" if ok else "FAILED")
sys.exit(not ok)
