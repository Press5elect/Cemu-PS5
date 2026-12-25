#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - checks the crash report's guest lines (src/platform/ps5/diag/GuestCrash.cpp) after the CPU
# test program's guest null read ("crash=1", ps5/tests/guest/src/crash_tests.c), written by
# cemu-guest-host --crash-report.
#
#   check-crash-report.py REPORT ELF NM MODE STATUS
#
# REPORT the report file, ELF the program's ELF (its symbols: the RPX's text is at the ELF's addresses),
# NM devkitPPC's powerpc-eabi-nm, MODE interpreter|singlecore|multicore, STATUS the driver's exit status
# (128 + 11: the signal ended it, as on the console the system closes the title).
import re
import subprocess
import sys


def main():
    report_path, elf, nm, mode, status = sys.argv[1:6]
    text = open(report_path, encoding="utf-8", errors="replace").read()
    symbols = {}
    for line in subprocess.run([nm, "-S", elf], check=True, capture_output=True, text=True).stdout.splitlines():
        parts = line.split()
        if len(parts) == 4 and parts[3].startswith("crash_"):
            symbols[parts[3]] = (int(parts[0], 16), int(parts[1], 16))
    failures = []

    def check(ok, what):
        print(f"crash report {mode}: {'ok' if ok else 'FAILED'}: {what}")
        if not ok:
            failures.append(what)

    def inside(address, name):
        start, size = symbols.get(name, (0, 0))
        return start <= address < start + size

    def find(pattern):
        return re.search(pattern, text, re.MULTILINE)

    check(status == "139", f"the process ended on SIGSEGV (status {status})")
    check(find(r"^==== Cemu stopped: SIGSEGV") is not None, "the report's header")
    check(find(r'^  guest: PPC core \d, thread 0x[0-9a-f]{8} "crash test", stack 0x[0-9a-f]{8}\.\.0x[0-9a-f]{8}$') is not None,
          'the PPC core and the OSThread "crash test" with its stack')
    check(find(r"^  guest: the fault is at guest address 0x00000018 \(memory base 0x[0-9a-f]+\): no guest memory: "
               r"Cemu maps nothing below 0x00010000") is not None, "the guest address 0x00000018, unmapped")
    ip = find(r"^  guest: IP 0x([0-9a-f]{8}) LR 0x([0-9a-f]{8}) Thread 0x[0-9a-f]{8}$")
    check(ip is not None, "upstream's IP/LR/Thread line")
    check(find(r"^  guest: IP = cemu-guest-test \+ 0x[0-9a-f]+ \(file address 0x[0-9a-f]{8}\)$") is not None
          or mode != "interpreter", "IP's module and offset")
    check(find(r"^  guest: LR = cemu-guest-test \+ 0x[0-9a-f]+ \(file address 0x[0-9a-f]{8}\)$") is not None, "LR's module and offset")
    check(find(r"^  guest: r0 =[0-9a-f]{8} r1 =[0-9a-f]{8} r2 =[0-9a-f]{8} r3 =00000000 ") is not None, "the registers (r3, the null)")
    if mode == "interpreter":
        check(find(r"^  guest: the recompiler is off \(interpreter mode\)") is not None, "interpreter mode named")
        check(ip is not None and inside(int(ip.group(1), 16), "crash_read_field"), "IP in the reader of the field")
    else:
        rec = find(r"^  guest: the host was in recompiled code: guest function 0x([0-9a-f]{8})\.\.0x[0-9a-f]{8} = cemu-guest-test \+ 0x")
        check(rec is not None and int(rec.group(1), 16) == symbols.get("crash_read_field", (0, 0))[0],
              "the recompiled guest function is the reader of the field")
    check(ip is not None and inside(int(ip.group(2), 16), "crash_level3"), "LR in its caller")
    chain = [int(m, 16) for m in re.findall(r"^  guest:   #\d+\s+sp 0x[0-9a-f]{8} lr 0x([0-9a-f]{8})  ", text, re.MULTILINE)]
    expected = ["crash_level2", "crash_level1", "crash_thread"]
    check(len(chain) >= 3 and all(inside(chain[i], expected[i]) for i in range(3)), "the backchain: level 2, level 1, the thread")
    check(find(r"^  guest:   [0-9a-f]{8} Ent [0-9a-f]{8} IP [0-9a-f]{8} LR [0-9a-f]{8} RUNNING .* Name crash test$") is not None,
          "upstream's PPC thread list")
    # the instructions: a load of the field at 0x18 of the null pointer, lwz rX,0x18(r3), in the reader
    def words(label):
        return {int(m[0], 16) + 4 * i: int(w, 16) for m in re.findall(rf"^  guest:   {label} +([0-9a-f]{{8}}):((?: [0-9a-f]{{8}})+)$", text, re.MULTILINE)
                for i, w in enumerate(m[1].split())}
    code = words("IP" if mode == "interpreter" else "fn")
    check(any(inside(a, "crash_read_field") and w & 0xFC1FFFFF == 0x80030018 for a, w in code.items()),
          "the instruction that reads the field at 0x18 is among the title's instructions")
    check(any(inside(a, "crash_level2") for a in words("ret")), "the instructions before the first return address")
    check(ip is not None and len(words("r1")) == 32, "the stack from r1")
    check(find(r"^  guest:   [0-9a-f]{8} coreinit\.OSReport\([0-9a-f]{8}, [0-9a-f]{8}, [0-9a-f]{8}\) = [0-9a-f]{8}, from [0-9a-f]{8}$") is not None,
          "the thread's last library calls: its line for the log, returned")
    check(find(r"^  guest:   /internal/code/cemu-guest-test\.rpx$") is not None, "the last files")
    check(find(r"^==== end of the report ====$") is not None, "the report's end")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
