// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the Mods page's work (ui/ModsPage.h's IMods) with mods/Mods.h, and a game's mods given to it at
// its start: each file goes in front of the game's own (Cemu's fscDeviceRedirect, as its graphic packs'
// replaced files do, above every pack). Adding, deleting and reading what a mod has run on a thread each.
// Boot-log lines start with "mods:".
#pragma once

#include "mods/Files.h"
#include "ui/ModsPage.h"

#include <cstddef>

namespace ps5::frontend
{
	// Files as the console wants them: read from network shares too, written with the write helper. Saves use them as well.
	ps5::mods::Files ConsoleFiles();
	ps5::ui::IMods& Mods();
	// How many mods the running game has.
	size_t ActiveMods();
	// Before a game starts, the data folder moves or the title closes: nothing is read or written any more.
	void StopModWork();
}
