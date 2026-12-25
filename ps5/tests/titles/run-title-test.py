#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - the title test on the PC: every title format mounted and run, and what must not be written.
#
#   ps5/tests/titles/run-title-test.py WORK --host CEMU_GUEST_HOST --rpx RPX --zarchive ZARCHIVE_TOOL
#
# Makes the test titles (make-test-titles.py) and runs the console's Debug > Title Mount Test through
# the PC's driver (cemu-guest-host --title-test), checking:
#   formats   each title of titles.json listed, mounted (its executable read through the mounts, with
#             an RPX header) and run to its end with the guest's checks passed: base, update and DLC
#             content where it has them, its save written and read back; the keyless disc left out
#             with its reason
#   rewrites  a second and a third run: the saves' run count goes up (the save is the game's), and
#             nothing else Cemu keeps is written again: title_list_cache.xml, account.dat,
#             persisid.dat and each save's meta.xml and iconTex.tga from the first run to the second;
#             these and PlayStats.dat and PlayDiary.dat (which the second run makes) from the second
#             to the third (same inode and mtime)
#   keys      keys.txt that cannot be read (mode 0200; as root, the driver runs as nobody) is left
#             as it is: not emptied, not replaced (KeyCache.cpp's PS5 hunk); in
#             the same run, an account.dat that cannot be read (damaged) is left as it is too
#             (Account.cpp's PS5 hunk)
#   refusal   make-test-titles.py leaves a folder it did not make alone (no .cemu-test-titles)
import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

here = Path(__file__).resolve().parent
failures = []


def check(ok, what):
    print(f"  {'ok  ' if ok else 'FAIL'} {what}")
    if not ok:
        failures.append(what)


def run_test(host, games, work, user=None, extra=()):
    cmd = [str(host), "--title-test", "--games", str(games), "--work", str(work), "--timeout", "120", *extra]
    if user is not None:
        cmd = ["setpriv", f"--reuid={user}", f"--regid={user}", "--clear-groups"] + cmd
    r = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace", timeout=1200)
    return r.returncode, r.stdout


def fresh_work(titles, work, keys=True):
    if work.exists():
        shutil.rmtree(work)
    work.mkdir(parents=True)
    shutil.copytree(titles / "mlc01", work / "mlc01")
    if keys:
        shutil.copy(titles / "keys.txt", work / "keys.txt")


def kept_files(work):
    mlc = work / "mlc01"
    files = [work / "title_list_cache.xml", mlc / "usr/save/system/act/80000001/account.dat", mlc / "usr/save/system/act/persisid.dat"]
    files += sorted((mlc / "usr/save/00050000").glob("*/meta/*"))
    files += sorted((mlc / "usr/save/system/pdm").glob("*/*.dat"))
    return {f: (f.stat().st_ino, f.stat().st_mtime_ns) for f in files if f.exists()}


def main():
    p = argparse.ArgumentParser()
    p.add_argument("work")
    p.add_argument("--host", required=True)
    p.add_argument("--rpx", required=True)
    p.add_argument("--zarchive", required=True)
    a = p.parse_args()
    work = Path(a.work).resolve()
    work.mkdir(parents=True, exist_ok=True)
    print("== refusal")
    theirs = work / "not-test-titles"
    if theirs.exists():
        shutil.rmtree(theirs)
    theirs.mkdir()
    (theirs / "theirs.txt").write_text("a file make-test-titles.py did not make\n")
    r = subprocess.run([sys.executable, str(here / "make-test-titles.py"), str(theirs), "--rpx", a.rpx, "--zarchive", a.zarchive],
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
    check(r.returncode != 0 and "--force" in r.stdout, "make-test-titles.py refuses a folder it did not make")
    check((theirs / "theirs.txt").is_file() and len(list(theirs.iterdir())) == 1, "the folder it refused is as it was")
    shutil.rmtree(theirs)

    titles = work / "titles"
    make = [sys.executable, str(here / "make-test-titles.py"), str(titles), "--rpx", a.rpx, "--zarchive", a.zarchive]
    if (titles / "titles.json").is_file() and not (titles / ".cemu-test-titles").exists():
        make.append("--force")  # a set made before the stamp (.cemu-test-titles) was written
    subprocess.run(make, check=True)
    manifest = json.loads((titles / "titles.json").read_text())
    games = titles / "games"

    print("== formats")
    w = work / "run"
    fresh_work(titles, w)
    code, out = run_test(a.host, games, w)
    (work / "run1.txt").write_text(out)
    check(code == 0, f"the title test passed (exit {code}; {work / 'run1.txt'})")
    for t in manifest:
        if not t["listed"]:
            check(f"title test: not listed: {games.parent / t['path']}: {t['why']}" in out, f"{t['format']} {t['path']}: not listed: {t['why']}")
            continue
        block = out.split(f"title test: {t['base']} ")[1].split("\ntitle test: 0005")[0] if f"title test: {t['base']} " in out else ""
        check(bool(block), f"{t['format']} {t['path']}: listed")
        check(re.search(r"executable code/cemu-guest-test\.rpx: \d+ bytes, fnv1a [0-9a-f]{16}, an RPX header", block) is not None,
              f"{t['format']} {t['path']}: the executable read through the mounts")
        check("mount: /vol/content <- " in block and "mount: /internal/current_title/code/ <- " in block, f"{t['format']} {t['path']}: base mounts logged")
        if t["update"]:
            check(f"update {t['update']}" in block and "(patch)" in block, f"{t['format']} {t['path']}: update mounted over the base")
            check("system content-version /vol/content/cemu-test/version.txt: update" in block, f"{t['format']} {t['path']}: the update's content wins")
        if t["aoc"]:
            check(f"mount: /vol/aoc{t['aoc']} <- " in block and "system content-dlc" in block and ": cemu-test dlc" in block,
                  f"{t['format']} {t['path']}: DLC mounted and read")
        check("system save runs 1 (read back 1)" in block, f"{t['format']} {t['path']}: save written and read back")
        check(re.search(r"ran [\d.]+ s, exited: passed", block) is not None, f"{t['format']} {t['path']}: ran to its end and passed")
    listed = sum(1 for t in manifest if t["listed"])
    check(f"{listed} of {listed} titles mounted, {listed} of {listed} test titles passed" in out, f"{listed} of {listed} titles mounted and passed")

    print("== rewrites")
    before = kept_files(w)
    code, out = run_test(a.host, games, w)
    (work / "run2.txt").write_text(out)
    check(code == 0, "the second run passed")
    check(out.count("system save runs 2 (read back 2)") == listed, "each save's run count went up to 2")
    after = kept_files(w)
    check(len(before) >= 3 + 2 * listed, f"{len(before)} kept files found (title list cache, account, persistent ids, save meta)")
    for f, state in before.items():
        check(after.get(f) == state, f"not written again: {f.relative_to(w)}")
    before = after
    check(any(f.name == "PlayStats.dat" for f in before), "the second run made PlayStats.dat")
    code, out = run_test(a.host, games, w)
    (work / "run3.txt").write_text(out)
    check(code == 0, "the third run passed")
    check(out.count("system save runs 3 (read back 3)") == listed, "each save's run count went up to 3")
    after = kept_files(w)
    for f, state in before.items():
        check(after.get(f) == state, f"not written again in the third run: {f.relative_to(w)}")

    print("== without the update")
    # Game Settings, Use Update: Disabled. The base alone, its DLC as before
    code, out = run_test(a.host, games, w, extra=("--no-update",))
    (work / "run-no-update.txt").write_text(out)
    check(code == 0, "the titles pass without their updates")
    updated = [t for t in manifest if t["listed"] and t["update"]]
    check(bool(updated), f"{len(updated)} titles have an update")
    for t in updated:
        block = out.split(f"title test: {t['base']} ")[1].split("\ntitle test: 0005")[0] if f"title test: {t['base']} " in out else ""
        content = [l for l in block.splitlines() if l.startswith("mount: /vol/content <- ")]
        check(len(content) == 1 and content[0].endswith("(base)") and "system content-version /vol/content/cemu-test/version.txt: base" in block,
              f"{t['format']} {t['path']}: the base's content, no update mounted")

    print("== keys")
    user = None
    keyRoot = work
    if os.geteuid() == 0:
        # nobody (root reads any file), in a folder of the system's temporary folder nobody can reach
        user = 65534
        keyRoot = Path(tempfile.mkdtemp(prefix="cemu-title-test-"))
        keyRoot.chmod(0o755)
        shutil.copytree(games, keyRoot / "games")
        games = keyRoot / "games"
    w = keyRoot / "keys"
    fresh_work(titles, w)
    keys = w / "keys.txt"
    digest = hashlib.sha256(keys.read_bytes()).hexdigest()
    size = keys.stat().st_size
    account = w / "mlc01/usr/save/system/act/80000001/account.dat"
    account.parent.mkdir(parents=True, exist_ok=True)
    damaged = b"not an account file\n\x00\xff\x10"
    account.write_bytes(damaged)
    if user is not None:
        for path in [w, *w.rglob("*")]:
            os.chown(path, user, user, follow_symlinks=False)
    keys.chmod(0o200)
    code, out = run_test(a.host, games, w, user)
    (work / "run-keys.txt").write_text(out)
    keys.chmod(0o600)
    check(code == 0, "the title test passed without the disc key")
    check(keys.stat().st_size == size and hashlib.sha256(keys.read_bytes()).hexdigest() == digest, "keys.txt that could not be read is unchanged")
    keyLog = (w / "log.txt").read_text(errors="replace") if (w / "log.txt").exists() else ""
    check("keys.txt could not be read, and is left as it is" in keyLog, "the log says keys.txt was left as it is")
    check(account.read_bytes() == damaged, "account.dat that could not be read is unchanged")
    check("account.dat could not be read, and is left as it is" in keyLog, "the log says account.dat was left as it is")
    discs = [t for t in manifest if t["format"] in ("WUD", "WUX")]
    for t in discs:
        check(f"not listed: {games.parent / t['path']}: keys.txt has no key for this disc" in out, f"{t['path']}: not listed without its key")

    if user is not None:
        shutil.rmtree(keyRoot, ignore_errors=True)
    print(f"title test: {'FAILED (' + str(len(failures)) + ')' if failures else 'all passed'}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
