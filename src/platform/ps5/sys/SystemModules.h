// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a function of a system module, found while the title runs.
//
// Crux2's PS5SystemModules::FindFunction (ps5/frontend/ps5_keyboard.cpp, Press5elect), as OGBox carries
// it (ps5/src/platform/ps5_modules.cpp): the same lookups in the same order. Used for the functions not
// every firmware's module exports, which a title must not import (a title that imports what the console
// lacks does not start): sceVideoOutVrrUnpegFromFixedRate for the driver's variable refresh
// (vulkan/Refresh.cpp).
//
// Console functions used (libkernel; in the payload SDK's stubs): sceKernelDlsym, sceKernelGetModuleList,
// sceKernelGetModuleInfo, dlsym.
#pragma once

namespace ps5::sys
{
	// A function of a module this process holds: module_name is the start of the module's file name
	// ("libSceVideoOut" matches "libSceVideoOut.sprx"); the function is looked up by its name, then by its
	// NID, then with dlsym, in the named module first, then in every module of the process and every
	// handle the loader gives. Null when it is nowhere; that is logged once with the modules the process
	// has.
	void* FindFunction(const char* moduleName, const char* function, const char* nid);

	// Where a module's first segment lies ("libc": libc.prx); 0 when it isn't in the list.
	unsigned long long ModuleAddress(const char* moduleName);
}
