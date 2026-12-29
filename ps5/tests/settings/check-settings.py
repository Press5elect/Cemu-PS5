#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
"""Cemu-PS5 - the launcher settings' inventory test.

    check-settings.py DUMP.json [--bless]

DUMP.json is what settings_dump prints from src/platform/ps5/ui/Settings.cpp. It is checked against
the baseline (inventory.json beside this file) and against Cemu's own source:

  - no setting of the baseline is gone (matched by section and key, never by label), and none has a
    different default or number of choices (the values the config keeps), or a different choice
    name at an index (after " (recommended)" is taken off): the config keeps a choice by its index,
    so a renamed or reordered choice would flip what a user saved;
  - an "exact" row's label is Cemu's, byte for byte, on the line its source names (file:line at the
    pin, inside _("...") or "...");
  - a "written" row follows the owner's naming rule: a Title Case label; a description of one to three
    sentences that starts with what the option does ("When enabled, ..." for a switch); American
    spelling; none of the words a setting of Cemu's would never use; the default choice marked
    "(recommended)" as Cemu marks one, except an on/off pair ("Disabled"/"Enabled", Cemu's own).

Changed labels and descriptions are listed, not failed; a changed choice name fails until blessed. --bless writes the dump as the new
baseline (for a change meant to remove or change a setting; say what changed and why in the commit).
"""
import json
import re
import sys
from pathlib import Path

here = Path(__file__).resolve().parent
root = here.parents[2]

SMALL = {"a", "an", "and", "as", "at", "by", "for", "in", "of", "on", "or", "the", "to", "with"}
VERBS = ("Determines", "Sets", "Returns", "Saves", "Ends", "Shows", "Enables", "Uses", "Runs", "Selects", "Controls", "Applies",
         "Reduces", "Allows", "Prevents", "Forces", "Changes", "Creates", "Displays", "Moves", "Switches",
         "When enabled", "When disabled")
BANNED = [r"\bPS5-only\b", r"Cemu-PS5's own", r"\bour\b", r"\bnew\b", r"\bnow\b", r"\bexperimental\b",
          r"takes effect at the next start", r"\bv?\d+\.\d+(\.\d+)?\b", r"\bM\d+\b", r"\bF-M\d+\b",
          r"\bcrux2\b", r"\bogbox\b", r"\bas before\b", r"\bowner\b"]
BRITISH = [r"\bcolour", r"\bcentre", r"\bfavourite", r"\bbehaviour", r"\blicence\b", r"\bgrey\b",
           r"\b\w+ise[sd]?\b(?<!\bwise)(?<!\bnoise)(?<!\botherwise)(?<!\bprecise)(?<!\bpromise)(?<!\bexercise)(?<!\bcompromise)(?<!\bmise)(?<!\bdise)",
           r"\banalys(e|ing)\b", r"\bcatalogue\b", r"\bdialogue\b"]
ON_OFF = ["Disabled", "Enabled"]


def title_case(label):
    words = re.split(r"[ /]+", label)
    for i, word in enumerate(words):
        for part in word.split("-"):
            if not part or not part[0].isalpha():
                continue
            if i > 0 and part.lower() in SMALL and part == part.lower():
                continue
            if not part[0].isupper():
                return False
    return True


def sentences(text):
    return [s for s in re.split(r"(?<=[.!?])\s+", text.strip()) if s]


def check_description(name, description, problems):
    count = len(sentences(description))
    if not 1 <= count <= 3:
        problems.append(f"{name}: description has {count} sentences (1 to 3)")
    if not description.startswith(VERBS):
        problems.append(f"{name}: description does not start with what the option does: {description[:40]!r}")
    for pattern in BANNED + BRITISH:
        if re.search(pattern, description, re.I):
            problems.append(f"{name}: wording {pattern!r} in the description")


def check_written(row, problems):
    name = f"{row['section']}/{row['key']}"
    words = " ".join([row["label"], row["description"]] + row["choices"])
    if not title_case(row["label"]):
        problems.append(f"{name}: label is not Title Case: {row['label']!r}")
    for choice in row["choices"]:
        if not title_case(re.sub(r"\s*\(recommended\)$", "", choice)):
            problems.append(f"{name}: choice is not Title Case: {choice!r}")
    check_description(name, row["description"], problems)
    for pattern in BANNED:
        if re.search(pattern, words, re.I):
            problems.append(f"{name}: banned wording {pattern!r}")
    for pattern in BRITISH:
        if re.search(pattern, words, re.I):
            problems.append(f"{name}: not American spelling ({pattern!r})")
    choices = row["choices"]
    # (an entry of the In-Game Menu is an action: it has no choices)
    if choices and choices != ON_OFF:
        default = choices[row["default"]] if 0 <= row["default"] < len(choices) else ""
        if not default.endswith("(recommended)"):
            problems.append(f"{name}: the default choice is not marked (recommended): {default!r}")
        for i, choice in enumerate(choices):
            if i != row["default"] and "(recommended)" in choice:
                problems.append(f"{name}: a choice that is not the default is marked (recommended)")


def check_exact(row, problems):
    name = f"{row['section']}/{row['key']}"
    m = re.fullmatch(r"(.+):(\d+)", row["source"])
    if not m:
        problems.append(f"{name}: exact row without a file:line source")
        return
    path = root / m.group(1)
    try:
        line = path.read_text(encoding="utf-8", errors="replace").splitlines()[int(m.group(2)) - 1]
    except (OSError, IndexError):
        problems.append(f"{name}: source {row['source']} not readable")
        return
    quoted = json.dumps(row["label"])  # the label as a C string literal would carry it
    if quoted not in line and quoted not in line.replace('"&', '"'):  # (a menu entry's shortcut mark)
        problems.append(f"{name}: label {row['label']!r} is not Cemu's at {row['source']}: {line.strip()}")
    # its choices and its description (Cemu's tooltip) are Cemu's too, in the same file; a device's
    # name may come from the audio API's file (choice_source), a slider's step from Cemu's format
    # string ("%dms", "%d%%")
    text = path.read_text(encoding="utf-8", errors="replace")
    other = ""
    if row.get("choice_source"):
        try:
            other = (root / row["choice_source"]).read_text(encoding="utf-8", errors="replace")
        except OSError:
            problems.append(f"{name}: choice source {row['choice_source']} not readable")
    for words in row["choices"]:
        if json.dumps(words) in text or (other and json.dumps(words) in other):
            continue
        if re.fullmatch(r"\d+ms", words) and '"%dms"' in text:
            continue
        if re.fullmatch(r"\d+%", words) and '"%d%%"' in text:
            continue
        problems.append(f"{name}: {words!r} is not in {m.group(1)}")
    if row.get("description_origin") == "written":
        # Cemu has no tooltip for it: the description is written in Cemu's style
        check_description(name, row["description"], problems)
    elif json.dumps(row["description"]) not in text:
        problems.append(f"{name}: {row['description']!r} is not in {m.group(1)}")


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    dump = json.loads(Path(sys.argv[1]).read_text())
    baseline_path = here / "inventory.json"
    if "--bless" in sys.argv:
        baseline_path.write_text(json.dumps(dump, indent=2) + "\n")
        print(f"blessed {len(dump)} settings into {baseline_path}")
        return 0
    baseline = json.loads(baseline_path.read_text())
    problems, notes = [], []
    current = {(r["section"], r["key"]): r for r in dump}
    if len(current) != len(dump):
        problems.append("two settings share a section and key")
    for old in baseline:
        key = (old["section"], old["key"])
        new = current.get(key)
        if new is None:
            problems.append(f"{key[0]}/{key[1]} ({old['label']}) is gone")
            continue
        if new.get("stored") != old.get("stored"):
            problems.append(f"{key[0]}/{key[1]}: the values kept in settings.xml changed")
        if new["default"] != old["default"] or len(new["choices"]) != len(old["choices"]):
            problems.append(f"{key[0]}/{key[1]}: default or choice values changed")
        else:
            plain = lambda choice: re.sub(r"\s*\(recommended\)$", "", choice)
            for index, (was, now) in enumerate(zip(old["choices"], new["choices"])):
                if plain(was) != plain(now):
                    problems.append(f"{key[0]}/{key[1]}: choice {index} is {plain(now)!r}, saved values mean {plain(was)!r} "
                                    "(bless the baseline if this is meant)")
        for field in ("label", "description", "choices", "category"):
            if new[field] != old[field]:
                notes.append(f"{key[0]}/{key[1]}: {field} changed: {old[field]!r} -> {new[field]!r}")
    for key in current.keys() - {(r["section"], r["key"]) for r in baseline}:
        notes.append(f"{key[0]}/{key[1]}: not in the baseline (new setting)")
    for row in dump:
        if not row["description"]:
            problems.append(f"{row['section']}/{row['key']}: no description")
        (check_exact if row["origin"] == "exact" else check_written)(row, problems)
    for note in notes:
        print("note:", note)
    for problem in problems:
        print("FAIL:", problem)
    print(f"settings inventory: {len(dump)} settings, {len(baseline)} in the baseline, "
          f"{sum(r['origin'] == 'exact' for r in dump)} with Cemu's exact words: "
          f"{'FAIL' if problems else 'pass'}")
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
