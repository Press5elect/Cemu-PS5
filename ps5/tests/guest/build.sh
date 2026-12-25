#!/usr/bin/env bash
# Cemu-PS5 - build the guest test program (a Wii U RPX) with devkitPPC and wut.
#
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
#
# Usage: ps5/tests/guest/build.sh [output directory]   (default ps5/tests/guest/build)
# Needs devkitPPC and wut (versions: ps5/deps.lock, GUEST_*), found through DEVKITPRO (default
# /opt/devkitpro), DEVKITPPC and WUT_ROOT. Writes cemu-guest-test.rpx and cemu-guest-test.elf (the CPU
# test, src/), and cemu-gfx-test.rpx and cemu-gfx-test.elf (the graphics test, gfx/).
# The programs are test tools: they are never part of a release (ps5/tools/package.sh ships only its
# allowlist, and build/ is ignored by git).
set -euo pipefail

here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
out=${1:-$here/build}
export DEVKITPRO=${DEVKITPRO:-/opt/devkitpro}
export DEVKITPPC=${DEVKITPPC:-$DEVKITPRO/devkitPPC}
WUT_ROOT=${WUT_ROOT:-$DEVKITPRO/wut}
cc=$DEVKITPPC/bin/powerpc-eabi-gcc
elf2rpl=$DEVKITPRO/tools/bin/elf2rpl

for need in "$cc" "$elf2rpl" "$WUT_ROOT/share/wut.specs" "$WUT_ROOT/lib/libwut.a"; do
    [[ -e $need ]] || { echo "build.sh: missing $need (see ps5/deps.lock, GUEST_*)" >&2; exit 1; }
done
# uint32_t must be unsigned int, as wut and devkitPro's own packages have it
if "$cc" -dM -E - < /dev/null | grep -q '__UINT32_TYPE__ long'; then
    echo "build.sh: this devkitPPC has uint32_t = unsigned long; rebuild it with CPPFLAGS=-DSTDINT_LONG32=0 (ps5/deps.lock)" >&2
    exit 1
fi

mkdir -p "$out"
machdep=(-DESPRESSO -mcpu=750 -meabi -mhard-float)
cflags=(-O2 -g -Wall -Wextra -Wno-unused-parameter -ffunction-sections -fno-strict-aliasing
        "${machdep[@]}" -D__WIIU__ -D__WUT__ -I"$WUT_ROOT/include" -Wa,-m750cl)
# program NAME SOURCE_FOLDER
program() {
    local name=$1 folder=$2 objects=() source object
    for source in "$folder"/*.c; do
        object="$out/$name-$(basename "${source%.c}").o"
        "$cc" "${cflags[@]}" -c "$source" -o "$object"
        objects+=("$object")
    done
    "$cc" "${machdep[@]}" -specs="$WUT_ROOT/share/wut.specs" -g "${objects[@]}" -L"$WUT_ROOT/lib" -lwut -lm \
        -Wl,-Map,"$out/$name.map" -o "$out/$name.elf"
    "$elf2rpl" "$out/$name.elf" "$out/$name.rpx"
    {
        echo "toolchain: $("$cc" --version | head -1)"
        echo "wut: $(sed -n 's/^GUEST_WUT_TAG=//p' "$here/../../deps.lock")"
        echo "sha256: $(sha256sum "$out/$name.rpx" | cut -d' ' -f1)"
    } | tee "$out/$name.txt"
}
program cemu-guest-test "$here/src"
program cemu-gfx-test "$here/gfx"
program cemu-settings-test "$here/settings"
# the library run-settings-live.py puts into cafeLibs (its own entry: wut 1.9.2's crt0_rpl.s returns without its return address)
"$cc" "${cflags[@]}" -c "$here/settings-lib/settingslib.c" -o "$out/settingslib.o"
"$cc" "${machdep[@]}" -specs="$WUT_ROOT/share/wut.specs" -specs="$WUT_ROOT/share/rpl.specs" -Wl,--entry=rpl_entry "$out/settingslib.o" -L"$WUT_ROOT/lib" -lwut -o "$out/settingslib.elf"
"$elf2rpl" --rpl "$out/settingslib.elf" "$out/settingslib.rpl"
echo "built $out/cemu-guest-test.rpx, $out/cemu-gfx-test.rpx and $out/cemu-settings-test.rpx"
