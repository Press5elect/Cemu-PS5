#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional terms (GPL-3.0 section 7(b)): keep the attributions "OGBox by Press5elect" (this script comes
# from OGBox) and "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - build the write helper (build/write-helper.elf).
#
# A payload the title sends to the payload loader on port 9021 (elfldr), as it sends the sandbox
# elevation helper (tools/build-elevator.sh); it does the title's cache writes in a process of its own,
# which the console does not hold back (ps5/broker; the title's side: src/platform/ps5/storage/WriteHelper.cpp).
#
#   ps5/tools/build-broker.sh [output]

set -euo pipefail

ps5=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
root=$(dirname "$ps5")
sdk=$(bash "$ps5/tools/setup-sdk.sh")
out=${1:-$root/build/write-helper.elf}
export PS5_CLANG=${PS5_CLANG:-$(command -v clang || true)}

sources=("$ps5/broker/payload/main.cpp" "$ps5/broker/server.cpp")
mkdir -p "$(dirname "$out")"
stale=0
[[ -f $out ]] || stale=1
for f in "${sources[@]}" "$ps5"/broker/*.hpp "$sdk/target/lib/crt1.o"; do
    [[ $f -nt $out ]] && stale=1
done
if ((stale)); then
    PS5_PAYLOAD_SDK="$sdk" "$sdk/bin/prospero-clang++" -std=c++20 -O2 -g -Wall -Wextra -Werror -Wl,--build-id=none \
        -o "$out" "${sources[@]}"
fi
# elfldr reads the ELF up to the end of its section table and hands the rest of the connection to
# the payload: one byte after that table would be read as the first request.
python3 "$ps5/elevation/validate-elevation-helper.py" "$out" >&2
echo "$out"
