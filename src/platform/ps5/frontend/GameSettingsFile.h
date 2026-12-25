// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - where a game's own settings are kept (gameSettings/<title id>.ini, ui/GameSettings.h).
#pragma once

#include <cstdint>
#include <string>

namespace ps5::frontend
{
	std::string GameSettingsPath(uint64_t titleId);
	// Own Controllers is on in the game's Game Settings.
	bool HasOwnControllers(uint64_t titleId);
}
