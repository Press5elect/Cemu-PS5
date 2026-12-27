#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
"""Cemu-PS5 - .cemod mods in a running game: guest/build.sh's test game with a mod of each kind beside it, started
again and again in one process (cemu-guest-host --cycles). The game says what its own function and the system's clock
return, so a line of it tells whether a mod is there: without one, with each kind allowed, with one that is on but was
never allowed, one that is broken, one that was rebuilt after the answer, and one that faults while the game runs.

    run-cemod-test.py WORK_FOLDER --titles FOLDER --host cemu-guest-host [--host ...]"""
import argparse
import hashlib
import pathlib
import re
import shutil
import subprocess
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent))
import cemods  # noqa: E402

READ, WRITE = 1, 2
CODE, MEMORY, FUNCTIONS, INPUT, SETTINGS = 1 << 0, 1 << 1, 1 << 2, 1 << 8, 1 << 10  # CemodAccess.h, Ask


def main():
    options = argparse.ArgumentParser()
    options.add_argument("work", type=pathlib.Path)
    options.add_argument("--titles", type=pathlib.Path, required=True)
    options.add_argument("--host", type=pathlib.Path, action="append", required=True)
    o = options.parse_args()
    failed = 0
    for host in o.host:
        failed += run(host.resolve(), o.titles.resolve(), o.work.resolve() / host.resolve().parent.parent.name)
    print("cemod in a game: " + ("all passed" if not failed else f"{failed} FAILED"))
    return failed != 0


def run(host, titles, work):
    shutil.rmtree(work, ignore_errors=True)
    work.mkdir(parents=True)
    failures = 0
    title = None

    def start(tag, mods=(), cycles=1):
        """mods: (file's name, manifest, program, what the answer has: "yes", "no" or "old")"""
        cemu = work / "cemu"
        if title:
            folder = cemu / "mods" / title.upper()
            shutil.rmtree(folder, ignore_errors=True)
            folder.mkdir(parents=True)
            answers = ""
            for name, manifest, program, answer, asks in mods:
                cemods.pack(folder / f"{name}.cemod", {**manifest, "title_ids": [title]}, program)
                digest = hashlib.sha256((folder / f"{name}.cemod").read_bytes()).hexdigest()
                if answer != "no":
                    answers += f"allow {digest if answer == 'yes' else 'a' * 64} {asks:08x} {manifest['mod_id']}\n"
            (folder / "cemods.txt").write_text(answers)
            (folder / "mods.txt").write_text("".join(f"on {m[0]}.cemod\n" for m in mods))
        log = work / f"{tag}.log"
        with open(log, "w") as f:
            status = subprocess.run([str(host), "--rpx", str(titles / "cemu-cemod-test.rpx"), "--mode", "multicore", "--work", str(cemu), "--timeout", "60", "--capture", "20", "--capture-out", str(work / f"{tag}.ppm"),
                                     *(["--cycles", str(cycles)] if cycles > 1 else [])], stdout=f, stderr=subprocess.STDOUT, timeout=300).returncode
        text = log.read_text(errors="replace")
        for extra in cemu.glob("log.txt"):
            shutil.copy(extra, work / f"{tag}.log.txt")
            text += extra.read_text(errors="replace")
        return status, text

    def expect(what, status, text, wanted, unwanted=(), times=1):
        nonlocal failures
        missing = [w for w in wanted if len(re.findall(w, text)) < times]
        there = [w for w in unwanted if re.search(w, text)]
        ok = status == 0 and not missing and not there and "cemod-game: end" in text
        failures += not ok
        print(f"cemod in a game: {host.parent.parent.name} {what}: " + ("passed" if ok else f"FAILED (status {status}, missing {missing}, there {there}, {work})"))

    plain = [r"frame 0: value 1, time before the epoch: 0", r"frame 40: value 81, time before the epoch: 0"]
    status, text = start("none")
    expect("without mods", status, text, plain, [r"cemod: "])
    found = re.search(r"TitleId: ([0-9a-f]{16})", text)
    title = found.group(1) if found else cemods.GAME

    program = {n: (titles / n).read_bytes() for n in ("cemod-plugin.wps", "cemod-plugin-never-ends.wps", "cemod-trusted.elf", "cemod-isolated.elf", "cemod-isolated10.elf")}
    plugin = cemods.manifest("test.plugin", permissions={"native_memory": True, "function_patching": True})
    trusted = cemods.manifest("test.trusted", kind="trusted", requested_permissions=["read", "write"])
    isolated = cemods.manifest("test.isolated", kind="isolated", requested_permissions=["write"])
    p = ("Plugin", plugin, program["cemod-plugin.wps"], "yes", CODE | MEMORY | FUNCTIONS)
    t = ("Trusted", trusted, program["cemod-trusted.elf"], "yes", CODE | INPUT | SETTINGS)
    i = ("Isolated", isolated, program["cemod-isolated.elf"], "yes", SETTINGS)

    status, text = start("plugin", [p])
    expect("a WUPS plugin", status, text, [r"plugin: init", r"plugin: the game starts, memory ok", r"frame 0: value 1, time before the epoch: 1", r"frame 40: value 81, time before the epoch: 1",
                                           r"plugin: the game ends, the time was asked for: yes", r"plugin: deinit"])
    status, text = start("trusted", [t])
    expect("a trusted mod", status, text, [r"trusted-mod: open 0, log 0, file 0, network 2, clipboard 3, close 0", r"a line of the trusted mod", r"frame 40: value 1040, time before the epoch: 0"])
    notes = [f.read_text() for f in (work / "cemu").rglob("note.txt")]
    failures += notes != ["written by the mod"]
    print(f"cemod in a game: {host.parent.parent.name} its file: {'passed' if notes == ['written by the mod'] else 'FAILED'} ({notes})")
    status, text = start("isolated", [i])
    expect("an isolated mod", status, text, [*plain, r"the isolated mod begins", r"the isolated mod ticks", r"the isolated mod ends"])
    status, text = start("fault", [("Isolated", isolated, program["cemod-isolated10.elf"], "yes", SETTINGS)])
    expect("an isolated mod that faults", status, text, [*plain, r"the isolated mod ticks", r"cemod: .*stopped by its own fault: an address it has not \(at 10000000\)"], [r"the isolated mod ends"])
    status, text = start("all", [p, t, i], 3)
    expect("all three, three times in a row", status, text, [r"frame 40: value 1040, time before the epoch: 1", r"plugin: deinit", r"the isolated mod ends", r"cemod: ended\b"], [r"without their own"], 3)
    status, text = start("never-ends", [("Plugin", plugin, program["cemod-plugin-never-ends.wps"], "yes", p[4]), t, i], 2)
    expect("a plugin that never ends, twice", status, text, [r"frame 40: value 1040, time before the epoch: 1", r"plugin: deinit", r"cemod: ended without their own clean-up"], times=2)
    status, text = start("no-answer", [(*p[:3], "no", 0), (*t[:3], "old", t[4]), (*i[:3], "yes", CODE)])
    expect("mods that were not allowed", status, text, [*plain, r"cemod: "], [r"plugin: init", r"trusted-mod:", r"the isolated mod"])
    broken = bytearray(program["cemod-plugin.wps"])
    broken[len(broken) // 2] ^= 0xFF
    wrong = bytearray(program["cemod-trusted.elf"])
    at = wrong.index(b"CMB1") + 20
    wrong[at:at + 4] = b"\x12\x34\x56\x78"
    status, text = start("broken", [("Plugin", plugin, bytes(broken), "yes", p[4]), ("Trusted", trusted, bytes(wrong), "yes", t[4]), i])
    expect("a broken plugin and one for another version of the game, beside a good one", status, text, [*plain, r"cemod: .*Plugin", r"cemod: .*Trusted", r"the isolated mod ends"], [r"plugin: init", r"trusted-mod:"])
    status, text = start("after")
    expect("and without mods again", status, text, plain, [r"cemod: "])
    return failures


if __name__ == "__main__":
    sys.exit(main())
