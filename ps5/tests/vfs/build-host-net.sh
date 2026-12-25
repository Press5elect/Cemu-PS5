#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - libsmb2 and libnfs for the PC, at the commits ps5/deps.lock pins and with the console's
# flags (setsockopt, getservbyport, getuid and getgid renamed to the share layer's), for the host
# tests and the PC's guest host (pc-core, pc-ps5abi). The console's are ps5/tools/build-deps.sh's.
#
#   ps5/tests/vfs/build-host-net.sh [PREFIX]     default .deps/host-net; prints the prefix
set -euo pipefail

here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
root=$(cd -- "$here/../../.." && pwd)
lock="$root/ps5/deps.lock"
prefix=${1:-$root/.deps/host-net}
pin() { sed -n "s/^$1=\([^ #]*\).*/\1/p" "$lock" | head -1; }
mkdir -p "$prefix/src" "$prefix/build"

fetch() {
    local name=$1 url commit dir="$prefix/src/$1"
    url=$(pin "${2}_URL") commit=$(pin "${2}_COMMIT")
    if [[ ! -d $dir/.git || $(git -C "$dir" rev-parse HEAD) != "$commit" ]]; then
        rm -rf "$dir"
        mkdir -p "$dir"
        git -C "$dir" init -q
        git -C "$dir" remote add origin "$url"
        git -C "$dir" fetch -q --depth 1 origin "$commit"
        git -C "$dir" checkout -q FETCH_HEAD
    fi
}
build() {
    local name=$1 stamp=$2 log="$prefix/build/$1.log"
    shift 2
    [[ -f $prefix/build/$name.done && $(<"$prefix/build/$name.done") == "$stamp" ]] && return 0
    rm -rf "$prefix/build/$name"
    { cmake -G Ninja -S "$prefix/src/$name" -B "$prefix/build/$name" -DCMAKE_BUILD_TYPE=RelWithDebInfo \
        -DCMAKE_INSTALL_PREFIX="$prefix" -DCMAKE_INSTALL_LIBDIR=lib -DBUILD_SHARED_LIBS=OFF \
        -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DCMAKE_POLICY_VERSION_MINIMUM=3.5 "$@" &&
        cmake --build "$prefix/build/$name" && cmake --install "$prefix/build/$name"; } > "$log" 2>&1 ||
        { tail -40 "$log" >&2; exit 1; }
    echo "$stamp" > "$prefix/build/$name.done"
}

net_flags="-g -O2 -fPIC -Dsetsockopt=ps5vfs_net_setsockopt"
fetch libsmb2 LIBSMB2
build libsmb2 "$(pin LIBSMB2_COMMIT) 1" -DENABLE_EXAMPLES=OFF -DENABLE_UTILS=OFF -DENABLE_LIBKRB5=OFF \
    -DENABLE_GSSAPI=OFF -DENABLE_LIBQUIC=OFF -DENABLE_RDMA=OFF -DENABLE_LIBDCERPC=OFF -DENABLE_OPENSSL=OFF \
    "-DCMAKE_C_FLAGS=$net_flags"
fetch libnfs LIBNFS
build libnfs "$(pin LIBNFS_COMMIT) 1" -DENABLE_TLS=OFF -DENABLE_MULTITHREADING=OFF -DENABLE_UTILS=OFF \
    -DENABLE_EXAMPLES=OFF -DENABLE_TESTS=OFF -DENABLE_DOCUMENTATION=OFF \
    "-DCMAKE_C_FLAGS=$net_flags -DNO_SRV_AUTOSCAN -Dgetservbyport=ps5vfs_nfs_getservbyport -Dgetuid=ps5vfs_nfs_getuid -Dgetgid=ps5vfs_nfs_getgid"
echo "$prefix"
