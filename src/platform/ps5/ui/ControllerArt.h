// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the Wii U GamePad and the Wii U Pro Controller as drawings: shapes at any size, no picture
// and no logo. `centre` and `width` in output pixels.
#pragma once

#include "imgui.h"

namespace ps5::ui
{
	// `lit`: a controller is connected (the lights are on); without one the drawing is faded.
	void DrawGamePad(ImDrawList* dl, ImVec2 centre, float width, bool lit);
	void DrawProController(ImDrawList* dl, ImVec2 centre, float width, bool lit);
	// The Pro Controller's outline in one colour, its sticks and buttons in another: Icon::Gamepad.
	void DrawControllerIcon(ImDrawList* dl, ImVec2 centre, float width, ImU32 colour, ImU32 marks);
}
