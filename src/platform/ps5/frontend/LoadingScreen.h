// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the loading screen of a game's stored shaders, in the interface's look and theme, in place of Cemu's
// (Cafe/HW/Latte/Core/LoadingScreenPS5.h). It follows the launcher's Starting screen: it fades in, and once all is
// loaded the game's picture grows to the whole screen and goes over into the game's first picture. The PC's test host uses it too.
#pragma once

#include <string>

namespace ps5::frontend
{
	// Before the game's GPU thread starts, with the interface's letters set (ImGui_SetInterfaceFont).
	void UseLoadingScreen(const std::string& game, bool reducedMotion);
	// Once the GPU thread has ended.
	void EndLoadingScreen();
}
