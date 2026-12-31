#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - the Wii U GamePad's buttons as a font (ps5/resources/fonts/WiiUButtons.ttf), beside make-button-font.py's.
# Every shape is drawn here: discs, bars and letters out of lines and arcs.
#
#   python3 ps5/tools/make-wiiu-button-font.py        (pip install fonttools skia-pathops)
#
# U+E040 + n, n in the order of ui/Icons.h's enum Glyph; the ones the GamePad does not have are left out
# (ui/DrawKit.cpp's kOnWiiU). A face button is one em high.
from pathlib import Path

import pathops
from fontTools.fontBuilder import FontBuilder
from fontTools.pens.cu2quPen import Cu2QuPen
from fontTools.pens.transformPen import TransformPen
from fontTools.pens.ttGlyphPen import TTGlyphPen

EM, PAD, K = 1000, 40, 0.5523

# in a box one high and `width` wide, y up: lines between points; ("arc", ...) is a cubic from the point before
LETTERS = {
    "A": (0.86, [[(0, 0), (0.43, 1), (0.86, 0)], [(0.16, 0.34), (0.70, 0.34)]]),
    "B": (0.70, [[(0, 0), (0, 1), (0.36, 1), ("arc", (0.70, 1), (0.70, 0.54), (0.36, 0.54)), (0, 0.54)],
                 [(0.36, 0.54), ("arc", (0.80, 0.54), (0.80, 0), (0.36, 0)), (0, 0)]]),
    "X": (0.80, [[(0, 0), (0.80, 1)], [(0, 1), (0.80, 0)]]),
    "Y": (0.84, [[(0, 1), (0.42, 0.48), (0.84, 1)], [(0.42, 0.48), (0.42, 0)]]),
    "L": (0.62, [[(0, 1), (0, 0), (0.62, 0)]]),
    "R": (0.72, [[(0, 0), (0, 1), (0.36, 1), ("arc", (0.74, 1), (0.74, 0.46), (0.36, 0.46)), (0, 0.46)], [(0.36, 0.46), (0.72, 0)]]),
    "Z": (0.72, [[(0, 1), (0.72, 1), (0, 0), (0.72, 0)]]),
    "+": (1.0, [[(0, 0.5), (1, 0.5)], [(0.5, 0), (0.5, 1)]]),
    "-": (1.0, [[(0, 0.5), (1, 0.5)]]),
}


def disc(cx, cy, r):
    p = pathops.Path()
    pen, k = p.getPen(), r * K
    pen.moveTo((cx + r, cy))
    pen.curveTo((cx + r, cy + k), (cx + k, cy + r), (cx, cy + r))
    pen.curveTo((cx - k, cy + r), (cx - r, cy + k), (cx - r, cy))
    pen.curveTo((cx - r, cy - k), (cx - k, cy - r), (cx, cy - r))
    pen.curveTo((cx + k, cy - r), (cx + r, cy - k), (cx + r, cy))
    pen.closePath()
    return p


def slab(x0, y0, x1, y1, top, bottom):
    """A bar whose upper corners and lower ones are round by so much."""
    p = pathops.Path()
    pen, t, b = p.getPen(), top * (1 - K), bottom * (1 - K)
    pen.moveTo((x0 + bottom, y0))
    pen.lineTo((x1 - bottom, y0))
    pen.curveTo((x1 - b, y0), (x1, y0 + b), (x1, y0 + bottom))
    pen.lineTo((x1, y1 - top))
    pen.curveTo((x1, y1 - t), (x1 - t, y1), (x1 - top, y1))
    pen.lineTo((x0 + top, y1))
    pen.curveTo((x0 + t, y1), (x0, y1 - t), (x0, y1 - top))
    pen.lineTo((x0, y0 + bottom))
    pen.curveTo((x0, y0 + b), (x0 + b, y0), (x0 + bottom, y0))
    pen.closePath()
    return p


def both(one, two, how):
    return pathops.op(one, two, how)


def word(letters, cx, cy, height, line, gap=0.42):
    width = sum(LETTERS[c][0] for c in letters) * height + gap * height * (len(letters) - 1)
    x, y, out = cx - width / 2, cy - height / 2, pathops.Path()
    for c in letters:
        for stroke in LETTERS[c][1]:
            p = pathops.Path()
            pen = p.getPen()
            at = lambda q: (x + q[0] * height, y + q[1] * height)
            pen.moveTo(at(stroke[0]))
            for q in stroke[1:]:
                if q[0] == "arc":
                    pen.curveTo(*map(at, q[1:]))
                else:
                    pen.lineTo(at(q))
            pen.endPath()
            p.stroke(line, pathops.LineCap.ROUND_CAP, pathops.LineJoin.ROUND_JOIN, 4)
            p.convertConicsToQuads()
            out = both(out, p, pathops.PathOp.UNION)
        x += (LETTERS[c][0] + gap) * height
    return out


def cut(shape, letters, cx, cy, height, line):
    return both(shape, word(letters, cx, cy, height, line), pathops.PathOp.DIFFERENCE)


def face(letter):
    return cut(disc(500, 500, 500), letter, 500, 500, 480, 118)


def small(sign):
    return cut(disc(400, 500, 400), sign, 400, 500, 400, 108)


def shoulder(letters):
    if len(letters) == 2:  # the triggers under them
        return cut(slab(0, 60, 1180, 940, 380, 170), letters, 590, 480, 440, 112)
    return cut(slab(0, 160, 1180, 840, 420, 120), letters, 590, 490, 400, 112)


def stick(letter, pressed=False):
    ring = both(disc(500, 500, 500), disc(500, 500, 420), pathops.PathOp.DIFFERENCE)
    if pressed:
        ring = disc(500, 500, 500)
        return cut(both(ring, both(disc(500, 500, 420), disc(500, 500, 370), pathops.PathOp.DIFFERENCE), pathops.PathOp.DIFFERENCE), letter, 500, 500, 330, 96)
    return both(ring, cut(disc(500, 500, 345), letter, 500, 500, 330, 96), pathops.PathOp.UNION)


def pad():
    return both(both(slab(330, 0, 670, 1000, 70, 70), slab(0, 330, 1000, 670, 70, 70), pathops.PathOp.UNION), disc(500, 500, 95), pathops.PathOp.DIFFERENCE)


BUTTONS = {0: face("A"), 1: face("B"), 2: face("Y"), 3: face("X"), 4: pad(), 5: small("+"), 9: shoulder("L"), 10: shoulder("R"),
           11: shoulder("ZL"), 12: shoulder("ZR"), 13: stick("L"), 14: stick("R"), 15: stick("L", True), 16: stick("R", True), 33: small("-")}


def main():
    out = Path(__file__).resolve().parent.parent / "resources" / "fonts" / "WiiUButtons.ttf"
    glyphs, widths, characters = {".notdef": TTGlyphPen(None).glyph()}, {".notdef": (EM, 0)}, {}
    for i, shape in BUTTONS.items():
        shape.simplify(fix_winding=True, keep_starting_points=False)
        x0, _, x1, _ = shape.bounds
        pen = TTGlyphPen(None)
        shape.draw(TransformPen(Cu2QuPen(pen, 1.0, reverse_direction=True), (1, 0, 0, 1, PAD - x0, 0)))
        name = f"button{i:02d}"
        glyphs[name], widths[name], characters[0xE040 + i] = pen.glyph(), (round(x1 - x0) + 2 * PAD, PAD), name
    font = FontBuilder(EM, isTTF=True)
    font.setupGlyphOrder(list(glyphs))
    font.setupCharacterMap(characters)
    font.setupGlyf(glyphs)
    font.setupHorizontalMetrics(widths)
    font.setupHorizontalHeader(ascent=EM, descent=0)
    font.setupNameTable({"familyName": "Cemu-PS5 Wii U Buttons", "styleName": "Regular", "copyright": "Copyright (C) 2026 Press5elect",
                         "licenseDescription": "GPL-3.0-or-later"})
    font.setupOS2(sTypoAscender=EM, sTypoDescender=0, usWinAscent=EM * 2, usWinDescent=EM // 2)
    font.setupPost()
    font.font["head"].created = font.font["head"].modified = 0  # the same file on every run
    font.font.recalcTimestamp = False
    font.save(out)
    print(out, out.stat().st_size, "bytes,", len(BUTTONS), "buttons")


if __name__ == "__main__":
    main()
