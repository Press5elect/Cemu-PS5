#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - the driver's memory code on this machine: run-memory-test.sh WORK
# Takes ../PS5_Mesa and ../PS5_PayloadSDK (PS5_MESA_DIR, PS5_PAYLOAD_SDK_FORK), PS5_Mesa at the series' tree.
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
root=$(cd -- "$here/../../.." && pwd)
work=${1:?usage: run-memory-test.sh WORK}
mesa=${PS5_MESA_DIR:-$root/../PS5_Mesa}
sdk=${PS5_PAYLOAD_SDK_FORK:-$root/../PS5_PayloadSDK}
if [[ ! -d $mesa/src || $(git -C "$mesa" rev-parse 'HEAD^{tree}') != "$(<"$root/ps5/patches/PS5_Mesa/EXPECTED_TREE")" ]]; then
    echo "driver memory test: skipped ($mesa is not at the series' tree)"
    exit 0
fi
mkdir -p "$work"
python3 - "$mesa/src/amd/vulkan/winsys/ps5/radv_ps5_platform.c" "$work/part.c" <<'PY'
import sys
s = open(sys.argv[1]).read()
s = s[:s.index("/* Where radv_ps5_submit's time went")]
s = s.replace("#include <ps5platform/agc.h>\n", "#define PS5_AGC_INIT_VERSION 0\nstatic int sceAgcInit(int v){(void)v;return 0;}\n")
open(sys.argv[2], "w").write(s + "\n#endif\n")
PY
gcc -std=gnu11 -O1 -g -w -D_GNU_SOURCE -DHAVE_PTHREAD -DHAVE_STRUCT_TIMESPEC -DHAVE_ENDIAN_H -DHAVE_TIMESPEC_GET -DHAVE___BUILTIN_FFS \
    -I"$work" -I"$mesa/src" -I"$mesa/include" -I"$sdk/platform/include" -I"$mesa/src/amd/vulkan/winsys/ps5" \
    "$here/memory_test.c" "$mesa/src/util/simple_mtx.c" "$mesa/src/util/futex.c" "$mesa/src/util/u_call_once.c" \
    "$mesa/src/c11/impl/threads_posix.c" -o "$work/memory_test" -lpthread -lm
"$work/memory_test"
"$work/memory_test" off
