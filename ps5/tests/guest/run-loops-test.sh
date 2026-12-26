#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Press5elect
# SPDX-License-Identifier: GPL-3.0-or-later
#
# run-loops-test.sh WORK HOST RPX
#
# Loops and library calls that kept an emulated core for ever (guest/src/loop_tests.c), in both recompiler modes,
# and what the emulator does about a core that is stuck all the same (src/platform/ps5/diag/StuckCore.h): the loop is
# reported and ended while the title runs, the title ends with a core in such a loop, and a core that stays in a
# library function does not keep the title's end waiting for ever.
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
        for kind in jump release sound; do
            one "$kind-$mode" 0 "passed: " --mode "$mode" --args "loops=$kind" --timeout 30 &
        done
        wait
    done
    one watch 0 "is compiled again, with a look at the time slice" --mode singlecore --args loops=return --stuck-watch --timeout 40 &
    one end 1 "taken out of the recompiled function" --mode singlecore --args loops=return --timeout 10 &
    one library 3 "the title.s end was given up" --mode singlecore --args loops=return --timeout 10 --hold-core-at 1000 &
    wait
} | tee "$work/result.txt"
[ "$(grep -c ': passed$' "$work/result.txt")" = 9 ]
