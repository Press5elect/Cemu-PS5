// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a game's Mods page. See ModsPage.h.
#include "ui/ModsPage.h"

#include "ui/Folders.h"
#include "ui/Icons.h"

#include <algorithm>

namespace ps5::ui
{
	namespace
	{
		constexpr float kListX = 260.f, kListW = 1400.f, kRowH = 70.f, kTopY = 150.f, kFirstRow = 270.f, kBottomY = 850.f;
		constexpr int kVisible = static_cast<int>((kBottomY - kFirstRow) / kRowH);
	}

	void ModsUI::Open(uint64_t titleId, const std::string& gameName)
	{
		if (!m_mods)
			return;
		m_open = true;
		m_view = View::List;
		m_titleId = titleId;
		m_gameName = gameName;
		m_focus = m_scroll = 0;
		Reload();
	}

	void ModsUI::Reload()
	{
		m_rows = m_mods->List(m_titleId);
		m_notes.clear();
		m_notesRead = false;
		m_requests.assign(m_rows.size(), {});
		m_error.clear();
		m_focus = std::clamp(m_focus, 0, static_cast<int>(m_rows.size()));
	}

	void ModsUI::Input(const NavFrame& in, float dt)
	{
		if (!m_open)
			return;
		m_time += dt;
		switch (m_view)
		{
		case View::List:
		{
			if (!m_notesRead)
			{
				m_notesRead = m_mods->Notes(m_titleId, m_notes);
				for (size_t i = 0; m_notesRead && i < m_rows.size(); ++i)
					if (m_rows[i].package)
						m_mods->Request(m_titleId, m_rows[i].name, m_requests[i]);
			}
			const int count = static_cast<int>(m_rows.size()) + 1;
			if (in.Pressed(kCircle))
			{
				m_open = false;
				return;
			}
			if (in.Repeat(kDown))
				m_focus = std::min(m_focus + 1, count - 1);
			if (in.Repeat(kUp))
				m_focus = std::max(m_focus - 1, 0);
			if (m_focus == count - 1)
			{
				if (in.Pressed(kCross) && m_browser)
					m_browser->OpenPicker(".zip;.cemod", [this](const std::string& path) {
						m_mods->Add(m_titleId, path);
						m_work = m_mods->PollWork();
						m_view = View::Working;
					});
				return;
			}
			const ModRow row = m_rows[static_cast<size_t>(m_focus)];
			std::string error;
			const int by = in.Pressed(kL1) ? -1 : in.Pressed(kR1) ? 1 : 0;
			const ModRequest& request = m_requests[static_cast<size_t>(m_focus)];
			if (in.Pressed(kCross) && row.package && !request.allowed && (!row.enabled || request.error.empty()))
			{
				// one that was on and changed since is a question again; one that cannot be used stays off
				if (m_notesRead && request.error.empty())
					m_view = View::Allow;
			}
			else if (in.Pressed(kCross))
			{
				m_mods->SetEnabled(m_titleId, row.name, !row.enabled, error);
				Reload();
				m_error = error;
			}
			else if (by && m_focus + by >= 0 && m_focus + by < count - 1)
			{
				if (m_mods->Move(m_titleId, row.name, by, error))
					m_focus += by;
				Reload();
				m_error = error;
			}
			else if (in.Pressed(kSquare))
				m_view = View::DeleteQuestion;
			break;
		}
		case View::Allow:
			if (in.Pressed(kCircle) || in.Pressed(kCross))
			{
				const ModRow row = m_rows[static_cast<size_t>(m_focus)];
				const bool yes = in.Pressed(kCross) && !in.Pressed(kCircle);
				std::string error;
				if (!yes)
				{
					if (row.enabled) // it was on, as another file
						m_mods->SetEnabled(m_titleId, row.name, false, error);
				}
				else if (m_mods->Allow(m_titleId, row.name, error))
					m_mods->SetEnabled(m_titleId, row.name, true, error);
				Reload();
				m_error = error;
				m_view = View::List;
			}
			break;
		case View::DeleteQuestion:
			if (in.Pressed(kCircle))
				m_view = View::List;
			else if (in.Pressed(kCross))
			{
				m_mods->Delete(m_titleId, m_rows[static_cast<size_t>(m_focus)].name);
				m_work = m_mods->PollWork();
				m_view = View::Working;
			}
			break;
		case View::Working:
			if (m_work.stage == ModWork::Stage::Adding && in.Pressed(kCircle))
				m_mods->CancelWork();
			m_work = m_mods->PollWork();
			if (m_work.stage == ModWork::Stage::Done || m_work.stage == ModWork::Stage::Failed || m_work.stage == ModWork::Stage::Idle)
			{
				Reload();
				m_view = m_work.message.empty() ? View::List : View::Result;
			}
			break;
		case View::Result:
			if (in.Pressed(kCross) || in.Pressed(kCircle))
				m_view = View::List;
			break;
		}
	}

	void ModsUI::Draw(Ctx& ctx, Theme& theme)
	{
		if (!m_open)
			return;
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		ImFont* body = ctx.F(Weight::SemiBold, theme.m.fontBody);
		ImFont* regular = ctx.F(Weight::Regular, theme.m.fontBody);
		ImFont* small = ctx.F(Weight::Regular, theme.m.fontSmall);
		const float size = theme.S(theme.m.fontBody), smallSize = theme.S(theme.m.fontSmall);
		widget::PageBackground(ctx);
		widget::PageTitle(ctx, Icon::Star, "Mods");
		kit::TextEllipsis(dl, small, smallSize, theme.P(kListX, kTopY + 66.f), theme.S(kListW), p.textSecondary, m_gameName.c_str());

		const int mods = static_cast<int>(m_rows.size());
		m_scroll = std::clamp(m_scroll, std::max(0, m_focus - kVisible + 1), std::max(0, m_focus));
		m_scroll = std::min(m_scroll, std::max(0, mods + 1 - kVisible));
		ctx.PointMore(ctx.R(kListX, kFirstRow, kListX + kListW, kFirstRow + kVisible * kRowH - 10.f), m_scroll > 0, m_scroll + kVisible < mods + 1);
		for (int i = m_scroll; i < std::min(mods + 1, m_scroll + kVisible); ++i)
		{
			const float y = kFirstRow + static_cast<float>(i - m_scroll) * kRowH;
			const Rect r = ctx.R(kListX, y, kListX + kListW, y + kRowH - 10.f);
			widget::Row(ctx, r, i, &m_focus);
			const float textY = r.Centre().y - size * 0.6f;
			if (i == mods)
			{
				kit::Text(dl, body, size, ImVec2(r.x0 + theme.S(28.f), textY), p.text, "Add Mod...");
				continue;
			}
			const ModRow& row = m_rows[static_cast<size_t>(i)];
			kit::TextEllipsis(dl, body, size, ImVec2(r.x0 + theme.S(28.f), textY), r.W() * 0.82f, row.enabled ? p.text : p.textSecondary, row.name.c_str());
			const bool waits = row.enabled && row.package && m_notesRead && !m_requests[static_cast<size_t>(i)].allowed;
			const char* value = waits ? "Not Allowed" : row.enabled ? "On" : "Off";
			kit::Text(dl, regular, size, ImVec2(r.x1 - theme.S(28.f) - kit::TextSize(regular, size, value).x, textY), waits ? p.bad : row.enabled ? p.accentText : p.textSecondary, value);
		}

		std::string help;
		if (!m_error.empty())
			help = m_error;
		else if (m_focus == mods)
			help = "Choose a mod's folder, its ZIP file or a .cemod file, on the console, a USB drive or a network share. It is copied into Cemu's data folder.";
		else if (m_focus < static_cast<int>(m_notes.size()))
			help = m_notes[static_cast<size_t>(m_focus)] + " Used from the game's next start.";
		else
			help = "Looking at the mod's files...";
		kit::TextWrapped(dl, small, smallSize, theme.P(kListX, kBottomY + 14.f), theme.S(kListW), m_error.empty() ? p.textSecondary : p.bad, help.c_str());

		if (m_view == View::List)
			return;
		dl->AddRectFilled(ImVec2(0, 0), ImVec2(theme.OutputW(), theme.OutputH()), p.dim);
		if (m_view == View::Allow)
		{
			DrawAllow(ctx, theme);
			return;
		}
		constexpr float x0 = 460.f, x1 = 1460.f, y0 = 360.f, y1 = 720.f, textX = x0 + 50.f, textW = x1 - x0 - 100.f;
		const bool adding = m_work.stage == ModWork::Stage::Adding;
		std::string title, text;
		if (m_view == View::DeleteQuestion)
		{
			title = "Delete Mod";
			text = "Delete " + m_rows[static_cast<size_t>(m_focus)].name + " and its files?";
		}
		else if (m_view == View::Working)
			title = adding ? "Adding the mod..." : "Deleting the mod...";
		else
		{
			title = m_work.stage == ModWork::Stage::Failed ? "Nothing Was Added" : "Mods";
			text = m_work.message;
		}
		widget::Dialog(ctx, x0, y0, x1, y1, title.c_str());
		kit::TextWrapped(dl, regular, size, theme.P(textX, y0 + 120.f), theme.S(textW), p.text, text.c_str());
		if (m_view == View::Working && adding)
		{
			const Rect track = ctx.R(textX, y0 + 190.f, textX + textW, y0 + 210.f);
			kit::RoundedRect(dl, track, track.H() * 0.5f, p.chip);
			if (const float f = std::clamp(m_work.progress, 0.f, 1.f); f > 0.f)
				kit::GradientRect(dl, Rect(track.x0, track.y0, track.x0 + track.W() * f, track.y1), track.H() * 0.5f, p.accentLight, p.accentDeep, true);
		}
		if (m_view == View::DeleteQuestion)
		{
			widget::CloseBar(ctx, 750.f, y1, Glyph::Cross, "Delete");
			widget::CloseBar(ctx, 1170.f, y1, Glyph::Circle, "Cancel");
		}
		else if (m_view == View::Result)
			widget::CloseBar(ctx, 960.f, y1, Glyph::Cross, "OK");
		else if (adding)
			widget::CloseBar(ctx, 960.f, y1, Glyph::Circle, "Cancel");
	}

	// What a .cemod mod is and asks for, and the player's answer.
	void ModsUI::DrawAllow(Ctx& ctx, Theme& theme)
	{
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		ImFont* body = ctx.F(Weight::SemiBold, theme.m.fontBody);
		ImFont* small = ctx.F(Weight::Regular, theme.m.fontSmall);
		const float size = theme.S(theme.m.fontBody), smallSize = theme.S(theme.m.fontSmall);
		const ModRequest& request = m_requests[static_cast<size_t>(m_focus)];
		constexpr float x0 = 330.f, x1 = 1590.f, textX = x0 + 50.f, textW = x1 - x0 - 100.f, kLine = 36.f;
		const float asks = static_cast<float>(request.asks.size()) * kLine;
		const float tall = 330.f + asks + (request.description.empty() ? 0.f : 74.f);
		const float y0 = std::max(60.f, 500.f - tall * 0.5f), y1 = y0 + tall;
		widget::Dialog(ctx, x0, y0, x1, y1, "Allow This Mod?");
		float y = y0 + 106.f;
		kit::TextEllipsis(dl, body, size, theme.P(textX, y), theme.S(textW), p.text, request.name.c_str());
		y += 40.f;
		kit::TextEllipsis(dl, small, smallSize, theme.P(textX, y), theme.S(textW), p.textSecondary, request.about.c_str());
		y += 38.f;
		if (!request.description.empty())
		{
			kit::TextWrapped(dl, small, smallSize, theme.P(textX, y), theme.S(textW), p.text, request.description.c_str());
			y += 74.f;
		}
		y += 6.f;
		for (const std::string& ask : request.asks)
		{
			const ImVec2 dot = theme.P(textX + 8.f, y + 13.f);
			dl->AddCircleFilled(dot, theme.S(4.f), p.accentText);
			kit::TextEllipsis(dl, small, smallSize, theme.P(textX + 28.f, y), theme.S(textW - 28.f), p.text, ask.c_str());
			y += kLine;
		}
		kit::TextWrapped(dl, small, smallSize, theme.P(textX, y + 10.f), theme.S(textW), p.textSecondary,
						 "A mod is a program, and Cemu cannot tell what it will do. Allow it only when you trust where it comes from.");
		widget::CloseBar(ctx, 750.f, y1, Glyph::Cross, "Allow");
		widget::CloseBar(ctx, 1170.f, y1, Glyph::Circle, "Don't Allow");
	}

	void ModsUI::Hints(Ctx& ctx, Theme& theme) const
	{
		if (!m_open || m_view != View::List)
			return;
		const float y = theme.P(0, theme.m.hintY).y;
		float x = theme.P(64.f, 0).x;
		const float gap = theme.S(40.f);
		auto hint = [&](Glyph g, const char* label) { x += widget::Hint(ctx, x, y, g, label, false) + gap; };
		const int mods = static_cast<int>(m_rows.size());
		hint(Glyph::DPad, "Navigate");
		if (m_focus == mods)
			hint(Glyph::Cross, "Add");
		else
		{
			hint(Glyph::Cross, m_rows[static_cast<size_t>(m_focus)].enabled ? "Turn Off" : "Turn On");
			if (m_focus > 0)
				hint(Glyph::L1, "Move Up");
			if (m_focus + 1 < mods)
				hint(Glyph::R1, "Move Down");
			hint(Glyph::Square, "Delete");
		}
		hint(Glyph::Circle, "Back");
	}
}
