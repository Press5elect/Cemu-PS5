// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the Wii U's controllers as drawings: shapes at any size, no picture
// and no logo. `centre` and `width` in output pixels.
#pragma once

#include "imgui.h"

namespace ps5::ui
{
	// `lit`: a controller is connected (the lights are on); without one the drawing is faded.
	void DrawGamePad(ImDrawList* dl, ImVec2 centre, float width, bool lit);
	void DrawProController(ImDrawList* dl, ImVec2 centre, float width, bool lit);
	// What a player holds (Controllers.h's held::Kind, in its order), as large as fits `width` and `height`. `faint`: the
	// lines of the empty place.
	enum class HeldArt { None, GamePad, Pro, Classic, WiiRemote, WiiRemoteSideways, WiiRemoteNunchuck };
	void DrawHeldController(ImDrawList* dl, HeldArt art, ImVec2 centre, float width, float height, bool lit, ImU32 faint);
	// The Pro Controller's outline in one colour, its sticks and buttons in another: Icon::Gamepad.
	void DrawControllerIcon(ImDrawList* dl, ImVec2 centre, float width, ImU32 colour, ImU32 marks);
	// The same for what a player holds, as large as fits a square of `size`.
	void DrawHeldIcon(ImDrawList* dl, HeldArt art, ImVec2 centre, float size, ImU32 colour, ImU32 marks);
}
