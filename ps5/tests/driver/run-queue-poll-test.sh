#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - how far the driver says the GPU is, while another thread submits: run-queue-poll-test.sh WORK
# Takes ../PS5_Mesa (PS5_MESA_DIR) at the series' tree.
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
root=$(cd -- "$here/../../.." && pwd)
work=${1:?usage: run-queue-poll-test.sh WORK}
mesa=${PS5_MESA_DIR:-$root/../PS5_Mesa}
if [[ ! -d $mesa/src || $(git -C "$mesa" rev-parse 'HEAD^{tree}') != "$(<"$root/ps5/patches/PS5_Mesa/EXPECTED_TREE")" ]]; then
    echo "driver queue poll test: skipped ($mesa is not at the series' tree)"
    exit 0
fi
mkdir -p "$work"
python3 - "$mesa/src/amd/vulkan/winsys/ps5/radv_ps5_winsys.c" "$work/poll.c" <<'PY'
import sys
s = open(sys.argv[1]).read()
start = s.index("uint64_t\nradv_ps5_queue_poll(")
open(sys.argv[2], "w").write(s[start:s.index("\n}\n", start) + 3])
PY
gcc -std=gnu11 -O2 -Wall -Wextra -I"$work" "$here/queue_poll_test.c" -o "$work/queue_poll_test" -lpthread
"$work/queue_poll_test"
