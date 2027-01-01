#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - the title folder dist/PPSA99250/ from a linked build.
#
#   ps5/tools/package.sh BUILD_DIR          (ps5/tools/build.sh runs it after link-title.sh)
#
# dist/PPSA99250/
#   eboot.bin                 the signed title (link-title.sh)
#   sce_sys/param.json        ps5/sce_sys/param.json, checked
#   sce_sys/icon0.png         ps5/sce_sys/icon0.png: the square logo
#                             (ps5/tools/make-logo-art.py); a placeholder only if the file is missing
#   sce_module/libc.prx       PS5_Vulkan's runtime/libc.prx, checked against its sha256 manifest
#   build-identity.txt        what the build is made of (build.sh)
#   symbols.txt               the program's function names, for Debug > CPU Profiler (link-title.sh)
#   resources/fonts/          the launcher's M PLUS 1 (ps5/resources/fonts, made by make-fonts.sh) and
#                             the DualSense's buttons (make-button-font.py)
#   resources/ui/cemu-banner.png     the wide logo (ps5/art): About, the splash
#   resources/ui/cemu-button.png     the square logo (ps5/art): Home
#   resources/sharedFonts/    Cemu's own stand-ins for the Wii U's shared fonts (bin/resources/sharedFonts:
#                             Noto Sans SC, KR, JP and TC Medium, OFL-1.1; never Nintendo's fonts), where
#                             CafeSystem's LoadSharedData looks when the MLC has none
#   resources/cacert.pem      Mozilla's certificate list (the certifi package's, MPL-2.0) for the
#                             graphic packs' download
#   resources/files.txt       every file of this folder (System Updates)
#   CHANGELOG.md              ps5/CHANGELOG.md, for What's New
#   gameProfiles/default/     Cemu's per-game profiles (bin/gameProfiles/default), lower-case names
#   LEGAL.txt, NOTICE.txt, licenses/   ps5/tools/stage-notices.py
# The release check (stage-notices.py --check) runs last; it fails a tree with uncommitted
# changes, which only stops the packaging with PS5_RELEASE=1.
set -euo pipefail

work=$(cd -- "${1:?usage: package.sh BUILD_DIR}" && pwd)
ps5=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
root=$(dirname "$ps5")
vulkan=$(cd -- "${PS5_VULKAN_DIR:-$root/../PS5_Vulkan}" && pwd)
tool="$vulkan/build/host/ps5-native-tool"
title_id=PPSA99250
app="$root/dist/$title_id"

for file in "$work/eboot.bin" "$work/build-identity.txt" "$ps5/sce_sys/param.json" "$tool" \
        "$vulkan/runtime/libc.prx" "$vulkan/runtime/libc.prx.sha256"; do
    [[ -f $file ]] || { echo "package.sh: missing $file" >&2; exit 2; }
done

# param.json: the keys the console reads, for this title.
python3 - "$ps5/sce_sys/param.json" "$title_id" "$(<"$ps5/VERSION")" <<'EOF'
import json, re, sys
param = json.load(open(sys.argv[1]))
title_id = sys.argv[2]
problems = []
for key in ("titleId", "contentId", "conceptId", "contentVersion", "applicationDrmType", "localizedParameters"):
    if key not in param:
        problems.append(f"no {key}")
if param.get("titleId") != title_id:
    problems.append(f"titleId is {param.get('titleId')}, not {title_id}")
if not re.fullmatch(r"[A-Z]{2}[0-9]{4}-" + title_id + r"_00-[A-Z0-9]{16}", param.get("contentId", "")):
    problems.append(f"contentId {param.get('contentId')} is not XXnnnn-{title_id}_00-<16 letters or digits>")
if param.get("conceptId") != title_id[4:]:
    problems.append(f"conceptId is {param.get('conceptId')}, not {title_id[4:]}")
if not re.fullmatch(r"[0-9]{2}\.[0-9]{3}\.[0-9]{3}", param.get("contentVersion", "")):
    problems.append(f"contentVersion {param.get('contentVersion')} is not nn.nnn.nnn")
# The console and the stores tell a newer version by contentVersion alone.
wanted = "{:02}.{:03}.{:03}".format(*(int(part) for part in sys.argv[3].split(".")))
if param.get("contentVersion") != wanted:
    problems.append(f"contentVersion is {param.get('contentVersion')}, and ps5/VERSION {sys.argv[3]} asks for {wanted}")
if param.get("applicationDrmType") != "free":
    problems.append("applicationDrmType is not free")
name = param.get("localizedParameters", {}).get("en-US", {}).get("titleName")
if not name:
    problems.append("no en-US titleName")
for problem in problems:
    print(f"package.sh: param.json: {problem}", file=sys.stderr)
sys.exit(1 if problems else 0)
EOF

rm -rf -- "$app"
mkdir -p "$app/sce_sys" "$app/sce_module" "$app/resources/fonts" "$app/resources/ui" "$app/resources/sharedFonts"
cp "$work/eboot.bin" "$app/eboot.bin"
cp "$ps5/sce_sys/param.json" "$app/sce_sys/param.json"
cp "$work/build-identity.txt" "$app/build-identity.txt"
cp "$work/link/symbols.txt" "$app/symbols.txt"
# The sandbox elevation helper (ps5/tools/build-elevator.sh), beside eboot.bin. Optional: a title
# without it stays in its sandbox (shares and the console's storage still work).
[[ -f $work/sandbox-elevator.elf ]] && cp "$work/sandbox-elevator.elf" "$app/sandbox-elevator.elf"
# The write helper (ps5/tools/build-broker.sh), optional too.
[[ -f $work/write-helper.elf ]] && cp "$work/write-helper.elf" "$app/write-helper.elf"
for font in Regular Medium Bold; do
    cp "$ps5/resources/fonts/MPLUS1-$font.ttf" "$app/resources/fonts/MPLUS1-$font.ttf"
done
cp "$ps5/resources/fonts/PS5Buttons.ttf" "$app/resources/fonts/PS5Buttons.ttf"
cp "$ps5/resources/fonts/WiiUButtons.ttf" "$app/resources/fonts/WiiUButtons.ttf"
cp "$ps5/art/cemu-banner.png" "$app/resources/ui/cemu-banner.png"
cp "$ps5/art/cemu-button.png" "$app/resources/ui/cemu-button.png"
for font in CafeCn CafeKr CafeStd CafeTw; do
    cp "$root/bin/resources/sharedFonts/$font.ttf" "$app/resources/sharedFonts/$font.ttf"
done
# Cemu's per-game profiles (bin/gameProfiles/default, MPL-2.0, part of Cemu): the settings a game needs
# to draw right (streamoutBufferCacheSize, accurateShaderMul, cpuMode...). Cemu reads them from its data
# folder (GameProfile.cpp, ActiveSettings::GetDataPath), which is the title folder: without them every
# game ran on Cemu's general defaults (a console run: a game's characters drawn black).
# Cemu looks a profile up by the title id in lower case ({:016x}); fourteen of upstream's files are
# named in upper case and are never found on a file system that tells case apart (the console's, and
# Linux's: an upstream bug). Each goes into the package under the name Cemu asks for.
mkdir -p "$app/gameProfiles/default"
for profile in "$root"/bin/gameProfiles/default/*.ini; do
    name=${profile##*/}
    cp "$profile" "$app/gameProfiles/default/${name,,}"
done
# The certificates the community graphic packs' download checks its servers with (Cemu's
# DownloadGraphicPacksWindow: cemu.info, then GitHub): Mozilla's list as the certifi package carries it
# (MPL-2.0), not the build machine's own store, which may hold certificates of that machine's network (a
# proxy's, a company's) that a console has no business trusting. CA_BUNDLE names another file. (Crux2's
# link-title.sh does the same.) The graphic packs themselves are never packaged: they are downloaded on
# the user's request.
ca_bundle=${CA_BUNDLE:-$(python3 -c 'import certifi; print(certifi.where())' 2>/dev/null || true)}
[[ -n $ca_bundle && -f $ca_bundle ]] ||
    { echo "package.sh: no certificate bundle: pip install certifi, or set CA_BUNDLE to a cacert.pem" >&2; exit 2; }
cp "$ca_bundle" "$app/resources/cacert.pem"
for asset in pic0.png pic1.png pic0.dds pic1.dds snd0.at9; do
    [[ -f $ps5/sce_sys/$asset ]] && cp "$ps5/sce_sys/$asset" "$app/sce_sys/$asset"
done
if [[ -f $ps5/sce_sys/icon0.png ]]; then
    cp "$ps5/sce_sys/icon0.png" "$app/sce_sys/icon0.png"
else
    # Placeholder art (after PS5_VulkanTemplate ps5/tools/new-title.py, icon()), until the owner's
    # is in ps5/sce_sys/icon0.png: 512x512, a dark gradient and the initials drawn as shapes (no
    # host font, so every machine makes the same file).
    python3 - "$app/sce_sys/icon0.png" <<'EOF'
import sys
from PIL import Image, ImageDraw
img = Image.new("RGB", (512, 512))
pixels = img.load()
for y in range(512):
    for x in range(512):
        t = (x + y) / 1022.0
        pixels[x, y] = (int(12 + 70 * t), int(10 + 10 * t), int(40 + 110 * t))
draw = ImageDraw.Draw(img)
ink = (240, 236, 248)
# "C": a thick arc open to the right; "E": a stem and three bars.
draw.arc((76, 146, 266, 366), start=40, end=320, fill=ink, width=40)
draw.rectangle((292, 146, 332, 366), fill=ink)
for top in (146, 236, 326):
    draw.rectangle((292, top, 436 if top != 236 else 410, top + 40), fill=ink)
img.save(sys.argv[1], optimize=False)
EOF
    echo "    note: sce_sys/icon0.png is a placeholder (no ps5/sce_sys/icon0.png yet)"
fi
(cd "$vulkan/runtime" && sha256sum --check --strict --quiet libc.prx.sha256)
cp "$vulkan/runtime/libc.prx" "$app/sce_module/libc.prx"
"$tool" self --inspect --file "$app/sce_module/libc.prx" > /dev/null
"$tool" self --inspect --file "$app/eboot.bin" > /dev/null

python3 "$ps5/tools/stage-notices.py" "$app"
# What's New, and every file of this version: the updater removes those that the next one no longer has.
cp "$ps5/CHANGELOG.md" "$app/CHANGELOG.md"
: > "$app/resources/files.txt"
(cd "$app" && find . -type f -printf '%P\n' | LC_ALL=C sort) > "$work/files.txt"
cp "$work/files.txt" "$app/resources/files.txt"
if ! python3 "$ps5/tools/stage-notices.py" --check "$app"; then
    if [[ ${PS5_RELEASE:-0} == 1 ]]; then
        echo "package.sh: the release check failed" >&2
        exit 1
    fi
    echo "    note: the release check fails (above); a development build may be run, not passed on"
fi
printf '==> title folder: %s (%s files)\n' "$app" "$(find "$app" -type f | wc -l)"
