#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - reads a frame captured with Capture Frame (In-Game Menu, More; src/platform/ps5/vulkan/DrawCapture.h
# says what is in one): <n>/index.jsonl and <n>/blobs.bin.
#
#   read-capture.py CAPTURE [--point N|all]         the frame, and the history of a probe point
#   read-capture.py CAPTURE --draw N                everything about one draw
#   read-capture.py CAPTURE --export FOLDER [--draw N]
#   read-capture.py CAPTURE --replay N,N-N,... | touching [--out FOLDER] [--point N|all]
#
# The history (the default) has one line for each draw that changed a probe point, in the frame's order: the
# render target, the texel before and after, as floats and as the raw bits, and under it what is odd about
# the draw. Points are 0 to 8, row by row over the screen's middle third; 4, the default, is the centre. The
# flags:
#   NAN, INF        in the texel after the draw
#   black           red, green and blue are all 0 after it
#   uniform ...     NaN or infinity in a uniform the shader was given, or all of them 0 ("registers": a
#                   uniform register array the shader indexes itself, as skinned models have their bones)
#   uniform GPU     the GPU read other bytes than the CPU wrote
#   texture ...     a texture whose every byte is 0, one with NaN, one that was not bound (null), one whose
#                   descriptor is not the texture bound now
#   guest           the GPU's copy of a vertex or uniform buffer is not the game's memory now (the game may
#                   have written it again since: a sign, not a proof)
#   changed between the texel is not what the last draw left there: a clear or a copy, which is not a draw
#
# --export writes the textures as PNGs (every mip and slice, a cube map's six faces beside each other; BC
# formats decoded; floats cut to 0..1; depth stretched between its smallest and largest), the shaders and
# the picture of the frame. A capture is the game's data: it stays out of the repository.
#
# --replay draws the draws again on this PC's Vulkan driver (replay-draw/replay-draw.cpp, built into the
# output folder with the C++ compiler, the repository's Vulkan headers and libvulkan.so.1; glslangValidator
# makes the shaders; VK_ICD_FILENAMES picks the driver, e.g. Mesa's lavapipe) from the console's own
# uniforms, vertices, indices, textures and state, onto targets that hold the console's texels from before
# the draw at the probe points. Its answer for each point the console's draw changed:
#   the same        the console's GPU did what the shader says: a wrong colour comes from the inputs
#                   (uniforms, vertices, textures, state), which are Cemu's or the port's to get right
#   DIFFERS         the same inputs give another colour on the PC: the fault is in the driver (its
#                   compiler, or how the GPU was set up or synchronized)
#   not drawn here  the PC's draw did not reach the point, even with the depth test's edge moved a little
# When the capture has the SPIR-V the console's driver was given, that is replayed too: "the same" with the
# SPIR-V and "DIFFERS" with the GLSL is the console's GLSL compiler.
#
# Needs Python's Pillow and NumPy. Exit status: 0; 1 when the capture cannot be read or a replay failed.
import argparse
import json
import math
import os
import struct
import subprocess
import sys
import zlib
from pathlib import Path

try:
    import numpy as np
    from PIL import Image
except ImportError:
    sys.exit("read-capture.py: needs Pillow and NumPy (python3 -m pip install pillow numpy)")

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
POINTS = 9
STAGES = {"vs": "vertex", "ps": "pixel", "gs": "geometry"}

# VkFormat: name, then either (NumPy type, channels, kind) or (bits of each channel from the lowest, order, kind)
FORMATS = {
    1: ("R4G4_UNORM", "packed", 1, ((4, "g"), (4, "r")), "unorm"),
    2: ("R4G4B4A4_UNORM", "packed", 2, ((4, "a"), (4, "b"), (4, "g"), (4, "r")), "unorm"),
    4: ("R5G6B5_UNORM", "packed", 2, ((5, "b"), (6, "g"), (5, "r")), "unorm"),
    5: ("B5G6R5_UNORM", "packed", 2, ((5, "r"), (6, "g"), (5, "b")), "unorm"),
    6: ("R5G5B5A1_UNORM", "packed", 2, ((1, "a"), (5, "b"), (5, "g"), (5, "r")), "unorm"),
    8: ("A1R5G5B5_UNORM", "packed", 2, ((5, "b"), (5, "g"), (5, "r"), (1, "a")), "unorm"),
    58: ("A2R10G10B10_UNORM", "packed", 4, ((10, "b"), (10, "g"), (10, "r"), (2, "a")), "unorm"),
    59: ("A2R10G10B10_SNORM", "packed", 4, ((10, "b"), (10, "g"), (10, "r"), (2, "a")), "snorm"),
    64: ("A2B10G10R10_UNORM", "packed", 4, ((10, "r"), (10, "g"), (10, "b"), (2, "a")), "unorm"),
    65: ("A2B10G10R10_SNORM", "packed", 4, ((10, "r"), (10, "g"), (10, "b"), (2, "a")), "snorm"),
    122: ("B10G11R11_UFLOAT", "b10g11r11", 4, None, "float"),
    124: ("D16_UNORM", "plain", 2, ("<u2", "r"), "unorm"),
    126: ("D32_SFLOAT", "plain", 4, ("<f4", "r"), "float"),
    127: ("S8_UINT", "plain", 1, ("u1", "r"), "uint"),
    129: ("D24_UNORM_S8_UINT", "packed", 4, ((24, "r"),), "unorm"),
    130: ("D32_SFLOAT_S8_UINT", "plain", 4, ("<f4", "r"), "float"),
}
for base, size, name in ((9, "1", "R8"), (16, "1", "R8G8"), (23, "1", "R8G8B8"), (30, "1", "B8G8R8"), (37, "1", "R8G8B8A8"), (44, "1", "B8G8R8A8"),
                         (70, "2", "R16"), (77, "2", "R16G16"), (84, "2", "R16G16B16"), (91, "2", "R16G16B16A16")):
    order = "bgra"[:name.count("8")] if name.startswith("B8") else "rgba"[:name.count("8") + name.count("16")]
    kinds = ["unorm", "snorm", "uscaled", "sscaled", "uint", "sint", "srgb" if size == "1" else "float"]
    for i, kind in enumerate(kinds):
        letter = "f" if kind == "float" else "i" if kind[0] == "s" and kind != "srgb" else "u"
        FORMATS[base + i] = (f"{name}_{kind.upper() if kind != 'float' else 'SFLOAT'}", "plain", int(size) * len(order), (f"<{letter}{size}", order), kind)
for base, name, order in ((98, "R32", "r"), (101, "R32G32", "rg"), (104, "R32G32B32", "rgb"), (107, "R32G32B32A32", "rgba")):
    for i, kind in enumerate(("uint", "sint", "float")):
        FORMATS[base + i] = (f"{name}_{'SFLOAT' if kind == 'float' else kind.upper()}", "plain", 4 * len(order), (f"<{'uif'[i]}4", order), kind)
BC = {131: ("BC1_RGB_UNORM", 1, "RGBA"), 132: ("BC1_RGB_SRGB", 1, "RGBA"), 133: ("BC1_RGBA_UNORM", 1, "RGBA"), 134: ("BC1_RGBA_SRGB", 1, "RGBA"),
      135: ("BC2_UNORM", 2, "RGBA"), 136: ("BC2_SRGB", 2, "RGBA"), 137: ("BC3_UNORM", 3, "RGBA"), 138: ("BC3_SRGB", 3, "RGBA"), 139: ("BC4_UNORM", 4, "L"),
      140: ("BC4_SNORM", 4, "L"), 141: ("BC5_UNORM", 5, "RGB"), 142: ("BC5_SNORM", 5, "RGB")}


def format_name(vk):
    return FORMATS[vk][0] if vk in FORMATS else BC[vk][0] if vk in BC else f"VkFormat {vk}"


def small_float(value, mantissa):
    """an unsigned 5-bit-exponent float (B10G11R11's channels) of a NumPy integer array"""
    exponent, fraction = value >> mantissa, (value & ((1 << mantissa) - 1)).astype(np.float64) / (1 << mantissa)
    out = np.where(exponent == 0, fraction * 2.0 ** -14, (1 + fraction) * 2.0 ** (exponent.astype(np.float64) - 15))
    return np.where(exponent == 31, np.where(fraction > 0, np.nan, np.inf), out)


def decode(vk, data, stencil=False):
    """texels as floats, shape (count, 4); a missing channel is 0, a missing alpha 1. sRGB is left encoded."""
    if stencil:
        vk = 127
    if vk not in FORMATS:
        return None
    _, how, size, layout, kind = FORMATS[vk]
    count = len(data) // size
    out = np.zeros((count, 4), np.float64)
    out[:, 3] = 1
    if how == "plain":
        dtype, order = layout
        values = np.frombuffer(data, dtype, count * len(order)).reshape(count, len(order))
        scale = 1.0
        if kind in ("unorm", "srgb", "snorm"):
            scale = float(np.iinfo(values.dtype).max)
        values = values.astype(np.float64) / scale
        if kind == "snorm":
            values = np.maximum(values, -1)
        for i, channel in enumerate(order):
            out[:, "rgba".index(channel)] = values[:, i]
        return out
    words = np.frombuffer(data, f"<u{size}", count).astype(np.int64)
    if how == "b10g11r11":
        out[:, 0], out[:, 1], out[:, 2] = small_float(words & 0x7FF, 6), small_float(words >> 11 & 0x7FF, 6), small_float(words >> 22, 5)
        return out
    shift = 0
    for bits, channel in layout:
        value = words >> shift & ((1 << bits) - 1)
        shift += bits
        if kind == "snorm":
            value = np.where(value >> (bits - 1), value - (1 << bits), value)
            out[:, "rgba".index(channel)] = np.maximum(value / ((1 << (bits - 1)) - 1), -1)
        else:
            out[:, "rgba".index(channel)] = value / ((1 << bits) - 1)
    return out


def channels(vk, stencil=False):
    if stencil or vk in (124, 126, 127, 129, 130):
        return 1
    if FORMATS[vk][1] == "plain":
        return len(FORMATS[vk][3][1])
    return 3 if FORMATS[vk][1] == "b10g11r11" else len(FORMATS[vk][3])


def number(v):
    return "NaN" if math.isnan(v) else ("inf" if v > 0 else "-inf") if math.isinf(v) else f"{v:.4g}"


def texel(vk, raw, stencil=False):
    values = decode(vk, bytes.fromhex(raw), stencil)
    if values is None:
        return raw, None
    values = values[0][:4]
    order = {1: [0], 2: [0, 1], 3: [0, 1, 2], 4: [0, 1, 2, 3]}[channels(vk, stencil)]
    return f"({', '.join(number(values[i]) for i in order)}) {raw}", values


class Capture:
    def __init__(self, folder):
        self.folder = Path(folder)
        self.head, self.end, self.picture = {}, None, None
        self.draws, self.shaders, self.textures, self.left = [], {}, {}, []
        try:
            self.blobs = open(self.folder / "blobs.bin", "rb")
            lines = open(self.folder / "index.jsonl", encoding="utf-8").read().splitlines()
        except OSError as e:
            sys.exit(f"read-capture.py: {e}")
        for number_, line in enumerate(lines, 1):
            try:
                record = json.loads(line)
            except ValueError:
                print(f"index.jsonl line {number_} is not whole: the capture was cut off there")
                continue
            kind = record["type"]
            if kind == "capture":
                self.head = record
            elif kind == "draw":
                self.draws.append(record)
            elif kind == "shader":
                self.shaders[record["stage"], record["name"]] = record
            elif kind == "texture":
                self.textures[record["id"]] = record
            elif kind == "picture":
                self.picture = record
            elif kind == "left-out":
                self.left.append(record)
            elif kind == "end":
                self.end = record

    def blob(self, ref):
        if ref is None:
            return None
        offset, stored, raw = ref
        self.blobs.seek(offset)
        data = self.blobs.read(stored)
        if len(data) != stored:
            raise ValueError(f"blobs.bin ends before {offset + stored}")
        return data if stored == raw else zlib.decompress(data)

    def texture_parts(self, record):
        """(mip, slice) -> (width, height, bytes), the bands of a large one joined"""
        out = {}
        for mip, slice_, y, width, height, offset, stored, raw in record["parts"]:
            data = self.blob((offset, stored, raw))
            if (mip, slice_) in out:
                w, h, before = out[mip, slice_]
                out[mip, slice_] = (w, h + height, before + data)
            else:
                out[mip, slice_] = (width, height, data)
        return out

    def draw(self, number_):
        for d in self.draws:
            if d["draw"] == number_:
                return d
        sys.exit(f"read-capture.py: the capture has no draw {number_} (0 to {len(self.draws) - 1})")


# ---------------------------------------------------------------- what is odd

def uniform_flags(capture, draw):
    flags = []
    for u in draw.get("uniforms", []):
        data = capture.blob(u["data"])
        if data is None:
            continue
        what = "registers" if u["registers"] >= 0 and u["remapped"] < 0 else "remapped"
        values = np.frombuffer(data[:len(data) // 4 * 4], "<f4")
        # floats that look like NaN can be integers (a loop count, a mask); say where they are
        bad = np.nonzero(~np.isfinite(values))[0]
        if len(bad):
            flags.append(f"uniform {u['stage']} ({what}): NaN or infinity in {len(bad)} of {len(values)} floats, the first in vec4 {bad[0] // 4}")
        if not values.any():
            flags.append(f"uniform {u['stage']} ({what}): all {len(values)} floats are 0")
        if "cpuDiffers" in u:
            count, first = u["cpuDiffers"]
            flags.append(f"uniform GPU {u['stage']}: the GPU read {count} bytes otherwise than the CPU wrote them, from byte {first}")
    for u in draw.get("uniformBuffers", []):
        data = capture.blob(u.get("data"))
        name = f"uniform block {u['stage']} {u['index']}"
        if "null" in u:
            flags.append(f"{name}: {u['null']}")
        elif data is not None:
            values = np.frombuffer(data[:len(data) // 4 * 4], "<f4")
            if not values.any():
                flags.append(f"{name}: all 0")
            bad = np.nonzero(~np.isfinite(values))[0]
            if len(bad):
                flags.append(f"{name}: NaN or infinity in {len(bad)} of {len(values)} floats")
            if u.get("guestDiffers"):
                flags.append(f"guest {name}: {u['guestDiffers'][0]} bytes differ from the game's memory, from byte {u['guestDiffers'][1]}")
    return flags


def content_flags(capture, content, cache={}):
    key = (id(capture), content)
    if key not in cache:
        record = capture.textures[content]
        parts = capture.texture_parts(record)
        flags = []
        if not any(any(data) for _, _, data in parts.values()):
            flags.append("every byte is 0")
        elif record["vk"] in FORMATS and FORMATS[record["vk"]][4] == "float":
            bad = sum(int((~np.isfinite(decode(record["vk"], data))).any(axis=1).sum()) for _, _, data in parts.values())
            if bad:
                flags.append(f"NaN or infinity in {bad} texels")
        cache[key] = flags
    return cache[key]


def texture_flags(capture, draw):
    flags = []
    for t in draw.get("textures", []):
        name = f"texture {t['stage']} {t['unit']}"
        if "null" in t:
            flags.append(f"{name}: none bound ({t['null']})")
            continue
        if t.get("content") is not None:
            flags += [f"{name} (T{t['texture']}): {f}" for f in content_flags(capture, t["content"])]
        elif "content" in t:
            flags.append(f"{name} (T{t['texture']}): its content is not in the capture ({t.get('note', '')})")
        if t.get("otherThanBound"):
            flags.append(f"{name} (T{t['texture']}): the descriptor is not the texture bound now")
        if t.get("alsoTarget"):
            flags.append(f"{name} (T{t['texture']}) is also this draw's render target (its content here is from after the draw)")
    for v in draw.get("vertexBuffers", []):
        if "null" in v:
            flags.append(f"vertex buffer {v['binding']}: {v['null']}")
            continue
        data = capture.blob(v.get("data"))
        if data is not None and not any(data):
            flags.append(f"vertex buffer {v['binding']}: every byte is 0")
        if v.get("guestDiffers"):
            flags.append(f"guest vertex buffer {v['binding']}: {v['guestDiffers'][0]} bytes differ from the game's memory, from byte {v['guestDiffers'][1]}")
    return flags


def value_flags(values, colour):
    flags = []
    if values is None:
        return flags
    if np.isnan(values).any():
        flags.append("NAN")
    if np.isinf(values).any():
        flags.append("INF")
    if colour and not values[:3].any():
        flags.append("black")
    return flags


# ---------------------------------------------------------------- output

PRIMITIVES = {1: "points", 2: "lines", 3: "line strip", 4: "triangles", 5: "triangle fan", 6: "triangle strip", 17: "rects", 18: "line loop", 19: "quads", 20: "quad strip"}


def shader_names(draw):
    return " ".join(f"{s} {draw[s]}" for s in STAGES if s in draw)


def drawn_points(draw):
    """the probe points a draw reached: a target's texel changed, or was written again as it was"""
    return {p for probe in draw.get("probes", []) for p in range(POINTS)
            if not probe["before"] or probe["before"][p] != probe["after"][p] or probe.get("drawn", [0] * POINTS)[p]}


def reached(draw, probe, point):
    """whether the point of this target is worth a line: its texel, or a colour where the draw reached another target"""
    changed = not probe["before"] or probe["before"][point] != probe["after"][point] or probe.get("drawn", [0] * POINTS)[point]
    return changed or (probe["target"].startswith("color") and point in drawn_points(draw))


def summary(capture):
    head, end = capture.head, capture.end
    print(f"capture {capture.folder}: frame {head.get('frame')} on {head.get('device')}")
    if end is None:
        print("  the capture has NO END: the title or the console stopped while it was written")
    else:
        print(f"  {end['draws']} draws ({end['skipped']} not drawn), {end['touching']} changed a probe point, {end['textures']} texture contents, {end['shaders']} shaders, "
              f"{end['seconds']:.1f} s" + ("" if end["complete"] else f"; NOT WHOLE: {end.get('cutShort', 'a file could not be written')}"))
        if end["uniformMismatches"]:
            print(f"  {end['uniformMismatches']} uniform ranges the GPU READ OTHERWISE than the CPU wrote them")
    for left in capture.left:
        print(f"  left out at draw {left['draw']}: {left['what']}: {left['why']}")
    skipped = {}
    for d in capture.draws:
        if "notDrawn" in d:
            skipped.setdefault(d["notDrawn"], []).append(d["draw"])
    for why, draws in skipped.items():
        print(f"  not drawn ({why}): {len(draws)} draws, {', '.join(map(str, draws[:20]))}{' ...' if len(draws) > 20 else ''}")


def history(capture, point):
    x, y = capture.head["points"][point]
    print(f"\npoint {point} ({x:.3f}, {y:.3f} of the target's size{', the centre' if point == capture.head['centre'] else ''}):")
    last = {}
    lines = 0
    for d in capture.draws:
        if not d.get("touched"):
            continue
        targets = {t["name"]: t for t in d["targets"]}
        shown = False
        for probe in d["probes"]:
            t = targets[probe["target"]]
            stencil = probe["target"] == "stencil"
            before, after = probe["before"][point] if probe["before"] else None, probe["after"][point]
            key = (t["texture"], t["mip"], t["slice"], stencil)
            between = key in last and before is not None and last[key] != before
            last[key] = after
            if not reached(d, probe, point):
                continue
            old = texel(t["vk"], before, stencil)[0] if before else "nothing"
            new, values = texel(t["vk"], after, stencil)
            flags = value_flags(values, t["slot"] < 8) + (["changed between"] if between else [])
            if not shown:
                print(f"  draw {d['draw']}: {d['count']} x {d['instances']} {PRIMITIVES.get(d['primitive'], d['primitive'])}, {shader_names(d)}")
                shown = True
            print(f"    {t['name']} T{t['texture']} {t['width']}x{t['height']} {format_name(t['viewVk'])}: {old} -> {new}{'  ' + ', '.join(flags) if flags else ''}")
        if shown:
            lines += 1
            for flag in uniform_flags(capture, d) + texture_flags(capture, d):
                print(f"      ! {flag}")
    if not lines:
        print("  no draw changed it")


def describe_texture(t):
    if "null" in t:
        return f"{t['stage']} {t['unit']}: none ({t['null']})"
    view = {0: "1D", 1: "2D", 2: "3D", 3: "cube", 4: "1D array", 5: "2D array", 6: "cube array"}.get(t["viewType"], t["viewType"])
    swizzle = "".join("=01rgba"[c] for c in t["swizzle"])
    first_mip, mips, first, slices = t["range"]
    return (f"{t['stage']} {t['unit']}: T{t['texture']} at {t['addr']}, {view} {t['width']}x{t['height']}, Wii U format {t['format']}, {format_name(t['viewVk'])}, mips {first_mip}+{mips}, "
            f"slices {first}+{slices}, swizzle {swizzle}, {'drawn by the GPU' if t['gpuWritten'] else 'loaded from memory'} (loaded in frame {t['loadedFrame']}), "
            f"content {t.get('content', 'not read')}")


def show_draw(capture, d):
    print(f"\ndraw {d['draw']}: {shader_names(d)}")
    if "notDrawn" in d:
        print(f"  not drawn: {d['notDrawn']}")
        return
    print(f"  {PRIMITIVES.get(d['primitive'], d['primitive'])}: {d['count']} vertices ({d['hostCount']} as drawn, {d['indexBytes']}-byte indices), {d['instances']} instances, "
          f"base vertex {d['baseVertex']}, base instance {d['baseInstance']}{'' if d['first'] else ', goes on with the sequence before'}")
    for t in d["targets"]:
        print(f"  target {t['name']}: T{t['texture']} at {t['addr']}, {t['width']}x{t['height']}, Wii U format {t['format']}, {format_name(t['viewVk'])}, mip {t['mip']}, slice {t['slice']}{' (' + t['note'] + ')' if 'note' in t else ''}")
    for probe in d.get("probes", []):
        t = next(t for t in d["targets"] if t["name"] == probe["target"])
        for p in range(POINTS):
            if reached(d, probe, p):
                stencil = probe["target"] == "stencil"
                print(f"    point {p} {probe['target']}: {texel(t['vk'], probe['before'][p], stencil)[0] if probe['before'] else 'nothing'} -> {texel(t['vk'], probe['after'][p], stencil)[0]}")
    print("  state: " + json.dumps({k: v for k, v in d["state"].items()}))
    for v in d["vertexBuffers"]:
        print(f"  vertex buffer {v['binding']}: at {v['addr']}, {v['size']} bytes, stride {v['stride']}" + (f", {v['null']}" if "null" in v else f", {v['data'][2]} bytes captured from {v['first']}" if v.get("data") else ""))
    for t in d["textures"]:
        print("  texture " + describe_texture(t))
    for u in d.get("uniforms", []) + [b for b in d["uniformBuffers"] if b.get("data")]:
        data = capture.blob(u["data"])
        print(f"  {'uniforms' if 'registers' in u else 'uniform block ' + str(u['index'])} {u['stage']}, {u['size']} bytes:")
        values = np.frombuffer(data[:len(data) // 16 * 16], "<f4").reshape(-1, 4)
        for i, row in enumerate(values):
            if row.any():
                print(f"    vec4 {i}: {', '.join(number(float(v)) for v in row)}")
        zero = int((~values.any(axis=1)).sum())
        if zero:
            print(f"    the other {zero} vec4s are 0")
    for flag in uniform_flags(capture, d) + texture_flags(capture, d):
        print(f"  ! {flag}")


def to_image(vk, width, height, data):
    """(picture, what it shows) of one mip's texels"""
    if vk in BC:
        name, n, mode = BC[vk]
        pw, ph = (width + 3) // 4 * 4, (height + 3) // 4 * 4
        if name.endswith("SNORM"):  # Pillow reads the end points as unsigned: moved up by half, 0 is grey
            blocks = np.frombuffer(data, np.uint8).reshape(-1, 8).copy()
            blocks[:, :2] ^= 0x80
            data = blocks.tobytes()
        return Image.frombytes(mode, (pw, ph), data, "bcn", (n, "")).crop((0, 0, width, height)), name
    values = decode(vk, data)
    if values is None:
        return None, format_name(vk)
    values = values.reshape(height, width, 4)
    note = format_name(vk)
    kind = FORMATS[vk][4]
    if vk in (124, 126, 129, 130):
        low, high = float(np.nanmin(values[..., 0])), float(np.nanmax(values[..., 0]))
        grey = (values[..., 0] - low) / ((high - low) or 1)
        return Image.fromarray((np.nan_to_num(grey) * 255 + 0.5).astype(np.uint8), "L"), f"{note}, {low:.6g} (black) to {high:.6g} (white)"
    if kind in ("float", "uint", "sint", "uscaled", "sscaled"):
        finite = values[np.isfinite(values)]
        note += f", {finite.min():.4g} to {finite.max():.4g}" if finite.size else ", nothing finite"
    out = (np.clip(np.nan_to_num(values, nan=0, posinf=1, neginf=0), 0, 1) * 255 + 0.5).astype(np.uint8)
    n = channels(vk)
    return (Image.fromarray(out[..., 0].copy(), "L") if n == 1 else Image.fromarray(out if n in (4,) else out[..., :3].copy())), note


def export_texture(capture, content, folder):
    record = capture.textures[content]
    parts = capture.texture_parts(record)
    cube = record["width"] == record["height"] and record["range"][3] == 6
    for mip in sorted({m for m, _ in parts}):
        pictures = []
        for (m, slice_), (width, height, data) in sorted(parts.items()):
            if m == mip:
                picture, note = to_image(record["vk"], width, height, data)
                if picture is None:
                    print(f"content {content}: {note} cannot be shown")
                    return
                pictures.append((slice_, picture))
        name = f"content-{content:04d}-T{record['texture']}-{record['addr']}"
        if cube:  # +x -x +y -y +z -z
            sheet = Image.new(pictures[0][1].mode, (sum(p.width for _, p in pictures), pictures[0][1].height))
            for i, (_, picture) in enumerate(pictures):
                sheet.paste(picture, (i * picture.width, 0))
            pictures = [("faces", sheet)]
        for slice_, picture in pictures:
            path = folder / f"{name}-mip{mip}{'-' + str(slice_) if len(pictures) > 1 or cube else ''}.png"
            picture.save(path)
            print(f"{path.name}: {picture.width}x{picture.height} {note}")


def export(capture, folder, draws):
    folder.mkdir(parents=True, exist_ok=True)
    contents, shaders = set(), set()
    if draws is None:
        contents, shaders = set(capture.textures), set(capture.shaders)
    else:
        for d in draws:
            contents |= {t["content"] for t in d["textures"] if t.get("content") is not None}
            shaders |= {(s, d[s]) for s in STAGES if s in d}
    if capture.picture and capture.picture["content"] is not None:
        contents.add(capture.picture["content"])
        print(f"the frame's TV picture is content {capture.picture['content']}")
    for content in sorted(contents):
        export_texture(capture, content, folder)
    for stage, name in sorted(shaders):
        shader = capture.shaders.get((stage, name))
        for key, suffix in (("glsl", "glsl"), ("spirv", "spv")):
            data = capture.blob(shader[key]) if shader else None
            if data:
                (folder / f"{name}_{stage}.{suffix}").write_bytes(data)
    print(f"{len(shaders)} shaders; all in {folder}")


# ---------------------------------------------------------------- replay

SPIRV_MAGIC = struct.pack("<I", 0x07230203)


def build_replay(folder):
    program = folder / "replay-draw"
    source = HERE / "replay-draw" / "replay-draw.cpp"
    if program.exists() and program.stat().st_mtime > source.stat().st_mtime:
        return program
    cmd = [os.environ.get("CXX", "c++"), "-std=c++20", "-O1", "-I", str(ROOT / "dependencies/Vulkan-Headers/include"), str(source), "-l:libvulkan.so.1", "-o", str(program)]
    done = subprocess.run(cmd, capture_output=True, text=True)
    if done.returncode:
        sys.exit(f"read-capture.py: replay-draw.cpp was not built:\n{done.stderr}")
    return program


def compile_glsl(source, stage, folder):
    kind = {"vs": "vert", "ps": "frag", "gs": "geom"}[stage]
    path = folder / f"{stage}.{kind}"
    path.write_bytes(source)
    done = subprocess.run(["glslangValidator", "-V", "--target-env", "vulkan1.1", "-S", kind, "-o", str(folder / f"{stage}.spv"), str(path)], capture_output=True, text=True)
    if done.returncode:
        raise RuntimeError(f"glslangValidator: {stage}: {done.stdout.strip()}")


def moved_depth(raw, vk, step):
    """a probe's depth texel moved by step, inside 0..1"""
    data = bytes.fromhex(raw)
    if vk in (126, 130):
        return struct.pack("<f", min(max(struct.unpack("<f", data)[0] + step, 0), 1))
    bits, form = (16, "<H") if vk == 124 else (24, "<I")
    top = (1 << bits) - 1
    return struct.pack(form, min(max((struct.unpack(form, data)[0] & top) + int(step * top), 0), top))


def write_replay(capture, d, folder, spirv, relaxed):
    """draw.txt and its files; what of the draw's inputs the capture lacks"""
    folder.mkdir(parents=True, exist_ok=True)
    missing, lines = [], []
    files = 0

    def save(data):
        nonlocal files
        files += 1
        name = f"{files:03d}.bin"
        (folder / name).write_bytes(data)
        return name

    stages = {s: capture.shaders.get((s, d[s])) for s in STAGES if s in d}
    for stage, shader in stages.items():
        code = capture.blob(shader["spirv"]) if shader and spirv else None
        if code:
            (folder / f"{stage}.spv").write_bytes(code)
        else:
            glsl = capture.blob(shader["glsl"]) if shader else None
            if not glsl:
                raise RuntimeError(f"the capture has no GLSL for {stage} {d[stage]}")
            compile_glsl(glsl, stage, folder)
        lines.append(f"shader {stage} {stage}.spv")
    if d.get("rectsGlsl"):
        compile_glsl(capture.blob(d["rectsGlsl"]), "gs", folder)
        lines.append("shader gs gs.spv")

    state = d["state"]
    depth_op = state["depthOp"]
    probes = {p["target"]: p for p in d["probes"]}
    for t in d["targets"]:
        if "note" in t:
            missing.append(f"target {t['name']}: {t['note']}")
            continue
        before = probes.get(t["name"], {}).get("before")
        name = "-"
        if before:
            texels = [bytes.fromhex(b) for b in before]
            if t["slot"] == 8 and relaxed:
                texels = [moved_depth(b, t["vk"], -2e-4 if depth_op in (4, 6) else 2e-4) for b in before]
            name = save(b"".join(b.ljust(16, b"\0") for b in texels))
        w, h = t["width"], t["height"]
        points = " ".join(f"{min(w * (2 + p % 3) // 6, w - 1)} {min(h * (2 + p // 3) // 6, h - 1)}" for p in range(POINTS))
        aspect = 1 if t["slot"] < 8 else 2 if t["slot"] == 8 else 4
        lines.append(f"target {t['slot']} {t['vk']} {t['viewVk']} {aspect} {w} {h} {t['bytes']} {points} {name}")
    if relaxed and depth_op == 2:
        depth_op = 3  # equal: a little nearer or as near

    def numbers(values):
        return " ".join(str(v) for v in values)

    lines.append("extent " + numbers(state["extent"]))
    lines += ["attribute " + numbers(a) for a in state["attributes"]]
    lines += ["binding " + numbers(b) for b in state["bindings"]]
    lines += ["divisor " + numbers(v) for v in state["divisors"]]
    lines.append(f"topology {state['topology']} {state['restart']}")
    lines.append(f"raster {state['discard']} {state['depthClamp']} {state['depthClip'] if capture.head['depthClipEnable'] else 1 - state['depthClamp']} {state['cull']} {state['frontFace']} "
                 f"{state['depthBias']} {numbers(state['depthBiasValues'])}")
    lines += ["blend " + numbers(b) for b in state["blend"]]
    lines.append(f"logic {state['logicOpEnable']} {state['logicOp']}")
    lines.append("blendconstants " + numbers(state["blendConstants"]))
    lines.append(f"depth {state['depthTest']} {state['depthWrite']} {depth_op} {state['stencilTest']}")
    lines.append("stencil front " + numbers(state["stencilFront"]))
    lines.append("stencil back " + numbers(state["stencilBack"]))
    lines.append("viewport " + numbers(state["viewport"]))
    lines.append("scissor " + numbers(state["scissor"]))
    lines.append(f"draw {d['hostCount']} {d['instances']} {d['baseVertex']} {d['baseInstance']}")
    if d["indexBytes"]:
        if d.get("indices"):
            lines.append(f"indices {d['indexBytes']} {save(capture.blob(d['indices']))}")
        else:
            raise RuntimeError("the capture lacks the draw's indices")
    for v in d["vertexBuffers"]:
        if v.get("data"):
            lines.append(f"vertices {v['binding']} {v['first']} {save(capture.blob(v['data']))}")
        elif "null" not in v:
            missing.append(f"vertex buffer {v['binding']}")
    for u in d["uniforms"] + d["uniformBuffers"]:
        if u.get("data"):
            lines.append(f"uniform {u['set']} {u['binding']} {save(capture.blob(u['data']))}")
        else:
            lines.append(f"uniform {u['set']} {u['binding']} {save(bytes(16))}")
            if "null" not in u:
                missing.append(f"uniforms of {u['stage']}")
    images = set()
    for t in d["textures"]:
        if t.get("content") is None:
            # nothing bound: Cemu binds a black texture; one the capture lacks: black too, and said
            key = f"9{t['set']}{t['binding']:03d}"
            cube = t["dim"] == 3
            lines.append(f"image {key} {0 if t['dim'] in (0, 4) else 2 if t['dim'] == 2 else 1} 37 1 1 1 1 {6 if cube else 1} 1")
            view = t["viewType"] if "viewType" in t else {0: 0, 1: 1, 2: 2, 3: 3, 4: 4, 5: 5}.get(t["dim"], 1)
            lines.append(f"texture {t['set']} {t['binding']} {key} {view} 37 0 0 0 0 0 1 0 {6 if cube else 1} 0 0 0 0 0 0 0 0 1 0 0 0 0 0 0 0 0 0")
            if "null" not in t:
                missing.append(f"texture {t['stage']} {t['unit']}")
            continue
        content = capture.textures[t["content"]]
        first_mip, mips, first, slices = content["range"]
        if content.get("note"):
            missing.append(f"part of texture {t['stage']} {t['unit']} ({content['note']})")
        if t.get("alsoTarget"):
            missing.append(f"texture {t['stage']} {t['unit']} as it was before the draw (it is also a target)")
        if t["content"] not in images:
            images.add(t["content"])
            one_d = t["viewType"] in (0, 4)
            lines.append(f"image {t['content']} {2 if content['3d'] else 0 if one_d else 1} {content['vk']} {content['width']} {1 if one_d else content['height']} "
                         f"{content['depth'] if content['3d'] else 1} {content['mips']} {1 if content['3d'] else first + slices} {2 if content['aspect'] == 'depth' else 1}")
            for mip, slice_, y, width, height, offset, stored, raw in content["parts"]:
                lines.append(f"part {t['content']} {mip} {slice_} {y} {width} {height} {save(capture.blob((offset, stored, raw)))}")
        lines.append(f"texture {t['set']} {t['binding']} {t['content']} {t['viewType']} {t['viewVk']} {numbers(t['swizzle'])} {t['range'][0]} {t['range'][1]} "
                     f"{0 if content['3d'] else t['range'][2]} {1 if content['3d'] else t['range'][3]} {numbers(t['sampler'])} {numbers(t.get('borderColor', [0, 0, 0, 0]))}")
    (folder / "draw.txt").write_text("\n".join(lines) + "\n")
    return missing


def run_replay(program, folder):
    done = subprocess.run([str(program), str(folder)], capture_output=True, text=True, timeout=600)
    after, info = {}, {}
    for line in done.stdout.splitlines():
        words = line.split()
        if line.startswith("failed: "):
            raise RuntimeError(line[8:])
        if words and words[0] == "after":
            after[int(words[1])] = words[2:]
        elif words and words[0] == "picture":
            info.setdefault("pictures", {})[int(words[1])] = (int(words[2]), int(words[3]), words[4])
        elif words and words[0] in ("samples", "device"):
            info[words[0]] = line.split(" ", 1)[1]
        elif "VUID" in line or "Validation" in line:
            info.setdefault("validation", []).append(line)
    if done.returncode:
        raise RuntimeError(f"replay-draw ended with status {done.returncode}: {done.stderr.strip()}")
    return after, info


def close(a, b):
    """equal but for another GPU's rounding"""
    for x, y in zip(a, b):
        if math.isnan(x) or math.isnan(y):
            if math.isnan(x) != math.isnan(y):
                return False
        elif x != y and not abs(x - y) <= max(2.5 / 255, 0.03 * max(abs(x), abs(y))):
            return False
    return True


def replay_draw(capture, d, out, points, quiet=False):
    """draws it again; a list of (shader source, target name, point, console's texel, the PC's, verdict)"""
    results = []
    if not d.get("touched"):
        print(f"draw {d['draw']}: changed no probe point: its inputs are not in the capture")
        return results
    shaders = [capture.shaders.get((s, d[s])) for s in STAGES if s in d]
    spirv = [capture.blob(s["spirv"]) if s else None for s in shaders]
    sources = ["glsl"] + (["spirv"] if spirv and all(code and code[:4] == SPIRV_MAGIC for code in spirv) else [])
    program = build_replay(out)
    probes = {p["target"]: p for p in d["probes"]}
    for source in sources:
        relaxed = False
        while True:
            folder = out / f"draw-{d['draw']}-{source}{'-depth-moved' if relaxed else ''}"
            missing = write_replay(capture, d, folder, source == "spirv", relaxed)
            after, info = run_replay(program, folder)
            found, any_drawn = [], False
            for t in d["targets"]:
                probe = probes.get(t["name"])
                if t["slot"] not in after or not probe:
                    continue
                stencil = t["name"] == "stencil"
                for p in range(POINTS):
                    before, console, pc = probe["before"][p] if probe["before"] else None, probe["after"][p], after[t["slot"]][p]
                    if t["vk"] == 129 and t["slot"] == 8:
                        pc = pc[:6] + "00"
                    if not reached(d, probe, p):
                        continue
                    a, b = texel(t["vk"], console, stencil), texel(t["vk"], pc, stencil)
                    drawn = (pc != before or before == console) and not (relaxed and t["slot"] == 8 and float(info["samples"]) == 0)
                    same = close(a[1], b[1]) if a[1] is not None and b[1] is not None else console == pc
                    any_drawn |= pc != before or (before == console and int(info["samples"]) > 0)
                    found.append((source, t["name"], p, a[0], b[0], "the same" if same else "DIFFERS" if drawn else "not drawn here"))
            if any_drawn or relaxed or not d["state"]["depthTest"] or not any(t["slot"] == 8 for t in d["targets"]):
                break
            relaxed = True  # another GPU's depth can be one step off: enough to fail an "equal" or "less or equal" test
        results += found
        for slot, (width, height, name) in info.get("pictures", {}).items():
            t = next(t for t in d["targets"] if t["slot"] == slot)
            picture, _ = to_image(t["viewVk"], width, height, (folder / name).read_bytes())
            if picture is not None:
                picture.save(folder / f"replay-color{slot}.png")
        if quiet:
            continue
        print(f"draw {d['draw']} on {info.get('device')}, from the capture's {'SPIR-V' if source == 'spirv' else 'GLSL'}{', with the depth moved a little' if relaxed else ''}: "
              f"{info.get('samples')} samples passed; its picture: {folder}/replay-color*.png")
        for what in missing:
            print(f"  NOT in the capture, so black here: {what}: the answer may be wrong")
        for line in info.get("validation", []):
            print(f"  {line}")
        for _, target, p, console, pc, verdict in found:
            if points is None or p in points:
                print(f"  point {p} {target}: console {console}, here {pc}: {verdict}")
        colours = [f[5] for f in found if f[1].startswith("color") and (points is None or f[2] in points)]
        if missing and colours:
            print("  -> no answer: an input it needs is not in the capture (above)")
        elif colours and all(c == "the same" for c in colours):
            print("  -> the console's GPU did what its inputs say: if the colour is wrong, an INPUT is (uniforms, vertices, textures or state)")
        elif "DIFFERS" in colours:
            print("  -> the same inputs give another colour here: the DRIVER side (shader compiler, GPU state or synchronization)")
        elif "not drawn here" in colours:
            print("  -> the PC's draw does not reach a point the console's did: look at its picture and its vertices")
    return results


def numbers_of(text, capture):
    if text == "touching":
        return [d for d in capture.draws if d.get("touched")]
    out = []
    for part in text.split(","):
        first, _, last = part.partition("-")
        out += [capture.draw(n) for n in range(int(first), int(last or first) + 1)]
    return out


def main():
    parser = argparse.ArgumentParser(description="Reads a frame captured with Cemu-PS5's Capture Frame (the header of this file says more).")
    parser.add_argument("capture", help="the capture's folder (dump/captures/<n>)")
    parser.add_argument("--point", help="0 to 8 or all (default: 4, the centre; with --replay: all)")
    parser.add_argument("--draw", help="these draws (N, N-N, N,N or touching)")
    parser.add_argument("--export", metavar="FOLDER", help="write textures, shaders and the frame's picture there")
    parser.add_argument("--replay", metavar="DRAWS", help="draw these again on this PC (N, N-N, N,N or touching)")
    parser.add_argument("--out", metavar="FOLDER", help="--replay's files (default: replay in the capture's folder)")
    o = parser.parse_args()
    capture = Capture(o.capture)
    points = None if o.point == "all" else [int(o.point)] if o.point else None
    if points and not 0 <= points[0] < POINTS:
        parser.error("--point: 0 to 8 or all")
    draws = numbers_of(o.draw, capture) if o.draw else None
    if o.replay:
        out = Path(o.out or capture.folder / "replay").resolve()
        out.mkdir(parents=True, exist_ok=True)
        failed = False
        for d in numbers_of(o.replay, capture):
            try:
                replay_draw(capture, d, out, points)
            except (RuntimeError, ValueError, OSError, subprocess.TimeoutExpired) as e:
                print(f"draw {d['draw']}: could not be replayed: {e}")
                failed = True
        return 1 if failed else 0
    if o.export:
        export(capture, Path(o.export), draws)
        return 0
    summary(capture)
    if draws:
        for d in draws:
            show_draw(capture, d)
        return 0
    for point in range(POINTS) if o.point == "all" else points or [capture.head["centre"]]:
        history(capture, point)
    return 0


if __name__ == "__main__":
    sys.exit(main())
