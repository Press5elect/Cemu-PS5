#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 guest test - compares two runs of the CPU test program, line by line.
#
#   compare.py EXPECTED RUN
#
# Each file is a results file (cemu-guest-host --out, or expected/pc-interpreter.txt), a boot log
# from the console ("cpu test: result ..." lines, Debug > CPU Test Program) or a captured console
# ("cemu-guest-test: sum|probe|value ..." lines). Only the lines that must be the same on every run
# and in every CPU mode are compared (sum, probe, value); the timings, timer and clock lines are not.
# Exit status 0 when they are the same, 1 when not, 2 when a file has no results.

import re
import sys

KINDS = ("sum ", "probe ", "value ")
PREFIXES = ("cpu test: result ", "cemu-guest-test: ")


def results(path):
    lines = []
    with open(path, encoding="utf-8", errors="replace") as f:
        for raw in f:
            line = raw.rstrip("\r\n").rstrip()
            for prefix in PREFIXES:
                at = line.find(prefix)
                if at >= 0:
                    line = line[at + len(prefix):]
                    break
            if line.startswith(KINDS):
                lines.append(line)
    return lines


def key(line):
    # "sum int-arith ..." -> "sum int-arith"
    return " ".join(line.split()[:2])


def main():
    if len(sys.argv) != 3:
        print(__doc__ or "usage: compare.py EXPECTED RUN", file=sys.stderr)
        return 2
    expected, run = results(sys.argv[1]), results(sys.argv[2])
    for path, lines in ((sys.argv[1], expected), (sys.argv[2], run)):
        if not lines:
            print(f"compare: {path}: no results", file=sys.stderr)
            return 2
    theirs = {key(l): l for l in run}
    ours = {key(l): l for l in expected}
    different = 0
    for line in expected:
        other = theirs.get(key(line))
        if other is None:
            print(f"missing:   {line}")
            different += 1
        elif other != line:
            print(f"expected:  {line}\n     got:  {other}")
            different += 1
    for line in run:
        if key(line) not in ours:
            print(f"extra:     {line}")
            different += 1
    same = len(expected) - sum(1 for l in expected if theirs.get(key(l)) != l)
    print(f"compare: {same} of {len(expected)} the same, {different} different")
    return 0 if different == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
