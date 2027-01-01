// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a text typed in the launcher. See TextEntry.h.
#include "ui/TextEntry.h"

#include "ui/DrawKit.h"

#include <cstdio>
#include <cstring>

namespace ps5::ui
{
	namespace
	{
		constexpr float kListX = 320.f, kListW = 1280.f, kTopY = 150.f; // as the lists it is opened from
	}

	void TextEntry::Open(const std::string& title, const std::string& text, bool numberPad, size_t maxLength, bool secret)
	{
		m_open = true;
		m_numberPad = numberPad;
		m_secret = secret;
		m_max = maxLength;
		m_title = title;
		m_text = text.substr(0, maxLength);
		m_cursor = {};
	}

	KeyAction TextEntry::Input(const NavFrame& in)
	{
		char typed = 0;
		const KeyAction action = KeyboardInput(in, m_cursor, m_numberPad, typed);
		if (action == KeyAction::Type && m_text.size() < m_max)
			m_text.push_back(typed);
		else if (action == KeyAction::Delete)
		{
			// a whole character: a name from a PC or a Mii file can hold more than ASCII
			while (!m_text.empty() && (static_cast<unsigned char>(m_text.back()) & 0xC0) == 0x80)
				m_text.pop_back();
			if (!m_text.empty())
				m_text.pop_back();
		}
		else if (action == KeyAction::Done || action == KeyAction::Cancel)
			m_open = false;
		return action;
	}

	void TextEntry::Draw(Ctx& ctx, Theme& theme)
	{
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		int rowCount = 0;
		const char* const* rowsData = KeyboardRows(m_numberPad, m_cursor.symbols, rowCount);

		widget::PageTitle(ctx, Icon::Info, m_title.c_str());
		// the field
		const Rect field = ctx.R(kListX, kTopY + 56.f, kListX + kListW, kTopY + 56.f + 70.f);
		kit::RoundedRect(dl, field, theme.S(14.f), Fade(p.panel, 1.f));
		widget::Selection(ctx, field, theme.S(14.f), 1.f);
		std::string shown = m_text + "_";
		if (m_secret && m_text.size() > 1)
			shown.replace(0, m_text.size() - 1, m_text.size() - 1, '*'); // the one typed last stays: a pad hits the wrong key easily
		ImFont* fieldFont = ctx.F(Weight::SemiBold, theme.m.fontBody);
		kit::TextEllipsis(dl, fieldFont, theme.S(theme.m.fontBody), ImVec2(field.x0 + theme.S(24.f), field.Centre().y - theme.S(theme.m.fontBody) * 0.6f),
						  field.W() - theme.S(140.f), p.text, shown.c_str());
		char count[24];
		std::snprintf(count, sizeof(count), "%zu/%zu", m_text.size(), m_max);
		ImFont* small = ctx.F(Weight::Regular, theme.m.fontSmall);
		const ImVec2 cs = kit::TextSize(small, theme.S(theme.m.fontSmall), count);
		kit::Text(dl, small, theme.S(theme.m.fontSmall), ImVec2(field.x1 - theme.S(24.f) - cs.x, field.Centre().y - cs.y * 0.5f), p.textSecondary, count);

		// the keys
		const float keyW = m_numberPad ? 120.f : 108.f;
		const float keyH = 84.f;
		const float startY = 380.f;
		for (int rowIdx = 0; rowIdx < rowCount; ++rowIdx)
		{
			const int cols = static_cast<int>(std::strlen(rowsData[rowIdx]));
			const bool spaceBar = cols == 1 && rowsData[rowIdx][0] == ' ';
			const float w = spaceBar ? keyW * 6.f : keyW;
			const float rowW = cols * w;
			const float x0 = 960.f - rowW * 0.5f;
			for (int c = 0; c < cols; ++c)
			{
				const Rect r = ctx.R(x0 + c * w + 6.f, startY + rowIdx * (keyH + 12.f), x0 + (c + 1) * w - 6.f,
									  startY + rowIdx * (keyH + 12.f) + keyH);
				const bool on = rowIdx == m_cursor.row && c == m_cursor.col;
				widget::Key(ctx, r, on);
				ctx.Point(r, [this, rowIdx, c] { m_cursor.row = rowIdx; m_cursor.col = c; });
				char label[2] = {rowsData[rowIdx][c], 0};
				if (m_cursor.shift && !m_cursor.symbols && label[0] >= 'a' && label[0] <= 'z')
					label[0] = static_cast<char>(label[0] - 'a' + 'A');
				ImFont* font = ctx.F(Weight::SemiBold, spaceBar ? theme.m.fontBody : theme.m.fontLarge);
				const float size = theme.S(spaceBar ? theme.m.fontBody : theme.m.fontLarge);
				const char* text = spaceBar ? "Space" : label;
				const ImVec2 ts = kit::TextSize(font, size, text);
				kit::Text(dl, font, size, ImVec2(r.Centre().x - ts.x * 0.5f, r.Centre().y - ts.y * 0.5f), on ? p.textOnAccent : p.text, text);
			}
		}
	}

	float TextEntry::Hints(Ctx& ctx, Theme& theme, float x) const
	{
		const float y = theme.P(0, theme.m.hintY).y;
		auto hint = [&](Glyph g, const char* label) { x += widget::Hint(ctx, x, y, g, label, false) + theme.S(40.f); };
		hint(Glyph::DPad, "Navigate");
		hint(Glyph::Cross, "Type");
		hint(Glyph::Square, "Delete");
		if (!m_numberPad && !m_cursor.symbols)
			hint(Glyph::Triangle, "Shift");
		if (!m_numberPad)
			hint(Glyph::L1, m_cursor.symbols ? "Letters" : "Symbols");
		hint(Glyph::R1, "Done");
		hint(Glyph::Circle, "Cancel");
		return x;
	}
}
