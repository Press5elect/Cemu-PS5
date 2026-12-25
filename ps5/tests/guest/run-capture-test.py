#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - Capture Frame's test on the PC (src/platform/ps5/vulkan/DrawCapture.cpp, ps5/tools/read-capture.py and
# ps5/tools/replay-draw).
#
#   run-capture-test.py WORK --rpx cemu-gfx-test.rpx --host cemu-guest-host
#
# The graphics test program's frame 59 is captured (cemu-guest-host --draw-capture 60) in each of its scenes:
#   capture  every draw's list entry, the values before and after it at the centre, its uniforms, vertices,
#            indices and textures (BC1 with its mips, a cube map's faces, a half-float render target) are what
#            gfx/gfx_main.c's scene_capture draws, worked out here; and each draw replayed on this PC gives
#            the same texels. Then a uniform is changed in a copy of the capture, and the replay must say
#            that the result differs
#   defaults the pixel shader's input that no vertex shader export matches holds the GPU's default value for it
#            (Vulkan leaves such an input undefined, and RADV makes it NaN)
#   2d, 3d   the picture of the captured frame is the reference picture, pixel for pixel: capturing changes
#            nothing of what is drawn (the pictures without a capture are run-gfx-test.py's)
# When Khronos' validation layer is installed the runs and the replays use it, with synchronization
# validation for the capture scene, and any message fails the test; a replay with a wrong value shows that
# the layer is heard. Needs Pillow, NumPy, a C++ compiler and glslangValidator.
import argparse
import contextlib
import importlib.util
import io
import json
import os
import shutil
import struct
import subprocess
import sys
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
spec = importlib.util.spec_from_file_location("read_capture", ROOT / "ps5/tools/read-capture.py")
rc = importlib.util.module_from_spec(spec)
spec.loader.exec_module(rc)
LAYER = "VK_LAYER_KHRONOS_validation"
HAVE_LAYER = any((Path(d) / "vulkan/explicit_layer.d/VkLayer_khronos_validation.json").exists() for d in ("/usr/share", "/usr/local/share", "/etc"))
CENTRE = 4
s_failed = 0
s_checks = 0


def check(what, ok, found=""):
    global s_failed, s_checks
    s_checks += 1
    if not ok:
        s_failed += 1
        print(f"capture: {what}: FAILED{' (' + str(found) + ')' if not isinstance(found, str) or found else ''}")


def near(values, wanted, tolerance=1.01 / 255):
    return len(values) >= len(wanted) and all(abs(a - b) <= tolerance for a, b in zip(values, wanted))


def run_scene(host, rpx, scene, work):
    folder = work / scene
    shutil.rmtree(folder, ignore_errors=True)
    folder.mkdir(parents=True)
    env = dict(os.environ)
    if HAVE_LAYER:
        env["VK_INSTANCE_LAYERS"] = LAYER
        if scene == "capture":
            env["VK_LAYER_ENABLES"] = "VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT"
    cmd = [str(host), "--rpx", str(rpx), "--mode", "multicore", "--args", f"scene={scene} frames=90", "--capture", "60", "--capture-out", str(folder / "picture.ppm"),
           "--draw-capture", "60", "--work", str(folder / "cemu"), "--timeout", "180"]
    with open(folder / "run.log", "w") as log:
        try:
            status = subprocess.run(cmd, stdout=log, stderr=subprocess.STDOUT, env=env, timeout=240).returncode
        except subprocess.TimeoutExpired:
            status = "a HANG (killed at the time limit)"
    text = open(folder / "run.log", errors="replace").read()
    capture = folder / "cemu/dump/captures/1"
    check(f"{scene}: the run", status == 0 and (capture / "index.jsonl").exists(), f"status {status}; {folder / 'run.log'}")
    messages = [line for line in text.splitlines() if "VUID-" in line or "SYNC-HAZARD" in line]
    check(f"{scene}: the validation layer has nothing to say", not messages, messages[0][:400] if messages else "")
    for line in open(folder / "cemu/log.txt", errors="replace"):
        if "[capture]" in line:
            print("  " + line.strip())
    return capture if (capture / "index.jsonl").exists() else None


def bc1_texels(c0, c1):
    """the four colours of a BC1 block, as 0..1"""
    def rgb(c):
        return [(c >> 11) / 31, (c >> 5 & 63) / 63, (c & 31) / 31]
    a, b = rgb(c0), rgb(c1)
    return [a, b, [(2 * x + y) / 3 for x, y in zip(a, b)], [(x + 2 * y) / 3 for x, y in zip(a, b)]]


def check_scene(capture):
    draws = capture.draws
    check("the draw list", len(draws) == 19 and all(d["count"] == 6 and d["primitive"] == 4 and d["instances"] == 1 for d in draws), len(draws))
    check("the capture is whole", capture.end and capture.end["complete"] and not capture.left and capture.end["uniformMismatches"] == 0, capture.left)
    check("the draws that reach a probe point", [d["draw"] for d in draws if d["touched"]] == [0, 1, 2, 3, 4, 5, 6, 7, 9, 10], [d["draw"] for d in draws if d["touched"]])
    check("one draw sequence goes on", [d["draw"] for d in draws if not d["first"]][:2] == [3, 4], [d["draw"] for d in draws if not d["first"]])
    # (colour after the draw at the centre, within one step of 8 bits)
    after = {0: None, 1: (0.25, 0.5, 0.75, 1), 2: (0.75, 0.75, 1, 1), 3: (0, 1, 0, 1), 4: (0, 0, 0.75, 1), 5: (96 / 255, 159 / 255, 64 / 255, 1),
             6: (0.25, 0.5, 0.75, 1), 7: (0.25, 0.5, 0.75, 1), 9: (0, 0, 0, 1), 10: (0, 0, 0, 1)}
    clear = (0.08, 0.10, 0.16, 1)
    last = clear
    for number, wanted in after.items():
        d = draws[number]
        if not d["touched"]:
            continue
        probe = next(p for p in d["probes"] if p["target"] == "color0")
        target = d["targets"][0]
        values = rc.decode(target["viewVk"], bytes.fromhex(probe["after"][CENTRE]))[0]
        if number == 0:
            check("draw 0: NaN, the most a half float holds (or infinity), -1, 2", values[0] != values[0] and values[1] >= 65504 and values[2] == -1 and values[3] == 2, values)
            check("draw 0's NaN is flagged", "NAN" in rc.value_flags(values, True) and any("NaN" in f for f in rc.uniform_flags(capture, d)))
        else:
            check(f"draw {number}: the colour at the centre", near(values, wanted), values)
        if number >= 2:
            before = rc.decode(target["viewVk"], bytes.fromhex(probe["before"][CENTRE]))[0]
            check(f"draw {number}: the colour before it", near(before, last), before)
            last = wanted
        check(f"draw {number}: its target", (target["width"], target["height"], rc.format_name(target["viewVk"])) ==
              ((32, 32, "R16G16B16A16_SFLOAT") if number < 2 else (1280, 720, "R8G8B8A8_UNORM")), target)
    check("draw 10, black on black, is seen", draws[10]["touched"] and CENTRE in rc.drawn_points(draws[10]))
    depth = next(p for p in draws[7]["probes"] if p["target"] == "depth")
    depths = [rc.decode(draws[7]["targets"][1]["vk"], bytes.fromhex(depth[k][CENTRE]))[0][0] for k in ("before", "after")]
    check("draw 7: the depth at the centre", depths == [1.0, 0.5], depths)
    check("draw 7: its depth state", draws[7]["state"]["depthTest"] == 1 and draws[7]["state"]["depthWrite"] == 1 and draws[7]["state"]["depthOp"] == 1)
    check("draw 6: its viewport and scissor", draws[6]["state"]["viewport"][:4] == [0, 720, 1280, -720] and draws[6]["state"]["scissor"] == [0, 0, 1280, 720], draws[6]["state"])

    def floats(ref, count):
        return struct.unpack(f"<{count}f", capture.blob(ref)[:4 * count])

    middle = (-0.75, 0.75, 1.5, -1.5)
    check("draw 2: its uniform registers", floats(draws[2]["uniforms"][0]["data"], 12) == middle + (1, 0.5, 1, 1, 0.5, 1, 1, 1) and draws[2]["uniforms"][0]["size"] == 4096, draws[2]["uniforms"])
    check("draw 4: its uniform registers", floats(draws[4]["uniforms"][0]["data"], 12) == middle + (0, 0, 1, 1, 0, 0, 0.5, 1))
    block = draws[6]["uniformBuffers"]
    check("draw 6: its uniform block", len(block) == 1 and block[0]["size"] == 64 and floats(block[0]["data"], 12) == middle + (0.25, 0.5, 0.75, 1) * 2 and block[0]["guestDiffers"] is None, block)
    quad = [0, 0, 0, 0, 1, 0, 1, 0, 1, 1, 1, 1, 0, 0, 0, 0, 1, 1, 1, 1, 0, 1, 0, 1]
    other = [v if i % 4 != 3 else 1 - v for i, v in enumerate(quad)]
    for number, wanted in ((2, quad), (3, quad), (4, other), (6, quad)):
        vertices = draws[number]["vertexBuffers"]
        check(f"draw {number}: its vertices", len(vertices) == 1 and vertices[0]["stride"] == 16 and struct.unpack(">24f", capture.blob(vertices[0]["data"])) == tuple(wanted) and
              vertices[0]["guestDiffers"] is None)
        check(f"draw {number}: its indices", struct.unpack("<6H", capture.blob(draws[number]["indices"])) == (3, 4, 5, 0, 1, 2))

    texture = draws[2]["textures"][0]
    content = capture.textures[texture["content"]]
    parts = capture.texture_parts(content)
    sizes = {(m, 0): (64 >> m, 64 >> m) for m in range(7)}
    check("the BC1 texture's mips", rc.format_name(content["vk"]) == "BC1_RGBA_UNORM" and {k: v[:2] for k, v in parts.items()} == sizes and not texture["gpuWritten"], content)
    second = [0xF800, 0x07E0, 0x001F, 0, 0, 0, 0]
    for (mip, _), (width, height, data) in parts.items():
        picture, _ = rc.to_image(content["vk"], width, height, data)
        wanted = bc1_texels(0xFFFF, second[mip])
        found = picture.convert("RGB").load()
        check(f"the BC1 texture's mip {mip}", all(near([v / 255 for v in found[x, y]], wanted[x % 4], 1.6 / 255) for y in range(height) for x in range(width)))
    texture = draws[5]["textures"][0]
    parts = capture.texture_parts(capture.textures[texture["content"]])
    check("the cube map's faces", texture["viewType"] in (3, 6) and len(parts) == 6 and
          all(parts[0, f][2] == bytes((32 * f, 255 - 32 * f, 64, 255)) * 256 for f in range(6)), {k: v[2][:4].hex() for k, v in parts.items()})
    texture = draws[7]["textures"][0]
    parts = capture.texture_parts(capture.textures[texture["content"]])
    check("the half-float target as a texture", texture["gpuWritten"] and texture["texture"] == draws[0]["targets"][0]["texture"] and
          parts[0, 0][2] == struct.pack("<4e", 0.25, 0.5, 0.75, 1) * 1024)
    for name, shader in capture.shaders.items():
        check(f"the GLSL of {name}", b"void main()" in (capture.blob(shader["glsl"]) or b""))
    check("the shaders' uniform modes", {capture.shaders["vs", draws[n]["vs"]]["uniformMode"] for n in (2, 6)} == {"registers", "buffers"})


def check_defaults(capture):
    draws = capture.draws
    values = ((0, 0, 0, 0), (0, 0, 0, 1), (1, 1, 1, 0), (1, 1, 1, 1)) * 2
    check("defaults: the draw list", len(draws) >= 8 and all(d["touched"] for d in draws[:8]), len(draws))
    for d, wanted in zip(draws[:8], values):
        probe = next(p for p in d["probes"] if p["target"] == "color0")
        found = rc.decode(d["targets"][0]["viewVk"], bytes.fromhex(probe["after"][CENTRE]))[0]
        check(f"defaults: draw {d['draw']} ({'a rectangle' if d['draw'] >= 4 else 'triangles'})", tuple(found) == wanted, found)
        vs = capture.blob(capture.shaders["vs", d["vs"]]["glsl"]).decode()
        check(f"defaults: draw {d['draw']}: the vertex shader writes the input", vs.count("passParameterSem7") == 2, vs.count("passParameterSem7"))


def check_replay(capture, work):
    out = work / "replay"
    shutil.rmtree(out, ignore_errors=True)
    out.mkdir(parents=True)
    if HAVE_LAYER:
        os.environ["REPLAY_VALIDATE"] = "1"
    for d in capture.draws:
        if not d["touched"]:
            continue
        results = rc.replay_draw(capture, d, out, None, quiet=True)
        points = {r[2] for r in results}
        check(f"draw {d['draw']}: the replay at all it reached", points == rc.drawn_points(d) and all(r[5] == "the same" for r in results), [r for r in results if r[5] != "the same"][:2])
    program = rc.build_replay(out)
    if HAVE_LAYER:
        for folder in sorted(out.glob("draw-*")):
            messages = rc.run_replay(program, folder)[1].get("validation", [])
            check(f"the replay's {folder.name}: the validation layer has nothing to say", not messages, messages[:1])
        # and the layer is heard: a scissor that starts before the target
        wrong = out / "wrong"
        shutil.copytree(out / "draw-2-glsl", wrong)
        text = (wrong / "draw.txt").read_text().replace("scissor 0 0", "scissor -1 0")
        (wrong / "draw.txt").write_text(text)
        check("the validation layer is heard", bool(rc.run_replay(program, wrong)[1].get("validation")))
    # a texture that is not in the capture: the replay must not blame anyone
    d = json.loads(json.dumps(next(d for d in capture.draws if d["touched"] and d["textures"])))
    for t in d["textures"]:
        t["content"] = None
    said = io.StringIO()
    with contextlib.redirect_stdout(said):
        rc.replay_draw(capture, d, out, None)
    check("a missing texture gives no answer", "no answer" in said.getvalue() and "DRIVER side" not in said.getvalue(), said.getvalue()[-300:])
    # another tint than the console's: the replay must see it
    d = json.loads(json.dumps(capture.draws[2]))
    data = bytearray(capture.blob(d["uniforms"][0]["data"]))
    struct.pack_into("<8f", data, 16, *([0.0, 0.0, 0.0, 1.0] * 2))
    folder = work / "changed"
    shutil.rmtree(folder, ignore_errors=True)
    shutil.copytree(capture.folder, folder)
    with open(folder / "blobs.bin", "ab") as blobs:
        packed = zlib.compress(bytes(data))
        d["uniforms"][0]["data"] = [blobs.tell(), len(packed), len(data)]
        blobs.write(packed)
    results = rc.replay_draw(rc.Capture(folder), d, out, None, quiet=True)
    check("a changed uniform gives another colour in the replay", any(r[5] == "DIFFERS" for r in results if r[2] == CENTRE), results[:2])


def check_decoder():
    """formats the scenes do not have"""
    inf, nan = float("inf"), float("nan")
    for vk, data, wanted in ((122, struct.pack("<I", 0x3C0 | 0x3C0 << 11 | 0x200 << 22), (1, 1, 2, 1)), (64, struct.pack("<I", 1023 | 3 << 30), (1, 0, 0, 1)),
                             (97, struct.pack("<4e", 1, inf, -inf, 0.5), (1, inf, -inf, 0.5)), (4, struct.pack("<H", 0xF800), (1, 0, 0, 1)), (44, bytes((0, 0, 255, 255)), (1, 0, 0, 1)),
                             (38, bytes((0x81, 0x7F, 0, 0x80)), (-1, 1, 0, -1)), (100, struct.pack("<f", nan), (nan, 0, 0, 1)), (124, b"\xff\xff", (1, 0, 0, 1))):
        found = rc.decode(vk, data)[0]
        check(f"{rc.format_name(vk)} decoded", all(a == b or (a != a and b != b) for a, b in zip(found, wanted)), found)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("work", type=Path)
    parser.add_argument("--rpx", required=True, type=Path)
    parser.add_argument("--host", required=True, type=Path)
    o = parser.parse_args()
    work = o.work.resolve()
    work.mkdir(parents=True, exist_ok=True)
    print(f"capture: {'with' if HAVE_LAYER else 'WITHOUT'} Khronos' validation layer")
    check_decoder()
    folder = run_scene(o.host, o.rpx, "capture", work)
    if folder:
        capture = rc.Capture(folder)
        check_scene(capture)
        check_replay(capture, work)
        rc.export(capture, work / "export", None)
    folder = run_scene(o.host, o.rpx, "defaults", work)
    if folder:
        check_defaults(rc.Capture(folder))
    for scene in ("2d", "3d"):
        folder = run_scene(o.host, o.rpx, scene, work)
        if not folder:
            continue
        with rc.Image.open(work / scene / "picture.ppm") as a, rc.Image.open(HERE / "expected" / f"gfx-{scene}.png") as b:
            check(f"{scene}: the captured frame's picture is the reference", a.size == b.size and a.convert("RGB").tobytes() == b.convert("RGB").tobytes())
            capture = rc.Capture(folder)
            content = capture.textures[capture.picture["content"]]
            saved, _ = rc.to_image(content["vk"], a.width, a.height, capture.texture_parts(content)[0, 0][2])
            check(f"{scene}: the picture in the capture is it too", saved.convert("RGB").tobytes() == b.convert("RGB").tobytes())
    print(f"capture: {s_checks} checks, {s_failed} failed: {'FAILED' if s_failed else 'passed'}")
    return 1 if s_failed else 0


if __name__ == "__main__":
    sys.exit(main())
