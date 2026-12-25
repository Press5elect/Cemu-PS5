#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - run the built title on the console once, with test switches, and fetch its boot log.
#
#   ps5/tools/run.sh [--setting NAME=VALUE]... [--fetch NAME]... [--until REGEX] [--timeout SECONDS]
#
#   e.g. ps5/tools/run.sh --setting testing.selftest=platform --until 'selftest: display end'
#        ps5/tools/run.sh --setting testing.capability_dump=1 --fetch capabilities.txt
#        ps5/tools/run.sh --setting testing.display=1080p --setting testing.screenshot=1 --fetch cemu-screenshot.png
#        ps5/tools/run.sh --setting testing.cpu_test=1 --setting testing.cpu=multicore --until 'cpu test: (PASSED|FAILED)'
#
# --fetch NAME downloads one more file of the title folder after the run (the boot log is always
# fetched); the run's cemu-screenshot.png is deleted on the console before the launch, so a fetched one
# is this run's. A requested run shows the launcher and closes itself after testing.seconds (20 by
# default, 40 with the self-test).
#
# A switch is the same as the launcher's Debug setting (TESTING.md; frontend/TestRequest.h), for this
# run only: the tool writes it to test-run.txt in the title folder, which the title reads at start and
# deletes. The run's boot log is written (a run asked for this way always writes it) and fetched.
# Nothing to edit on the console. Uses PS5_Vulkan's tools: deploy-title-folder.py (uploads
# dist/PPSA99250, only what changed, plus test-run.txt) and run-title.py (starts the title, captures
# klog until the line matches, closes it, fetches the files). The console's address and ports come
# from PS5_Vulkan's .env (tools/ps5_console.py). Close the title on the console first.
# The console's cemu-boot.log (and cemu-boot.previous.log) is deleted before the launch, so the log
# fetched is this run's, even if the run hangs or is killed (the title streams a requested run's log
# to the file from the start). A crash is symbolised with the ELF of the build dist/ holds: the
# preset build-identity.txt names, when that build's identity is dist's.
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
root=$(cd -- "$here/../.." && pwd)
vulkan=$(cd -- "${PS5_VULKAN_DIR:-$root/../PS5_Vulkan}" && pwd)
title=PPSA99250
folder="$root/dist/$title"
until='boot log: (written|kept in memory)'
timeout=300
settings=()
fetch=(--fetch cemu-boot.log)
while [ $# -gt 0 ]; do
    case "$1" in
        --setting) settings+=("$2"); shift 2 ;;
        --fetch)
            case "$2" in */*|.*|"") echo "run.sh: --fetch takes a file name of the title folder" >&2; exit 2 ;; esac
            fetch+=(--fetch "$2"); shift 2 ;;
        --until) until=$2; shift 2 ;;
        --timeout) timeout=$2; shift 2 ;;
        *) echo "usage: run.sh [--setting NAME=VALUE]... [--fetch NAME]... [--until REGEX] [--timeout SECONDS]" >&2; exit 2 ;;
    esac
done
[ -f "$folder/eboot.bin" ] || { echo "run.sh: no $folder/eboot.bin (run ps5/tools/build.sh first)" >&2; exit 2; }

request="$folder/test-run.txt"
trap 'rm -f "$request"' EXIT
{
    echo "# written by ps5/tools/run.sh; the title deletes it after reading"
    echo "testing.bootlog=always"
    for s in "${settings[@]}"; do echo "$s"; done
} > "$request"

python3 "$vulkan/tools/deploy-title-folder.py" "$folder" --always test-run.txt
# The previous run's logs go first (ps5_console.py's delete_if_present: the console's FTP server
# answers a deletion with 226).
python3 - "$vulkan/tools" "$title" <<'EOF'
import sys
from ftplib import FTP
sys.path.insert(0, sys.argv[1])
import ps5_console
settings = ps5_console.load_settings()
with FTP() as ftp:
    ftp.connect(settings["host"], settings["ftp_port"], timeout=30)
    ftp.login(settings["ftp_user"], settings["ftp_password"] or "codex")
    for name in ("cemu-boot.log", "cemu-boot.previous.log", "cemu-screenshot.png"):
        if ps5_console.delete_if_present(ftp, f"/data/homebrew/{sys.argv[2]}/{name}"):
            print(f"  deleted the previous {name}")
EOF
identity() { sed -n "s/^$1: //p" "$2" 2>/dev/null | head -1; }
preset=$(identity preset "$folder/build-identity.txt")
elf="$root/build/${preset:-ps5-release}/link/llvm-pie.elf"
elf_args=()
if [ -f "$elf" ] && [ "$(identity identity "$folder/build-identity.txt")" = "$(identity identity "$root/build/${preset:-ps5-release}/build-identity.txt")" ]; then
    elf_args=(--elf "$elf")
else
    echo "run.sh: no ELF of the build dist/ holds (preset ${preset:-unknown}): a crash is not symbolised" >&2
fi
python3 "$vulkan/tools/run-title.py" "$title" --until "$until" --timeout "$timeout" \
    "${fetch[@]}" --echo '^\[Cemu\] (selftest|storage|init|memory|display|driver|capability dump|boot log)' "${elf_args[@]}"
