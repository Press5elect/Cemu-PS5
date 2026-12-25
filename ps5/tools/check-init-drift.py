#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 Press5elect
# Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#
# Cemu-PS5 - does the headless init still follow Cemu's start-up? (ROADMAP M2; run at every upstream merge)
#
#   ps5/tools/check-init-drift.py [--list]
#
# The PC starts in CemuApp::OnInit (src/gui/wxgui/CemuApp.cpp), which calls CemuCommonInit
# (src/main.cpp). The console's src/platform/ps5/frontend/Init.cpp follows both and marks each step
# with a comment, "// OnInit: <call>" or "// CemuCommonInit: <call>". This reads every call in the
# two upstream functions, in order, and checks that each one is either a marked step of Init.cpp, in
# the same order, or in ALLOWED below with the reason it is not one. A call upstream adds, removes or
# moves fails the check until Init.cpp or ALLOWED says what the console does about it.
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
UPSTREAM = {
    "OnInit": (ROOT / "src/gui/wxgui/CemuApp.cpp", r"bool CemuApp::OnInit\(\)"),
    "CemuCommonInit": (ROOT / "src/main.cpp", r"void CemuCommonInit\(\)"),
}
INIT = ROOT / "src/platform/ps5/frontend/Init.cpp"

# Calls in the upstream functions that are not steps of the console's init, and why.
ALLOWED = {
    "OnInit": {
        "GTKSuppressDiagnostics": "GTK",
        "wxInitAllImageHandlers": "wxWidgets",
        "ActiveSettings::GetConfigPath": "an argument of a step",
        "generic_wstring": "an argument of a step",
        "GetWxGUIConfig": "the wx GUI's own settings",
        "fs::exists": "the first-start test, done the same way",
        "config.language.GetValue": "the wx GUI's language",
        "LocalizeUI": "wxWidgets translations",
        "static_cast<wxLanguage>": "wxWidgets translations",
        "static_cast<int>": "Windows",
        "wxLocale::GetSystemLanguage": "wxWidgets translations",
        "SetTranslationCallback": "wxWidgets translations",
        "MSWEnableDarkMode": "Windows",
        "wxGuiConfig.msw_theme.GetValue": "Windows",
        "wxToolTip::SetDelay": "Windows",
        "wxToolTip::SetAutoPop": "Windows",
        "MAKELPARAM": "Windows",
        "std::numeric_limits<short>::max": "Windows",
        "wxMessageBox": "dialogs go to the boot log (DeterminePaths)",
        "formatWxString": "dialogs go to the boot log",
        "_": "translated text of a dialog",
        "wxHelper::FromPath": "an argument of a dialog",
        "dia": "the Getting Started dialog",
        "dia.ShowModal": "the Getting Started dialog: games/ is the game folder (AddDefaultGamePath)",
        "ActiveSettings::GetMlcPath": "an argument of a step",
        "HandlePostUpdate": "the PC's updater",
        "UnitTests": "debug builds of the PC only",
        "SDLControllerProvider::InitSDL": "macOS",
        "CemuCommonInit": "its steps are marked one by one (CemuCommonInit:)",
        "wxTimer": "macOS",
        "Bind": "wxWidgets",
        "m_sdlEventPumpTimer->Start": "macOS",
        "wxTheColourDatabase->AddColour": "wxWidgets",
        "wxColour": "wxWidgets",
        "GetParentProcess": "Windows",
        "parent_path.has_filename": "Windows",
        "parent_path.filename().generic_string": "Windows",
        "boost::icontains": "Windows",
        "__fastfail": "Windows",
        "MainWindow": "wxWidgets",
        "lock": "wxWidgets",
        "HotkeySettings::Init": "wxWidgets",
        "SetTopWindow": "wxWidgets",
        "m_mainFrame->Show": "wxWidgets",
        "wxWlIsWaylandWindow": "Wayland",
        "wxWlSetAppId": "Wayland",
        "if": "",
    },
    "CemuCommonInit": {
        "reconfigureGLDrivers": "the PC's OpenGL driver environment",
        "reconfigureVkDrivers": "the PC's Vulkan driver environment",
        "WindowsInitCwd": "Windows",
        "WSAStartup": "Windows",
        "MAKEWORD": "Windows",
        "NetworkConfig::XMLExists": "the condition of n_config.Load, kept",
        "std::async": "audio and graphic packs load one after the other (Init.cpp)",
        "futureInitAudioAPI.wait": "no threads to wait for",
        "futureInitGraphicPacks.wait": "no threads to wait for",
        "ActiveSettings::GetUserDataPath": "an argument of a step",
        "GetConfig": "the loop over the game paths, kept",
        "_utf8ToPath": "an argument of a step",
        "ActiveSettings::GetMlcPath": "kept as upstream has it",
        "mlcPath.empty": "kept as upstream has it",
        "if": "",
    },
}

CALL = re.compile(r"(?:[A-Za-z_]\w*(?:<[^<>()]*>)?(?:::|\.|->))*[A-Za-z_]\w*(?:<[^<>()]*>)?(?:\(\)(?:\.|->)[A-Za-z_]\w*)*\s*\(")
KEYWORDS = {"if", "for", "while", "switch", "return", "sizeof", "catch", "defined", "case"}


def function_body(path, signature):
    text = path.read_text(encoding="utf-8", errors="replace")
    match = re.search(signature + r"\s*\{", text)
    if not match:
        sys.exit(f"check-init-drift: {signature} not found in {path.relative_to(ROOT)}")
    depth, start = 0, match.end() - 1
    for i in range(start, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if depth == 0:
                return text[start + 1 : i]
    sys.exit(f"check-init-drift: {signature}: no end")


def strip(body):
    body = re.sub(r"//[^\n]*", "", body)
    body = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
    body = re.sub(r'R"\((.*?)\)"', '""', body, flags=re.S)
    return re.sub(r'"(?:\\.|[^"\\])*"', '""', body)


def calls(body):
    out = []
    for m in CALL.finditer(strip(body)):
        name = re.sub(r"\s+", "", m.group(0)[:-1])
        if name in KEYWORDS or name.split("::")[-1] in KEYWORDS:
            continue
        out.append(name)
    return out


def markers():
    found = []
    for line in INIT.read_text(encoding="utf-8").splitlines():
        m = re.match(r"\s*// (OnInit|CemuCommonInit): (\S+)\s*$", line)
        if m:
            found.append((m.group(1), m.group(2)))
    return found


def main():
    failed = []
    marked = markers()
    for function, (path, signature) in UPSTREAM.items():
        upstream = calls(function_body(path, signature))
        if "--list" in sys.argv:
            print(f"{function}: {upstream}")
        steps = [name for (f, name) in marked if f == function]
        allowed = ALLOWED[function]
        position = 0
        for name in upstream:
            if name in allowed:
                continue
            if name in steps[position:]:
                position = steps.index(name, position) + 1
                continue
            if name in steps:
                failed.append(f"{function}: {name} is a step of Init.cpp in another order than upstream's")
            else:
                failed.append(f"{function}: {name} (upstream {path.relative_to(ROOT)}) is neither a step of Init.cpp nor allowed")
        for name in steps:
            if name not in upstream:
                failed.append(f"{function}: Init.cpp's step {name} is no longer in upstream's {function}")
        print(f"init drift: {function}: {len(upstream)} calls upstream, {len(steps)} steps in Init.cpp, "
              f"{sum(1 for n in upstream if n in allowed)} allowed")
    for line in failed:
        print("FAIL:", line)
    if failed:
        print("init drift: FAILED")
        return 1
    print("init drift: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
