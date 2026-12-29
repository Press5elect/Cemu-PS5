// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher's Game Settings page. See GameSettings.h.
#include "ui/GameSettings.h"

#include "ui/Icons.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

#include <algorithm>

namespace ps5::ui
{
	namespace
	{
		constexpr float kListX = 320.f;
		constexpr float kListW = 1280.f;
		constexpr float kRowH = 66.f;
		constexpr float kTopY = 130.f;
		constexpr float kFirstRow = 278.f;
		constexpr float kBottomY = 886.f;
		constexpr int kVisible = static_cast<int>((kBottomY - kFirstRow) / kRowH);
	}

	void GameSettingsUI::Open(uint64_t titleId, const std::string& gameName)
	{
		if (!m_settings)
			return;
		m_settings->Open(titleId);
		m_open = true;
		m_editing = m_asked = false;
		m_gameName = gameName;
		m_focus = m_scroll = 0;
		m_message.clear();
		m_messageTime = 0.f;
		Reload();
	}

	void GameSettingsUI::Reload()
	{
		m_rows.clear();
		m_settings->Rows(m_rows);
		const int count = static_cast<int>(m_rows.size());
		m_focus = std::clamp(m_focus, 0, std::max(0, count - 1));
		while (m_focus < count - 1 && !GameRowFocusable(m_rows[static_cast<size_t>(m_focus)]))
			++m_focus;
	}

	void GameSettingsUI::Say(const std::string& text)
	{
		m_message = text;
		m_messageTime = 3.f;
	}

	void GameSettingsUI::Input(const NavFrame& in, float dt)
	{
		if (!m_open)
			return;
		if (m_editing)
		{
			m_controllers.Input(in, dt);
			if (!m_controllers.Active())
			{
				m_editing = false;
				m_settings->EditControllers(false);
				Reload();
			}
			return;
		}
		m_messageTime = std::max(0.f, m_messageTime - dt);
		if (m_messageTime <= 0.f)
			m_asked = false;
		if (in.Pressed(kCircle))
		{
			if (!m_settings->Save())
			{
				// once: a second Circle leaves without it
				if (m_message != "The game's settings could not be saved.")
				{
					Say("The game's settings could not be saved.");
					return;
				}
			}
			m_open = false;
			return;
		}
		const int count = static_cast<int>(m_rows.size());
		if (count == 0)
			return;
		auto move = [&](int dir) {
			for (int i = m_focus + dir; i >= 0 && i < count; i += dir)
				if (GameRowFocusable(m_rows[static_cast<size_t>(i)]))
				{
					m_focus = i;
					break;
				}
			m_asked = false;
		};
		const GameSettingRow row = m_rows[static_cast<size_t>(m_focus)];
		if (in.Repeat(kUp))
			move(-1);
		else if (in.Repeat(kDown))
			move(+1);
		else if (in.Pressed(kSquare))
		{
			if (!m_settings->AnyOwn())
				return;
			if (!m_asked)
			{
				Say(kGameSettingsAsk);
				m_asked = true;
				return;
			}
			m_asked = false;
			m_settings->ResetAll();
			Say(kGameSettingsRemoved);
			Reload();
		}
		else if (in.Pressed(kTriangle) && row.from == GameSettingRow::From::Own && row.kind != GameSettingRow::Kind::Open)
		{
			m_settings->PutBack(row.key);
			Reload();
		}
		else if (row.kind == GameSettingRow::Kind::Open)
		{
			if (in.Pressed(kCross) && row.enabled)
			{
				m_settings->EditControllers(true);
				m_controllers.Open(m_gameName);
				m_editing = m_controllers.Active();
				if (!m_editing)
					m_settings->EditControllers(false);
			}
		}
		else if (row.enabled && (in.Repeat(kLeft) || in.Repeat(kRight) || in.Pressed(kCross)))
		{
			m_settings->Change(row.key, in.Repeat(kLeft) ? -1 : 1);
			Reload();
		}
	}

	void GameSettingsUI::Draw(Ctx& ctx, Theme& theme, Fonts& fonts, float dt)
	{
		if (!m_open)
			return;
		if (m_editing)
		{
			m_controllers.Draw(ctx, theme, fonts, dt);
			return;
		}
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		widget::PageBackground(ctx);
		ImFont* body = ctx.F(Weight::SemiBold, theme.m.fontBody);
		ImFont* regular = ctx.F(Weight::Regular, theme.m.fontBody);
		ImFont* small = ctx.F(Weight::Regular, theme.m.fontSmall);
		const float size = theme.S(theme.m.fontBody);
		const float smallSize = theme.S(theme.m.fontSmall);

		widget::PageTitle(ctx, Icon::Gear, "Game Settings");
		kit::TextEllipsis(dl, body, size, theme.P(kListX, kTopY + 58.f), theme.S(kListW), p.text, m_gameName.c_str());
		kit::Text(dl, small, smallSize, theme.P(kListX, kTopY + 96.f), p.textSecondary, kGameSettingsNote);

		const int count = static_cast<int>(m_rows.size());
		// the group's name just above the focused row is shown with it
		const int top = m_focus > 0 && !GameRowFocusable(m_rows[static_cast<size_t>(m_focus - 1)]) ? m_focus - 1 : m_focus;
		if (top < m_scroll)
			m_scroll = top;
		if (m_focus >= m_scroll + kVisible)
			m_scroll = m_focus - kVisible + 1;
		ctx.PointMore(ctx.R(kListX, kFirstRow, kListX + kListW, kFirstRow + kVisible * kRowH - 10.f), m_scroll > 0, m_scroll + kVisible < count);
		for (int i = m_scroll; i < std::min(count, m_scroll + kVisible); ++i)
		{
			const GameSettingRow& row = m_rows[static_cast<size_t>(i)];
			const float y = kFirstRow + static_cast<float>(i - m_scroll) * kRowH;
			if (row.kind == GameSettingRow::Kind::Heading)
			{
				kit::Text(dl, ctx.F(Weight::Bold, theme.m.fontSmall), smallSize, theme.P(kListX + 8.f, y + 24.f), p.textSecondary, row.label.c_str());
				continue;
			}
			const bool focused = i == m_focus, own = row.from == GameSettingRow::From::Own && row.kind != GameSettingRow::Kind::Open;
			const Rect r = ctx.R(kListX, y, kListX + kListW, y + kRowH - 8.f);
			widget::Row(ctx, r, i, &m_focus);
			// a dot at the rows the game has its own value of
			if (own)
				dl->AddCircleFilled(ImVec2(r.x0 + theme.S(20.f), r.Centre().y), theme.S(6.f), p.accent, 20);
			kit::TextEllipsis(dl, body, size, ImVec2(r.x0 + theme.S(40.f), r.Centre().y - size * 0.6f), r.W() * 0.45f, row.enabled ? p.text : p.disabled,
							  row.label.c_str());
			std::string value = GameRowValue(row);
			if (focused && row.enabled && row.kind == GameSettingRow::Kind::Choice)
				value = "\xE2\x80\xB9  " + value + "  \xE2\x80\xBA";
			const float w = std::min(kit::TextSize(own ? body : regular, size, value.c_str()).x, r.W() * 0.5f);
			kit::TextEllipsis(dl, own ? body : regular, size, ImVec2(r.x1 - theme.S(28.f) - w, r.Centre().y - size * 0.6f), r.W() * 0.5f + 1.f,
							  !row.enabled ? p.disabled : own ? p.accentText : p.textSecondary, value.c_str());
		}
		if (count > 0)
			kit::TextWrapped(dl, small, smallSize, theme.P(kListX, kBottomY + 8.f), theme.S(kListW), p.textSecondary,
							 m_rows[static_cast<size_t>(m_focus)].help.c_str());
		if (m_messageTime > 0.f && !m_message.empty())
		{
			const float alpha = std::min(1.f, m_messageTime / 0.3f);
			const ImVec2 ts = kit::TextSize(body, size, m_message.c_str());
			const float w = ts.x + theme.S(90.f), h = theme.S(60.f);
			const ImVec2 c = theme.P(960.f, 92.f);
			const Rect r(c.x - w * 0.5f, c.y - h * 0.5f, c.x + w * 0.5f, c.y + h * 0.5f);
			widget::Message(ctx, r, alpha);
			kit::Text(dl, body, size, ImVec2(r.x0 + theme.S(45.f), c.y - ts.y * 0.5f), Fade(p.text, alpha), m_message.c_str());
		}
	}

	void GameSettingsUI::Hints(Ctx& ctx, Theme& theme) const
	{
		if (!m_open)
			return;
		if (m_editing)
		{
			m_controllers.Hints(ctx, theme);
			return;
		}
		const float y = theme.P(0, theme.m.hintY).y;
		float x = theme.P(64.f, 0).x;
		const float gap = theme.S(40.f);
		auto hint = [&](Glyph g, const char* label) { x += widget::Hint(ctx, x, y, g, label, false) + gap; };
		hint(Glyph::DPad, "Navigate");
		if (!m_rows.empty())
		{
			const GameSettingRow& row = m_rows[static_cast<size_t>(m_focus)];
			if (row.kind == GameSettingRow::Kind::Open)
			{
				if (row.enabled)
					hint(Glyph::Cross, "Open");
			}
			else
			{
				hint(Glyph::Cross, "Change");
				if (row.from == GameSettingRow::From::Own)
					hint(Glyph::Triangle, GameRowPutBack(row, m_settings->HasGlobal(row.key)));
			}
		}
		if (m_settings->AnyOwn())
			hint(Glyph::Square, "Reset All");
		hint(Glyph::Circle, "Back");
	}
}
