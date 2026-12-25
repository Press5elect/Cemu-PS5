// Cemu-PS5 settings test - a library for cafeLibs (Load shared libraries): settings/settings_main.c looks for it.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
#include <coreinit/dynload.h>

int rpl_entry(OSDynLoad_Module module, OSDynLoad_EntryReason reason)
{
	return 0;
}
