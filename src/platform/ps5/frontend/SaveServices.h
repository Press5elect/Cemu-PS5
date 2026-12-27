// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the Saves page's work (ui/SavesPage.h's ISaves) with saves/Saves.h, on Cemu's MLC and accounts. Each
// job runs on a thread; when one ends, Cemu looks for the saves again. Boot-log lines start with "saves:".
#pragma once

#include "ui/SavesPage.h"

namespace ps5::frontend
{
	ps5::ui::ISaves& Saves();
	// The title closes: nothing is read or written any more.
	void StopSaveWork();
}
