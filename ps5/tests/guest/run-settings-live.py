#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 settings test - which settings of a game apply while it runs, found by changing each one while it runs.
#
#   run-settings-live.py WORK --titles FOLDER --host cemu-guest-host [--only TEXT] [--jobs N]
#
# FOLDER is what build.sh made. The settings title (settings/settings_main.c) is installed with an update, a library
# in cafeLibs and one community patch of every kind; then every setting of the In-Game Menu's Game Settings, Overlay
# and Community Patches is changed in a run of its own (host/live_settings.cpp says what a run does and measures), every
# value of the Settings pages a game uses is changed between two games, and what can be seen, heard or counted of it is compared:
#   at once     it changed with the menu alone;
#   could be    not with the menu, but once the running emulator read it anew;
#   the game    only when the game was started again;
#   Cemu        only when Cemu was started again.
# The test fails when the menu says something else than what was measured, or a setting could not be seen at all.
import argparse
import concurrent.futures
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

from PIL import Image

HERE = Path(__file__).resolve().parent
BASE = 0x00050000FFCE5100  # as make-test-titles.py: a range no released title uses
PHASES = ("before", "menu", "reread", "next", "alone")


def write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(data if isinstance(data, bytes) else data.encode())


def title(folder, rpx, kind, program="cemu-settings-test.rpx", arguments=""):
    version, app = (0, 0x80000000) if kind == "base" else (16, 0x0800001B)
    number = BASE if kind == "base" else BASE | 0xE00000000
    write(folder / "code/app.xml", f"""<?xml version="1.0" encoding="utf-8"?>
<app type="complex" access="777">
  <version type="unsignedInt" length="4">16</version>
  <os_version type="hexBinary" length="8">000500101000400A</os_version>
  <title_id type="hexBinary" length="8">{number:016X}</title_id>
  <title_version type="hexBinary" length="2">{version:04X}</title_version>
  <sdk_version type="unsignedInt" length="4">21204</sdk_version>
  <app_type type="hexBinary" length="4">{app:08X}</app_type>
  <group_id type="hexBinary" length="4">0000FFCE</group_id>
</app>
""")
    write(folder / "code/cos.xml", f"""<?xml version="1.0" encoding="utf-8"?>
<app type="complex" access="777">
  <version type="unsignedInt" length="4">1</version>
  <argstr type="string" length="4096">{(program + " " + arguments).strip()}</argstr>
</app>
""")
    write(folder / "meta/meta.xml", f"""<?xml version="1.0" encoding="utf-8"?>
<menu type="complex" access="777">
  <version type="unsignedInt" length="4">33</version>
  <product_code type="string" length="32">WUP-P-CE5S</product_code>
  <company_code type="string" length="8">0001</company_code>
  <title_id type="hexBinary" length="8">{number:016X}</title_id>
  <title_version type="hexBinary" length="4">{version:04X}</title_version>
  <region type="hexBinary" length="4">FFFFFFFF</region>
  <longname_en type="string" length="512">Settings Test</longname_en>
  <shortname_en type="string" length="256">Settings Test</shortname_en>
  <publisher_en type="string" length="256">Test Publisher A</publisher_en>
</menu>
""")
    write(folder / "code" / program, rpx)
    write(folder / ("content/base.txt" if kind == "base" else "content/update-only.txt"), "cemu-test\n")


def pack(folder, name, rest, preset=""):
    write(folder / "rules.txt", f"""[Definition]
titleIds = *
name = {name}
path = "Cemu-PS5 Tests/Live/{name}"
description = Used by the host tests.
version = 7
{preset}
{rest}
""")


def packs(folder, address, shaders, on):
    pack(folder / "size", "Resolution", """[TextureRedefine]
width = 1280
height = 720
formats = 0x01a,0x41a
overwriteWidth = 640
overwriteHeight = 360""")
    pack(folder / "code", "Code Patch", "")
    write(folder / "code/patch_value.asm", f"[Value]\nmoduleMatches = rpx\n0x{address:08X} = li r3, 2\n")
    pack(folder / "rate", "10 FPS", "[Control]\nvsyncFrequency = 10")
    pack(folder / "output", "Output Shader", "")
    write(folder / "output/output.glsl", "void outputShader()\n{\n\tcolorOut0 = vec4(texture(textureSrc, passUV).bgr, 1.0);\n}\n")
    pack(folder / "file", "Replaced File", "")
    write(folder / "file/content/live-pack.txt", "cemu-test\n")
    if shaders:
        def replaced(path, source, line):
            name, text = source
            end = text.rindex("}")
            write(folder / path / name, text[:end] + line + "\n" + text[end:])
        pack(folder / "shader", "Shader", "")
        replaced("shader", shaders["picture"], "passPixelColor0 = passPixelColor0.bgra;")
        # one that is on when the game starts, with presets: turned off, and another preset
        pack(folder / "on", "Shader On", "[Default]\n$blue = 1.0\n\n[Preset]\nname = A\n$blue = 1.0\n\n[Preset]\nname = B\n$blue = 0.5", "default = true\n" if on else "")
        replaced("on", shaders["square"], "passPixelColor0.b = float($blue);")


def install(work, titles, shaders=None, on=True):
    """A work folder with the title, its update, the library and the packs (off, but for Shader On)"""
    shutil.rmtree(work, ignore_errors=True)
    rpx = (titles / "cemu-settings-test.rpx").read_bytes()
    title(work / "games/base", rpx, "base")
    title(work / "games/update", rpx, "update")
    write(work / "cemu/cafeLibs/settingslib.rpl", (titles / "settingslib.rpl").read_bytes())
    nm = Path(os.environ.get("DEVKITPRO", "/opt/devkitpro")) / "devkitPPC/bin/powerpc-eabi-nm"
    symbols = subprocess.run([nm, titles / "cemu-settings-test.elf"], capture_output=True, text=True, check=True).stdout
    address = int(re.search(r"^(\w+) T settings_patch_target$", symbols, re.M).group(1), 16)
    packs(work / "packs", address, shaders, on)


# The settings.xml a run starts with: a TV larger than the picture (the filter shows), the overlay on for its scale,
# two screens for the second one's place and size, a GamePad device for its volume.
def settings(name):
    values = {"Display": {}, "Graphic": {"UpscaleFilter": 0, "AsyncCompile": "false"}, "Audio": {"TVVolume": 50, "PadVolume": 50, "PadDevice": "", "TVDevice": "default"}}
    if "Second Screen" in name or name == "list":  # the list: every row there is
        values["Display"]["ScreenLayout"] = 1
    if name.endswith("Gamepad: Volume") or name == "list":
        values["Audio"]["PadDevice"] = "pad_speaker"
    if name == "Overlay > Scale":
        values["Graphic"]["Overlay"] = {"Position": 1, "FPS": "true", "DrawCalls": "false", "RAMUsage": "false", "VRAMUsage": "false"}

    def xml(tree):
        return "".join(f"<{k}>{xml(v) if isinstance(v, dict) else v}</{k}>" for k, v in tree.items())
    return f'<?xml version="1.0" encoding="UTF-8"?>\n<content>{xml(values)}</content>\n'


def run(host, titles, work, what, log, tag, first=True):
    command = [str(host), "--rpx", str(titles / "cemu-settings-test.rpx"), "--games", str(work / "games"), "--work", str(work / "cemu"), "--graphic-pack-folder",
               str(work / "packs"), "--output", "1920x1080", "--live", what, "--shown-out", str(work / tag)]
    config = work / "cemu/config/settings.xml"
    if first:
        write(work / "start.xml", settings(what.split("=")[0]))
        command += ["--settings", str(work / "start.xml")]
    elif config.exists():
        shutil.copy(config, work / "kept.xml")
        command += ["--settings", str(work / "kept.xml")]
    with open(log, "a") as f:
        try:
            status = subprocess.run(command, stdout=f, stderr=subprocess.STDOUT, timeout=120).returncode
        except subprocess.TimeoutExpired:
            status = "a HANG"
    return status


def measure(work, log):
    """{phase: {what: value}} of the runs in `log`"""
    text = open(log, errors="replace").read()
    phases = {}
    for name in PHASES:
        block = re.search(rf"^live: {name} begins\n(.*?)^live: {name} (rendered=[^\n]*)$", text, re.S | re.M)
        if not block:
            continue
        values = dict(re.findall(r"(\w+)=(\S+)", block.group(2)))
        lines = re.findall(r"settings: turn (\d+) rate (\d+) patch (\d+) library (\d+) synced (\d+) heard (-?\d+)", block.group(1))
        if lines:  # the last ones: the first may have begun before the phase
            tail = lines[1:] or lines
            values["turn"] = sorted(int(l[0]) for l in tail)[len(tail) // 2]
            values["speed"] = sorted(int(l[1]) for l in tail)[len(tail) // 2]
            values["patch"], values["library"], values["synced"], values["heard"] = lines[-1][2:6]
        shot = work / f"live-{name}.ppm"
        if shot.exists():
            values["image"] = Image.open(shot).convert("RGB")
            values["image"].load()
        phases[name] = values
    # the draws left out while their pipeline compiled
    skipped = 0
    for log_file in (work / "cemu").glob("log*.txt"):
        for name, n in re.findall(r"live phase (\w+) ends: (\d+) draw\(s\) skipped", open(log_file, errors="replace").read()):
            if name in phases:
                phases[name]["skipped"] = int(n)
    return phases


# What shows a setting: a value of a phase's measurements, made comparable
def squares(v):
    """red of the square of the shader made at the start, and of the newest one (TV 1920x1080)"""
    return tuple("Wii U" if v["image"].getpixel((x, 270))[0] > 60 else "IEEE" for x in (1170, 1470))


def picture(v):
    return v["image"].resize((480, 270), Image.BOX)


def sound(key, what):
    def value(v):
        m = re.fullmatch(r"(\d+)/(\d+)@(\d+)Hz", v.get(key, ""))
        if not m:
            return "silent"
        left, right, tone = map(int, m.groups())
        if left < 20:
            return "silent"
        return {"level": round(left / 100), "sides": f"{right / left:.1f} {'1 kHz' if abs(tone - 1000) < 60 else f'{tone} Hz: WRONG'}", "there": "sound"}[what]
    return value


def tv_device(v):
    return "main " + sound("port0", "there")(v) + ", controller " + sound("port4", "there")(v)


SHOWN_BY = {  # setting: (steps, what shows it, how it is worked out)
    "General > Load shared libraries": (1, "library found", lambda v: v["library"]),
    "General > Launch with gamepad view": (1, "screen on the TV", lambda v: v["gamepad"]),
    "General > Use Update": (1, "the update's file", lambda v: v["update"]),
    "CPU > Mode": (2, "scheduler threads", lambda v: v["threads"]),
    "CPU > Thread quantum": (3, "work between two turns", lambda v: round(v["turn"] / 1000)),
    "Graphic > Screen Layout": (1, "the picture", picture),
    "Graphic > Second Screen Position": (1, "the picture", picture),
    "Graphic > Second Screen Size": (2, "the picture", picture),
    "Graphic > Upscale filter": (1, "the picture", lambda v: v["image"].crop((150, 150, 900, 900))),
    "Graphic > Async shader compile": (1, "draws left out", lambda v: v["skipped"] > 0),
    "Graphic > Full sync at GX2DrawDone()": (1, "a result there when GX2DrawDone is back", lambda v: v["synced"]),
    "Graphic > Shader multiplication accuracy": (1, "old and new shaders", squares),
    "Audio > Latency": (4, "blocks the sound stream holds", lambda v: f'{v["latency"]} ({v["queued"]} ms queued)'),
    "Audio > TV: Device": (1, "sound on", tv_device),
    "Audio > TV: Channels": (-1, "the sides", sound("port0", "sides")),
    "Audio > TV: Volume": (6, "loudness", sound("port0", "level")),
    "Audio > Gamepad: Device": (2, "sound on the controller", sound("port4", "there")),
    "Audio > Gamepad: Volume": (6, "loudness", sound("port4", "level")),
    "Controls > Own Controllers": (1, "controllers in use", lambda v: v["controllers"]),
    "Overlay > Position": (1, "the picture", picture),
    "Overlay > Scale": (4, "the picture", picture),
    "Community Patches > Resolution": (1, "rendered size", lambda v: v["rendered"]),
    "Community Patches > Code Patch": (1, "the patched value", lambda v: v["patch"]),
    "Community Patches > 10 FPS": (1, "pictures a second", lambda v: "10" if float(v["rate"]) < 14 else "more"),
    "Community Patches > Output Shader": (1, "the picture", picture),
    "Community Patches > Replaced File": (1, "the pack's file", lambda v: v["packfile"]),
    "Community Patches > Shader": (1, "the picture", picture),
    "Community Patches > Shader On": (1, "the picture", picture),
    "Community Patches > Shader On > preset": (1, "the picture", picture),
}
# the same values on the launcher's Settings pages
SHOWN_BY |= {"Settings > " + ("CPU Mode" if name == "CPU > Mode" else name.split(" > ")[1]): how for name, how in SHOWN_BY.items()
             if name.split(" > ")[0] in ("CPU", "Graphic", "Audio") and name not in ("CPU > Thread quantum", "Graphic > Shader multiplication accuracy")}
# the title's start-up sound has an output of its own beside the title's (that it is heard: run-loading-test.py)
SHOWN_BY["Settings > Enable intro sound"] = (1, "start-up sound", lambda v: {"1": "no", "2": "played"}.get(v["opened"], f'{v["opened"]} outputs: WRONG'))

# the title has the GamePad's microphone open; the stand-in for the DualSense's hears a tone (host/live_settings.cpp)
SHOWN_BY["Settings > Microphone: Device"] = (-1, "the microphone", lambda v: "silence" if v["heard"] == "0" else "the DualSense's tone" if 9000 < int(v["heard"]) < 11500 else f'{v["heard"]}: WRONG')


def same(a, b):
    if isinstance(a, str) and a.endswith(" ms queued)"):  # how much is queued swings with the PC's load
        return a.split()[0] == b.split()[0]
    if isinstance(a, Image.Image):
        from PIL import ImageChops
        extrema = ImageChops.difference(a, b).getextrema()
        return max(high for _, high in extrema) <= 6
    if isinstance(a, int) and isinstance(b, int) and not isinstance(a, bool):
        return abs(a - b) <= max(1, 0.15 * max(a, b))
    return a == b


def text(value):
    return "" if isinstance(value, Image.Image) else str(value)


def judge(phases, shows):
    values = {p: shows(phases[p]) for p in PHASES if p in phases}
    before = values["before"]
    changed = {p: not same(before, v) for p, v in values.items()}
    if changed.get("menu"):
        verdict = "at once"
    elif changed.get("reread") and same(values["reread"], values["next"]):
        verdict = "could be at once"
    elif changed["next"]:
        verdict = "the game"
    elif changed.get("alone"):
        verdict = "Cemu"
    else:
        verdict = "NOT SEEN"
    return verdict, "; ".join(f"{p} {text(v) or ('changed' if changed[p] else 'the same')}" for p, v in values.items())


def one(host, titles, root, setting, told, shader, quick):
    number, name = setting
    steps, what, shows = SHOWN_BY[name]
    work = root / f"{number:02d}"
    install(work, titles, shader, on="Shader On" in name)
    if name.endswith("Enable intro sound"):
        for folder in ("base", "update"):  # flags, the sample it repeats from, a second of a square wave
            (work / "games" / folder / "meta/bootSound.btsnd").write_bytes(bytes([0, 0, 0, 2, 0, 0, 0, 0]) + (bytes([32, 0] * 96) + bytes([224, 0] * 96)) * 500)
    log = work / "run.log"
    status = run(host, titles, work, f"{name}={steps}", log, "live")
    seen = {p: shows(v) for p, v in measure(work, log).items()} if quick and status == 0 else {}
    if status == 0 and not ("next" in seen and not same(seen["before"], seen["next"])):
        shutil.copy(work / "cemu/log.txt", work / "cemu/log-first.txt")  # Cemu begins a new one
        status = run(host, titles, work, "none", log, "live", first=False)
    phases = measure(work, log)
    wanted = ("before", "next", "alone") if name.startswith("Settings > ") else PHASES
    if quick:
        wanted = wanted[:-1]
    if status != 0 or not all(p in phases for p in wanted):
        return name, told, f"the run FAILED (status {status}; {log})", what, ""
    verdict, values = judge(phases, shows)
    return name, told, verdict, what, values


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("work", type=Path)
    parser.add_argument("--titles", type=Path, required=True)
    parser.add_argument("--host", type=Path, required=True)
    parser.add_argument("--only", default="")
    parser.add_argument("--jobs", type=int, default=1)
    parser.add_argument("--quick", action="store_true", help="start Cemu again only for a setting the game's restart did not change")
    args = parser.parse_args()
    root = args.work.resolve()
    first = root / "list"
    install(first, args.titles)
    # two pixel shaders as Cemu translates them: the shader packs replace them
    log = first / "run.log"
    run(args.host, args.titles, first, "dump", log, "live")
    shader = {}
    for path in (first / "cemu/dump/shaders").glob("*_ps.txt"):
        source = path.read_text(errors="replace")
        if "texture(" in source:
            shader["picture"] = (path.name, source)
        elif "R4f.y = 0.25" in source:  # 0.25, the first square's green
            shader["square"] = (path.name, source)
    if len(shader) != 2:
        sys.exit(f"settings: the title's shaders were not dumped ({log})")
    install(first, args.titles, shader)
    run(args.host, args.titles, first, "list", log, "live")
    listed = [(name, told == "1") for told, name in re.findall(r"^live: setting (\d) (.*)$", open(log, errors="replace").read(), re.M)]
    if not listed:
        sys.exit(f"settings: the settings could not be listed ({log})")
    unknown = [name for name, _ in listed if name not in SHOWN_BY]
    chosen = [(i, name, told) for i, (name, told) in enumerate(listed) if name in SHOWN_BY and args.only in name]
    failed = len(unknown)
    for name in unknown:
        print(f"settings: {name}: no way to see it is known here: FAILED")
    timed = [c for c in chosen if c[1].endswith("FPS")]  # pictures a second: on their own, after the others

    def results():
        with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
            yield from pool.map(lambda c: one(args.host, args.titles, root, c[:2], c[2], shader, args.quick), [c for c in chosen if c not in timed])
        for c in timed:
            yield one(args.host, args.titles, root, c[:2], c[2], shader, args.quick)
    if chosen:
        for name, told, verdict, what, values in results():
            right = verdict == ("the game" if told else "at once")
            failed += 0 if right else 1
            print(f"settings: {name}: the menu says {'restart the game' if told else 'at once'}, measured: {verdict} ({what}: {values}): {'passed' if right else 'FAILED'}", flush=True)
    print(f"settings: {len(chosen)} changed in a running title, {failed} not as the menu says")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
