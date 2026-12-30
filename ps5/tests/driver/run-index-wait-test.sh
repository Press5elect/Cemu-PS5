#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - what stands between the compute passes of a geometry shader and the draw of their indices, read from the
# driver's own command stream; and that such a pipeline comes back from the driver's shader cache, in a process of its own,
# and draws with the same commands: run-index-wait-test.sh WORK [MESA_REVISION]
# Builds ../PS5_Mesa (PS5_MESA_DIR) for this machine, on a GPU that does nothing (Mesa's drm shim, a Navi 21 told that it has no
# legacy geometry shaders, as the console's), about four minutes the first time. Takes CLC_BIN, build-radv.sh's folder of
# mesa_clc and vtn_bindgen2, and a libdrm new enough for Mesa (PKG_CONFIG_PATH).
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
root=$(cd -- "$here/../../.." && pwd)
work=${1:?usage: run-index-wait-test.sh WORK [MESA_REVISION]}
revision=${2:-HEAD}
mesa=${PS5_MESA_DIR:-$root/../PS5_Mesa}
clc=${CLC_BIN:-$root/.deps/work/stack/PS5_Vulkan-build/.deps/work/radv-clc-bin}
if [[ ! -d $mesa/src || ! -x $clc/mesa_clc ]] || ! command -v glslangValidator meson ninja > /dev/null; then
    echo "index wait: skipped (needs $mesa, $clc, glslangValidator, meson and ninja)"
    exit 0
fi
if ! pkg-config --atleast-version=2.4.133 libdrm_amdgpu; then
    echo "index wait: skipped (Mesa wants libdrm 2.4.133 or newer; PKG_CONFIG_PATH has none)"
    exit 0
fi
mkdir -p "$work"
work=$(cd -- "$work" && pwd)
tree=$(git -C "$mesa" rev-parse "$revision^{tree}")
if [[ ! -f $work/tree || $(<"$work/tree") != "$tree" ]]; then
    rm -f "$work/tree"
    mkdir -p "$work/new"
    git -C "$mesa" archive "$revision" | tar x -C "$work/new"
    # the console's path in a driver for Linux's kernel interface
    python3 - "$work/new" <<'PY'
import sys
def change(name, pairs):
    path = f"{sys.argv[1]}/{name}"
    text = open(path).read()
    for old, new in pairs:
        assert old in text, (name, old)
        text = text.replace(old, new, 1)
    open(path, "w").write(text)
change("src/amd/vulkan/meson.build", [("if with_radv_ps5\n  # poly's bindings", "if true\n  # poly's bindings")])
change("meson.build", [("with poly.\n  with_radv_ps5,", "with poly.\n  true,"), ("with_panfrost_vk, with_radv_ps5,", "with_panfrost_vk, true,")])
change("src/amd/vulkan/radv_device.c", [(".no_legacy_gs = pdev->use_ngg && !pdev->info.has_legacy_gs,", ".no_legacy_gs = true,")])
change("src/amd/vulkan/radv_physical_device.c", [('#include "git_sha1.h"\n', '#ifndef PS5_CRUMB\n#define PS5_CRUMB(text) ((void)0)\n#endif\n#include "git_sha1.h"\n')])
PY
    mkdir -p "$work/src"
    rsync -rlc --delete "$work/new/" "$work/src/"
    rm -rf "$work/new"
    printf "[binaries]\nmesa_clc='%s'\nvtn_bindgen2='%s'\n" "$clc/mesa_clc" "$clc/vtn_bindgen2" > "$work/native.ini"
    if [[ ! -f $work/b/build.ninja ]]; then
        meson setup "$work/b" "$work/src" --native-file "$work/native.ini" --buildtype release -Dvulkan-drivers=amd -Dtools=drm-shim \
            -Dgallium-drivers= -Dplatforms= -Dvideo-codecs= -Dopengl=false -Dgles1=disabled -Dgles2=disabled -Degl=disabled -Dglx=disabled \
            -Dgbm=disabled -Dllvm=disabled -Dlibunwind=disabled -Dvalgrind=disabled -Dmesa-clc=system -Dprecomp-compiler=system > "$work/setup.log" 2>&1 ||
            { tail -5 "$work/setup.log" >&2; exit 1; }
    fi
    ninja -C "$work/b" src/amd/vulkan/libvulkan_radeon.so src/amd/drm-shim/libamdgpu_noop_drm_shim.so > "$work/build.log" 2>&1 ||
        { grep -A6 "FAILED" "$work/build.log" | cut -c1-400 | head -20 >&2; exit 1; }
    echo "$tree" > "$work/tree"
fi
for stage in vert geom frag; do
    glslangValidator -V "$here/index_wait.$stage" -o "$work/$stage.spv" > /dev/null
done
gcc -std=gnu11 -g -Wall -I"$mesa/include" "$here/index_wait_test.c" -o "$work/index_wait_test" -l:libvulkan.so.1
printf '{"file_format_version":"1.0.1","ICD":{"api_version":"1.4.354","library_path":"%s"}}' "$work/b/src/amd/vulkan/libvulkan_radeon.so" > "$work/icd.json"
# program NAME KIND DEBUG [store|stored]: its output is NAME.txt
program() {
    LD_PRELOAD=$work/b/src/amd/drm-shim/libamdgpu_noop_drm_shim.so AMDGPU_GPU_ID=navi21 VK_ICD_FILENAMES=$work/icd.json VK_DRIVER_FILES=$work/icd.json \
        RADV_PS5_GS_COMPUTE=1 RADV_DEBUG=$3 MESA_SHADER_CACHE_DIR=$work/cache timeout 60 \
        "$work/index_wait_test" "$2" "$work/vert.spv" "$work/geom.spv" "$work/frag.spv" "${@:4}" > "$work/$1.txt" 2>&1 ||
        { echo "index wait: $1: the test program FAILED"; tail -3 "$work/$1.txt"; exit 1; }
}
dumps=()
rm -rf "$work/cache"
mkdir "$work/cache"
for kind in direct list restart indirect; do
    program "$kind" "$kind" nocache,dumpibs
    program "$kind-store" "$kind" "" store
    program "$kind-stored" "$kind" dumpibs stored
    cmp <(grep -v "^radv" "$work/$kind.txt") <(grep -v "^radv" "$work/$kind-stored.txt") ||
        { echo "index wait: $kind: FAILED: a stored pipeline draws with other commands than a new one"; exit 1; }
    dumps+=("$work/$kind.txt" "$work/$kind-stored.txt")
done
python3 -B "$here/check-index-wait.py" "${dumps[@]}"
