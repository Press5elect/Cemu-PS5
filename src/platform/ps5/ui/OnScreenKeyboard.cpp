// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the on-screen keyboard. See OnScreenKeyboard.h.
#include "ui/OnScreenKeyboard.h"
#include "ui/Widgets.h"
#include "ui/WiiUInGame.h"

#include "ui/DrawKit.h"
#include "ui/Theme.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace ps5::ui
{
	namespace
	{
		// The pages: letters and symbols (each ends with the space bar, one wide key), and the number pad.
		// Every printable ASCII character is on one of the two keyboard pages.
		const char* const kLetterRows[] = {"1234567890", "qwertyuiop", "asdfghjkl-", "zxcvbnm._/", " "};
		const char* const kSymbolRows[] = {"1234567890", "!@#$%^&*()", "`~-_=+[]{}", "\\|;:'\",.<>/?", " "};
		const char* const kNumberRows[] = {"123", "456", "789", ".0/"};
	}

	const char* const* KeyboardRows(bool numberPad, bool symbols, int& rowCount)
	{
		if (numberPad)
		{
			rowCount = 4;
			return kNumberRows;
		}
		rowCount = 5;
		return symbols ? kSymbolRows : kLetterRows;
	}

	KeyAction KeyboardInput(const NavFrame& in, KeyboardCursor& k, bool numberPad, char& typed)
	{
		int rowCount = 0;
		const char* const* rows = KeyboardRows(numberPad, k.symbols, rowCount);
		k.row = std::clamp(k.row, 0, rowCount - 1);
		if (in.Repeat(kDown))
			k.row = (k.row + 1) % rowCount;
		if (in.Repeat(kUp))
			k.row = (k.row + rowCount - 1) % rowCount;
		const int cols = static_cast<int>(std::strlen(rows[k.row]));
		k.col = std::clamp(k.col, 0, cols - 1);
		if (in.Repeat(kRight))
			k.col = (k.col + 1) % cols;
		if (in.Repeat(kLeft))
			k.col = (k.col + cols - 1) % cols;
		if (in.Pressed(kTriangle) && !numberPad && !k.symbols)
			k.shift = !k.shift;
		if (in.Pressed(kL1) && !numberPad)
		{
			k.symbols = !k.symbols;
			k.col = std::clamp(k.col, 0, static_cast<int>(std::strlen(KeyboardRows(false, k.symbols, rowCount)[k.row])) - 1);
		}
		if (in.Pressed(kCross))
		{
			char c = rows[k.row][k.col];
			if (k.shift && !k.symbols && c >= 'a' && c <= 'z')
				c = static_cast<char>(c - 'a' + 'A');
			typed = c;
			return KeyAction::Type;
		}
		if (in.Pressed(kSquare))
			return KeyAction::Delete;
		if (in.Pressed(kR1))
			return KeyAction::Done;
		if (in.Pressed(kCircle))
			return KeyAction::Cancel;
		return KeyAction::None;
	}

	void DrawGameKeyboard(ImDrawList* dl, ImFont* font, float width, float height, const GameKeyboardView& view, ImFont* large)
	{
		if (!dl || !font || !view.open)
			return;
		DrawWiiUGameKeyboard(dl, font, large, width, height, view);
	}
}
