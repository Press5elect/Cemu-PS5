// Cemu-PS5 .cemod test - what the game gives the mod that takes its function over.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <coreinit/dynload.h>
struct GameApi
{
	void (*report)(const char* text, ...);
	OSDynLoad_Error (*acquire)(const char* name, OSDynLoad_Module* module);
	OSDynLoad_Error (*find)(OSDynLoad_Module module, OSDynLoad_ExportType type, const char* name, void** address);
};
