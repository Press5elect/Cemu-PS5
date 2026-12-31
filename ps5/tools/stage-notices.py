#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - the notices a title folder carries, and the check before one leaves the machine.
#
#   ps5/tools/stage-notices.py dist/PPSA99250            write LEGAL.txt, NOTICE.txt and licenses/
#   ps5/tools/stage-notices.py --check dist/PPSA99250    check a title folder (or an unpacked ZIP)
#
# Staging (ps5/tools/package.sh runs it) writes, from ps5/notices/components.json:
#   LEGAL.txt                 what the title is and is not, the licences, trademarks
#   NOTICE.txt                Cemu-PS5's notice (ps5/notices/NOTICE): Press5elect and the attribution term
#   licenses/README.txt       every part with its authors, licence and source
#   licenses/components.json  the same, with each part's source revision and the sha256 of its files
#   licenses/*                the licence texts the parts require
# "@NAME" in a part's source names a deps.lock pin; "@SOURCE" is this tree's revision. A licence text
# is a path in this tree, or one in a checkout the build reads (PS5_Mesa, PS5_Vulkan, PS5_PayloadSDK),
# read at the pinned revision with git show (the first of its revisions the checkout has), never from
# the checkout's files: the checkout is found as the build scripts find it (ps5/tools/build-radv.sh,
# setup-sdk.sh): the folder its variable names (PS5_MESA_DIR, PS5_VULKAN_DIR, PS5_PAYLOAD_SDK_FORK),
# else the one beside this repository, else build-radv.sh's clone in .deps/work/stack.
#
# The check fails when a file is there that is not on the package's list (ALLOWED below, the
# licence texts the parts name: anything else, a Wii U disc, title or key file, a console's
# settings or logs, a leftover test-run.txt, is refused), an executable file is not accounted for
# by a part, a notice or a licence text is missing, a file changed since the notices were written,
# the logo is not the owner's (its sha256), a part's source revision is unknown or a tree with
# uncommitted changes, or build-identity.txt names uncommitted changes or another revision than
# this tree's. A placeholder icon0.png (no owner art in ps5/sce_sys yet) is a warning.
#
# Crux2's ps5/tools/stage-notices.py (Press5elect), made for Cemu's parts.
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
from pathlib import Path

PS5 = Path(__file__).resolve().parent.parent
ROOT = PS5.parent

# Every file a package may hold, by its exact path; licenses/<text> for the texts the parts name.
REQUIRED = ("LEGAL.txt", "NOTICE.txt", "licenses/README.txt", "licenses/components.json", "eboot.bin",
            "sce_sys/param.json", "sce_sys/icon0.png", "sce_module/libc.prx", "build-identity.txt",
            "resources/fonts/MPLUS1-Regular.ttf",
            "resources/fonts/MPLUS1-Medium.ttf", "resources/fonts/MPLUS1-Bold.ttf",
            "resources/fonts/PS5Buttons.ttf", "resources/fonts/WiiUButtons.ttf",
            "resources/ui/cemu-banner.png", "resources/ui/cemu-button.png",
            "resources/sharedFonts/CafeCn.ttf", "resources/sharedFonts/CafeKr.ttf", "resources/sharedFonts/CafeStd.ttf",
            "resources/sharedFonts/CafeTw.ttf", "resources/cacert.pem", "resources/files.txt", "CHANGELOG.md",
            "symbols.txt")  # the program's function names (Debug > CPU Profiler; ps5/tools/make-symbols.py)
OPTIONAL = ("sce_sys/pic0.png", "sce_sys/pic1.png", "sce_sys/pic0.dds", "sce_sys/pic1.dds", "sce_sys/snd0.at9",
            "sandbox-elevator.elf")  # the USB-drive helper (ps5/tools/build-elevator.sh); accounted for by the "elevator" part
OPTIONAL += ("write-helper.elf",)  # the shader caches' writes (ps5/tools/build-broker.sh); the "write-helper" part
ALLOWED = set(REQUIRED) | set(OPTIONAL)
EXECUTABLE_SUFFIXES = {".bin", ".prx", ".elf", ".sprx", ".self", ".so"}
# The banner (ps5/art/cemu-banner.png, made by ps5/tools/make-logo-art.py).
BANNER_SHA256 = "423b5511ac3c04192ad247c08c7f3da48bb34858d3465374a127e9c388c3bb2d"
# The square logo (ps5/art/cemu-button.png, made by ps5/tools/make-logo-art.py).
BUTTON_SHA256 = "5317305481a9e4a44cb476aff3cea249dfd3e97b5341dd00f70722d6e92c423e"
# Where the corresponding source of every build is offered (GPL-3.0 section 6(d), MPL-2.0 3.2).
SOURCE_URL = "https://github.com/Press5elect/Cemu-PS5"


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as file:
        for block in iter(lambda: file.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def pins() -> dict:
    values = {}
    for line in (PS5 / "deps.lock").read_text().splitlines():
        match = re.match(r"^([A-Z0-9_]+)=([^ #]*)", line)
        if match:
            values["@" + match.group(1)] = match.group(2)
    revision = subprocess.run(["git", "-C", str(ROOT), "rev-parse", "HEAD"], capture_output=True, text=True)
    dirty = subprocess.run(["git", "-C", str(ROOT), "status", "--porcelain"],
                           capture_output=True, text=True)
    source = revision.stdout.strip() or "unknown"
    if dirty.stdout.strip():
        source += " with local changes"
    values["@SOURCE"] = source
    return values


def resolve(value: str, values: dict) -> str:
    return re.sub(r"@[A-Z0-9_]+", lambda match: values.get(match.group(0), "unknown"), value)


# A checkout's variable, as the build scripts read it.
CHECKOUT_VARIABLES = {"PS5_Mesa": "PS5_MESA_DIR", "PS5_Vulkan": "PS5_VULKAN_DIR", "PS5_PayloadSDK": "PS5_PAYLOAD_SDK_FORK"}


def checkout(name: str) -> Path | None:
    variable = CHECKOUT_VARIABLES[name]
    given = Path(os.environ[variable]) if os.environ.get(variable) else ROOT.parent / name
    for folder in (given, ROOT / ".deps/work/stack" / name):
        if (folder / ".git").exists():
            return folder
    return None


def licence_text(component: str, source, values: dict) -> tuple[bytes | None, str]:
    """A licence text's bytes and where they were read; None and the reason when they cannot be."""
    if isinstance(source, str):
        path = (ROOT / source).resolve()
        return (path.read_bytes(), source) if path.is_file() else (None, f"not found: {source}")
    folder = checkout(source["checkout"])
    if folder is None:
        variable = CHECKOUT_VARIABLES[source["checkout"]]
        return None, (f"no {source['checkout']} checkout ({variable}, ../{source['checkout']} or "
                      f".deps/work/stack/{source['checkout']}: ps5/tools/build-radv.sh makes the last)")
    tried = []
    for revision in source["revisions"]:
        revision = resolve(revision, values)
        shown = subprocess.run(["git", "-C", str(folder), "show", f"{revision}:{source['path']}"], capture_output=True)
        if shown.returncode == 0:
            return shown.stdout, f"{source['checkout']} {revision[:12]}:{source['path']}"
        tried.append(revision[:12])
    return None, f"{folder} has {source['path']} at none of {', '.join(tried)}"


def legal_text(identity: str, revision: str) -> str:
    return f"""Cemu-PS5 (PPSA99250) - legal notes
==================================

Cemu-PS5 by Press5elect is a port of Cemu, the Wii U emulator, to the PlayStation 5 as a homebrew
title. It is free software: Cemu is licensed under the Mozilla Public License 2.0 and the PS5 port
under the GNU General Public License 3.0 or later; licenses/README.txt names every part this title
is built from, with its licence and source, and licenses/ holds the licence texts.

This title contains no Nintendo software, firmware, keys or games, and none are needed to build it.
Play only games you own and dumped yourself from your own console, with keys from your own console.
Do not share games, keys or firmware: a package that carries any is not this title.

Wii U and Nintendo are trademarks of Nintendo. PlayStation and PS5 are trademarks of Sony
Interactive Entertainment. Cemu-PS5 is not affiliated with or endorsed by Nintendo, Sony
Interactive Entertainment or the Cemu project.

The corresponding source of this build is offered at {SOURCE_URL}, at revision {revision}
(the release's tag points to it), with the same licences. build-identity.txt names the revision and
every pinned input (build identity {identity}); licenses/README.txt names where each other part's
source is.

This title comes with ABSOLUTELY NO WARRANTY, to the extent permitted by the licences above.
"""


def stage(app: Path) -> int:
    values = pins()
    components = json.loads((PS5 / "notices/components.json").read_text())["components"]
    licenses = app / "licenses"
    if licenses.exists():
        shutil.rmtree(licenses)
    licenses.mkdir(parents=True)
    copied = {}
    records = []
    readme = [(PS5 / "notices/NOTICE").read_text().rstrip(), "", "The parts of this title", "=======================", ""]
    for component in components:
        texts_from = {}
        for name, source in component["texts"].items():
            text, where = licence_text(component["id"], source, values)
            if text is None:
                print(f"stage-notices: {component['id']}: licence text {name}: {where}", file=sys.stderr)
                return 1
            if name in copied and copied[name] != text:
                print(f"stage-notices: two different texts named {name}", file=sys.stderr)
                return 1
            copied[name] = text
            texts_from[name] = where
            (licenses / name).write_bytes(copied[name])
        artifacts = []
        for artifact in component["artifacts"]:
            path = app / artifact
            if not path.is_file():
                print(f"stage-notices: {component['id']}: {artifact} is not in {app}", file=sys.stderr)
                return 1
            artifacts.append({"path": artifact, "sha256": sha256(path)})
        source = {"url": resolve(component["source"]["url"], values),
                  "revision": resolve(component["source"]["revision"], values)}
        records.append({**component, "texts": texts_from, "source": source, "artifacts": artifacts})
        readme += [f"{component['name']}",
                   f"    licence:   {component['licence']}",
                   f"    copyright: {component['copyright']}"]
        if component["modifications"]:
            readme.append(f"    changes:   {component['modifications']}")
        readme += [f"    source:    {source['url']} at {source['revision']}",
                   f"    texts:     {', '.join(component['texts']) or '(none required)'}",
                   f"    in:        {', '.join(component['artifacts'])}", ""]
    identity_file = app / "build-identity.txt"
    identity = "unknown"
    if identity_file.is_file():
        identity = identity_file.read_text().splitlines()[0].removeprefix("identity: ")
    (licenses / "README.txt").write_text("\n".join(readme) + "\n")
    (licenses / "components.json").write_text(json.dumps(
        {"title": app.name, "build_identity": identity, "components": records}, indent=2, ensure_ascii=False) + "\n")
    shutil.copyfile(PS5 / "notices/NOTICE", app / "NOTICE.txt")
    (app / "LEGAL.txt").write_text(legal_text(identity, values["@SOURCE"]))
    print(f"notices: {len(records)} parts, {len(list(licenses.iterdir()))} files in {licenses.relative_to(app.parent)}")
    return 0


def identity_fields(path: Path) -> dict:
    fields = {}
    for line in path.read_text().splitlines():
        key, _, value = line.partition(": ")
        fields[key] = value
    return fields


def check(app: Path) -> int:
    problems, warnings = [], []
    manifest = app / "licenses/components.json"
    components = json.loads(manifest.read_text())["components"] if manifest.is_file() else []
    allowed = ALLOWED | {f"licenses/{text}" for component in components for text in component["texts"]}
    # Cemu's per-game profiles, exactly the set in bin/gameProfiles/default (package.sh).
    # Each under the lower-case name Cemu looks up (package.sh).
    profiles = {f"gameProfiles/default/{path.name.lower()}": path for path in (ROOT / "bin/gameProfiles/default").glob("*.ini")}
    allowed |= set(profiles)
    for profile, source in sorted(profiles.items()):
        if not (app / profile).is_file():
            problems.append(f"missing: {profile}")
        elif sha256(app / profile) != sha256(source):
            problems.append(f"{profile} is not Cemu's ({source.relative_to(ROOT).as_posix()})")
    for path in sorted(app.rglob("*")):
        relative = path.relative_to(app).as_posix()
        if path.is_file() and relative not in allowed:
            problems.append(f"not a file a package holds: {relative}")
        elif not path.is_file() and not path.is_dir():
            problems.append(f"not a regular file: {relative}")
    for required in REQUIRED:
        if not (app / required).is_file():
            problems.append(f"missing: {required}")
    logo = app / "resources/ui/cemu-banner.png"
    if logo.is_file() and sha256(logo) != BANNER_SHA256:
        problems.append("resources/ui/cemu-banner.png is not the banner (sha256)")
    button = app / "resources/ui/cemu-button.png"
    if button.is_file() and sha256(button) != BUTTON_SHA256:
        problems.append("resources/ui/cemu-button.png is not the square logo (sha256)")
    if not (PS5 / "sce_sys/icon0.png").is_file():
        warnings.append("sce_sys/icon0.png is a generated placeholder (no owner art in ps5/sce_sys yet)")
    identity = app / "build-identity.txt"
    if identity.is_file():
        fields = identity_fields(identity)
        source = fields.get("source", "")
        tree = pins()["@SOURCE"]
        if "uncommitted changes" in source:
            problems.append("build-identity.txt: built from a tree with uncommitted changes")
        if source.split(" ")[0] != tree.split(" ")[0]:
            problems.append(f"build-identity.txt: built from {source.split(' ')[0] or 'unknown'}, this tree is {tree}")
    if components:
        covered = set()
        for component in components:
            revision = component["source"]["revision"]
            if "unknown" in revision or "unknown" in component["source"]["url"]:
                problems.append(f"{component['id']}: the revision of its source is unknown")
            if "with local changes" in revision:
                problems.append(f"{component['id']}: built from a tree with uncommitted changes")
            for text in component["texts"]:
                if not (app / "licenses" / text).is_file():
                    problems.append(f"{component['id']}: licence text missing: licenses/{text}")
            for artifact in component["artifacts"]:
                covered.add(artifact["path"])
                path = app / artifact["path"]
                if not path.is_file():
                    problems.append(f"{component['id']}: {artifact['path']} is not in the package")
                elif sha256(path) != artifact["sha256"]:
                    problems.append(f"{component['id']}: {artifact['path']} changed since the notices were written")
        for path in sorted(app.rglob("*")):
            relative = path.relative_to(app).as_posix()
            if path.is_file() and path.suffix.lower() in EXECUTABLE_SUFFIXES and relative not in covered:
                problems.append(f"an executable file no part accounts for: {relative}")
    for warning in warnings:
        print(f"warning: {warning}", file=sys.stderr)
    for problem in problems:
        print(f"FAILED: {problem}", file=sys.stderr)
    if not problems:
        print(f"release check: {app} passes ({sum(1 for p in app.rglob('*') if p.is_file())} files"
              f"{', ' + str(len(warnings)) + ' warning(s)' if warnings else ''})")
    return 1 if problems else 0


def main() -> int:
    arguments = sys.argv[1:]
    checking = bool(arguments) and arguments[0] == "--check"
    if checking:
        arguments = arguments[1:]
    if len(arguments) != 1 or not Path(arguments[0]).is_dir():
        print("usage: stage-notices.py [--check] <title folder>", file=sys.stderr)
        return 2
    app = Path(arguments[0]).resolve()
    return check(app) if checking else stage(app)


if __name__ == "__main__":
    sys.exit(main())
