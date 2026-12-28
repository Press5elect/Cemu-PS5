#!/usr/bin/env bash
# Cemu-PS5 - the payload SDK this title builds with, at a pinned revision.
#
#   ps5/tools/setup-sdk.sh       install it into .deps/native/ps5-payload-sdk (once a revision); prints its path
#
# The SDK is the fork ../PS5_PayloadSDK (PS5_PAYLOAD_SDK_FORK overrides): the upstream release with
# the PS5 platform layer (libps5platform.a, include/ps5platform) installed over it. The pinned
# revision, with this port's patches on it (ps5/patches/PS5_PayloadSDK), is exported with git archive, so a build never depends on the fork's working tree, and the
# SDK directory records it (.ps5-sdk-revision), as PS5_VulkanTemplate and Crux2 pin theirs. RADV's
# archive, its link recipe and the packaging tools stay PS5_Vulkan's.
#
# Copyright (C) 2026 Mihawk (PS5_VulkanTemplate's ps5/tools/setup-sdk.sh, MIT)
# Copyright (C) 2026 Press5elect (the changes for Cemu-PS5)
# SPDX-License-Identifier: MIT
set -euo pipefail
root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." && pwd)
cache="$root/.deps/native"
sdk="$cache/ps5-payload-sdk"
sdk_fork="${PS5_PAYLOAD_SDK_FORK:-$root/../PS5_PayloadSDK}"
# The pin is ps5/deps.lock's (PS5_PAYLOAD_SDK). 88d6e41 (2026-11-17) is the fork's newest: a
# committed unit is filled before any thread can see it (ps5_vrange_commit), ps5_heap_trace, the
# heap's dlmalloc under names of its own; upstream release v0.45 under it.
sdk_revision=$(sed -n 's/^PS5_PAYLOAD_SDK=\([0-9a-f]\{40\}\).*/\1/p' "$root/ps5/deps.lock")
[[ -n $sdk_revision ]] || { echo "ps5/deps.lock names no PS5_PAYLOAD_SDK revision" >&2; exit 2; }

# The patches' digest is part of the stamp: a changed patch installs the SDK again.
patches=("$root"/ps5/patches/PS5_PayloadSDK/*.patch)
sdk_stamp="$sdk_revision+$(cat "${patches[@]}" | sha256sum | cut -c1-16)"

if [[ ! -f $sdk/.ps5-sdk-revision || $(<"$sdk/.ps5-sdk-revision") != "$sdk_stamp" ]]; then
    git -C "$sdk_fork" cat-file -e "$sdk_revision^{commit}" 2>/dev/null || {
        echo "the payload SDK fork at $sdk_fork does not have $sdk_revision (ps5/tools/bootstrap.sh fetches it)" >&2
        exit 2
    }
    mkdir -p "$cache"
    sdk_tree=$(mktemp -d)
    git -C "$sdk_fork" archive "$sdk_revision" | tar -x -C "$sdk_tree"
    for patch in "${patches[@]}"; do
        patch -d "$sdk_tree" -p1 --quiet --forward < "$patch" >&2 || { echo "setup-sdk.sh: ${patch##*/} does not apply" >&2; exit 2; }
    done
    rm -f -- "$sdk/.ps5-sdk-revision" # the SDK's installer keeps an install at the same revision
    bash "$sdk_tree/platform/tools/setup-sdk.sh" "$sdk" "$sdk_revision" "$cache" >&2
    # The start-up code of the two helpers (ps5/elevation, ps5/broker). The installer keeps the release's,
    # which ends a payload before main() on a firmware newer than 14.10; this one is the tree's source,
    # with patch 0004. (The title has its own start-up code.)
    make -s -C "$sdk_tree/crt" crt1.o >&2
    cmp -s "$sdk_tree/crt/crt1.o" "$sdk/target/lib/crt1.o" || install -m 0644 "$sdk_tree/crt/crt1.o" "$sdk/target/lib/crt1.o"
    printf '%s\n' "$sdk_stamp" > "$sdk/.ps5-sdk-revision"
    rm -rf -- "$sdk_tree"
fi
[[ -x $sdk/bin/prospero-lld && -d $sdk/target/include ]] || { echo "the pinned PS5 payload SDK is incomplete" >&2; exit 2; }
echo "$sdk"
