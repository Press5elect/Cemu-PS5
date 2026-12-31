// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a real Wii U GamePad in the title (gamepad/Host.h does the work): the saved pairing, the running game's
// picture, sound, buttons, touch, motion and rumble, the frontend's pages, and what the pairing page shows.
//
// gamePad.xml in Cemu's settings folder has the pairing. The GamePad plays beside the controllers of the first player with
// a Wii U GamePad: either can be used at any time. HOME is the menu, as the DualSense's is.
#pragma once

#include "ui/Controllers.h"
#include "ui/Input.h"

class PS5PadPictureSink;
class VPADController;

namespace ps5::frontend
{
	void StartRealGamePad(bool leftSandbox); // once; the adapter is only touched when a GamePad is paired
	void StopRealGamePad();
	void RealGamePadRests(bool rests); // rest mode
	void RealGamePadView(ps5::ui::RealGamePad& view);
	void PairRealGamePad(bool on);
	void ForgetRealGamePad();

	PS5PadPictureSink& RealGamePadPictures();
	// Around a game, and while a page of the frontend is over it: the game gets nothing then.
	void RealGamePadGame(bool starts);
	void BlockRealGamePad(bool blocked, bool typing = false); // typing: the software keyboard is what blocks it
	bool RealGamePadPlays();								  // a game runs, and its GamePad is the real one
	void AddRealGamePad(ps5::ui::PadState& pad); // its buttons on the frontend's pages
	void ReportRealGamePad();
	// Whether the game's GamePad is the real one, and then whether a finger is on its screen.
	bool RealGamePadTouch(const VPADController* controller, bool& touched, glm::vec2& position);
}
