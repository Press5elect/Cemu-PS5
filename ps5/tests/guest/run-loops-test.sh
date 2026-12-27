#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Press5elect
# SPDX-License-Identifier: GPL-3.0-or-later
#
# run-loops-test.sh WORK HOST RPX
#
# Loops and library calls that kept an emulated core for ever (guest/src/loop_tests.c), in both recompiler modes,
# and what the emulator does about a core that is stuck all the same (src/platform/ps5/diag/StuckCore.h): the loop is
# reported and ended while the title runs, the title ends with a core in such a loop, and a core that stays in a
# library function does not keep the title's end waiting for ever; nor does a part of that end that never comes back.
set -u
work=$1 host=$2 rpx=$3
mkdir -p "$work"

one() { # NAME EXPECTED-STATUS TEXT-IN-THE-LOG ARGS...
    local name=$1 expected=$2 text=$3 status=0
    shift 3
    rm -rf "$work/$name"
    timeout -s KILL 60 "$host" --rpx "$rpx" --work "$work/$name" "$@" > "$work/$name.log" 2>&1 || status=$?
    if [ "$status" != "$expected" ]; then
        echo "loops $name: FAILED: exit $status, not $expected ($work/$name.log)"
    elif ! grep -qa "$text" "$work/$name.log" "$work/$name/log.txt"; then
        echo "loops $name: FAILED: no \"$text\" ($work/$name.log)"
    else
        echo "loops $name: passed"
    fi
}

{
    for mode in singlecore multicore; do
        for kind in jump release entered long sound; do
            one "$kind-$mode" 0 "passed: " --mode "$mode" --args "loops=$kind" --timeout 30 &
        done
        wait
    done
    # a community patch that puts a call right in front of a function's return, as one that was released does
    log="$work/jump-singlecore/log.txt $work/jump-singlecore.log"
    at=$(cat $log | grep -aoP 'the patched function is at \K[0-9a-f]{8}' | head -1)
    sum=$(cat $log | grep -aoP "Loaded module '.*' with checksum \K0x[0-9a-f]+" | head -1)
    mkdir -p "$work/packs/call-before-return"
    printf '[Definition]\ntitleIds = *\nname = Call before a return\npath = "Test/Call before a return"\nversion = 7\ndefault = true\n' \
        > "$work/packs/call-before-return/rules.txt"
    printf '[CallBeforeReturn]\nmoduleMatches = %s\nCodeCaveSize = 0x08\n_code = 0x00000000\n0x00000000 = lfs f1,4(r3)\n0x00000004 = blr\n0x%s = bla _code\n' \
        "$sum" "$at" > "$work/packs/call-before-return/patches.txt"
    for mode in singlecore multicore; do
        one "patched-$mode" 0 "passed: " --mode "$mode" --args loops=patched --timeout 20 --graphic-pack-folder "$work/packs" &
    done
    wait
    one watch 0 "is compiled again, with a look at the time slice" --mode singlecore --args loops=return --stuck-watch --timeout 40 &
    one end 1 "taken out of the recompiled function" --mode singlecore --args loops=return --timeout 10 &
    one title-end 3 "1 s without an end in: files and folders" --mode multicore --args loops=jump --timeout 30 --hold-title-end "files and folders" &
    one library 3 "the title.s end was given up" --mode singlecore --args loops=return --timeout 10 --hold-core-at 1000 &
    wait
} | tee "$work/result.txt"
[ "$(grep -c ': passed$' "$work/result.txt")" = 16 ]
