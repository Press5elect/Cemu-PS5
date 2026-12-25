#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - the launcher settings' inventory test (check-settings.py).
#
#   ps5/tests/settings/run-settings-test.sh WORK_FOLDER [--bless]
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
root=$(cd -- "$here/../../.." && pwd)
work=${1:?usage: run-settings-test.sh WORK_FOLDER [--bless]}
mkdir -p "$work"
"${CXX:-clang++}" -std=c++20 -O1 -Wall -Wextra -I "$root/src/platform/ps5" \
    "$here/settings_dump.cpp" "$root/src/platform/ps5/ui/Settings.cpp" -o "$work/settings_dump"
"$work/settings_dump" > "$work/settings.json"
python3 "$here/check-settings.py" "$work/settings.json" ${2:-}
