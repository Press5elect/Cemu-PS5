// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the on-screen keyboard on the pad: its pages of keys and what the buttons do, shared by
// Settings > Folders (ui/Folders.cpp, drawn with the launcher's kit) and the Wii U software keyboard in a
// game (frontend/GameSession.cpp, drawn into the game's picture like the in-game menu).
//
// The buttons: the D-pad (or the left stick) moves over the keys, Cross types the key, Square deletes the
// last character, Triangle is Shift, L1 the symbols page, R1 is Done.
#pragma once

#include "ui/Input.h"

#include "imgui.h"

#include <cstdint>

namespace ps5::ui
{
	struct KeyboardCursor
	{
		int row = 0, col = 0;
		bool shift = false;
		bool symbols = false;
	};

	enum class KeyAction : uint8_t
	{
		None,
		Type,	// `typed` holds the character
		Delete, // the last character
		Done,
		Cancel, // Circle
	};

	// The key rows of a page (letters or symbols, each ending with the space bar; or the number pad).
	const char* const* KeyboardRows(bool numberPad, bool symbols, int& rowCount);
	// One step of the keyboard's input: moves the cursor and returns what was pressed.
	KeyAction KeyboardInput(const NavFrame& in, KeyboardCursor& cursor, bool numberPad, char& typed);

	// The Wii U software keyboard as it is drawn in a game: the text typed so far over the keys, in a
	// frame of width x height pixels with `font` (a 1080p layout, scaled).
	struct GameKeyboardView
	{
		bool open = false;
		KeyboardCursor cursor;
		char text[256] = "";
		int maxLength = 0; // 0: no limit shown
	};
	void DrawGameKeyboard(ImDrawList* dl, ImFont* font, float width, float height, const GameKeyboardView& view, ImFont* large = nullptr);
}
