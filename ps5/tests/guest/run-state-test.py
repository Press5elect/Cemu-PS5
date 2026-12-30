#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
"""Cemu-PS5 - save states (src/Cafe/SaveState) with the program of guest/state.

In each CPU mode the program runs once without a state, once while states are made all the time, and once from each of those
states in a process of its own. All of them must end with the same results. Then: a running program that goes back to its
first state, a state that is saved again before one of its threads has run, and files that must be refused with the right words and leave the program as it was.

Usage: run-state-test.py WORK --rpx cemu-state-test.rpx --host CEMU_GUEST_HOST [--host ...] [--states N] [--jobs N]
"""
import argparse
import concurrent.futures
import pathlib
import re
import shutil
import subprocess
import sys

SAVES = "mlc01/usr/save" # where the program's files are
START = "state test: " # what the program says first: one that goes on from a state must not say it
MODES = ["interpreter", "singlecore", "multicore"]
# every way to wait that a state can be made in: each must have been met in one of the states, or the test proves less than it says
WAITS = ["own code", "system threads", "OSLockMutex", "OSFastMutex_Lock", "OSWaitCond", "OSFastCond_Wait", "OSWaitSemaphore", "OSWaitEvent",
         "OSWaitEventWithTimeout", "OSReceiveMessage", "OSSendMessage", "OSGetAlarmFromQueue", "OSJoinThread", "OSSuspendThread",
         "OSSleepThread", "OSSleepTicks", "OSWaitRendezvous"]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("work", type=pathlib.Path)
    parser.add_argument("--rpx", required=True, type=pathlib.Path)
    parser.add_argument("--host", required=True, action="append", type=pathlib.Path)
    parser.add_argument("--states", type=int, default=12)
    parser.add_argument("--jobs", type=int, default=3)
    options = parser.parse_args()
    shutil.rmtree(options.work, ignore_errors=True)
    options.work.mkdir(parents=True)
    failures, waits, checks = [], set(), 0

    def run(host, mode, name, *arguments, save=None, keep=False, change=None, modules=None):
        """the program's exit code, results, output and log; save: the run whose save folder it starts with"""
        work = options.work / f"{host.parent.parent.name}-{mode}-{name}"
        if save:
            shutil.copytree(options.work / f"{host.parent.parent.name}-{mode}-{save}" / SAVES, work / SAVES)
            if change:
                change(next((work / SAVES).rglob("a0.bin")))
        libs = work / "cafeLibs" # the modules the program loads while it runs
        libs.mkdir(parents=True)
        for number in "12":
            source = str(int(number) % 2 + 1) if modules == "others" else number
            shutil.copy(options.rpx.parent / f"statelib{source}.rpl", libs / f"statelib{number}.rpl")
        out = work.with_suffix(".txt")
        command = [host.resolve(), "--rpx", options.rpx.resolve(), "--mode", mode, "--work", work.resolve(), "--out", out.resolve(), "--timeout", "60",
                   *map(str, arguments)]
        done = subprocess.run(command, capture_output=True, text=True, errors="replace", timeout=120)
        results = out.read_text().splitlines()[1:] if out.exists() else []
        ended = re.search(r"end checks (\d+) failed (\d+)", done.stdout)
        ok = done.returncode == 0 and ended is not None and ended[2] == "0"
        log = (work / "log.txt").read_text(errors="replace") if (work / "log.txt").exists() else ""
        work.with_suffix(".log").write_text(done.stdout + done.stderr + log)
        if not keep:
            shutil.rmtree(work, ignore_errors=True)
        return ok, results, done.stdout, log

    def check(name, ok, detail=""):
        nonlocal checks
        checks += 1
        if not ok:
            failures.append(name)
            print(f"FAILED {name}: {detail}")

    def states(name):
        """where one run keeps its states: a folder of its own, for states of one folder share files and one Cemu PS5 looks after them"""
        folder = (options.work / name).resolve()
        folder.mkdir(exist_ok=True)
        return folder / "state"

    with concurrent.futures.ThreadPoolExecutor(options.jobs) as pool:
        # the runs without a state and those that make them
        first = {}
        for host in options.host:
            for mode in MODES:
                base = states(f"state-{host.parent.parent.name}-{mode}")
                first[host, mode, "plain"] = pool.submit(run, host, mode, "plain")
                first[host, mode, "saving"] = pool.submit(run, host, mode, "saving", "--state-save", base.resolve(), "--state-every", 3300 // options.states,
                                                         "--state-count", options.states, keep=True)
        expected = first[options.host[0], MODES[0], "plain"].result()[1]
        check("the program", len(expected) > 30, f"{len(expected)} results")
        for (host, mode, name), future in first.items():
            ok, results, output, log = future.result()
            check(f"{host.parent.parent.name} {mode} {name}", ok and START in output and results == expected, output[-600:])
            for line in re.findall(r"Save state: threads: (.*)", log):
                waits.update(re.sub(r" \d+( \(\d+ woken\))?$", "", part) for part in line.split(", "))

        # from each of the states
        loads = {}
        for host in options.host:
            for mode in MODES:
                base = states(f"state-{host.parent.parent.name}-{mode}")
                for number in range(1, options.states + 1):
                    state = pathlib.Path(f"{base}.{number}").resolve()
                    more = []
                    if number % 4 == 1: # this one is also saved again at once, for the next step
                        more = ["--state-save", states(f"again-{host.parent.parent.name}-{mode}-{number}"), "--state-every", 0]
                    loads[host, mode, number] = pool.submit(run, host, mode, f"from-{number}", "--state-load", state, *more, save="saving")
        for (host, mode, number), future in loads.items():
            ok, results, output, _ = future.result()
            check(f"{host.parent.parent.name} {mode} from state {number}", ok and START not in output and results == expected, output[-600:])

        back = {(host, mode): pool.submit(run, host, mode, "back", "--state-save", states(f"back-{host.parent.parent.name}-{mode}"),
                                          "--state-every", 900, "--state-count", 3, "--state-back") for host in options.host for mode in MODES}
        for (host, mode), future in back.items():
            ok, results, output, _ = future.result()
            check(f"{host.parent.parent.name} {mode} back to the first state", ok and "back to the first\n" in output and results == expected, output[-600:])

        again = {}
        for host in options.host:
            for mode in MODES:
                for number in range(1, options.states + 1, 4):
                    again[host, mode, number] = pool.submit(run, host, mode, f"again-{number}", "--state-load", f"{states(f'again-{host.parent.parent.name}-{mode}-{number}')}.1", save="saving")
        for (host, mode, number), future in again.items():
            ok, results, output, _ = future.result()
            check(f"{host.parent.parent.name} {mode} from state {number}, saved again", ok and START not in output and results == expected, output[-600:])

        # what must be refused, and the program then starts as if nothing had been asked
        host = options.host[0]
        beside = states(f"state-{host.parent.parent.name}-multicore").parent
        good = (beside / "state.1").read_bytes()
        damaged = bytearray(good)
        damaged[len(good) // 2] ^= 1
        files = {"cut": (good[:-1], "damaged"), "damaged": (bytes(damaged), "damaged"), "empty": (b"", "damaged"),
                 "other": (b"something else, long enough", "not a save state"), "version": (good[:8] + b"\xff" + good[9:], "another version")}
        refused = {}
        for name, (data, why) in files.items():
            path = beside / f"bad-{name}"
            path.write_bytes(data)
            refused[name, why] = pool.submit(run, host, "multicore", f"bad-{name}", "--state-load", path.resolve(), "--state-refused")
        single = f"{states(f'state-{host.parent.parent.name}-singlecore')}.1"
        refused["mode", "another CPU mode"] = pool.submit(run, host, "multicore", "bad-mode", "--state-load", single, "--state-refused")
        if len(options.host) > 1:
            path = f"{states(f'state-{options.host[1].parent.parent.name}-multicore')}.1"
            refused["build", "another version"] = pool.submit(run, host, "multicore", "bad-build", "--state-load", path, "--state-refused")
        # a file the state has open is no longer there, or is another one
        first_state = beside / "state.1"
        for name, change in (("file gone", lambda file: file.unlink()), ("file changed", lambda file: file.write_bytes(b"short"))):
            refused[name, "a0.bin"] = pool.submit(run, host, "multicore", "bad-" + name.replace(" ", "-"), "--state-load", first_state, "--state-refused",
                                                  save="saving", change=change)
        # a module it had loaded is another one now: any state with one will do, and most have
        with_modules = [n for n in range(1, options.states + 1) if b"statelib1" in (beside / f"state.{n}").read_bytes()]
        check("a state with a module of the program's", with_modules)
        for number in with_modules[:1]:
            other = pool.submit(run, host, "multicore", "bad-module", "--state-load", beside / f"state.{number}", "--state-refused", modules="others")
            ok, _, output, _ = other.result()
            check("refused: another module", ok and START in output and re.search(r"state: not loaded: the game had another statelib\d\.rpl loaded in it", output), output[-600:])
        for (name, why), future in refused.items():
            ok, results, output, _ = future.result()
            check(f"refused: {name}", ok and START in output and results == expected and re.search(rf"state: not loaded: .*{why}", output), output[-600:])

    for wait in WAITS:
        check(f"a state with a thread in {wait}", wait in waits, f"only {sorted(waits)}")
    print(f"save states: {checks} checks, {len(failures)} failed; states met: {', '.join(sorted(waits))}")
    if not failures:
        shutil.rmtree(options.work)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
