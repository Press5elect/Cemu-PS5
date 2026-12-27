#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - build the title from this tree: dist/PPSA99250/.
#
#   ps5/tools/build.sh [--preset ps5-release|ps5-debug]
#
# Steps: the sources against what they follow (check-sources.sh, a report; CEMU_PS5_STRICT_SOURCES=1
# stops on a pin behind), the SDK (setup-sdk.sh), the libraries (build-deps.sh), the build identity,
# CMake (configure and build), the link (link-title.sh), the title folder (package.sh).
# PS5_RELEASE=1 refuses a tree with uncommitted changes (ARCHITECTURE.md 3, build identity).
#
# The build identity: one digest over everything that decides the binary (this tree's revision and
# its uncommitted changes, deps.lock, the SDK pin, PS5_Vulkan's and the RADV archive's revisions and
# the archive's sha256, the compiler). It is compiled in (boot log line 2) and written to
# dist/<id>/build-identity.txt, so a boot log names the build that wrote it. build-identity.txt is
# put in place only once the link succeeded. The build date is the commit's (SOURCE_DATE_EPOCH
# when set), so the same tree builds the same title on any day.
set -euo pipefail

ps5=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
root=$(dirname "$ps5")
preset=ps5-release
[[ ${1:-} == --preset ]] && preset=${2:?--preset needs a name}
work="$root/build/$preset"
lock="$ps5/deps.lock"
pin() { sed -n "s/^$1=\([^ #]*\).*/\1/p" "$lock" | head -1; }
vulkan=$(cd -- "${PS5_VULKAN_DIR:-$root/../PS5_Vulkan}" && pwd)
# The archive ps5/tools/build-radv.sh release made (.deps/radv-release), else PS5_Vulkan's own (as link-title.sh).
archive=${RADV_ARCHIVE:-$root/.deps/radv-release/lib/libvulkan_radeon.ps5.a}
[[ -n ${RADV_ARCHIVE:-} || -f $archive ]] || archive=$vulkan/.deps/native/radv-release/lib/libvulkan_radeon.ps5.a
version=$(<"$ps5/VERSION")

echo "==> [build] sources against what they follow"
if [[ ${CEMU_PS5_STRICT_SOURCES:-0} == 1 ]]; then
    bash "$ps5/tools/check-sources.sh"
else
    bash "$ps5/tools/check-sources.sh" --warn || true
fi
sdk=$(bash "$ps5/tools/setup-sdk.sh")
# The pinned SDK, whatever the environment had: ps5/cmake/ps5-toolchain.cmake takes this one and
# refuses an SDK whose revision is not deps.lock's.
export PS5_PAYLOAD_SDK="$sdk"
bash "$ps5/tools/build-deps.sh"

echo "==> [build] build identity"
revision=$(git -C "$root" rev-parse HEAD)
dirty=0
# Untracked files count too: a new source file that is not committed is part of the build.
[[ -n $(git -C "$root" status --porcelain) ]] && dirty=1
if [[ ${PS5_RELEASE:-0} == 1 && $dirty == 1 ]]; then
    echo "PS5_RELEASE=1: the tree has uncommitted changes" >&2
    exit 1
fi
vulkan_head=$(git -C "$vulkan" rev-parse HEAD 2>/dev/null || echo unknown)
vulkan_dirty=""
[[ -n $(git -C "$vulkan" status --porcelain 2>/dev/null) ]] && vulkan_dirty=" (uncommitted changes)"
# A release's own build carries its tag (v<version>); any other build of that version comes before the
# release, so System Updates offers it (updates/TitleUpdate.h, Setup::release).
is_release=0
[[ $dirty == 0 && $(git -C "$root" rev-parse -q --verify "refs/tags/v$version^{commit}" 2>/dev/null) == "$revision" ]] && is_release=1
build_date=$(if [[ -n ${SOURCE_DATE_EPOCH:-} ]]; then date -u -d "@$SOURCE_DATE_EPOCH" +%Y-%m-%d; else
    TZ=UTC git -C "$root" log -1 --format=%cd --date=format-local:%Y-%m-%d HEAD; fi)
radv_provenance="$(dirname "$(dirname "$archive")")/PROVENANCE.txt"
radv_revision=$(sed -n 's/^revision: //p' "$radv_provenance" 2>/dev/null | head -1)
radv_tree=$(sed -n 's/^tree: //p' "$radv_provenance" 2>/dev/null | head -1)
radv_build_id=$(sed -n 's/^build id: //p' "$radv_provenance" 2>/dev/null | head -1)
vulkan_tree=$(git -C "$vulkan" rev-parse HEAD^{tree} 2>/dev/null || echo unknown)
radv_sha=$(sha256sum "$archive" | cut -d' ' -f1)
compiler=$("$sdk/bin/prospero-clang" --version | head -1)
mkdir -p "$work/ps5-generated"
identity_text="$work/build-identity.txt"
{
    echo "title: PPSA99250 Cemu-PS5 $version"
    echo "source: $revision$([[ $dirty == 1 ]] && echo ' (uncommitted changes)')"
    echo "source diff sha256: $(cd "$root" && { git diff HEAD; git ls-files --others --exclude-standard -z |
        xargs -0 -r sha256sum; } | sha256sum | cut -d' ' -f1)"
    echo "cemu upstream: $(pin CEMU_UPSTREAM)"
    echo "deps.lock sha256: $(sha256sum "$lock" | cut -d' ' -f1)"
    echo "payload SDK: $(<"$sdk/.ps5-sdk-revision")"
    echo "PS5_Vulkan: $vulkan_head, tree $vulkan_tree$vulkan_dirty (ps5/patches/PS5_Vulkan: tree $(<"$ps5/patches/PS5_Vulkan/EXPECTED_TREE"))"
    echo "RADV archive: PS5_Mesa ${radv_revision:-unknown}, tree ${radv_tree:-unknown}, build id ${radv_build_id:-the revision}, sha256 $radv_sha"
    echo "compiler: $compiler"
    echo "preset: $preset"
} > "$identity_text.body"
digest=$(sha256sum "$identity_text.body" | cut -c1-16)
# In place only after the link (below): a failed build leaves no identity that names it.
rm -f "$identity_text"
{ echo "identity: $digest"; cat "$identity_text.body"; } > "$identity_text.new"
rm -f "$identity_text.body"
header="$work/ps5-generated/cemu_ps5_identity.h"
cat > "$header.new" <<EOF
// generated by ps5/tools/build.sh; see build-identity.txt
#define CEMU_PS5_VERSION "$version"
#define CEMU_PS5_BUILD_IDENTITY "$digest"
#define CEMU_PS5_SOURCE_REVISION "${revision:0:12}"
#define CEMU_PS5_SOURCE_DIRTY $dirty
#define CEMU_PS5_IS_RELEASE $is_release
#define CEMU_PS5_BUILD_DATE "$build_date"
#define CEMU_PS5_CEMU_REVISION "$(pin CEMU_UPSTREAM | cut -c1-8)"
#define CEMU_PS5_PIN_SDK "$(cut -c1-7 "$sdk/.ps5-sdk-revision")"
#define CEMU_PS5_PIN_VULKAN "${vulkan_tree:0:12}"
#define CEMU_PS5_PIN_MESA "${radv_tree:0:12}"
#define CEMU_PS5_RADV_SHA256 "${radv_sha:0:16}"
EOF
# Rewritten only when it changes: the build does not recompile App.cpp for nothing.
if cmp -s "$header.new" "$header"; then rm -f "$header.new"; else mv "$header.new" "$header"; fi
echo "    identity $digest"

echo "==> [build] CMake ($preset)"
cmake --preset "$preset" > "$work.configure.log" 2>&1 || { tail -30 "$work.configure.log" >&2; exit 1; }
cmake --build --preset "$preset" -j "$(nproc)"

echo "==> [build] link"
bash "$ps5/tools/link-title.sh" "$work"
mv "$identity_text.new" "$identity_text"
echo "==> [build] sandbox elevator"
# The helper the title sends to leave its sandbox for USB drives (ps5/elevation). It is packaged
# beside eboot.bin; without it the title stays in its sandbox (shares and the console's storage
# still work). Built for this title's ID.
bash "$ps5/tools/build-elevator.sh" "$work/sandbox-elevator.elf"
echo "==> [build] write helper"
# The helper that writes the shader caches in a process of its own (ps5/broker); without it, or without a
# payload loader, the title writes them itself.
bash "$ps5/tools/build-broker.sh" "$work/write-helper.elf"
echo "==> [build] title folder"
bash "$ps5/tools/package.sh" "$work"
