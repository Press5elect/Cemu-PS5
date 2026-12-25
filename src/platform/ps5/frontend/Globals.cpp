// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the definitions Cemu's core takes from the PC frontend (src/main.cpp), which the
// PS5 title does not build.

#include "Cafe/CafeSystem.h"

// src/main.cpp: set by the GPU thread once the renderer is up (LatteThread.cpp), waited for by
// CafeSystem.cpp.
std::atomic_bool g_isGPUInitFinished = false;

// src/main.cpp: attaches a console window on Windows for the command-line options that print.
// The title has no console; what they print reaches the boot log through stdout/stderr capture.
void requireConsole()
{
}
