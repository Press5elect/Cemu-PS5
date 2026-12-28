#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - build the sandbox elevation helper (build/sandbox-elevator.elf).
#
# A title's sandbox hides /mnt, where the console mounts USB drives. The title sends this helper
# to the payload loader on port 9021 (elfldr, which kstuff setups run); the helper gives this one
# title (by its exact title ID, PPSA99250) the file system outside its sandbox. It is the
# sandbox-elevation example of BlackBearReloaded's ps5-native-app-boilerplate (GPL-3.0-or-later),
# by way of Crux2 (ps5/elevation/), with this title's ID and OGBox's root reference-count trade fix.
#
#   ps5/tools/build-elevator.sh [output]

set -euo pipefail

ps5=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
root=$(dirname "$ps5")
sdk=$(bash "$ps5/tools/setup-sdk.sh")
out=${1:-$root/build/sandbox-elevator.elf}
src=$ps5/elevation/payload/main.cpp
export PS5_CLANG=${PS5_CLANG:-$(command -v clang || true)}

mkdir -p "$(dirname "$out")"
if [[ ! -f $out || $src -nt $out || $ps5/elevation/protocol.hpp -nt $out ||
      $sdk/target/lib/crt1.o -nt $out ]]; then
    PS5_PAYLOAD_SDK="$sdk" "$sdk/bin/prospero-clang++" -std=c++20 -O2 -g -Wall -Wextra -Werror \
        -Wl,--build-id=none -o "$out" "$src"
fi
# elfldr reads the ELF up to the end of its section table and hands the rest of the connection to
# the helper: one byte after that table would be read as the first message.
python3 "$ps5/elevation/validate-elevation-helper.py" "$out" >&2
echo "$out"
