#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - build and run the launcher's PC preview (preview.cpp).
#
#   ps5/tests/ui-preview/run-preview.sh WORK_FOLDER [shots|dark|themes|bench|all] [WIDTHxHEIGHT]
#
# Host needs: a C++20 compiler, libpng, zlib, pugixml (Debian/Ubuntu: libpng-dev zlib1g-dev
# libpugixml-dev), Python 3 with Pillow (the test titles). Writes into WORK_FOLDER:
#   titles/      the made-up test titles (make-test-titles.py)
#   resources/   laid out as the title folder's: fonts/ (ps5/resources/fonts), ui/cemu-banner.png
#                and ui/cemu-button.png (ps5/art, unchanged)
#   shots/       one PNG a screen in the default theme, White ("shots"; the default)
#   shots-NAME/  the same in another theme: dark ("dark": it and shots/), or every one ("themes")
#   shots*.log   what each run checked
# "bench": a frame's cost and the heap allocations of a steady state (it fails if there are any).
set -euo pipefail

here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
ps5=$(cd -- "$here/../.." && pwd)
root=$(dirname "$ps5")
work=${1:?usage: run-preview.sh WORK_FOLDER [shots|dark|themes|bench|all] [WxH]}
what=${2:-shots}
size=${3:-1920x1080}
mkdir -p "$work/obj" "$work/shots" "$work/resources/ui" "$work/resources/fonts" "$work/resources/sharedFonts"
work=$(cd -- "$work" && pwd)

[[ $work/titles -nt $here/make-test-titles.py ]] || { rm -rf "$work/titles"; python3 "$here/make-test-titles.py" "$work/titles" 30; }
cp "$ps5/resources/fonts/"*.ttf "$work/resources/fonts/"
cp "$root/bin/resources/sharedFonts/CafeStd.ttf" "$work/resources/sharedFonts/" # Cemu's stand-in: the names' other characters
cp "$ps5/art/cemu-banner.png" "$work/resources/ui/cemu-banner.png"
cp "$ps5/art/cemu-button.png" "$work/resources/ui/cemu-button.png"
# The in-game menu's pictures draw it over the graphics test's 3D reference picture (preview only).
cp "$ps5/tests/guest/expected/gfx-3d.png" "$work/resources/ui/game-picture.png"

ui="$root/src/platform/ps5/ui"
imgui="$root/dependencies/imgui"
sources=("$here/preview.cpp" "$here/DirectoryLibrary.cpp" "$root/src/resource/CafeDefaultFont.cpp"
    "$imgui/imgui.cpp" "$imgui/imgui_draw.cpp" "$imgui/imgui_tables.cpp" "$imgui/imgui_widgets.cpp")
for source in "$ui"/*.cpp "$ps5/third_party/qrcodegen/qrcodegen.cpp"; do
    [[ $(basename "$source") == PadHubPS5.cpp ]] && continue # the console's pad hub
    sources+=("$source")
done
cxx=${CXX:-clang++}
flags=(-std=c++20 -O2 -g -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers
    "-DImTextureID=void*" # as Cemu builds Dear ImGui (src/imgui/CMakeLists.txt)
    -I "$root/src/platform/ps5" -I "$imgui" -I "$here" -I "$ps5/third_party/qrcodegen" $(pkg-config --cflags libpng pugixml))
objects=()
for source in "${sources[@]}"; do
    object="$work/obj/$(basename "$source").o"
    objects+=("$object")
    extra=()
    # Cemu's embedded font uses Cemu's integer type names.
    [[ $(basename "$source") == CafeDefaultFont.cpp ]] && extra=(-include cstdint -include cstdlib -Duint8=uint8_t -Dsint32=int32_t -w)
    [[ $source == "$imgui"/* ]] && extra=(-w)
    if [[ ! -f $object || $source -nt $object || -n $(find "$ui" "$here" -name '*.h' -newer "$object" -print -quit) ]]; then
        "$cxx" "${flags[@]}" "${extra[@]}" -c "$source" -o "$object" &
    fi
done
wait
"$cxx" "${objects[@]}" $(pkg-config --libs libpng pugixml) -lz -pthread -o "$work/preview"

status=0
# every screen in the themes named, side by side; the default theme's go into shots/
screens() {
    local pids=() theme folder
    for theme in "$@"; do
        folder="$work/shots"
        [[ $theme == white ]] || folder="$work/shots-$theme"
        mkdir -p "$folder"
        {
            "$work/preview" shots "$work/resources" "$work/titles" "$folder" "$size" "$theme" || exit $?
            "$work/preview" shots "$work/resources" "$work/titles" "$folder" "$size" "$theme" home
        } > "$folder.log" 2>&1 &
        pids+=($!)
    done
    for pid in "${pids[@]}"; do wait "$pid" || status=$?; done
    for theme in "$@"; do
        folder="$work/shots"
        [[ $theme == white ]] || folder="$work/shots-$theme"
        grep -v '^wrote ' "$folder.log" || true
    done
}
others=(blue green orange red pink purple)
[[ $what != shots ]] || screens white
[[ $what != dark ]] || screens white dark
if [[ $what == themes || $what == all ]]; then
    screens white dark
    screens "${others[@]:0:3}"
    screens "${others[@]:3}"
fi
if [[ $what == bench || $what == all ]]; then
    TMPDIR="$work" "$work/preview" bench "$work/resources" "$work/titles" || status=$?
fi
exit $status
