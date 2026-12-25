// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a text typed in the launcher: the field over the on-screen keyboard's keys
// (ui/OnScreenKeyboard.h) or the number pad, full-screen. Settings > Folders, Settings > General > Active account and Input
// settings' profiles use it.
#pragma once

#include "ui/OnScreenKeyboard.h"
#include "ui/Theme.h"
#include "ui/Widgets.h" // Ctx

#include <string>

namespace ps5::ui
{
	class TextEntry
	{
	public:
		static constexpr size_t kMaxText = 255;

		void Open(const std::string& title, const std::string& text, bool numberPad = false, size_t maxLength = kMaxText);
		void Close() { m_open = false; }
		bool Active() const { return m_open; }
		// Done and Cancel close it; Text() keeps what was typed.
		KeyAction Input(const NavFrame& in);
		const std::string& Text() const { return m_text; }
		void Draw(Ctx& ctx, Theme& theme) const;
		// The buttons, from x on; returns the x after them.
		float Hints(Ctx& ctx, Theme& theme, float x) const;

	private:
		bool m_open = false;
		bool m_numberPad = false;
		size_t m_max = kMaxText;
		std::string m_title, m_text;
		KeyboardCursor m_cursor;
	};
}
