#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - the driver the title links: RADV from PS5_Mesa, built by PS5_Vulkan, both from the
# series in ps5/patches (ARCHITECTURE.md 3; ROADMAP.md M3).
#
#   ps5/tools/build-radv.sh [check|release]
#
#   check    (the default) applies each series to its base in throwaway worktrees (git am) and
#            checks the tree against the folder's EXPECTED_TREE; then that a checkout holding
#            deps.lock's PS5_MESA or PS5_VULKAN commit has that tree there, and says whether the
#            PS5_Vulkan checkout link-title.sh uses has it.
#   release  the check, then the release archive, built from the series' own commits: PS5_Vulkan's
#            tools/build-radv.sh release in a worktree of PS5_Vulkan at the series' commit
#            (.deps/work/stack/PS5_Vulkan-build, kept for the next build), with PS5_Mesa at the
#            series' commit. Commits are compared by tree, never by id: the series gives the same
#            trees on every machine. The build id (RADV's shader cache key) is ps5/patches/
#            SHADER_BUILD_ID, the same wherever the archive is built. The archive, its headers and
#            PROVENANCE.txt are copied to .deps/radv-release, where link-title.sh takes them.
#
# Checkouts: ../PS5_Mesa, ../PS5_Vulkan and ../PS5_PayloadSDK (PS5_MESA_DIR, PS5_VULKAN_DIR,
# PS5_PAYLOAD_SDK_FORK). One that is missing is cloned from deps.lock's URL into .deps/work/stack.
# Nothing is committed to, pushed from or fetched into the checkouts' branches; the throwaway
# worktrees are removed at the end.
set -euo pipefail

ps5=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
root=$(dirname "$ps5")
mode=${1:-check}
lock="$ps5/deps.lock"
pin() { sed -n "s/^$1=\([^ #]*\).*/\1/p" "$lock" | head -1; }
case $mode in check|release) ;; *) echo "usage: ps5/tools/build-radv.sh [check|release]" >&2; exit 2 ;; esac

work="$root/.deps/work/stack"
mkdir -p "$work"
mesa_expected=$(<"$ps5/patches/PS5_Mesa/EXPECTED_TREE")
vulkan_expected=$(<"$ps5/patches/PS5_Vulkan/EXPECTED_TREE")
# deps.lock repeats the bases and trees (the notices name them): the same as the folders'.
for name in MESA:PS5_Mesa VULKAN:PS5_Vulkan; do
    key=${name%%:*} folder="$ps5/patches/${name#*:}"
    if [[ $(pin "PS5_${key}_BASE") != "$(<"$folder/BASE")" || $(pin "PS5_${key}_TREE") != "$(<"$folder/EXPECTED_TREE")" ]]; then
        echo "build-radv.sh: deps.lock PS5_${key}_BASE/PS5_${key}_TREE are not $folder's BASE/EXPECTED_TREE" >&2
        exit 1
    fi
done

# The checkout of a repository: the one given, or a clone of deps.lock's URL.
checkout() {
    local name=$1 dir=$2 url=$3
    if [[ -d $dir/.git || -f $dir/.git ]]; then
        (cd -- "$dir" && pwd)
        return
    fi
    if [[ ! -d $work/$name/.git ]]; then
        echo "==> [radv] cloning $url (no $dir)" >&2
        git clone -q "$url" "$work/$name" >&2
    fi
    echo "$work/$name"
}

mesa=$(checkout PS5_Mesa "${PS5_MESA_DIR:-$root/../PS5_Mesa}" "$(pin PS5_MESA_URL)")
vulkan=$(checkout PS5_Vulkan "${PS5_VULKAN_DIR:-$root/../PS5_Vulkan}" "$(pin PS5_VULKAN_URL)")

# Applies folder's series to its BASE in a detached worktree of repo; prints the result commit.
apply_series() {
    local repo=$1 folder=$2 name=$3
    local base expected tree tree_dir
    base=$(<"$folder/BASE")
    expected=$(<"$folder/EXPECTED_TREE")
    tree_dir="$work/$name-series"
    git -C "$repo" worktree remove --force "$tree_dir" > /dev/null 2>&1 || rm -rf "$tree_dir"
    git -C "$repo" worktree prune
    git -C "$repo" cat-file -e "$base^{commit}" 2>/dev/null ||
        { echo "build-radv.sh: $repo does not have $name's BASE $base (fetch it from GitHub's main)" >&2; return 1; }
    git -C "$repo" worktree add -q --detach "$tree_dir" "$base" >&2
    # Fixed committer and dates: the result's commit is the same on every machine (its tree is
    # what is checked).
    GIT_COMMITTER_NAME=Press5elect GIT_COMMITTER_EMAIL=noreply@users.noreply.github.com \
        git -C "$tree_dir" -c core.autocrlf=false am -q --keep-cr --whitespace=nowarn --committer-date-is-author-date "$folder"/*.patch >&2 ||
        { echo "build-radv.sh: $name's series does not apply to $base" >&2; return 1; }
    tree=$(git -C "$tree_dir" rev-parse HEAD^{tree})
    if [[ $tree != "$expected" ]]; then
        echo "build-radv.sh: $name's series gives tree $tree, EXPECTED_TREE is $expected" >&2
        return 1
    fi
    echo "==> [radv] $name: $(ls "$folder"/*.patch | wc -l) patches on ${base:0:12} give tree ${tree:0:12} (EXPECTED_TREE), commit $(git -C "$tree_dir" rev-parse --short=12 HEAD)" >&2
    git -C "$tree_dir" rev-parse HEAD
}

cleanup() {
    git -C "$mesa" worktree remove --force "$work/PS5_Mesa-series" > /dev/null 2>&1 || true
    git -C "$vulkan" worktree remove --force "$work/PS5_Vulkan-series" > /dev/null 2>&1 || true
}
trap cleanup EXIT

mesa_series=$(apply_series "$mesa" "$ps5/patches/PS5_Mesa" PS5_Mesa)
vulkan_series=$(apply_series "$vulkan" "$ps5/patches/PS5_Vulkan" PS5_Vulkan)

# deps.lock's commits, where a checkout has them: the series' trees.
check_pin() {
    local repo=$1 name=$2 expected=$3 commit
    commit=$(pin "$name")
    if git -C "$repo" cat-file -e "$commit^{commit}" 2>/dev/null; then
        if [[ $(git -C "$repo" rev-parse "$commit^{tree}") != "$expected" ]]; then
            echo "build-radv.sh: $name ${commit:0:12} (deps.lock) in $repo is not the series' tree ${expected:0:12}" >&2
            return 1
        fi
        echo "==> [radv] $name ${commit:0:12} (deps.lock) has the series' tree"
    else
        echo "==> [radv] $repo has no ${commit:0:12} ($name, deps.lock): the series' trees are what is checked"
    fi
}
check_pin "$mesa" PS5_MESA "$mesa_expected"
check_pin "$vulkan" PS5_VULKAN "$vulkan_expected"

# The build id. With a new one a player's games compile all their pipelines again, so it stays for as long as the
# sources the shaders come out of stay the same: ps5/patches/SHADER_SOURCES is their checksum. That is both trees
# without how the driver submits and waits (three of the winsys' files) and places memory (a fourth), and without PS5_Vulkan's pin of the Mesa commit.
build_id=$(<"$ps5/patches/SHADER_BUILD_ID")
shader_sources() {
    local mesa_tree=$1 vulkan_tree=$2 winsys=src/amd/vulkan/winsys/ps5
    {
        git -C "$mesa" ls-tree -r "$mesa_tree" |
            grep -v -e "$winsys/radv_ps5_winsys.c\$" -e "$winsys/radv_ps5_sync.c\$" -e "$winsys/radv_ps5_cs.c\$" -e "$winsys/radv_ps5_platform.c\$"
        # radv_ps5_winsys.c also describes the GPU to the compiler, from this heading on
        git -C "$mesa" show "$mesa_tree:$winsys/radv_ps5_winsys.c" | sed -n '/^\/\* -* the GPU itself/,$p' | grep .
        git -C "$vulkan" ls-tree -r "$vulkan_tree" | grep -v 'tools/build-radv.sh$'
        git -C "$vulkan" show "$vulkan_tree:tools/build-radv.sh" | grep -v '^mesa_revision='
    } | sha256sum | cut -d' ' -f1
}
sources=$(shader_sources "$mesa_expected" "$vulkan_expected")
if [[ $sources != "$(<"$ps5/patches/SHADER_SOURCES")" ]]; then
    echo "build-radv.sh: the sources the shaders come out of are not those of ps5/patches/SHADER_SOURCES. A new driver gets" >&2
    echo "    a new shader cache key. In ps5/patches/SHADER_BUILD_ID: $mesa_expected$vulkan_expected" >&2
    echo "    and in ps5/patches/SHADER_SOURCES: $sources" >&2
    exit 1
fi
[[ $build_id == "$mesa_expected$vulkan_expected" ]] ||
    echo "==> [radv] the shaders' sources are those of the shader cache key ${build_id:0:12}: it stays"

# The PS5_Vulkan checkout link-title.sh uses (the link recipe, ps5-native-tool, libc.prx).
if [[ $(git -C "$vulkan" rev-parse HEAD^{tree}) == "$vulkan_expected" ]]; then
    echo "==> [radv] $vulkan is at the series' tree (link-title.sh takes it)"
else
    echo "==> [radv] note: $vulkan is at $(git -C "$vulkan" rev-parse --short=12 HEAD), not the series' tree ${vulkan_expected:0:12};"
    echo "    link-title.sh needs one that is: git am ps5/patches/PS5_Vulkan/*.patch on BASE there, or PS5_VULKAN_DIR"
fi
[[ $mode == check ]] && { echo "==> [radv] check passed"; exit 0; }

# The build: PS5_Vulkan's own script, in a worktree of PS5_Vulkan at the series' commit.
build="$work/PS5_Vulkan-build"
if [[ -e $build/.git ]] && git -C "$build" rev-parse HEAD > /dev/null 2>&1; then
    if [[ -n $(git -C "$build" status --porcelain) ]]; then
        echo "build-radv.sh: $build has uncommitted changes; the release archive is built from a clean series tree" >&2
        git -C "$build" status --short >&2
        exit 1
    fi
    if [[ $(git -C "$build" rev-parse HEAD^{tree}) != "$vulkan_expected" ]]; then
        echo "==> [radv] $build moves to the series' commit ${vulkan_series:0:12}"
        git -C "$build" checkout -q --detach "$vulkan_series"
    fi
else
    rm -rf "$build"
    git -C "$vulkan" worktree prune
    git -C "$vulkan" worktree add -q --detach "$build" "$vulkan_series"
fi
if [[ -n $(git -C "$build" status --porcelain) || $(git -C "$build" rev-parse HEAD^{tree}) != "$vulkan_expected" ]]; then
    echo "build-radv.sh: $build is not the clean series tree ${vulkan_expected:0:12}" >&2
    exit 1
fi

# PS5_Vulkan's own SDK pin, from the payload SDK fork (a clone of deps.lock's URL when there is none).
sdk_fork=$(checkout PS5_PayloadSDK "${PS5_PAYLOAD_SDK_FORK:-$root/../PS5_PayloadSDK}" "$(pin PS5_PAYLOAD_SDK_URL)")
(cd "$build" && PS5_PAYLOAD_SDK_FORK="$sdk_fork" bash tools/setup-native-dependencies.sh > /dev/null)

echo "==> [radv] building RADV (release) from PS5_Mesa ${mesa_series:0:12} (tree ${mesa_expected:0:12}) in $build; build id ${build_id:0:12}..."
PS5_MESA_FORK="$mesa" PS5_MESA_REVISION="$mesa_series" PS5_RADV_BUILD_ID="$build_id" bash "$build/tools/build-radv.sh" release

out="$root/.deps/radv-release"
rm -rf "$out.new"
cp -a "$build/.deps/native/radv-release" "$out.new"
rm -rf "$out"
mv "$out.new" "$out"
provenance="$out/PROVENANCE.txt"
for line in "tree: $mesa_expected" "build id: $build_id" "ps5-vulkan tree: $vulkan_expected"; do
    grep -qx "$line" "$provenance" || { echo "build-radv.sh: $provenance has no \"$line\"" >&2; exit 1; }
done
echo "==> [radv] $out: $(grep '^archive sha256' "$provenance")"
