#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - is this machine ready to build the title? Checks only: it changes nothing, and says
# what to do for each thing missing.
#
#   ps5/tools/bootstrap.sh
#
# The title is built beside three checkouts:
#   ../PS5_PayloadSDK   the payload SDK fork with the platform layer (deps.lock PS5_PAYLOAD_SDK)
#   ../PS5_Vulkan       the link recipe, ps5-native-tool, libc.prx: at the tree ps5/patches/PS5_Vulkan
#                       gives on its BASE (EXPECTED_TREE), whatever the commit
#   ../PS5_Mesa         the Mesa fork the RADV archive is built from: it needs ps5/patches/PS5_Mesa's
#                       BASE (GitHub's PS5_Mesa has it); ps5/tools/build-radv.sh applies the series
# Commits are compared by tree: the series give the same trees on every machine, not the same ids.
set -uo pipefail

ps5=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
root=$(dirname "$ps5")
lock="$ps5/deps.lock"
pin() { sed -n "s/^$1=\([^ #]*\).*/\1/p" "$lock" | head -1; }
missing=0
ok() { printf '  ok       %s\n' "$*"; }
need() { printf '  MISSING  %s\n' "$*"; missing=$((missing + 1)); }

echo "==> host tools"
for tool in git cmake ninja python3 clang ld.lld curl tar sha256sum; do
    if command -v "$tool" > /dev/null; then ok "$tool ($(command -v "$tool"))"; else need "$tool (install it)"; fi
done
if command -v clang > /dev/null; then
    builtins="$(clang --print-resource-dir)/lib/linux/libclang_rt.builtins-x86_64.a"
    [[ -f $builtins ]] && ok "compiler-rt builtins" ||
        need "compiler-rt builtins $builtins (apt-get install libclang-rt-$(clang -dumpversion | cut -d. -f1)-dev)"
fi
if command -v ld.lld > /dev/null; then
    lld_major=$(ld.lld --version | sed -n 's/.*LLD \([0-9]*\).*/\1/p' | head -1)
    ok "LLD $lld_major (18 links the title with --no-dynamic-linker; newer reads -z nodynamic-undefined-weak too)"
fi
python3 -c 'import PIL' 2> /dev/null && ok "Pillow (the placeholder icon)" ||
    need "Pillow (python3-pil), for the placeholder icon0.png"

echo "==> this tree"
for sub in imgui ZArchive Vulkan-Headers; do
    [[ -n $(ls -A "$root/dependencies/$sub" 2> /dev/null) ]] && ok "dependencies/$sub" ||
        need "dependencies/$sub (git submodule update --init dependencies/$sub)"
done

echo "==> the checkouts beside this tree"
check_commit() {
    local name=$1 dir=$2 commit=$3
    if [[ ! -d $dir/.git ]]; then
        need "$name: no checkout at $dir"
    elif git -C "$dir" cat-file -e "$commit^{commit}" 2> /dev/null; then
        local branches
        branches=$(git -C "$dir" branch --contains "$commit" --format='%(refname:short)' 2> /dev/null | tr '\n' ' ')
        ok "$name has ${commit:0:12} (branches: ${branches:-none})"
    else
        need "$name does not have ${commit:0:12} (deps.lock); fetch it into $dir"
    fi
}
check_commit PS5_PayloadSDK "${PS5_PAYLOAD_SDK_FORK:-$root/../PS5_PayloadSDK}" "$(pin PS5_PAYLOAD_SDK)"
vulkan=${PS5_VULKAN_DIR:-$root/../PS5_Vulkan}
vulkan_expected=$(<"$ps5/patches/PS5_Vulkan/EXPECTED_TREE")
mesa_expected=$(<"$ps5/patches/PS5_Mesa/EXPECTED_TREE")
if [[ ! -d $vulkan/.git && ! -f $vulkan/.git ]]; then
    need "PS5_Vulkan: no checkout at $vulkan (git clone $(pin PS5_VULKAN_URL); then the series, below)"
elif [[ $(git -C "$vulkan" rev-parse HEAD^{tree} 2> /dev/null) == "$vulkan_expected" ]]; then
    ok "PS5_Vulkan at the series' tree ${vulkan_expected:0:12} ($(git -C "$vulkan" rev-parse --short=12 HEAD))"
else
    need "PS5_Vulkan at the series' tree ${vulkan_expected:0:12} (it is at $(git -C "$vulkan" rev-parse --short=12 HEAD 2> /dev/null)): in $vulkan, git checkout -b cemu-ps5-series $(<"$ps5/patches/PS5_Vulkan/BASE" cut -c1-12) && git am $ps5/patches/PS5_Vulkan/*.patch"
fi
check_commit "PS5_Mesa (the series' BASE)" "${PS5_MESA_DIR:-$root/../PS5_Mesa}" "$(<"$ps5/patches/PS5_Mesa/BASE")"

echo "==> PS5_Vulkan's outputs"
[[ -x $vulkan/build/host/ps5-native-tool ]] && ok "ps5-native-tool" ||
    need "ps5-native-tool (PS5_Vulkan: tools/build.sh builds build/host/ps5-native-tool)"
[[ -f $vulkan/runtime/libc.prx ]] && ok "runtime/libc.prx" || need "runtime/libc.prx (PS5_Vulkan: tools/rebuild-libc.sh)"
# The archive ps5/tools/build-radv.sh release made, else PS5_Vulkan's own (as link-title.sh takes it).
provenance="$root/.deps/radv-release/PROVENANCE.txt"
[[ -f $provenance ]] || provenance="$vulkan/.deps/native/radv-release/PROVENANCE.txt"
archive_tree=$(sed -n 's/^tree: //p' "$provenance" 2> /dev/null | head -1)
archive_build_id=$(sed -n 's/^build id: //p' "$provenance" 2> /dev/null | head -1)
if [[ $archive_tree == "$mesa_expected" && $archive_build_id == "$mesa_expected$vulkan_expected" ]]; then
    ok "RADV release archive (PS5_Mesa tree ${archive_tree:0:12}, build id from the trees; $provenance)"
elif [[ $archive_tree == "$mesa_expected" ]]; then
    ok "RADV release archive (PS5_Mesa tree ${archive_tree:0:12}); its build id is not the trees' yet, which a release needs (ps5/tools/build-radv.sh release)"
else
    need "RADV release archive of PS5_Mesa tree ${mesa_expected:0:12} (found: ${archive_tree:-none}; ps5/tools/build-radv.sh release)"
fi

if ((missing > 0)); then
    echo "==> $missing thing(s) missing"
    exit 1
fi
echo "==> ready: ps5/tools/build.sh"
