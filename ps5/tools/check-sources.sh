#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - before a build: is every pin in ps5/deps.lock the newest that should be taken?
#
#   ps5/tools/check-sources.sh            report; exit 1 when a pin is behind
#   ps5/tools/check-sources.sh --warn     report only (exit 0)
#
# Each pin is compared with what it follows (git ls-remote and the checkouts beside this
# repository; nothing is cloned or changed):
#
#   Cemu             main (Cemu's builds are nightly: a pin behind main is behind)
#   its submodules   the revisions Cemu's pinned tree names (dependencies/*), not their newest
#   PS5_PayloadSDK   the fork's newest commit (the checkout beside this repository, then GitHub)
#   PS5_Vulkan       the checkout's tree against ps5/patches/PS5_Vulkan's EXPECTED_TREE; main on
#                    GitHub for PS5_VULKAN_MAIN
#   PS5_Mesa         main on GitHub for PS5_MESA_MAIN; the RADV archive's tree against
#                    ps5/patches/PS5_Mesa's EXPECTED_TREE
#   template         PS5_VulkanTemplate's newest commit
#   libraries        each git library's newest release tag (no pre-releases); zlib is held at the
#                    release inside the RADV archive (deps.lock says why)
# The tarball libraries (Boost, OpenSSL, curl) are shown, not checked.
#
# Crux2's ps5/tools/check-sources.sh (Press5elect), for Cemu's sources. A source that cannot be
# reached is said so and does not count as behind.
set -uo pipefail

ps5=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
root=$(dirname "$ps5")
lock="$ps5/deps.lock"
warn=false
[[ ${1:-} == --warn ]] && warn=true
behind=0

pin() { sed -n "s/^$1=\([^ #]*\).*/\1/p" "$lock" | head -1; }
head_of() { timeout 60 git ls-remote "$1" "${2:-HEAD}" 2> /dev/null | awk 'NR==1{print $1}'; }
newest_tag() {
    timeout 60 git ls-remote --tags --refs "$1" 2> /dev/null | awk '{sub("refs/tags/","",$2); print $2}' |
        grep -Ev -i '(rc|alpha|beta|pre|dev|snapshot|nightly|test)' | grep -E "${2:-.}" | sort -V | tail -1
}
report() {
    local name=$1 pinned=$2 want=$3 what=${4:-upstream}
    if [[ -z $pinned ]]; then
        printf '  ?       %-18s no pin found\n' "$name"
    elif [[ -z $want ]]; then
        printf '  offline %-18s %s could not be read\n' "$name" "$what"
    elif [[ $want == "$pinned" ]] || { [[ $want =~ ^[0-9a-f]{7,40}$ && $pinned =~ ^[0-9a-f]{7,40}$ ]] &&
        [[ $want == "$pinned"* || $pinned == "$want"* ]]; }; then
        # Tags compare exactly (v1.16 is behind v1.16.1); commit ids by prefix (a short id).
        printf '  current %-18s %s\n' "$name" "${pinned:0:12}"
    else
        printf '  BEHIND  %-18s pinned %s, %s %s\n' "$name" "${pinned:0:12}" "$what" "${want:0:12}"
        behind=$((behind + 1))
    fi
}
info() { printf '  info    %-18s %s\n' "$1" "$2"; }

echo "==> sources against what they follow"
report Cemu "$(pin CEMU_UPSTREAM)" "$(head_of "$(pin CEMU_UPSTREAM_URL)" refs/heads/main)" main
# imgui is ahead of the one Cemu names: it follows imgui's own newest release
report imgui "$(pin CEMU_SUB_IMGUI)" "$(git ls-remote --tags --refs --sort=v:refname https://github.com/ocornut/imgui.git 'v*' 2> /dev/null | grep -E '/v[0-9.]+[a-z]?$' | tail -1 | cut -f1)" "newest release"
for sub in ZARCHIVE:ZArchive VULKAN_HEADERS:Vulkan-Headers; do
    key=${sub%%:*} dir=${sub#*:}
    tree=$(git -C "$root" ls-tree "$(pin CEMU_UPSTREAM)" "dependencies/$dir" 2> /dev/null | awk '{print $3}')
    report "$dir" "$(pin "CEMU_SUB_$key")" "$tree" "Cemu's tree names"
done

sdk_fork=${PS5_PAYLOAD_SDK_DIR:-$root/../PS5_PayloadSDK}
sdk_head=$(git -C "$sdk_fork" rev-parse HEAD 2> /dev/null || head_of "$(pin PS5_PAYLOAD_SDK_URL)")
report PS5_PayloadSDK "$(pin PS5_PAYLOAD_SDK)" "$sdk_head" "the fork's newest"

vulkan=${PS5_VULKAN_DIR:-$root/../PS5_Vulkan}
# PS5_Vulkan and PS5_Mesa are compared by tree (ps5/patches/*/EXPECTED_TREE), not by commit id.
report "PS5_Vulkan tree" "$(<"$ps5/patches/PS5_Vulkan/EXPECTED_TREE")" "$(git -C "$vulkan" rev-parse HEAD^{tree} 2> /dev/null)" \
    "the checkout ($(git -C "$vulkan" branch --show-current 2> /dev/null || echo '?'))"
report "PS5_Vulkan main" "$(pin PS5_VULKAN_MAIN)" "$(head_of "$(pin PS5_VULKAN_URL)" refs/heads/main)" main
report "PS5_Mesa main" "$(pin PS5_MESA_MAIN)" "$(head_of "$(pin PS5_MESA_URL)" refs/heads/main)" main
report "template" "$(pin PS5_VULKAN_TEMPLATE)" "$(head_of "$(pin PS5_VULKAN_TEMPLATE_URL)")" newest
provenance="$root/.deps/radv-release/PROVENANCE.txt"
[[ -f $provenance ]] || provenance="$vulkan/.deps/native/radv-release/PROVENANCE.txt"
if [[ -f $provenance ]]; then
    report "RADV archive tree" "$(<"$ps5/patches/PS5_Mesa/EXPECTED_TREE")" "$(sed -n 's/^tree: //p' "$provenance" | head -1)" "the archive is"
fi

for library in ZSTD FMT PUGIXML GLM LIBPNG LIBJPEG_TURBO GLSLANG; do
    case $library in
        ZSTD | PUGIXML) filter='^v[0-9]+(\.[0-9]+)*$' ;;
        LIBJPEG_TURBO) filter='^[0-9]+\.[0-9]+\.[0-9]+$' ;; # not the betas, which end in 90 or more
        LIBPNG) filter='^v1\.6\.[0-9]+$' ;;        # libpng 1.6 (1.7 is not released)
        *) filter='^[0-9]+(\.[0-9]+)*$' ;;
    esac
    report "$library" "$(pin "${library}_TAG")" "$(newest_tag "$(pin "${library}_URL")" "$filter")" "newest release"
done
info ZLIB "$(pin ZLIB_TAG): held at the RADV archive's zlib (newest $(newest_tag "$(pin ZLIB_URL)"))"
# libsmb2 and libnfs are pinned at a master commit (nightly, newer than the newest release): report the
# master head, and name the newest release as info (deps.lock says why).
for library in LIBSMB2 LIBNFS; do
    report "$library" "$(pin "${library}_COMMIT")" "$(head_of "$(pin "${library}_URL")" "$(pin "${library}_BRANCH")")" "$(pin "${library}_BRANCH") head"
    info "$library tag" "newest release $(newest_tag "$(pin "${library}_URL")")"
done
report "M PLUS" "$(pin MPLUS_COMMIT)" "$(head_of "$(pin MPLUS_URL)")" "newest (no releases upstream)"
for library in BOOST OPENSSL CURL; do
    info "$library" "$(pin "${library}_VERSION") (tarball, sha256 pinned)"
done

if ((behind > 0)); then
    echo "==> $behind pin(s) behind"
    $warn || exit 1
fi
exit 0
