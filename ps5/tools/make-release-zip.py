#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - a release's two files, from the built title folder (after Crux2's tool of this name).
#
#   ps5/tools/make-release-zip.py [--date YYYY-MM-DD] [--out DIR]
#
# Writes into DIR (default dist/release-v<version>):
#
#   Cemu-PS5-v<version>.zip   dist/PPSA99250/, every entry open to all users (777: the console starts a title
#                             only so) and with the same timestamp. It is unpacked again and the release check
#                             (stage-notices.py --check) runs on the copy.
#   SHA256SUMS                its checksum
#
# System Updates (src/platform/ps5/updates/TitleUpdate.h) finds a release by these names. Order: ps5/VERSION
# and ps5/CHANGELOG.md, the commit, its tag v<version>, PS5_RELEASE=1 ps5/tools/build.sh (a build without the
# tag calls itself a developer build), this tool, the release on GitHub.
import argparse
import hashlib
import json
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile
from datetime import datetime, timezone
from pathlib import Path

PS5 = Path(__file__).resolve().parent.parent
ROOT = PS5.parent


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as file:
        for block in iter(lambda: file.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def check(app: Path) -> None:
    if subprocess.run([sys.executable, str(PS5 / "tools/stage-notices.py"), "--check", str(app)]).returncode != 0:
        raise SystemExit(f"{app}: the release check fails")


def pack(app: Path, out: Path, stamp: tuple) -> None:
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for path in [app, *sorted(app.rglob("*"), key=lambda p: p.relative_to(app).as_posix())]:
            name = path.relative_to(app.parent).as_posix()
            info = zipfile.ZipInfo(name + "/" if path.is_dir() else name, date_time=stamp)
            info.create_system = 3
            if path.is_dir():
                info.external_attr = (0o40777 << 16) | 0x10
                archive.writestr(info, b"")
                continue
            info.external_attr = 0o100777 << 16
            info.compress_type = zipfile.ZIP_DEFLATED
            with path.open("rb") as source, archive.open(info, "w") as sink:
                shutil.copyfileobj(source, sink, 1 << 20)


def main() -> int:
    parser = argparse.ArgumentParser(description="Pack the title folder as a release.")
    parser.add_argument("--date", default=datetime.now(timezone.utc).strftime("%Y-%m-%d"), help="every entry's date")
    parser.add_argument("--out", type=Path)
    args = parser.parse_args()
    version = (PS5 / "VERSION").read_text().strip()
    app = ROOT / "dist" / json.loads((PS5 / "sce_sys/param.json").read_text())["titleId"]
    if not (app / "eboot.bin").is_file():
        raise SystemExit(f"no {app}/eboot.bin: run ps5/tools/build.sh first")
    if not re.search(rf"^## v{re.escape(version)}\b", (app / "CHANGELOG.md").read_text(), re.M):
        raise SystemExit(f"ps5/CHANGELOG.md has no entry for v{version}")
    check(app)
    out = args.out or ROOT / "dist" / f"release-v{version}"
    out.mkdir(parents=True, exist_ok=True)
    whole = out / f"Cemu-PS5-v{version}.zip"
    pack(app, whole, (*(int(part) for part in args.date.split("-")), 0, 0, 0))
    with tempfile.TemporaryDirectory() as scratch:
        with zipfile.ZipFile(whole) as archive:
            archive.extractall(scratch)  # each entry's checksum is checked as it is read
        check(Path(scratch) / app.name)
    (out / "SHA256SUMS").write_text(f"{sha256(whole)}  {whole.name}\n")
    print(f"{whole}: {whole.stat().st_size / 1048576:.1f} MiB, sha256 {sha256(whole)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
