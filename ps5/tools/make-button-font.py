#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - the controller's buttons as a font (ps5/resources/fonts/PS5Buttons.ttf), so that they are sharp at every
# size and can stand inside a sentence: made from "PS5 Button Icons and Controls" by Zacksly (CC BY 3.0,
# https://zacksly.itch.io), its "Buttons Full Solid" SVGs. The shapes are the pack's; strokes become outlines.
#
#   python3 ps5/tools/make-button-font.py PACK_FOLDER        (pip install fonttools picosvg)
#
# The order is ui/Icons.h's enum Glyph, from U+E000 on. The face buttons are one em high, the others to the same scale.
import re
import sys
from pathlib import Path

from fontTools.fontBuilder import FontBuilder
from fontTools.misc.transform import Transform
from fontTools.pens.cu2quPen import Cu2QuPen
from fontTools.pens.transformPen import TransformPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from picosvg.svg import SVG
from picosvg.svg_pathops import union
from picosvg.svg_types import SVGPath

NAMES = ["Cross", "Circle", "Square", "Triangle", "D-Pad", "Options", "Touch Pad Press", "Touch Pad Swipe Left",
         "Touch Pad Swipe Right", "L1", "R1", "L2", "R2", "Left Stick", "Right Stick", "Left Stick Click",
         "Right Stick Click", "D-Pad Up", "D-Pad Down", "D-Pad Left", "D-Pad Right", "Left Stick Up", "Left Stick Down",
         "Left Stick Left", "Left Stick Right", "Right Stick Up", "Right Stick Down", "Right Stick Left",
         "Right Stick Right", "Left Stick Up-Down", "Left Stick Left-Right", "Right Stick Up-Down",
         "Right Stick Left-Right", "Create"]
EM, FACE, PAD = 1000, 305.0, 40  # FACE: a face button's height in the pack's 512 box


def styled(text: str) -> str:
    """The SVG with its style sheet's classes written into the shapes: picosvg reads attributes only."""
    rules = {}
    for names, body in re.findall(r"([^{}<>]+)\{([^}]*)\}", "".join(re.findall(r"<style>(.*?)</style>", text, re.S))):
        for name in names.split(","):
            rules.setdefault(name.strip().lstrip("."), {}).update(d.split(":") for d in body.split(";") if ":" in d)
    text = re.sub(r"<defs>.*?</defs>", "", text, flags=re.S)
    return re.sub(r'class="([^"]+)"', lambda m: " ".join(
        f'{k}="{v[:-2] if v.endswith("px") else v}"' for c in m[1].split() for k, v in rules[c].items()), text)


def main() -> int:
    if len(sys.argv) != 2:
        print(__doc__ or "make-button-font.py PACK_FOLDER", file=sys.stderr)
        return 2
    folder = Path(sys.argv[1]) / "Buttons Full Solid" / "White" / "SVG"
    out = Path(__file__).resolve().parent.parent / "resources" / "fonts" / "PS5Buttons.ttf"
    scale = EM / FACE
    glyphs, widths, characters = {".notdef": TTGlyphPen(None).glyph()}, {".notdef": (EM, 0)}, {}
    for i, name in enumerate(NAMES):
        shapes = SVG.fromstring(styled((folder / f"{name}.svg").read_text())).topicosvg().shapes()
        path = union([s.as_path().arcs_to_cubics().as_cmd_seq() for s in shapes], [s.fill_rule for s in shapes])
        shape = SVGPath.from_commands(path)
        box = shape.bounding_box()
        pen = TTGlyphPen(None)
        # the ink from PAD on; the middle of the pack's box at half an em over the baseline
        move = Transform(scale, 0, 0, -scale, PAD - box.x * scale, EM / 2 + 256 * scale)
        to = TransformPen(Cu2QuPen(pen, 1.0), move)
        open_ = False
        for command, args in shape.absolute().explicit_lines().as_cmd_seq():
            if command == "M":
                if open_:
                    to.closePath()
                to.moveTo(args[0:2])
                open_ = True
            elif command == "L":
                to.lineTo(args[0:2])
            elif command == "C":
                to.curveTo(args[0:2], args[2:4], args[4:6])
            elif command == "Q":
                to.qCurveTo(args[0:2], args[2:4])
            elif command == "Z":
                to.closePath()
                open_ = False
            else:
                raise ValueError(f"{name}: {command}")
        if open_:
            to.closePath()
        glyph = f"button{i:02d}"
        glyphs[glyph] = pen.glyph()
        widths[glyph] = (round(box.w * scale) + 2 * PAD, PAD)
        characters[0xE000 + i] = glyph
    font = FontBuilder(EM, isTTF=True)
    font.setupGlyphOrder(list(glyphs))
    font.setupCharacterMap(characters)
    font.setupGlyf(glyphs)
    font.setupHorizontalMetrics(widths)
    font.setupHorizontalHeader(ascent=EM, descent=0)
    font.setupNameTable({"familyName": "PS5 Button Icons and Controls", "styleName": "Regular",
                         "copyright": "Based on PS5 Button Icons and Controls by Zacksly",
                         "licenseDescription": "CC BY 3.0; converted to a font", "vendorURL": "https://zacksly.itch.io",
                         "licenseInfoURL": "http://creativecommons.org/licenses/by/3.0/"})
    font.setupOS2(sTypoAscender=EM, sTypoDescender=0, usWinAscent=EM * 2, usWinDescent=EM // 2)
    font.setupPost()
    font.font["head"].created = font.font["head"].modified = 0  # the same file on every run
    font.font.recalcTimestamp = False
    font.save(out)
    print(out, out.stat().st_size, "bytes,", len(NAMES), "buttons")
    return 0


if __name__ == "__main__":
    sys.exit(main())
