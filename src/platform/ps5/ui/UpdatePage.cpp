// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a game's update. See UpdatePage.h.
#include "ui/UpdatePage.h"

#include <algorithm>
#include <cstdio>

namespace ps5::ui
{
	namespace
	{
		using Stage = UpdateStatus::Stage;

		std::string Amount(uint64_t bytes)
		{
			char text[32];
			if (bytes >= 1000000000)
				std::snprintf(text, sizeof(text), "%.2f GB", static_cast<double>(bytes) / 1e9);
			else
				std::snprintf(text, sizeof(text), "%.1f MB", std::max(0.1, static_cast<double>(bytes) / 1e6));
			return text;
		}
	}

	void UpdateUI::Open(uint64_t titleId, const std::string& gameName)
	{
		if (!m_updates)
			return;
		m_open = true;
		m_gameName = gameName;
		m_time = m_rate = 0.f;
		m_from = 0;
		m_updates->Check(titleId);
		m_status = m_updates->Poll();
	}

	void UpdateUI::Input(const NavFrame& in, float dt)
	{
		if (!m_open)
			return;
		m_status = m_updates->Poll();
		switch (m_status.stage)
		{
		case Stage::Question:
			if (in.Pressed(kCross))
				m_updates->Answer(true);
			else if (in.Pressed(kCircle))
			{
				m_updates->Answer(false);
				m_open = false;
			}
			break;
		case Stage::Downloading:
			m_time += dt;
			if (m_time >= 3.f)
			{
				m_rate = static_cast<float>(m_status.done - std::min(m_from, m_status.done)) / m_time;
				m_from = m_status.done;
				m_time = 0.f;
			}
			[[fallthrough]];
		case Stage::Checking:
			if (in.Pressed(kCircle))
				m_updates->Cancel();
			break;
		case Stage::Installing: break; // moments; not to be broken off
		case Stage::Finished:
		case Stage::Failed:
			if (in.Pressed(kCross) || in.Pressed(kCircle))
				m_open = false;
			break;
		}
	}

	void UpdateUI::Draw(Ctx& ctx, Theme& theme)
	{
		if (!m_open)
			return;
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		ImFont* regular = ctx.F(Weight::Regular, theme.m.fontBody);
		ImFont* small = ctx.F(Weight::Regular, theme.m.fontSmall);
		const float size = theme.S(theme.m.fontBody), smallSize = theme.S(theme.m.fontSmall);
		dl->AddRectFilled(ImVec2(0, 0), ImVec2(theme.OutputW(), theme.OutputH()), p.dim);
		constexpr float x0 = 460.f, x1 = 1460.f, y0 = 360.f, y1 = 720.f, textX = x0 + 50.f, textW = x1 - x0 - 100.f;
		std::string title = "Game Update", text;
		switch (m_status.stage)
		{
		case Stage::Checking: title = "Checking for updates..."; break;
		case Stage::Question:
			text = "Update v" + std::to_string(m_status.version) + " is available (" + Amount(m_status.total) + "). " +
				   (m_status.installed ? "It replaces v" + std::to_string(m_status.installedVersion) + ". " : "") + "Do you want to download and install it?";
			break;
		case Stage::Downloading:
		{
			title = "Downloading update...";
			text = Amount(m_status.done) + " of " + Amount(m_status.total);
			if (m_rate > 0.f)
			{
				const auto left = static_cast<uint64_t>(static_cast<float>(m_status.total - std::min(m_status.done, m_status.total)) / m_rate);
				text += ", " + Amount(static_cast<uint64_t>(m_rate)) + "/s, " + (left < 60 ? "less than a minute left" : std::to_string((left + 59) / 60) + " minutes left");
			}
			break;
		}
		case Stage::Installing: title = "Installing..."; break;
		case Stage::Finished: text = m_status.message; break;
		case Stage::Failed: title = "Error"; text = m_status.message; break;
		}
		widget::Dialog(ctx, x0, y0, x1, y1, title.c_str());
		kit::TextEllipsis(dl, small, smallSize, theme.P(textX, y0 + 104.f), theme.S(textW), p.textSecondary, m_gameName.c_str());
		kit::TextWrapped(dl, regular, size, theme.P(textX, y0 + 146.f), theme.S(textW), p.text, text.c_str());
		if (m_status.stage == Stage::Downloading)
		{
			const Rect track = ctx.R(textX, y0 + 220.f, textX + textW, y0 + 240.f);
			kit::RoundedRect(dl, track, track.H() * 0.5f, p.chip);
			const float f = m_status.total ? std::clamp(static_cast<float>(static_cast<double>(m_status.done) / static_cast<double>(m_status.total)), 0.f, 1.f) : 0.f;
			if (f > 0.f)
				kit::GradientRect(dl, Rect(track.x0, track.y0, track.x0 + track.W() * f, track.y1), track.H() * 0.5f, p.accentLight, p.accentDeep, true);
		}
		if (m_status.stage == Stage::Question)
		{
			widget::CloseBar(ctx, 750.f, y1, Glyph::Cross, "Yes");
			widget::CloseBar(ctx, 1170.f, y1, Glyph::Circle, "No");
		}
		else if (m_status.stage == Stage::Checking || m_status.stage == Stage::Downloading)
			widget::CloseBar(ctx, 960.f, y1, Glyph::Circle, "Cancel");
		else if (m_status.stage != Stage::Installing)
			widget::CloseBar(ctx, 960.f, y1, Glyph::Cross, "OK");
	}
}
