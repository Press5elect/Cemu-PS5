#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
"""check-index-wait.py DUMP...: the command streams index_wait_test submitted, as RADV_DEBUG=dumpibs prints them.

The command processor's prefetch parser (PFP) reads a draw's indices and an indirect draw's or dispatch's counts
ahead of the micro engine (ME), which waits for the shaders. When a compute pass wrote them, two things must stand
between that pass and the packet that takes them, in this order: a wait for the compute shaders, and one that holds the
PFP until the ME is there (PFP_SYNC_ME, or an ACQUIRE_MEM on the PFP)."""
import re
import sys

PACKET = re.compile(r"^[0-9a-f]{8} ([A-Z][A-Z0-9_]+)(?:\(.*\))?:$")
DISPATCHES = ("DISPATCH_DIRECT", "DISPATCH_INDIRECT")
DRAWS = ("DRAW_INDEX_2", "DRAW_INDEX_OFFSET_2", "DRAW_INDEX_INDIRECT", "DRAW_INDIRECT", "DRAW_INDEX_INDIRECT_MULTI", "DRAW_INDIRECT_MULTI")


def packets(path):
    text = re.sub(r"\x1b\[[0-9;]*m", "", open(path, errors="replace").read())
    text = text[text.rfind("Main IB begin"):]
    found = []
    for line in text.splitlines():
        m = PACKET.match(line.strip())
        if m:
            found.append((m[1], []))
        elif found:
            found[-1][1].append(line.strip())
    return found


def check(path):
    """(packets that take what a pass wrote, those without the wait for the shaders, those the PFP runs ahead of)"""
    takes = shaders = ahead = 0
    written = idle = held = False
    for name, body in packets(path):
        body = "\n".join(body)
        if name in DRAWS or name == "DISPATCH_INDIRECT":
            if written:
                takes += 1
                shaders += not idle
                ahead += not (idle and held)
        if name in DISPATCHES:
            written, idle, held = True, False, False
        elif name == "EVENT_WRITE" and "CS_PARTIAL_FLUSH" in body:
            idle, held = True, False
        elif name == "WAIT_REG_MEM":  # for a RELEASE_MEM's end of pipe event
            idle, held = True, False
        elif name == "PFP_SYNC_ME" or (name == "ACQUIRE_MEM" and re.search(r"ENGINE_SEL <- (PFP|PREFETCH_PARSER)", body)):
            held = True
    return takes, shaders, ahead


def main():
    ok = len(sys.argv) > 1
    for path in sys.argv[1:]:
        takes, shaders, ahead = check(path)
        good = takes > 0 and not shaders and not ahead
        ok = ok and good
        print(f"index wait: {path.rsplit('/', 1)[-1]}: {takes} packets take what a compute pass wrote, {shaders} without a wait for the pass, "
              f"{ahead} read ahead of it: {'passed' if good else 'FAILED'}")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
