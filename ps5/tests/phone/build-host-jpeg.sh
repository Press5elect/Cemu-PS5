#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - libjpeg-turbo for the PC, at the commit ps5/deps.lock pins, for Phone GamePad in the host tests
# and the PC's guest host (pc-core, pc-ps5abi). The console's is ps5/tools/build-deps.sh's.
#
#   ps5/tests/phone/build-host-jpeg.sh [PREFIX]     default .deps/host-jpeg; prints the prefix
set -euo pipefail

root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../../.." && pwd)
prefix=${1:-$root/.deps/host-jpeg}
pin() { sed -n "s/^$1=\([^ #]*\).*/\1/p" "$root/ps5/deps.lock" | head -1; }
commit=$(pin LIBJPEG_TURBO_COMMIT)
if [[ ! -f $prefix/.done || $(<"$prefix/.done") != "$commit" ]]; then
    rm -rf "${prefix:?}/src" "${prefix:?}/build"
    mkdir -p "$prefix/src"
    git -C "$prefix/src" init -q
    git -C "$prefix/src" fetch -q --depth 1 "$(pin LIBJPEG_TURBO_URL)" "$commit"
    git -C "$prefix/src" checkout -q FETCH_HEAD
    { cmake -G Ninja -S "$prefix/src" -B "$prefix/build" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$prefix" \
        -DCMAKE_INSTALL_LIBDIR=lib -DENABLE_SHARED=OFF -DREQUIRE_SIMD=ON -DWITH_TOOLS=OFF -DWITH_TESTS=OFF \
        -DCMAKE_POSITION_INDEPENDENT_CODE=ON && cmake --build "$prefix/build" && cmake --install "$prefix/build"; } \
        > "$prefix/build.log" 2>&1 || { tail -40 "$prefix/build.log" >&2; exit 1; }
    echo "$commit" > "$prefix/.done"
fi
echo "$prefix"
