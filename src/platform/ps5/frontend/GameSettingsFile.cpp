// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a game's settings file. See GameSettingsFile.h.

#include "frontend/GameSettingsFile.h"

#include "ui/GameSettings.h"

#include "config/ActiveSettings.h"

namespace ps5::frontend
{
	std::string GameSettingsPath(uint64_t titleId)
	{
		return _pathToUtf8(ActiveSettings::GetConfigPath("gameSettings/{:016x}.ini", titleId));
	}

	bool HasOwnControllers(uint64_t titleId)
	{
		ps5::ui::GameOwnSettings own;
		own.Load(GameSettingsPath(titleId));
		return own.ownControllers;
	}
}
