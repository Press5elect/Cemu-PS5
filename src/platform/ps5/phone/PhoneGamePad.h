// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Phone GamePad in the title: the server (PhoneServer.h) while the setting is on, the running
// game's GamePad picture (vulkan/PadCapture.h) and the phone's finger as the GamePad's touch screen.
//
// Main thread only, but for the two hooks: the picture's on the GPU thread, the touch's on a guest core.
#pragma once

#include <string>

namespace ps5::phone
{
	// The setting: the server started or stopped. The key is the one the launcher's config keeps.
	void Use(bool on, const std::string& key);
	void ChangeKey(const std::string& key);
	bool On();		  // the server runs (false with the setting on: the port could not be opened)
	bool Connected(); // a phone is there

	// What a real GamePad shows when it is not a game's own picture for it: the TV's screen (On), or that one last time (Once).
	enum class Mirror { Off, On, Once };
	void MirrorScreen(Mirror mirror);
	// The In-Game Menu is up: a real GamePad shows the TV's screen with it, and after it the game's last picture for it again.
	void MirrorMenu(bool on);
	// Around the frontend's time on the display: from its renderer being made until that one is shut down.
	void FrontendShown(bool shown);

	// Around a game (frontend/GameSession.cpp). GameEnds is called when the GPU thread has ended.
	void GameStarts();
	void GameEnds();
	// The In-Game Menu or the software keyboard is up: the game sees no touch, nor any of them afterwards.
	void BlockTouch(bool blocked);
	// Every 60 s of a game: what was measured, in the boot log; nothing when no phone was there.
	void Report();
}
