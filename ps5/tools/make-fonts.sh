#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - the interface's font files (ps5/resources/fonts): M PLUS 1 from its upstream (deps.lock
# MPLUS_URL / MPLUS_COMMIT; SIL OFL 1.1, ps5/notices/texts/MPLUS-OFL.txt).
#
#   ps5/tools/make-fonts.sh [MPLUS_CHECKOUT]
#
# Upstream's own static files, cut with fontTools (pip install fonttools) to the characters the interface
# bakes (Fonts.cpp kRanges); the outlines are unchanged. The files are committed; run this after the pin
# moves. SOURCE_DATE_EPOCH is the pinned commit's time, so the files' "modified" stamp, and with it the
# output, is the same on every run (same input, same fontTools release).
set -euo pipefail

ps5=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
lock="$ps5/deps.lock"
pin() { sed -n "s/^$1=\([^ #]*\).*/\1/p" "$lock" | head -1; }
commit=$(pin MPLUS_COMMIT)
out="$ps5/resources/fonts"

checkout=${1:-}
if [[ -z $checkout ]]; then
    checkout=$(mktemp -d)
    trap 'rm -rf "$checkout"' EXIT
    git -C "$checkout" init -q
    git -C "$checkout" fetch -q --depth 1 --filter=blob:none "$(pin MPLUS_URL)" "$commit"
    git -C "$checkout" sparse-checkout set --no-cone /OFL.txt '/fonts/MPLUS1/ttf/*'
    git -C "$checkout" checkout -q FETCH_HEAD
fi
[[ $(git -C "$checkout" rev-parse HEAD) == "$commit" ]] || { echo "make-fonts.sh: $checkout is not at $commit" >&2; exit 2; }
command -v fonttools > /dev/null || { echo "make-fonts.sh: fonttools is not installed (pip install fonttools)" >&2; exit 2; }

export SOURCE_DATE_EPOCH=$(git -C "$checkout" log -1 --format=%ct)
mkdir -p "$out"
for weight in Regular Medium Bold; do
    fonttools subset "$checkout/fonts/MPLUS1/ttf/MPLUS1-$weight.ttf" --unicodes=U+0020-017F,U+2000-209F,U+20A0-20CF,U+2100-214F \
        --name-IDs='*' --no-hinting --layout-features= --output-file="$out/MPLUS1-$weight.ttf"
done
cp "$checkout/OFL.txt" "$ps5/notices/texts/MPLUS-OFL.txt"
(cd "$out" && sha256sum MPLUS1-*.ttf)
