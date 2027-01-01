#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - the host tests: the port's platform code on the PC (Linux, x86-64).
#
#   ps5/tests/run-host-tests.sh [WORK_FOLDER]      (default: .deps/host-tests)
#
#   clock     sys/clock.c against stand-ins for the console's counter and kernel clock; each case
#             in a process of its own, with the address and undefined-behaviour sanitizers, the
#             threads case with the thread sanitizer
#   mapper    memory/GuestMapper.cpp against mock_platform.cpp (the platform layer's rules on mmap)
#   fiber     fiber/FiberPS5.cpp and FiberContext.cpp, stacks from GuestMapper on the mock; a new
#             fiber's MXCSR (cpu/fp_env.cpp)
#   (mapper and fiber with the undefined-behaviour sanitizer only: the address sanitizer's shadow
#   covers 64 GiB, where the console's ranges start, and it does not follow a switch of stacks)
#   thunk     cpu/AbiThunks.cpp: the recompiler's Microsoft-ABI calls into SysV host functions
#             (arguments, the registers a Microsoft callee keeps, the stack's alignment), with the
#             undefined-behaviour sanitizer only (the caller in the test changes RBP)
#   renderer limits  vulkan/CopyLimits.h: a copy cut to what both images have, the bytes of a copy to a buffer;
#             vulkan/DescriptorPools.h against a Vulkan that counts; shadercache/StoredFetchShader.h: the programs
#             Cemu's parser would stop the emulator on, told from those it reads
#   write policy  storage/WritePolicy.cpp: which writer a file is, what is counted
#   boot log  diag/bootlog.cpp: nothing written until a write-out; after one the lines stay in memory
#             (written at the next), the last run's log kept once; streaming only when asked, from the log's own
#             thread (a file that takes 0.9 s a write holds no other thread back)
#   file cache  Cemu's FileCache on storage/CacheFile.cpp and storage/WriteHelper.cpp (with the helper's own
#             ps5/broker/server.cpp): no thread waits for a slow disk, a close ends in time, a process killed at
#             any moment leaves only whole entries; a helper that dies or is not there loses nothing
#   save file storage/SaveFile.cpp: settings.xml replaced only by a save that reached the disk whole
#             (a full disk, /dev/full), the file replaced kept as .bak
#   write wraps   storage/WriteWraps.cpp linked with the title's --wrap list: a descriptor number used
#             again never carries what was known of its last file
#   refresh   vulkan/Refresh.h: param.json's 120 Hz declaration as the driver reads it (and the
#             title's own), the guest's flip plan
#   mods      mods/Mods.cpp and ZipFile.cpp: a game's mods, their order, what they replace, and adding one
#             from a folder or a ZIP file (mods-zips.py makes those)
#   saves     saves/Saves.cpp: a game's saves copied, exported, imported and deleted, and what stays when that fails
#             saves/SaveWatch.cpp: when a running game counts as saving
#   gfxpack   gfxpack/MiniJson.cpp and MiniZip.cpp, the graphic packs' download readers: a release
#             answer as GitHub gives it, broken JSON refused; a ZIP made here (stored and deflated
#             entries, CRC-32 checked, Cemu's skipped names and sizes, nothing written outside the folder);
#             a release put in place whole, a damaged or cancelled one leaving the packs that were there
#   shader caches  shadercache/CacheInstall.cpp: a downloaded cache merged into the player's, nothing of
#             theirs lost; a refused, broken or cancelled one changing nothing
#   perf      diag/PerfStats.h: the boot log's perf: and slow: lines (waits, frame times, the pace)
#   elevation the elevation client (ps5/elevation/elevation.cpp): the payload loader asked again for a
#             few seconds, the helper's answer final, the boot-log steps (Crux2's test); the firmware versions
#             the helpers' start-up code knows; leaving the sandbox with Search USB Drives on and off
#   audio     audio/AudioStream.cpp on a simulated clock: 30 minutes with no underrun and the latency
#             held at Cemu's setting (the audio clock 100 ppm off either way), the pause (silence, the
#             queue kept, the resume on the same sample), an underrun and the start again, the mix
#   input     input/PadMath.cpp: the sticks, triggers, buttons, touch filter, the GamePad touch point
#             within 2% of the finger's place, the motion units as SDL's, the light bar colours, the
#             In-Game Menu's hold (nothing reaches the game after the close until every button is up)
#   wii remotes  input/bluetooth/RemoteHost, input/WiiRemotes and usb/UsbBus against a made-up Bluetooth controller
#             with made-up Wii Remotes (FakeBluetooth.h): pairing by SYNC and by 1+2, the way back with any button, four
#             at once, refused PINs, an adapter pulled out, one that needs firmware or is stuck, garbage; and the console's
#             own chip with a DualSense on it and a system that takes some of the packets: nothing is sent to the DualSense
#   game settings   ui/GameSettings.cpp: the file of a game's own settings, what follows Settings and
#             what does not, a damaged file
#   folders   Settings > Folders without its screen: a system file copied in (put in place whole,
#             never empty, the list of files copied in), keys.txt's keys counted, the background jobs
#             cancelled while they block and let go (address and undefined-behaviour sanitizers)
#   settings  the launcher settings' inventory (settings/run-settings-test.sh)
#   init      Init.cpp's start-up against Cemu's (ps5/tools/check-init-drift.py)
#   titles    Debug > Title Mount Test on the PC (ps5/tests/titles/run-title-test.py): the test titles
#             in every format mounted and run, Cemu's kept files not written again, an unreadable
#             keys.txt left as it is. Builds the guest test program (devkitPPC and wut) and the pc-core
#             preset's cemu-guest-host (configured once: cmake --preset pc-core); skipped, and said so,
#             when devkitPPC is not there
#   pause     the quick menu's pause (CafeSystem::PauseTitle) 1.5 s into the CPU test program for
#             1.5 s, in each CPU mode: every core stopped, the guest clock still, then the program's
#             results the PC's (compare.py, 87 of 87); after titles, whose program it uses
#   gfx       the graphics test program (ps5/tests/guest/gfx) on Cemu's VulkanRenderer with Mesa's lavapipe
#             (ps5/tests/guest/run-gfx-test.py): the 2D and 3D scenes' picture 60 from the pc-core and the
#             pc-ps5abi presets' cemu-guest-host (pc-ps5abi configured once too), each the reference
#             picture pixel for pixel and the other's; then the ways a game can end early (an error in a
#             surface copy, a stop while it starts, a renderer never initialized, an executable that
#             cannot be loaded), each followed by a run that must draw the reference picture; skipped,
#             and said so, without devkitPPC or lavapipe; last, the 3D scene paused for 1.5 s (the last
#             picture shown again under the pause), its picture 60 still the reference's
#             (and Cemu's overlay the same share of a 1280x720 and of a 3840x2160 picture)
#   loading screen  the screen a game's stored shaders load behind, in the running emulator (guest/run-loading-test.py):
#             the boot picture the right way up and the name under it, on a first and on a second start
#   ui preview  the launcher's screens drawn to PNGs (ui-preview/run-preview.sh): its own checks,
#             Settings' write count, Audio and Controls, Cemu's Input settings, the In-Game Menu and
#             the Wii U software keyboard
#   gfx readback  the graphics test program's readback=1 on pc-ps5abi with no host-cached memory type
#             (CEMU_TEST_HIDE_HOST_CACHED=1): every texel of an 8x8 copy read back to the CPU, the shared
#             buffers' memory types in Cemu's log, the picture still the reference's
#   libraries  the calls of the system libraries Cemu lacked (snd_user, snduser2, nsyskbd, nn_sl): 44 scripts on pc-core's
#             cemu-guest-host against what they gave when compared with the console's (guest/libs/run-library-test.py)
#   gfx readback late  the same with Full sync at GX2DrawDone() off: the texels come some pictures later
#   frame capture  Capture Frame on pc-ps5abi (ps5/tests/guest/run-capture-test.py): frame 59 of the graphics test
#             program's three scenes captured, the capture scene's draws, probe points, uniforms, vertices and
#             textures against known values, each draw replayed on the PC (ps5/tools/read-capture.py, built from
#             ps5/tools/replay-draw), Khronos' validation layer silent when it is installed, and the captured frames'
#             pictures still the references; needs NumPy and glslangValidator too
#   loops     loops and library calls that kept an emulated core for ever, and what the emulator does about a
#             core that is stuck (guest/run-loops-test.sh), on pc-core and pc-ps5abi
#   crash report  a guest null read in the CPU test program ("crash=1") on pc-ps5abi's cemu-guest-host
#             --crash-report, interpreter and multi-core recompiler: the console's crash report's guest
#             lines (diag/GuestCrash.cpp) checked against the program's symbols (guest/check-crash-report.py)
#   settings live  every setting changed in a running title (ps5/tests/guest/run-settings-live.py): when it applies
#             is measured and compared with what the In-Game Menu says
#   phone     Phone GamePad: the touch queue, the server (src/platform/ps5/phone) with the page in a real browser as a
#             phone (the picture, touches, a second phone, a wrong key, broken requests), with the address and the thread
#             sanitizers; then with a running game (phone/run-phone-game-test.py: the GamePad's picture, touches to the
#             pixel, a pause) and what it costs, alone and with the game on a network share
#             (phone/run-phone-performance.py); the page skipped, and said so, without Node.js and Playwright
#   input profile  cemu-guest-host --input-test (pc-core): the PS5 pad controller in Cemu's input
#             manager with a stand-in pad, controller0.xml saved and read back, presses, sticks,
#             touch and motion through Cemu's VPAD controller; a real Wii Remote (FakeBluetooth.h) through
#             Cemu's Wiimote code to KPADRead
#
# Only the platform layer's headers come from the payload SDK (its ps5platform folder); the C and
# C++ libraries are the PC's.
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
root=$(cd -- "$here/../.." && pwd)
work=${1:-$root/.deps/host-tests}
mkdir -p "$work/include"
# the PC's Vulkan driver keeps translated code that fits one processor only: none from another machine or an earlier run
export MESA_SHADER_CACHE_DIR="$work/mesa-cache"
rm -rf "$work/mesa-cache"
CC=${CC:-clang}
CXX=${CXX:-clang++}

sdk=$(bash "$root/ps5/tools/setup-sdk.sh")
ln -sfn "$sdk/target/include/ps5platform" "$work/include/ps5platform"

port="$root/src/platform/ps5"
common=(-g -Wall -Wextra -I "$port" -I "$root/src" -I "$work/include" -I "$here")
failed=0
run() {
    local name=$1
    shift
    if "$@"; then :; else
        echo "$name: FAILED"
        failed=1
    fi
}

echo "== clock"
"$CC" -std=gnu11 -O1 "${common[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all \
    -c "$port/sys/clock.c" -o "$work/clock_asan.o"
"$CXX" -std=c++20 -O1 "${common[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$here/clock_test.cpp" "$work/clock_asan.o" -o "$work/clock_test" -lpthread
"$CC" -std=gnu11 -O1 "${common[@]}" -fsanitize=thread -c "$port/sys/clock.c" -o "$work/clock_tsan.o"
"$CXX" -std=c++20 -O1 "${common[@]}" -fsanitize=thread \
    "$here/clock_test.cpp" "$work/clock_tsan.o" -o "$work/clock_test_tsan" -lpthread
for which in math exact fast slow far-fast far-slow sleep other not-believable; do
    run "clock $which" "$work/clock_test" "$which"
done
run "clock threads" "$work/clock_test_tsan" threads

echo "== mapper"
"$CXX" -std=c++20 -O1 "${common[@]}" -fsanitize=undefined -fno-sanitize-recover=all \
    "$here/mapper_test.cpp" "$here/mock_platform.cpp" "$port/memory/GuestMapper.cpp" -o "$work/mapper_test"
run mapper "$work/mapper_test"

echo "== fiber"
"$CXX" -std=c++20 -O2 -fno-omit-frame-pointer "${common[@]}" -fsanitize=undefined -fno-sanitize-recover=all \
    "$here/fiber_test.cpp" "$port/fiber/FiberPS5.cpp" "$port/fiber/FiberContext.cpp" "$port/cpu/fp_env.cpp" \
    "$here/mock_platform.cpp" "$port/memory/GuestMapper.cpp" -o "$work/fiber_test" -lpthread
run fiber "$work/fiber_test"

echo "== thunk"
"$CXX" -std=c++20 -O2 "${common[@]}" -DCEMU_ABI_THUNKS_STANDALONE -fsanitize=undefined -fno-sanitize-recover=all \
    "$here/thunk_test.cpp" "$port/cpu/AbiThunks.cpp" -o "$work/thunk_test"
run thunk "$work/thunk_test"

echo "== renderer limits"
"$CXX" -std=c++20 -O2 "${common[@]}" -fsanitize=undefined -fno-sanitize-recover=all "$here/copy_limits_test.cpp" -o "$work/copy_limits_test"
run "copy limits" "$work/copy_limits_test"
"$CXX" -std=c++20 -O1 "${common[@]}" -DVK_NO_PROTOTYPES -I "$root/dependencies/Vulkan-Headers/include" -fsanitize=address,undefined \
    -fno-sanitize-recover=all "$here/descriptor_pools_test.cpp" -o "$work/descriptor_pools_test"
run "descriptor pools" "$work/descriptor_pools_test"
for sanitizer in address,undefined thread; do
    "$CXX" -std=c++20 -O1 "${common[@]}" -fsanitize=$sanitizer -fno-sanitize-recover=all "$here/memory_reserve_test.cpp" -pthread -o "$work/memory_reserve_test"
    run "memory reserve ($sanitizer)" "$work/memory_reserve_test"
done
"$CXX" -std=c++20 -O2 "${common[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all "$here/buffer_uses_test.cpp" -o "$work/buffer_uses_test"
run "buffer uses" "$work/buffer_uses_test"
# Cemu's own headers: fmt from CEMU_HOST_PREFIX, as the pc-core preset takes it
"$CXX" -std=c++20 -O1 "${common[@]}" ${CEMU_HOST_PREFIX:+-isystem "$CEMU_HOST_PREFIX/include"} -fsanitize=undefined \
    -fno-sanitize-recover=all "$here/stored_shader_test.cpp" -o "$work/stored_shader_test"
run "stored fetch shaders" "$work/stored_shader_test"

echo "== guest report"
"$CXX" -std=c++20 -O2 "${common[@]}" -fsanitize=undefined -fno-sanitize-recover=all \
    "$here/guest_report_test.cpp" "$port/frontend/GuestTestReport.cpp" -o "$work/guest_report_test"
run "guest report" "$work/guest_report_test"

echo "== write policy"
"$CXX" -std=c++20 -O1 "${common[@]}" -DCEMU_PS5_HOST_TEST -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$here/write_policy_test.cpp" "$port/storage/WritePolicy.cpp" -o "$work/write_policy_test"
run "write policy" "$work/write_policy_test"

echo "== boot log"
"$CXX" -std=c++20 -O1 "${common[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$here/bootlog_test.cpp" "$port/diag/bootlog.cpp" -Wl,--wrap=write -Wl,--wrap=fsync -o "$work/bootlog_test" -lpthread
run "boot log" "$work/bootlog_test" "$work"

echo "== save file"
"$CXX" -std=c++20 -O1 "${common[@]}" -DCEMU_PS5_HOST_TEST -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$here/save_file_test.cpp" "$port/storage/SaveFile.cpp" -o "$work/save_file_test"
run "save file" "$work/save_file_test"

echo "== file cache"
# Two at once: most of each is waiting for the slow disk it stands in for
file_cache_pids=()
for sanitizer in address,undefined thread; do
    (
        mkdir -p "$work/file-cache-${sanitizer%%,*}"
        "$CXX" -std=c++20 -O1 -I "$here/filecache" "${common[@]}" -Wno-unused -Wno-sign-compare -DCEMU_GUEST_TEST_HOST \
            -include "$here/filecache/filecache_shim.h" "-fsanitize=$sanitizer" -fno-sanitize-recover=all \
            "$here/file_cache_test.cpp" "$root/src/Cemu/FileCache/FileCache.cpp" "$port/storage/CacheFile.cpp" \
            "$port/storage/WriteHelper.cpp" "$root/ps5/broker/server.cpp" -Wl,--wrap=pwrite -lz -lpthread -o "$work/file_cache_test_${sanitizer%%,*}" &&
            TSAN_OPTIONS=die_after_fork=0 "$work/file_cache_test_${sanitizer%%,*}" "$work/file-cache-${sanitizer%%,*}"
    ) &
    file_cache_pids+=($!)
done
for pid in "${file_cache_pids[@]}"; do
    run "file cache" wait "$pid"
done

echo "== audio"
"$CXX" -std=c++20 -O1 "${common[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$here/audio_test.cpp" "$port/audio/AudioStream.cpp" -o "$work/audio_test"
run audio "$work/audio_test"

echo "== sound effects"
"$CXX" -std=c++20 -O1 "${common[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all "$here/axfx/axfx_test.cpp" -o "$work/axfx_test"
run "sound effects" "$work/axfx_test"

run "driver memory" "$here/driver/run-memory-test.sh" "$work/driver-memory"
run "driver queue poll" "$here/driver/run-queue-poll-test.sh" "$work/driver-queue-poll"
run "index wait" "$here/driver/run-index-wait-test.sh" "$work/index-wait"

echo "== input"
"$CXX" -std=c++20 -O1 "${common[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$here/input_test.cpp" "$port/input/PadMath.cpp" "$port/ui/Input.cpp" -o "$work/input_test"
run input "$work/input_test"

echo "== wii remotes"
# threads and real time in the second half: with the thread sanitizer as well
for sanitizer in address,undefined thread; do
    "$CXX" -std=c++20 -O1 "${common[@]}" "-fsanitize=$sanitizer" -fno-sanitize-recover=all "$here/wii_remotes_test.cpp" \
        "$port/input/bluetooth/RemoteHost.cpp" "$port/input/bluetooth/Realtek.cpp" "$port/input/WiiRemotes.cpp" "$port/input/WiiRemoteRadio.cpp" "$port/input/WiiRemoteBar.cpp" "$port/usb/UsbBus.cpp" \
        -lpthread -o "$work/wii_remotes_test_${sanitizer%%,*}"
    run "wii remotes" "$work/wii_remotes_test_${sanitizer%%,*}"
done

echo "== write wraps"
# The title's --wrap list (ps5/tools/link-title.sh); the undefined-behaviour sanitizer only (the
# address sanitizer's runtime has functions of these names of its own).
wraps=()
for name in $(sed -n 's/^for name in write pwrite \(.*\) \\$/write pwrite \1/p; s/^        \(accept .*\); do$/\1/p' "$root/ps5/tools/link-title.sh"); do
    wraps+=("-Wl,--wrap=$name")
done
"$CXX" -std=c++20 -O1 "${common[@]}" -DCEMU_PS5_HOST_TEST -fsanitize=undefined -fno-sanitize-recover=all \
    "$here/write_wraps_test.cpp" "$port/storage/WritePolicy.cpp" "$port/storage/WriteWraps.cpp" "${wraps[@]}" -o "$work/write_wraps_test"
run "write wraps" "$work/write_wraps_test"

echo "== refresh"
"$CXX" -std=c++20 -O1 "${common[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$here/refresh_test.cpp" -o "$work/refresh_test"
run refresh "$work/refresh_test" "$root/ps5/sce_sys/param.json"

echo "== gfxpack"
"$CXX" -std=c++20 -O1 "${common[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$here/gfxpack_test.cpp" "$port/gfxpack/MiniJson.cpp" "$port/gfxpack/MiniZip.cpp" "$port/gfxpack/PackInstall.cpp" -lz -o "$work/gfxpack_test"
run gfxpack "$work/gfxpack_test" "$work"

echo "== mods"
python3 "$here/mods-zips.py" "$work/mods/zips"
"$CXX" -std=c++20 -O1 "${common[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$here/mods_test.cpp" "$port/mods/Mods.cpp" "$port/mods/Files.cpp" "$port/mods/ZipFile.cpp" -lz -o "$work/mods_test"
run mods "$work/mods_test" "$work"

echo "== saves"
"$CXX" -std=c++20 -O1 "${common[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$here/saves_test.cpp" "$port/saves/Saves.cpp" "$port/saves/ZipWriter.cpp" "$port/mods/Files.cpp" "$port/mods/ZipFile.cpp" -lz -lpugixml -o "$work/saves_test"
run saves "$work/saves_test" "$work"
"$CXX" -std=c++20 -O1 "${common[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$here/savewatch_test.cpp" "$port/saves/SaveWatch.cpp" -o "$work/savewatch_test"
run "save watch" "$work/savewatch_test"
# another reader's opinion of the exported ZIP file: names, sizes, checksums and contents
python3 - "$work/saves/usb" <<'PY'
import sys, zipfile
from pathlib import Path
path = Path(sys.argv[1]) / "A Game_ Two - Player.zip"
with zipfile.ZipFile(path) as z:
    assert z.testzip() is None
    assert sorted(z.namelist()) == ["0/", "0/game.sav", "cemu_meta", "empty/", "zero.bin", "\u00fc.sav"], z.namelist()
    assert len(z.read("0/game.sav")) == 3_000_000 and z.read("zero.bin") == b"" and z.read("\u00fc.sav") == b"umlaut"
    assert z.getinfo("0/game.sav").date_time[0] >= 2025
print("saves: ok   Python's zipfile reads the exported file")
PY

echo "== cemod"
if [ -n "${CEMU_HOST_PREFIX:-}" ]; then # fmt from there, as the pc-core preset takes it
    python3 -B "$here/cemods.py" "$work/cemod/packages"
    "$CXX" -std=c++20 -O1 "${common[@]}" -Wno-missing-field-initializers -I "$here/cemod" -isystem "$CEMU_HOST_PREFIX/include" -DFMT_HEADER_ONLY \
        -fsanitize=address,undefined -fno-sanitize-recover=all "$here/cemod_test.cpp" "$root/src/Cemu/CemuExtend/CemodAccess.cpp" \
        "$root"/src/Cemu/CemuExtend/Formats/*.cpp "$port/gfxpack/MiniJson.cpp" "$port/mods/ZipFile.cpp" -lz -lcrypto -o "$work/cemod_test"
    run cemod "$work/cemod_test" "$work/cemod/packages"
else
    echo "cemod: skipped (needs CEMU_HOST_PREFIX)"
fi

echo "== updates"
"$CXX" -std=c++20 -O1 "${common[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$here/updates_test.cpp" "$port/updates/Package.cpp" -lcrypto -o "$work/updates_test"
run updates "$work/updates_test" "$work"

echo "== the title's own updates"
"$CXX" -std=c++20 -O1 "${common[@]}" -DCEMU_PS5_UPDATE_TEST -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$here/title_update_test.cpp" "$port/updates/TitleUpdate.cpp" "$port/updates/ChangeLog.cpp" "$port/gfxpack/MiniJson.cpp" \
    "$port/mods/ZipFile.cpp" -lz -pthread -o "$work/title_update_test"
rm -rf "$work/title-update"
run "title updates" "$work/title_update_test" "$work/title-update"

echo "== shader caches"
"$CXX" -std=c++20 -O1 "${common[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$here/shader_cache_test.cpp" "$port/shadercache/CacheInstall.cpp" "$port/gfxpack/MiniZip.cpp" -lz -o "$work/shader_cache_test"
run "shader caches" "$work/shader_cache_test" "$work"

echo "== perf"
"$CXX" -std=c++20 -O1 "${common[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all "$here/perf_stats_test.cpp" -pthread -o "$work/perf_stats_test"
run perf "$work/perf_stats_test"

echo "== spin lock and priorities"
"$CXX" -std=c++20 -O2 -DCEMU_GUEST_TEST_HOST -I"$here/../../src" "$here/spinlock_priority_test.cpp" -pthread -o "$work/spinlock_priority_test"
run spinlock "$work/spinlock_priority_test"

echo "== profiler"
# the samples' folding into functions, then the profiler itself on threads whose work is known: plain (the
# figures are checked), with the address sanitizer, and with the thread sanitizer (no figures: it delivers
# signals late). The names are the test program's own, from a symbols.txt made of it.
"$CXX" -std=c++20 -O1 "${common[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all "$here/profile_fold_test.cpp" -o "$work/profile_fold_test"
run "profile folding" "$work/profile_fold_test"
profiler_test() { # profiler_test NAME ARGUMENT FLAGS...
    local name=$1 argument=$2 dir="$work/profiler-$1"
    shift 2
    mkdir -p "$dir"
    "$CXX" -std=c++20 -O1 "${common[@]}" -fno-omit-frame-pointer -DCEMU_PROFILE_WINDOW_MS=500 "$@" \
        "$here/profiler_test.cpp" "$port/diag/Profiler.cpp" -pthread -o "$dir/profiler_test" &&
        python3 "$here/host-symbols.py" "$root/ps5/tools/make-symbols.py" "$dir/profiler_test" "$dir/symbols.txt" &&
        ASAN_OPTIONS=detect_stack_use_after_return=0 "$dir/profiler_test" "$dir" $argument > "$dir/run.log" 2>&1 || { tail -40 "$dir/run.log"; return 1; }
    tail -1 "$dir/run.log"
}
run "profiler" profiler_test plain ""
run "profiler asan" profiler_test asan "" -fsanitize=address,undefined -fno-sanitize-recover=undefined
run "profiler tsan" profiler_test tsan relaxed -fsanitize=thread

echo "== data folder"
# /dev/shm: another file system, where a move copies instead of renaming
"$CXX" -std=c++20 -O1 "${common[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$here/data_folder_test.cpp" "$port/storage/DataFolder.cpp" -pthread -o "$work/data_folder_test"
run "data folder" "$work/data_folder_test" "$work" /dev/shm

echo "== screen layout"
"$CXX" -std=c++20 -O1 "${common[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all "$here/screen_layout_test.cpp" -o "$work/screen_layout_test"
run "screen layout" "$work/screen_layout_test"

echo "== game settings"
"$CXX" -std=c++20 -O1 "${common[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all "-DImTextureID=void*" -I "$root/dependencies/imgui" \
    "$here/game_settings_test.cpp" "$port/ui/GameSettings.cpp" "$port/ui/Settings.cpp" -o "$work/game_settings_test"
run "game settings" "$work/game_settings_test" "$work"

echo "== elevation"
"$CXX" -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all -I "$root/ps5/elevation" \
    "$here/elevation/elevation_retry_test.cpp" "$root/ps5/elevation/elevation.cpp" -o "$work/elevation_retry_test"
run elevation "$work/elevation_retry_test"
"$CXX" -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$here/elevation/sandbox_test.cpp" "$port/sys/Sandbox.cpp" -o "$work/sandbox_test"
run "leaving the sandbox" "$work/sandbox_test" "$work"
# The start-up code both helpers are linked with, run here for each firmware version.
objcopy --weaken-symbol=__crt_syscall --redefine-sym _start=payload_start "$sdk/target/lib/crt1.o" "$work/helper_crt1.o"
"$CC" -std=gnu11 -O1 -g -Wall -Wextra -no-pie "$here/elevation/helper_firmware_test.c" "$work/helper_crt1.o" -o "$work/helper_firmware_test"
run "helpers' firmware" "$work/helper_firmware_test"

echo "== vfs"
# The virtual file layer (network shares) and Cemu's use of it. ZArchive is the one patched for the
# console (ps5/patches/ZArchive, OpenFromCallback): built here from a copy, as the CMake build does.
vfs="$port/vfs"
za_src="$root/dependencies/ZArchive"
za="$work/zarchive"
za_key=$(cat "$za_src"/include/zarchive/*.h "$za_src"/src/*.cpp "$root"/ps5/patches/ZArchive/*.patch | sha256sum | cut -d' ' -f1)
if [ ! -f "$za/.key" ] || [ "$(cat "$za/.key")" != "$za_key" ]; then
    rm -rf "$za"
    cp -r "$za_src" "$za"
    for p in "$root"/ps5/patches/ZArchive/*.patch; do (cd "$za" && patch -p1 --forward --quiet -i "$p"); done
    echo "$za_key" > "$za/.key"
fi
za_inc="$za/include"
zstd_flags=$(pkg-config --cflags --libs libzstd 2>/dev/null || echo -lzstd)
"$CC" -O1 -c "$za/src/sha_256.c" -o "$work/sha_256.o"
"$CXX" -std=c++20 -O1 -c "$za/src/zarchivereader.cpp" -I "$za_inc" -o "$work/zarchivereader.o"
"$CXX" -std=c++20 -O1 -c "$za/src/zarchivewriter.cpp" -I "$za_inc" -o "$work/zarchivewriter.o"
za_objs="$work/zarchivereader.o $work/zarchivewriter.o $work/sha_256.o"
vfs_common=(-g -Wall -Wextra -Wno-unused-function -I "$vfs" -I "$za_inc" -I "$here")
"$CXX" -std=c++20 -O1 "${vfs_common[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$here/vfs/vfs_test.cpp" "$vfs/ps5_vfs.cpp" "$vfs/ps5_vfs_nonet.cpp" -o "$work/vfs_test"
run vfs "$work/vfs_test"
"$CXX" -std=c++20 -O1 "${vfs_common[@]}" -DPS5_SHARES_HOST_TEST -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$here/vfs/shares_test.cpp" "$vfs/ps5_shares.cpp" -o "$work/shares_test"
run "vfs shares" "$work/shares_test" "$work"
"$CXX" -std=c++20 -O1 "${vfs_common[@]}" \
    "$here/vfs/zarchive_callback_test.cpp" $za_objs $zstd_flags -o "$work/za_cb_test"
run "vfs zarchive callback" "$work/za_cb_test" "$work"
"$CXX" -std=c++20 -O1 "${vfs_common[@]}" \
    "$here/vfs/cemuvfs_test.cpp" "$vfs/CemuVfs.cpp" "$vfs/ps5_vfs.cpp" "$vfs/ps5_vfs_nonet.cpp" $za_objs $zstd_flags -o "$work/cemuvfs_test"
run "vfs cemu" "$work/cemuvfs_test" "$work"

echo "== folders"
"$CXX" -std=c++20 -O1 "${vfs_common[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all -pthread \
    -I "$port" -I "$root/dependencies/imgui" "-DImTextureID=void*" \
    "$here/folders/folders_test.cpp" "$port/frontend/SystemFileCopy.cpp" "$vfs/CemuVfs.cpp" "$vfs/ps5_vfs.cpp" "$vfs/ps5_vfs_nonet.cpp" \
    $za_objs $zstd_flags -o "$work/folders_test"
run folders "$work/folders_test" "$work"

echo "== real gamepad"
pad=("$port/gamepad/PadEncoder.cpp" "$port/gamepad/PadPicture.cpp")
"$CXX" -std=c++20 -O2 -march=x86-64-v3 "${common[@]}" "$here/gamepad_encoder_test.cpp" "${pad[@]}" -o "$work/pad_encoder"
run "gamepad encoder" "$work/pad_encoder"
"$CXX" -std=c++20 -O1 -march=x86-64-v3 -fsanitize=address,undefined -fno-sanitize-recover=all "${common[@]}" "$here/gamepad_encoder_test.cpp" "${pad[@]}" -o "$work/pad_encoder_address"
run "gamepad encoder (address)" "$work/pad_encoder_address" quick
"$CXX" -std=c++20 -O2 -march=x86-64-v3 "${common[@]}" -c "$port/gamepad/PadEncoder.cpp" -o "$work/pad_encoder.o"
for kind in address,undefined thread; do
    # one thread's, and seven times slower with that checker: too slow for the clock the session keeps
    [[ $kind != thread ]] || pad=("$work/pad_encoder.o" "$port/gamepad/PadPicture.cpp")
    "$CXX" -std=c++20 -O1 -march=x86-64-v3 -fsanitize="$kind" -fno-sanitize-recover=all "${common[@]}" "$here/gamepad_session_test.cpp" "$port/gamepad/Session.cpp" "$port/gamepad/PadInput.cpp" "${pad[@]}" -pthread -o "$work/pad_session_${kind%%,*}"
    run "gamepad session ($kind)" "$work/pad_session_${kind%%,*}"
    "$CXX" -std=c++20 -O1 -fsanitize="$kind" -fno-sanitize-recover=all "${common[@]}" "$here/gamepad_host_test.cpp" "$port/gamepad/Host.cpp" -pthread -o "$work/pad_host_${kind%%,*}"
    run "gamepad host ($kind)" "$work/pad_host_${kind%%,*}"
    "$CXX" -std=c++20 -O1 -fsanitize="$kind" -fno-sanitize-recover=all "${common[@]}" "$here/gamepad_link_test.cpp" "$port"/gamepad/Link{,Crypto,Keys,Net}.cpp -pthread -lcrypto -o "$work/pad_link_${kind%%,*}"
    run "gamepad link ($kind)" "$work/pad_link_${kind%%,*}"
    "$CXX" -std=c++20 -O1 -fsanitize="$kind" -fno-sanitize-recover=all "${common[@]}" "$here/gamepad_radio_test.cpp" "$port/gamepad/Rtl8821au.cpp" "$port/usb/UsbBus.cpp" -pthread -o "$work/pad_radio_${kind%%,*}"
    run "gamepad radio ($kind)" "$work/pad_radio_${kind%%,*}"
done

echo "== ui preview"
# the launcher's PC preview: its pictures and its checks (the in-game menu, Input settings, the keyboard)
run "ui preview" bash "$here/ui-preview/run-preview.sh" "$work/ui-preview" shots

echo "== settings"
run settings bash "$here/settings/run-settings-test.sh" "$work/settings"

echo "== init"
run init python3 "$root/ps5/tools/check-init-drift.py"

echo "== phone"
jpeg=$(bash "$here/phone/build-host-jpeg.sh")
for kind in address,undefined thread; do
    "$CXX" -std=c++20 -O2 "${common[@]}" -I "$jpeg/include" -fsanitize="$kind" -fno-sanitize-recover=all "$here/phone/phone_host.cpp" \
        "$port/phone/PhoneServer.cpp" "$jpeg/lib/libturbojpeg.a" -lcrypto -lpthread -o "$work/phone_host_${kind%%,*}"
done
run "phone touch" "$work/phone_host_address" --touch
if command -v node >/dev/null && NODE_PATH=$(npm root -g) node -e 'require("playwright")' 2>/dev/null; then
    for kind in address thread; do
        run "phone page ($kind)" env NODE_PATH="$(npm root -g)" node "$here/phone/run-phone-test.js" "$work/phone_host_$kind" "$work/phone-$kind"
    done
else
    echo "phone page: skipped (needs Node.js with Playwright)"
fi

echo "== titles"
if [ -x "${DEVKITPRO:-/opt/devkitpro}/devkitPPC/bin/powerpc-eabi-gcc" ]; then
    [ -f "$root/build/pc-core/build.ninja" ] || (cd "$root" && cmake --preset pc-core >/dev/null)
    run "titles build" cmake --build "$root/build/pc-core" --target cemu-guest-host zarchiveTool
    run "titles guest" bash "$root/ps5/tests/guest/build.sh" "$work/titles-guest"
    run titles python3 "$here/titles/run-title-test.py" "$work/titles" --host "$root/build/pc-core/guest-test-host/cemu-guest-host" \
        --rpx "$work/titles-guest/cemu-guest-test.rpx" --zarchive "$root/build/pc-core/dependencies/ZArchive/zarchive"
    rm -rf "$work/saves-service"
    rm -rf "$work/covers"
    run covers "$root/build/pc-core/guest-test-host/cemu-guest-host" --covers-test --games "$work/titles/titles/games" --work "$work/covers"
    rm -rf "$work/save-close"
    run "save and close" "$root/build/pc-core/guest-test-host/cemu-guest-host" --save-close-test --rpx "$work/titles-guest/cemu-save-test.rpx" --work "$work/save-close"
    rm -rf "$work/states-folder" "/dev/shm/cemu-states-folder"
    run "states folder" "$root/build/pc-core/guest-test-host/cemu-guest-host" --states-folder-test /dev/shm/cemu-states-folder --work "$work/states-folder"
    run "saves service" "$root/build/pc-core/guest-test-host/cemu-guest-host" --saves-test --games "$work/titles/titles/games" --work "$work/saves-service"
    run "sockets" python3 "$root/ps5/tests/guest/run-net-test.py" "$work/net" --rpx "$work/titles-guest/cemu-net-test.rpx" --host "$root/build/pc-core/guest-test-host/cemu-guest-host"
    # NINTENDO_CLIENTS: a Python that has nintendoclients, for the friends server (run-online-test.py)
    run "online" python3 "$root/ps5/tests/guest/run-online-test.py" "$work/online" --rpx "$work/titles-guest/cemu-net-test.rpx" --host "$root/build/pc-core/guest-test-host/cemu-guest-host" ${NINTENDO_CLIENTS:+--clients "$NINTENDO_CLIENTS"}
    run "game update" python3 "$here/titles/run-update-test.py" "$work/updates-titles" --host "$root/build/pc-core/guest-test-host/cemu-guest-host" \
        --rpx "$work/titles-guest/cemu-guest-test.rpx"
else
    echo "titles: skipped (no devkitPPC: ps5/deps.lock, GUEST_*)"
fi

echo "== pause"
# The quick menu's pause (CafeSystem::PauseTitle) in the middle of the CPU test program, in each
# CPU mode: no core runs and the guest clock stands still while paused, and after the resume the
# program ends with the PC's results (87 of 87 the same). In the recompiler modes the program first waits
# until its code is compiled ("compiled=1"; the results are then expected/pc-recompiler.txt's), and the
# pause falls into laps of the same sections, each checked against the first. Then the same without a
# pause on the pc-ps5abi preset: the PS5's thunks and entry prologue give the PC's results.
if [ -x "${DEVKITPRO:-/opt/devkitpro}/devkitPPC/bin/powerpc-eabi-gcc" ] && [ -f "$work/titles-guest/cemu-guest-test.rpx" ]; then
    for mode in interpreter singlecore multicore; do
        rm -rf "$work/pause-$mode"
        expected=pc-recompiler args="clock=10 compiled=1 laps=4" at=3000
        [ "$mode" != interpreter ] || { expected=pc-interpreter args="clock=10" at=1500; }
        if "$root/build/pc-core/guest-test-host/cemu-guest-host" --rpx "$work/titles-guest/cemu-guest-test.rpx" --mode "$mode" \
            --args "$args" --work "$work/pause-$mode" --out "$work/pause-$mode.txt" --pause-at $at --pause-for 1500 --timeout 300 \
            > "$work/pause-$mode.log" 2>&1; then
            grep "cemu-guest-host: pause:" "$work/pause-$mode.log"
            run "pause $mode compare" python3 "$root/ps5/tests/guest/compare.py" "$root/ps5/tests/guest/expected/$expected.txt" "$work/pause-$mode.txt"
        else
            grep "cemu-guest-host:" "$work/pause-$mode.log"
            echo "pause $mode: FAILED ($work/pause-$mode.log)"
            failed=1
        fi
    done
    [ -f "$root/build/pc-ps5abi/build.ninja" ] || (cd "$root" && cmake --preset pc-ps5abi >/dev/null)
    run "compiled build" cmake --build "$root/build/pc-ps5abi" --target cemu-guest-host
    for mode in singlecore multicore; do
        rm -rf "$work/compiled-$mode"
        run "compiled $mode" "$root/build/pc-ps5abi/guest-test-host/cemu-guest-host" --rpx "$work/titles-guest/cemu-guest-test.rpx" \
            --mode "$mode" --args "clock=1 compiled=1" --work "$work/compiled-$mode" --out "$work/compiled-$mode.txt" --timeout 300 \
            > "$work/compiled-$mode.log" 2>&1
        run "compiled $mode compare" python3 "$root/ps5/tests/guest/compare.py" "$root/ps5/tests/guest/expected/pc-recompiler.txt" "$work/compiled-$mode.txt"
    done
    # loops that kept an emulated core for ever, and a core that is stuck all the same (guest/run-loops-test.sh)
    echo "== loops"
    for preset in pc-core pc-ps5abi; do
        run "loops $preset" bash "$root/ps5/tests/guest/run-loops-test.sh" "$work/loops-$preset" \
            "$root/build/$preset/guest-test-host/cemu-guest-host" "$work/titles-guest/cemu-guest-test.rpx"
    done
else
    echo "pause: skipped (no devkitPPC or no test program)"
fi

echo "== save states"
# A program that waits in every way the system's library has is saved over and over; each state is loaded by a new process,
# which must end with the results of a run without one. And files that must be refused (guest/run-state-test.py).
if [ -f "$work/titles-guest/cemu-state-test.rpx" ]; then
    run "save states" python3 "$root/ps5/tests/guest/run-state-test.py" "$work/states" --rpx "$work/titles-guest/cemu-state-test.rpx" \
        --host "$root/build/pc-core/guest-test-host/cemu-guest-host" --host "$root/build/pc-ps5abi/guest-test-host/cemu-guest-host" --states 8
else
    echo "save states: skipped (no devkitPPC)"
fi

echo "== state slots"
# The In-Game Menu's save states: made, loaded, replaced, deleted and refused, by a title in the game list.
slots_icd=${CEMU_PS5_LAVAPIPE_ICD:-/usr/share/vulkan/icd.d/lvp_icd.json}
if [ -f "$work/titles-guest/cemu-gfx-test.rpx" ] && [ -f "$slots_icd" ] && python3 -c "import PIL" 2>/dev/null; then
    run "state slots" env VK_ICD_FILENAMES="$slots_icd" python3 "$root/ps5/tests/guest/run-state-slots-test.py" "$work/state-slots" \
        --titles "$work/titles-guest" --host "$root/build/pc-core/guest-test-host/cemu-guest-host"
else
    echo "state slots: skipped (no graphics test program, lavapipe or Pillow)"
fi

echo "== settings live"
# Every setting of a game changed in the middle of a running title, and every value of the Settings pages changed
# between two games: what is seen, heard and counted of it against what the menu says (at once, or restart the game).
live_icd=${CEMU_PS5_LAVAPIPE_ICD:-/usr/share/vulkan/icd.d/lvp_icd.json}
if [ -f "$work/titles-guest/cemu-settings-test.rpx" ] && [ -f "$live_icd" ] && python3 -c "import PIL" 2>/dev/null; then
    run "settings live" env VK_ICD_FILENAMES="$live_icd" python3 "$root/ps5/tests/guest/run-settings-live.py" "$work/settings-live" \
        --titles "$work/titles-guest" --host "$root/build/pc-core/guest-test-host/cemu-guest-host" --jobs 2 --quick
else
    echo "settings live: skipped (no settings test program, lavapipe or Pillow)"
fi

echo "== input profile"
# Cemu's input system with the PS5 pad controller on a stand-in pad: the default mapping, a press, the
# sticks, the touch screen, the motors, motion, and controller0.xml written and read back.
if [ -x "$root/build/pc-core/guest-test-host/cemu-guest-host" ]; then
    rm -rf "$work/input-profile"
    run "input profile" "$root/build/pc-core/guest-test-host/cemu-guest-host" --input-test --work "$work/input-profile"
else
    echo "input profile: skipped (no pc-core cemu-guest-host)"
fi

echo "== gfx"
# lavapipe on purpose (the references are its pictures), not whatever VK_ICD_FILENAMES already names;
# CEMU_PS5_LAVAPIPE_ICD points at another lavapipe's ICD file
lavapipe=${CEMU_PS5_LAVAPIPE_ICD:-/usr/share/vulkan/icd.d/lvp_icd.json}
if [ -x "${DEVKITPRO:-/opt/devkitpro}/devkitPPC/bin/powerpc-eabi-gcc" ] && [ -f "$lavapipe" ] && python3 -c "import PIL" 2>/dev/null; then
    [ -f "$root/build/pc-ps5abi/build.ninja" ] || (cd "$root" && cmake --preset pc-ps5abi >/dev/null)
    run "gfx build" cmake --build "$root/build/pc-core" --target cemu-guest-host
    run "gfx build ps5abi" cmake --build "$root/build/pc-ps5abi" --target cemu-guest-host
    [ -f "$work/titles-guest/cemu-gfx-test.rpx" ] || run "gfx guest" bash "$root/ps5/tests/guest/build.sh" "$work/titles-guest"
    run gfx env VK_ICD_FILENAMES="$lavapipe" python3 "$root/ps5/tests/guest/run-gfx-test.py" "$work/gfx" \
        --rpx "$work/titles-guest/cemu-gfx-test.rpx" --host "$root/build/pc-core/guest-test-host/cemu-guest-host" \
        --host "$root/build/pc-ps5abi/guest-test-host/cemu-guest-host"
    run "loading screen" env VK_ICD_FILENAMES="$lavapipe" python3 -B "$root/ps5/tests/guest/run-loading-test.py" "$work/gfx-loading" \
        --rpx "$work/titles-guest/cemu-gfx-test.rpx" --host "$root/build/pc-core/guest-test-host/cemu-guest-host"
    # the quick menu's pause in the 3D scene: the last picture shown again while paused, picture 60 the reference's
    rm -rf "$work/gfx-pause"; mkdir -p "$work/gfx-pause"
    if env VK_ICD_FILENAMES="$lavapipe" "$root/build/pc-core/guest-test-host/cemu-guest-host" --rpx "$work/titles-guest/cemu-gfx-test.rpx" \
        --mode multicore --args "scene=3d frames=90" --capture 60 --capture-out "$work/gfx-pause/gfx-3d.ppm" --work "$work/gfx-pause/cemu" \
        --timeout 120 --pause-at 400 --pause-for 1500 > "$work/gfx-pause/run.log" 2>&1; then
        grep "cemu-guest-host: pause:" "$work/gfx-pause/run.log"
        run "gfx pause" python3 "$root/ps5/tests/guest/run-gfx-test.py" --compare "$root/ps5/tests/guest/expected/gfx-3d.png" "$work/gfx-pause/gfx-3d.ppm"
    else
        echo "gfx pause: FAILED ($work/gfx-pause/run.log)"
        failed=1
    fi
    run "save states of a program that draws" env VK_ICD_FILENAMES="$lavapipe" python3 "$root/ps5/tests/guest/run-state-picture-test.py" "$work/state-pictures" \
        --rpx "$work/titles-guest/cemu-gfx-test.rpx" --host "$root/build/pc-core/guest-test-host/cemu-guest-host"
    # the system libraries' calls, against what they gave when they were compared with the console's (guest/libs)
    run "libraries" python3 -B "$root/ps5/tests/guest/libs/run-library-test.py" "$work/libraries" --host "$root/build/pc-core/guest-test-host/cemu-guest-host"
    # Full sync at GX2DrawDone() off: the readback comes after GX2DrawDone, but it comes, and the picture is the reference's
    rm -rf "$work/gfx-late"; mkdir -p "$work/gfx-late"
    echo '<?xml version="1.0"?><content><Graphic><GX2DrawdoneSync>false</GX2DrawdoneSync></Graphic></content>' > "$work/gfx-late/settings.xml"
    if env VK_ICD_FILENAMES="$lavapipe" "$root/build/pc-core/guest-test-host/cemu-guest-host" --rpx "$work/titles-guest/cemu-gfx-test.rpx" \
        --mode multicore --args "scene=2d frames=90 readback=1" --capture 60 --capture-out "$work/gfx-late/gfx-2d.ppm" --settings "$work/gfx-late/settings.xml" \
        --work "$work/gfx-late/cemu" --timeout 120 > "$work/gfx-late/run.log" 2>&1 \
        && grep -q "gfx: readback: complete [0-9]* picture(s) later" "$work/gfx-late/run.log"; then
        grep "gfx: readback:" "$work/gfx-late/run.log"
        run "gfx readback late" python3 "$root/ps5/tests/guest/run-gfx-test.py" --compare "$root/ps5/tests/guest/expected/gfx-2d.png" "$work/gfx-late/gfx-2d.ppm"
    else
        echo "gfx readback late: FAILED ($work/gfx-late/run.log)"
        failed=1
    fi
    # a texture readback on a driver without host-cached memory types (the hook hides them from Cemu): the
    # readback, uniform and query buffers in the next type, said in the log, the CPU given what the GPU drew
    rm -rf "$work/gfx-readback"; mkdir -p "$work/gfx-readback"
    if env VK_ICD_FILENAMES="$lavapipe" CEMU_TEST_HIDE_HOST_CACHED=1 "$root/build/pc-ps5abi/guest-test-host/cemu-guest-host" \
        --rpx "$work/titles-guest/cemu-gfx-test.rpx" --mode multicore --args "scene=2d frames=90 readback=1" --capture 60 \
        --capture-out "$work/gfx-readback/gfx-2d.ppm" --work "$work/gfx-readback/cemu" --timeout 120 > "$work/gfx-readback/run.log" 2>&1 \
        && grep -q "gfx: readback: 64 of 64 texels" "$work/gfx-readback/run.log" \
        && grep -Eq "\[memory\] texture readback buffer: type [0-9]+ flags 0x[0-7] " "$work/gfx-readback/cemu/log.txt" \
        && grep -Eq "\[memory\] occlusion query result buffer: type [0-9]+ flags 0x[0-7] " "$work/gfx-readback/cemu/log.txt" \
        && grep -q "\[copy\] readback 1 done: .* 33 99 ff 00" "$work/gfx-readback/cemu/log.txt"; then
        grep -h "gfx: readback:" "$work/gfx-readback/run.log"
        grep -h "\[memory\]" "$work/gfx-readback/cemu/log.txt"
        run "gfx readback" python3 "$root/ps5/tests/guest/run-gfx-test.py" --compare "$root/ps5/tests/guest/expected/gfx-2d.png" \
            "$work/gfx-readback/gfx-2d.ppm" --tolerance 0 --share 0
    else
        echo "gfx readback: FAILED ($work/gfx-readback/run.log, $work/gfx-readback/cemu/log.txt)"
        failed=1
    fi
    # Cemu's shader cache: the second start takes every shader and stored pipeline from it (the "[cache]" lines)
    rm -rf "$work/gfx-cache"; mkdir -p "$work/gfx-cache"
    for n in 1 2; do
        env VK_ICD_FILENAMES="$lavapipe" "$root/build/pc-ps5abi/guest-test-host/cemu-guest-host" --rpx "$work/titles-guest/cemu-gfx-test.rpx" \
            --mode multicore --args "scene=3d frames=60" --capture 50 --capture-out "$work/gfx-cache/$n.ppm" --keep-shaders \
            --work "$work/gfx-cache/cemu" --timeout 60 > "$work/gfx-cache/run$n.log" 2>&1 || echo "run $n ended with an error" >> "$work/gfx-cache/errors"
        grep -h "\[cache\]" "$work/gfx-cache/cemu/log.txt" > "$work/gfx-cache/cache$n.txt"
    done
    if [ ! -e "$work/gfx-cache/errors" ] && cmp -s "$work/gfx-cache/1.ppm" "$work/gfx-cache/2.ppm" \
        && grep -Eq "shaders: 0 from the cache, 4 .* compiled; pipelines" "$work/gfx-cache/cache1.txt" \
        && grep -Eq "start: 4 stored shaders in [0-9]+ ms, 2 stored pipelines in [0-9]+ ms; shaders: 4 .* from the cache, 0 compiled; pipelines" "$work/gfx-cache/cache2.txt" \
        && ! grep "end;" "$work/gfx-cache/cache2.txt" | grep -qv "shaders: 0 from the cache, 0 compiled"; then
        echo "gfx cache: the second start took all 4 shaders from the cache, the same picture: passed"
    else
        echo "gfx cache: FAILED ($work/gfx-cache)"
        failed=1
    fi
    if command -v glslangValidator >/dev/null && python3 -c 'import numpy' 2>/dev/null; then
        run "frame capture" env VK_ICD_FILENAMES="$lavapipe" python3 -B "$root/ps5/tests/guest/run-capture-test.py" "$work/gfx-capture" \
            --rpx "$work/titles-guest/cemu-gfx-test.rpx" --host "$root/build/pc-ps5abi/guest-test-host/cemu-guest-host"
    else
        echo "frame capture: skipped (needs glslangValidator and Python's NumPy)"
    fi
else
    echo "gfx: skipped (needs devkitPPC, Mesa's lavapipe ($lavapipe) and Python's Pillow)"
fi

echo "== cemod in a game"
if [ -f "$work/titles-guest/cemu-cemod-test.rpx" ] && [ -f "$lavapipe" ] && [ -x "$root/build/pc-core/guest-test-host/cemu-guest-host" ]; then
    run "cemod in a game" env VK_ICD_FILENAMES="$lavapipe" python3 -B "$root/ps5/tests/guest/run-cemod-test.py" "$work/cemod/game" --titles "$work/titles-guest" \
        --host "$root/build/pc-core/guest-test-host/cemu-guest-host" --host "$root/build/pc-ps5abi/guest-test-host/cemu-guest-host"
else
    echo "cemod in a game: skipped (needs devkitPPC and Mesa's lavapipe ($lavapipe))"
fi

echo "== phone game"
if [ -f "$work/titles-guest/cemu-gfx-test.rpx" ] && [ -f "$lavapipe" ] && [ -x "$root/build/pc-core/guest-test-host/cemu-guest-host" ]; then
    run "phone game" env VK_ICD_FILENAMES="$lavapipe" python3 -B "$here/phone/run-phone-game-test.py" "$work/phone-game" \
        --rpx "$work/titles-guest/cemu-gfx-test.rpx" --host "$root/build/pc-core/guest-test-host/cemu-guest-host"
    run "phone performance" env VK_ICD_FILENAMES="$lavapipe" python3 -B "$here/phone/run-phone-performance.py" "$work/phone-performance" \
        --rpx "$work/titles-guest/cemu-gfx-test.rpx" --host "$root/build/pc-core/guest-test-host/cemu-guest-host" --seconds 6
else
    echo "phone game: skipped (needs devkitPPC and Mesa's lavapipe)"
fi

echo "== crash report"
# The crash report's guest lines (diag/GuestCrash.cpp) after a guest null read: the CPU test program's
# "crash=1" on the pc-ps5abi preset's cemu-guest-host --crash-report, in the interpreter and in the
# multi-core recompiler; ps5/tests/guest/check-crash-report.py checks them against the program's symbols.
ppc_nm=${DEVKITPRO:-/opt/devkitpro}/devkitPPC/bin/powerpc-eabi-nm
if [ -x "${DEVKITPRO:-/opt/devkitpro}/devkitPPC/bin/powerpc-eabi-gcc" ] && [ -x "$ppc_nm" ]; then
    [ -f "$root/build/pc-ps5abi/build.ninja" ] || (cd "$root" && cmake --preset pc-ps5abi >/dev/null)
    run "crash report build" cmake --build "$root/build/pc-ps5abi" --target cemu-guest-host
    [ -f "$work/titles-guest/cemu-guest-test.rpx" ] || run "crash report guest" bash "$root/ps5/tests/guest/build.sh" "$work/titles-guest"
    for mode in interpreter multicore; do
        rm -rf "$work/crash-$mode"; mkdir -p "$work/crash-$mode"
        status=0
        "$root/build/pc-ps5abi/guest-test-host/cemu-guest-host" --rpx "$work/titles-guest/cemu-guest-test.rpx" --mode "$mode" \
            --args "crash=1" --work "$work/crash-$mode/cemu" --crash-report "$work/crash-$mode/report.txt" --timeout 120 \
            > "$work/crash-$mode/run.log" 2>&1 || status=$?
        run "crash report $mode" python3 "$root/ps5/tests/guest/check-crash-report.py" "$work/crash-$mode/report.txt" \
            "$work/titles-guest/cemu-guest-test.elf" "$ppc_nm" "$mode" "$status"
    done
else
    echo "crash report: skipped (needs devkitPPC)"
fi

if [ "$failed" != 0 ]; then
    echo "host tests: FAILED"
    exit 1
fi
echo "host tests: all passed"
