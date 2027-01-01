#!/usr/bin/env bash
# Cemu-PS5 - link the title into a signed eboot.bin.
#
#   ps5/tools/link-title.sh BUILD_DIR          (ps5/tools/build.sh runs it after the CMake build)
#
# PS5_VulkanTemplate's ps5/tools/link-title.sh (Mihawk, MIT) and Crux2's, for Cemu's archives:
#   1. RADV's link recipe, unchanged (PS5_Vulkan tools/radv-link.sh: the RADV release archive whole,
#      the platform layer of this title's SDK pin, the heap and thread wraps, the libc names bound to
#      ps5_*), with ps5/link/cemu-title.ld over PS5_Vulkan's PIE layout;
#   2. the title's own archive (CemuPS5: its _start, main, crash reporter) whole, then Cemu's core
#      archives and the cross-built libraries (.deps/ps5/lib) in one group;
#   3. --wrap of abort/exit/_exit/_Exit to the crash reporter (Crux2), so an ending without a signal
#      is reported in the boot log; of clock_gettime to the counter's clock (sys/clock.c, Crux2's),
#      for the whole title, RADV included; and of write, pwrite, writev, fwrite, fputs, fprintf,
#      vfprintf, fputc, putc_unlocked, fputwc, open and fopen to the count of bytes written, and of
#      close, socket, pipe, accept, dup, dup2, fcntl and fdopen, where it forgets or copies what it
#      knew of a descriptor (storage/WriteWraps.cpp; fclose is the recipe's own wrap);
#   4. the checks: PS5_Vulkan at the tree ps5/patches/PS5_Vulkan gives (EXPECTED_TREE; any commit
#      with it, and clean with PS5_RELEASE=1), localeconv bound, no import that only libkernel_sys's
#      or libScePosixForWebKit's stub defines (null at run time), the RADV archive built from the
#      tree ps5/patches/PS5_Mesa gives (its PROVENANCE.txt "tree:"; with PS5_RELEASE=1 also its
#      build id made from the two trees, as ps5/tools/build-radv.sh release builds it);
#   5. ps5-native-tool link (the console's dynamic tables), self --sign, self --inspect.
# Output: BUILD_DIR/link/llvm-pie.elf (kept for symbolising crashes), BUILD_DIR/link/symbols.txt,
# BUILD_DIR/eboot.bin (signed). ps5/tools/package.sh makes dist/<TITLE_ID>/ from them.
#
# Copyright (C) 2026 Mihawk (PS5_VulkanTemplate's ps5/tools/link-title.sh, MIT)
# Copyright (C) 2026 Press5elect (the changes for Cemu-PS5)
# SPDX-License-Identifier: MIT
set -euo pipefail
[[ -n ${LINK_TRACE:-} ]] && set -x
# The archives' order (globs, sort) the same on every machine.
export LC_ALL=C

work=$(cd -- "${1:?usage: link-title.sh BUILD_DIR}" && pwd)
ps5=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
root=$(dirname "$ps5")
lock="$ps5/deps.lock"
pin() { sed -n "s/^$1=\([^ #]*\).*/\1/p" "$lock" | head -1; }
sdk=$(bash "$ps5/tools/setup-sdk.sh")
vulkan=$(cd -- "${PS5_VULKAN_DIR:-$root/../PS5_Vulkan}" && pwd)
# The archive ps5/tools/build-radv.sh release made (.deps/radv-release), else PS5_Vulkan's own.
archive=${RADV_ARCHIVE:-$root/.deps/radv-release/lib/libvulkan_radeon.ps5.a}
[[ -n ${RADV_ARCHIVE:-} || -f $archive ]] || archive=$vulkan/.deps/native/radv-release/lib/libvulkan_radeon.ps5.a
export PS5_CLANG=${PS5_CLANG:-$(command -v clang || true)}
tool="$vulkan/build/host/ps5-native-tool"
inputs="$work/ps5-link-inputs.txt"
deps="$root/.deps/ps5/lib"
link="$work/link"

for file in "$archive" "$tool" "$inputs" "$sdk/bin/prospero-lld" "$vulkan/tools/radv-link.sh" \
        "$vulkan/tooling/psbc/ps5-pie-unwind.ld" "$vulkan/tooling/native/app-symbols.map"; do
    [[ -e $file ]] || { echo "link-title.sh: missing $file" >&2; exit 2; }
done

# PS5_Vulkan (the link recipe, the CRT, ps5-native-tool, libc.prx) must be at the series' tree,
# whatever its commit id; a release also refuses one with uncommitted changes.
vulkan_expected=$(<"$ps5/patches/PS5_Vulkan/EXPECTED_TREE")
vulkan_tree=$(git -C "$vulkan" rev-parse HEAD^{tree} 2>/dev/null || echo unknown)
if [[ $vulkan_tree != "$vulkan_expected" ]]; then
    echo "link-title.sh: PS5_Vulkan at $vulkan is at tree $vulkan_tree, ps5/patches/PS5_Vulkan gives $vulkan_expected" >&2
    echo "link-title.sh: git am ps5/patches/PS5_Vulkan/*.patch on its BASE there, or set PS5_VULKAN_DIR (ps5/tools/build-radv.sh check)" >&2
    exit 2
fi
if [[ ${PS5_RELEASE:-0} == 1 && -n $(git -C "$vulkan" status --porcelain) ]]; then
    echo "link-title.sh: PS5_RELEASE=1: PS5_Vulkan at $vulkan has uncommitted changes" >&2
    exit 2
fi

# The RADV archive must be built from the series' Mesa tree (PROVENANCE.txt beside it), whatever
# commit carried it. A release also wants the build id of ps5/patches/SHADER_BUILD_ID (build-radv.sh
# release), so the shader cache key is the same wherever the archive was built.
provenance="$(dirname "$(dirname "$archive")")/PROVENANCE.txt"
mesa_expected=$(<"$ps5/patches/PS5_Mesa/EXPECTED_TREE")
archive_tree=$(sed -n 's/^tree: //p' "$provenance" 2>/dev/null | head -1 || true)
archive_build_id=$(sed -n 's/^build id: //p' "$provenance" 2>/dev/null | head -1 || true)
if [[ $archive_tree != "$mesa_expected" ]]; then
    echo "link-title.sh: the RADV archive ($provenance) is PS5_Mesa tree ${archive_tree:-unknown}, ps5/patches/PS5_Mesa gives $mesa_expected" >&2
    echo "link-title.sh: rebuild it (ps5/tools/build-radv.sh release) or set RADV_ARCHIVE" >&2
    exit 2
fi
if [[ $archive_build_id != "$(<"$ps5/patches/SHADER_BUILD_ID")" ]]; then
    if [[ ${PS5_RELEASE:-0} == 1 ]]; then
        echo "link-title.sh: PS5_RELEASE=1: the RADV archive's build id is ${archive_build_id:-its revision}, not ps5/patches/SHADER_BUILD_ID's (ps5/tools/build-radv.sh release)" >&2
        exit 2
    fi
    echo "link-title.sh: warning: the RADV archive's build id is ${archive_build_id:-its revision}, not ps5/patches/SHADER_BUILD_ID's (ps5/tools/build-radv.sh release)" >&2
fi

mkdir -p "$link/obj" "$link/stubs"
cc() { PS5_PAYLOAD_SDK="$sdk" sh "$vulkan/tooling/prospero-clang18" "$@"; }

# RADV calls AGC, which the SDK has no usable stubs for: these name its imports.
stub() {
    local library=$1 source=$2
    cc -std=c11 -O2 -fPIC -c "$source" -o "$link/obj/${library}_stub.o"
    "$sdk/bin/prospero-lld" --shared -soname "${library}.prx" \
        -o "$link/stubs/${library}.so" "$link/obj/${library}_stub.o"
}
stub libSceAgc "$vulkan/vendor/ps5/sdk/stubs/agc_canary_link_stub.c"
stub libSceAgcDriver "$vulkan/vendor/ps5/sdk/stubs/agc_driver_canary_link_stub.c"
# The microphone's (src/audio/PS5MicrophoneAPI.cpp), which the SDK has no import library for
stub libSceAudioIn "$ps5/stubs/audio_in_link_stub.c"

# shellcheck source=/dev/null
source "$vulkan/tools/radv-link.sh"
# The recipe writes its version script under ROOT/build: give it a root of the title's own whose
# tooling is PS5_Vulkan's, so nothing is written into the PS5_Vulkan tree.
recipe_root="$link/vulkan-root"
mkdir -p "$recipe_root/build"
ln -sfn "$vulkan/tooling" "$recipe_root/tooling"
radv_link_recipe "$recipe_root" "$sdk" "$archive" || exit 2
# Name lookups: the title's own (src/platform/ps5/sys/netdb.cpp, Crux2's) in place of the platform
# layer's, which refuses every lookup, a numeric address included: network shares, curl and Cemu's DSU
# client all ask getaddrinfo.
lookup_bound=0
for index in "${!radv_link_flags[@]}"; do
    case ${radv_link_flags[$index]} in
        --defsym=getaddrinfo=*) radv_link_flags[index]=--defsym=getaddrinfo=ps5compat_getaddrinfo; lookup_bound=$((lookup_bound + 1)) ;;
        --defsym=freeaddrinfo=*) radv_link_flags[index]=--defsym=freeaddrinfo=ps5compat_freeaddrinfo; lookup_bound=$((lookup_bound + 1)) ;;
    esac
done
if [[ $lookup_bound != 2 ]]; then
    radv_link_flags+=(--defsym=getaddrinfo=ps5compat_getaddrinfo --defsym=freeaddrinfo=ps5compat_freeaddrinfo)
fi
# The title's script over the recipe's (the same layout, two more symbols).
radv_linker_script=(-T "$ps5/link/cemu-title.ld" -L "$vulkan/tooling/psbc" -L "$vulkan/tooling/native")

# The rest of the platform layer's libc (ps5platform/libc.h) the recipe leaves unbound, bound when
# the SDK pin has it: names no module a title loads exports (they would import as null), and those
# the console refuses or answers wrongly (realpath, sysconf, the affinity calls). Then the title's
# own stand-ins (src/platform/ps5/sys/compat.cpp: libc gaps the platform layer does not cover yet).
platform_defined=$("$sdk/bin/llvm-nm" --defined-only "$sdk/target/lib/libps5platform.a" 2>/dev/null || true)
recipe_bound=" ${radv_link_flags[*]} "
title_bindings=()
for name in memccpy times sockatmark getpwuid getpwnam_r posix_madvise strsignal gethostbyaddr \
        tmpfile if_nametoindex if_indextoname isatty fchown gethostbyname gai_strerror \
        accept4 getpagesizes in6addr_any realpath syscall pthread_getaffinity_np \
        pthread_setaffinity_np getcwd statfs fstatfs umask fork setsid wait4; do
    [[ $recipe_bound == *" --defsym=$name="* ]] && continue
    grep -Eq " [TDRB] ps5_$name$" <<<"$platform_defined" && title_bindings+=("--defsym=$name=ps5_$name")
done
# A stand-in that ends by calling the name it stands in for cannot be bound over that name: its own
# call would reach itself (ps5_sysconf did, and ran out of stack on the console). sysconf and
# pthread_exit are wrapped instead (src/platform/ps5/sys/libc_wraps.c), and every name bound here
# is checked: the platform member that defines ps5_NAME must not refer to NAME.
libc_wraps=(--wrap=sysconf --wrap=pthread_exit)
platform_members=$("$sdk/bin/llvm-nm" "$sdk/target/lib/libps5platform.a" 2>/dev/null || true)
for flag in "${title_bindings[@]}"; do
    flag=${flag#--defsym=}
    name=${flag%%=*}
    target=${flag#*=}
    [[ $target == ps5_* ]] || continue
    if awk -v def="$target" -v ref="$name" '
        /:$/ { member = $0; next }
        $NF == def && $(NF-1) ~ /^[TDRB]$/ { defines[member] = 1 }
        $NF == ref && $(NF-1) == "U" { refers[member] = 1 }
        END { for (m in defines) if (m in refers) found = 1; exit !found }' <<<"$platform_members"; then
        echo "link-title.sh: $target refers to $name itself; binding $name to it would make it call itself (wrap it as libc_wraps does)" >&2
        exit 2
    fi
done
for name in timegm pipe2 sendmmsg recvmmsg pathconf getnameinfo; do
    title_bindings+=("--defsym=$name=ps5compat_$name")
done
{
    printf '{\n    local:\n'
    for flag in "${title_bindings[@]}"; do flag=${flag#--defsym=}; printf '        %s;\n' "${flag%%=*}"; done
    printf '};\n'
} > "$link/title-local.map"
title_bindings+=(--version-script "$link/title-local.map")

mapfile -t archives < <(grep -v '^$' "$inputs")
title_archive=${archives[0]}
core_archives=("${archives[@]:1}")
# zlib comes from the RADV archive (Mesa's zlib subproject, linked whole): the title's own libz.a
# would define every symbol twice. Its headers are built at the same release (deps.lock ZLIB_TAG).
zlib_release=$(pin ZLIB_TAG)
zlib_release=${zlib_release#v}
if ! grep -aq "subprojects/zlib-$zlib_release/" "$archive"; then
    echo "link-title.sh: the RADV archive's zlib is not $zlib_release (deps.lock ZLIB_TAG)" >&2
    exit 2
fi
mapfile -t dep_archives < <(ls "$deps"/*.a | grep -v '/libz\.a$')

ending_wraps=(--wrap=abort --wrap=exit --wrap=_exit --wrap=_Exit)
# The title's monotonic clock from the processor's counter, for the whole title, RADV included
# (src/platform/ps5/sys/clock.c, Crux2's), and the count of what the title writes to storage
# (src/platform/ps5/storage/WriteWraps.cpp; ARCHITECTURE.md 4.11).
clock_wraps=(--wrap=clock_gettime)
write_wraps=()
# fputc, putc_unlocked and fputwc: the title imports them (fmt, libpng, zstd, curl, Mesa).
# close, socket, pipe, accept, dup, dup2, fcntl and fdopen: what the count knew of a descriptor is
# forgotten or copied (storage/WritePolicy.cpp). fclose is wrapped by RADV's recipe for the platform's
# memory streams and cannot be wrapped twice: WritePolicy.h says how a FILE's number is found again.
for name in write pwrite writev fwrite fputs fprintf vfprintf fputc putc_unlocked fputwc open fopen close socket pipe \
        accept dup dup2 fcntl fdopen; do
    write_wraps+=("--wrap=$name")
done

# --no-dynamic-linker -z nodynamic-undefined-weak: a weak reference nothing defines (Mesa's
# dispatch-table entry points, zstd's ZSTD_trace_* hooks, the thread_local init hooks _ZTH*) stays
# null in the program instead of becoming an import no module exports, which ps5-native-tool
# refuses. LLD 18 does it for --no-dynamic-linker and warns about the -z option, which newer LLD
# reads (Crux2's ps5/tools/link-title.sh and PS5_Vulkan's tools/check-driver.sh link the same way).
"$sdk/bin/prospero-lld" "${radv_linker_script[@]}" --eh-frame-hdr --error-limit=0 \
    --no-dynamic-linker -z nodynamic-undefined-weak "${radv_link_flags[@]}" \
    "${ending_wraps[@]}" "${clock_wraps[@]}" "${write_wraps[@]}" "${libc_wraps[@]}" "${title_bindings[@]}" \
    --version-script "$vulkan/tooling/native/app-symbols.map" --exclude-libs=ALL \
    -e _start -o "$link/llvm-pie.elf" -Map="$link/llvm-pie.map" \
    --whole-archive "$title_archive" --no-whole-archive \
    --start-group "${core_archives[@]}" "${dep_archives[@]}" --end-group \
    "$link/stubs/libSceAgc.so" "$link/stubs/libSceAgcDriver.so" "$link/stubs/libSceAudioIn.so" \
    "${radv_link_inputs[@]}" \
    --as-needed "$sdk"/target/lib/*.so 2>&1 | tee "$link/lld.log"
[[ ${PIPESTATUS[0]} == 0 ]] || { echo "link-title.sh: the link failed (see $link/lld.log)" >&2; exit 1; }

nm_all=$("$sdk/bin/llvm-nm" "$link/llvm-pie.elf" 2>/dev/null)
if grep -q " U localeconv$" <<<"$nm_all"; then
    echo "link-title.sh: localeconv is not bound to the platform layer's ps5_localeconv" >&2
    exit 1
fi
# An import only libkernel_sys's or libScePosixForWebKit's stub defines is null at run time
# (PS5_VulkanTemplate's check).
null_imports=$(comm -23 \
    <("$sdk/bin/llvm-nm" -D --undefined-only "$link/llvm-pie.elf" |
        awk '$1 == "U" { sub(/@.*/, "", $2); print $2 }' | sort -u) \
    <(for library in "$sdk"/target/lib/*.so "$link/stubs/libSceAgc.so" "$link/stubs/libSceAgcDriver.so" "$link/stubs/libSceAudioIn.so"; do
        case ${library##*/} in libkernel_sys.so | libScePosixForWebKit.so) continue ;; esac
        "$sdk/bin/llvm-nm" -D --defined-only "$library" 2>/dev/null | awk '{ print $NF }'
    done | sort -u))
if [[ -n $null_imports ]]; then
    echo "link-title.sh: imports that no module a title loads exports (null at run time): ${null_imports//$'\n'/ }" >&2
    echo "link-title.sh: bind them to the platform layer (PS5_Vulkan's tools/radv-link.sh)" >&2
    exit 1
fi
# The names of the program's functions (program-relative addresses), packaged beside eboot.bin for
# Debug > CPU Profiler (src/platform/ps5/diag/Profiler.cpp), and for reading crash reports without the ELF.
python3 "$ps5/tools/make-symbols.py" "$link/llvm-pie.elf" "$link/llvm-pie.map" "$link/symbols.txt" --nm "$sdk/bin/llvm-nm"
rm -f "$link/llvm-pie.map"

"$tool" link --in "$link/llvm-pie.elf" --out "$link/eboot.elf.new" \
    --stub-dir "$sdk/target/lib" --stub "$link/stubs/libSceAgc.so" \
    --stub "$link/stubs/libSceAgcDriver.so" --stub "$link/stubs/libSceAudioIn.so" --module-sdk 0x02000009 \
    --companion-sdk 0x08050001 --file-name eboot.elf
"$tool" self --sign --in "$link/eboot.elf.new" --out "$work/eboot.bin" --magic 0x1D3D154F
"$tool" self --inspect --file "$work/eboot.bin" > "$link/self-inspect.txt"
mv "$link/eboot.elf.new" "$link/eboot.elf"
printf '==> link: %s (%s bytes; RADV from PS5_Mesa tree %s)\n' "$work/eboot.bin" "$(stat -c %s "$work/eboot.bin")" "${archive_tree:0:12}"
