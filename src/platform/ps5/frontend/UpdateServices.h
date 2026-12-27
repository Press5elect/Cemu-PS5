// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a game's update from Nintendo's servers (ui/UpdatePage.h's IGameUpdates). Its list of contents and
// its ticket are given to anyone, so no account or file of a Wii U is needed; Cemu's own Download Manager signs
// in first, because it also lists what an account bought. It is put together beside the MLC's titles
// (updates/Package.h) and takes the older update's place once it is whole. Boot-log lines start with "update:".
#pragma once

#include "ui/UpdatePage.h"

namespace ps5::frontend
{
	ps5::ui::IGameUpdates& GameUpdates();

	// The download stopped: before a game starts or the data folder moves, and when the title closes.
	void StopGameUpdate(bool titleEnds);
}
