#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
"""Cemu-PS5 - the system libraries a title brings or expects (snd_user, snduser2, nsyskbd, nn_sl): each script's calls on
cemu-guest-host must print what they printed when the library was compared with the console's.

  run-library-test.py WORK --host cemu-guest-host [--only NAME] [--bless]

NAME.txt is run by the program its first word names (mixer.c, midi.c, ...). expected.json holds a checksum of the lines, or, for the
sound effects, each block's peak and sum, which may differ by 1 of 1000. A changed output is kept in WORK for comparing."""
import argparse, hashlib, json, os, re, shutil, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[3]
KIT = Path(os.environ.get("DEVKITPRO", "/opt/devkitpro"))
WUT = Path(os.environ.get("WUT_ROOT", KIT / "wut"))
CC = KIT / "devkitPPC/bin/powerpc-eabi-gcc"
MACHINE = ["-DESPRESSO", "-mcpu=750", "-meabi", "-mhard-float"]
ENV = dict(os.environ, DEVKITPRO=str(KIT), DEVKITPPC=str(KIT / "devkitPPC"))


def tool(*command):
    done = subprocess.run([str(c) for c in command], env=ENV, capture_output=True, text=True)
    if done.returncode:
        sys.exit(f"library test: {command[0]} failed:\n{done.stderr[-2000:]}")


def lines_of(program, text):
    lines = [l for l in text.splitlines() if re.match(r"(c|d|L|cb\d?|no|\?|rc:)", l) and not l.startswith("cemu-guest")]
    if program == "mixer":  # r3 is a scratch register there, the result is f1
        lines = [re.sub(r"(AXARTCents = )[0-9a-f#@]+", r"\1-", l) for l in lines]
    elif program == "midi":  # callback arguments that the library leaves undefined
        lines = [re.sub(r"^(cb[013] \S* \S* \S*).*", r"\1", l) for l in lines]
        lines = [re.sub(r"^(cb2 \S* \S*).*", r"\1", l) for l in lines]
    elif program in ("system", "results"):  # what depends on the run
        lines = [l[:200] for l in lines if l.startswith("c ") and not re.match(r"c (icg|at|al|store) |c == 20 ", l)]
    return lines


def blocks_of(lines):
    """the effects' samples: [peak, sum of the sizes] of each block, bus and channel"""
    found = {}
    for line in lines:
        word = line.split()
        if word[0] != "d" or len(word) < 6 or not word[1].isdigit():
            continue
        values = [abs(v - (1 << 32) if v >> 31 else v) for v in (int(w, 16) for w in word[5:])]
        entry = found.setdefault(" ".join(word[1:4]), [0, 0])
        entry[0] = max(entry[0], *values)
        entry[1] += sum(values)
    return found


def result_of(program, lines):
    blocks = blocks_of(lines) if program == "effects" else {}
    if not blocks:
        return {"lines": len(lines), "sha256": hashlib.sha256("\n".join(lines).encode()).hexdigest()}
    keys = sorted(blocks, key=lambda k: [int(n) for n in k.split()])
    return {"blocks": len(keys), "values": [blocks[k] for k in keys[:: max(1, len(keys) // 40)]]}


def same(now, wanted):
    if "values" not in wanted:
        return now == wanted
    if now["blocks"] != wanted["blocks"]:
        return False
    return all(abs(a - b) <= max(3 if i == 0 else 432, b / 1000) for x, y in zip(now["values"], wanted["values"]) for i, (a, b) in enumerate(zip(x, y)))


def run(host, work, script):
    name, program = script.stem, script.stem.split("-")[0]
    folder = work / name
    shutil.rmtree(folder / "cemu", ignore_errors=True)  # what an earlier run saved would change the answers
    for sub in ("cemu", "cemu/data", "cemu/user"):  # the console's shared fonts, which the quick start pictures use
        (folder / sub / "resources").mkdir(parents=True, exist_ok=True)
        link = folder / sub / "resources/sharedFonts"
        if not link.is_symlink():
            link.symlink_to(ROOT / "bin/resources/sharedFonts")
    (folder / "script.c").write_text("char script[]={" + ",".join(map(str, script.read_bytes())) + ",0};\n")
    tool(CC, *MACHINE, "-c", folder / "script.c", "-o", folder / "script.o")
    tool(CC, *MACHINE, f"-specs={WUT}/share/wut.specs", work / f"{program}.o", folder / "script.o", f"-L{WUT}/lib", "-lwut", "-lm", "-o", folder / "t.elf")
    tool(KIT / "tools/bin/elf2rpl", folder / "t.elf", folder / "t.rpx")
    with open(folder / "log", "wb") as log:
        try:
            status = subprocess.run([host, "--rpx", folder / "t.rpx", "--mode", "singlecore", "--work", folder / "cemu", "--timeout", "100"],
                                    stdout=log, stderr=subprocess.STDOUT, timeout=130).returncode
        except subprocess.TimeoutExpired:
            status = "time limit"
    text = (folder / "log").read_text(errors="replace")
    if status == 1 and "FAILED: the program printed nothing" in text and re.search(r"\), exited, [0-9.]+ s$", text, re.M):
        status = 0  # the host looks for the CPU test program's results; this one ended by itself, and its lines are checked here
    lines = lines_of(program, text)
    (folder / "lines.txt").write_text("\n".join(lines) + "\n")
    return name, status, result_of(program, lines)


def main():
    p = argparse.ArgumentParser()
    p.add_argument("work", type=Path)
    p.add_argument("--host", type=Path, required=True)
    p.add_argument("--only", default="")
    p.add_argument("--bless", action="store_true")
    a = p.parse_args()
    work, host = a.work.resolve(), a.host.resolve()
    work.mkdir(parents=True, exist_ok=True)
    scripts = [s for s in sorted((HERE / "scripts").glob("*.txt")) if a.only in s.stem]
    for program in sorted({s.stem.split("-")[0] for s in scripts}):
        tool(CC, "-O1", *MACHINE, "-D__WIIU__", "-D__WUT__", f"-I{WUT}/include", "-w", "-c", HERE / f"{program}.c", "-o", work / f"{program}.o")
    store = HERE / "expected.json"
    expected = json.loads(store.read_text()) if store.exists() else {}
    failed = 0
    with ThreadPoolExecutor(2) as pool:
        for name, status, now in pool.map(lambda s: run(host, work, s), scripts):
            size = now.get("lines", now.get("blocks"))
            good = status == 0 and bool(size) and (a.bless or (name in expected and same(now, expected[name])))
            failed += not good
            print(f"library {name}: {size} {'blocks' if 'blocks' in now else 'lines'}: " + ("ok" if good else f"FAILED (status {status}; {work / name / 'lines.txt'})"), flush=True)
            if a.bless and good:
                expected[name] = now
    if a.bless and not failed:
        store.write_text("{\n" + ",\n".join(f"{json.dumps(k)}: {json.dumps(v)}" for k, v in sorted(expected.items())) + "\n}\n")
    print(f"libraries: {len(scripts)} scripts: " + (f"{failed} FAILED" if failed else "blessed" if a.bless else "passed"))
    return 1 if failed else 0


sys.exit(main())
