#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - host-symbols.py <make-symbols.py> <PC program> <symbols.txt>: for the profiler's test, what
# ps5/tools/make-symbols.py makes for the title. (Crux2's, Press5elect.)

# symbols.txt of the test program, in the title's format: the same reading of the ELF's code
# sections as the title's tool (its link map is lld's, which the PC's linker does not write).
import importlib.util, subprocess, sys
from pathlib import Path
spec = importlib.util.spec_from_file_location("make_symbols", sys.argv[1])
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)
end = max(section[1] for section in tool.code_sections(Path(sys.argv[2])).values())
base, functions = None, {}
for line in subprocess.run(["nm", "-n", "--defined-only", sys.argv[2]], check=True, capture_output=True,
                           text=True).stdout.splitlines():
    parts = line.split(" ", 2)
    if len(parts) != 3:
        continue
    address, kind, name = int(parts[0], 16), parts[1], parts[2]
    if name == "__executable_start":
        base = address
    if kind in "tTwW" and address < end:
        functions.setdefault(address, name)
assert base is not None, "no __executable_start in the test program"
framed = tool.frame_test(Path(sys.argv[2]))
with open(sys.argv[3], "w") as out:
    for address in sorted(a for a in functions if a > base):
        out.write(f"{address - base:x} {'E' if framed(address) else 'e'} {functions[address]}\n")
    out.write(f"{end - base:x} - end\n")
