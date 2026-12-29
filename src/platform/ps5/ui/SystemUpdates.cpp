// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - System Updates. See SystemUpdates.h.
#include "ui/SystemUpdates.h"
#include "ui/GraphicPacks.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace ps5::ui
{
	namespace
	{
		using titleupdate::State;
		using updates::NoteLine;
		constexpr float kX0 = 280.f, kX1 = 1640.f, kFirst = 204.f, kRowH = 124.f;
		constexpr int kRows = 3;
		constexpr float kStep = 90.f; // the notes, a press

		std::string Megabytes(double bytes)
		{
			char text[32];
			std::snprintf(text, sizeof(text), "%.1f MB", std::max(0.1, bytes / 1e6));
			return text;
		}
	}

	void SystemUpdatesUI::Bind(ISystemUpdates* updates, IGraphicPacks* packs, void (*quit)(void*), void* quitUser)
	{
		m_updates = updates;
		m_packs = packs;
		m_quit = quit;
		m_quitUser = quitUser;
	}

	bool SystemUpdatesUI::Waiting() const
	{
		if (!m_updates)
			return false;
		const State state = m_updates->State();
		return state == State::Available || state == State::Ready;
	}

	void SystemUpdatesUI::Open(bool newPatches)
	{
		if (!m_updates)
			return;
		m_open = true;
		m_changesOnly = false;
		m_newPatches = newPatches;
		m_view = View::List;
		m_focus = newPatches && !Waiting() ? 1 : 0;
		if (!Waiting())
			m_updates->Check();
		m_status = m_updates->Status();
	}

	void SystemUpdatesUI::OpenChanges(std::vector<NoteLine> lines)
	{
		m_open = m_changesOnly = true;
		m_view = View::Changes;
		m_lines = std::move(lines);
		m_scroll = m_scrollEnd = 0.f;
	}

	// Cross on Cemu PS5: its window; one that could not look before looks again.
	void SystemUpdatesUI::StartUpdate()
	{
		if (m_status.state == State::Idle || m_status.state == State::Failed || m_status.state == State::NoRelease)
			m_updates->Check();
		m_view = View::Update;
		m_linesOfUpdate = false;
		m_readyFrames = 0;
	}

	void SystemUpdatesUI::Scroll(const NavFrame& in)
	{
		if (in.Repeat(kUp))
			m_scroll -= kStep;
		else if (in.Repeat(kDown))
			m_scroll += kStep;
		else if (in.Repeat(kL2))
			m_scroll -= kStep * 5.f;
		else if (in.Repeat(kR2))
			m_scroll += kStep * 5.f;
		m_scroll = std::clamp(m_scroll, 0.f, m_scrollEnd);
	}

	bool SystemUpdatesUI::Input(const NavFrame& in)
	{
		if (!m_open)
			return false;
		if (m_view == View::Changes)
		{
			Scroll(in);
			if (in.Pressed(kCross) || in.Pressed(kCircle))
			{
				m_view = View::List;
				m_open = !m_changesOnly;
			}
			return false;
		}
		m_status = m_updates->Status();
		if (m_view == View::List)
		{
			if (in.Repeat(kUp))
				m_focus = std::max(0, m_focus - 1);
			else if (in.Repeat(kDown))
				m_focus = std::min(kRows - 1, m_focus + 1);
			else if (in.Pressed(kCircle))
				m_open = false;
			else if (in.Pressed(kCross) && m_focus == 0)
				StartUpdate();
			else if (in.Pressed(kCross) && m_focus == 1 && m_packs)
			{
				m_newPatches = false;
				return true;
			}
			else if (in.Pressed(kCross) && m_focus == 2)
			{
				m_lines = m_updates->Changes();
				if (m_lines.empty())
					m_lines.push_back({NoteLine::Kind::Text, "The list of changes is missing from the title folder."});
				m_scroll = m_scrollEnd = 0.f;
				m_view = View::Changes;
			}
			return false;
		}
		switch (m_status.state)
		{
		case State::Idle:
		case State::Checking:
			if (in.Pressed(kCircle))
				m_view = View::List; // it goes on by itself
			break;
		case State::Available:
			if (!m_linesOfUpdate)
			{
				m_lines = m_updates->NewerNotes();
				m_scroll = m_scrollEnd = 0.f;
				m_linesOfUpdate = true;
			}
			Scroll(in);
			if (in.Pressed(kCross))
				m_updates->Download();
			else if (in.Pressed(kCircle))
				m_view = View::List;
			break;
		case State::Downloading:
		case State::Verifying:
			if (in.Pressed(kCircle))
				m_updates->Cancel();
			break;
		case State::Ready:
			if (++m_readyFrames > 3)
			{
				m_readyFrames = 0;
				(void)m_updates->Install();
				m_status = m_updates->Status();
			}
			break;
		case State::Installed: // the program on the drive is another one now
			if (in.Pressed(kCross) && m_quit)
				m_quit(m_quitUser);
			break;
		case State::UpToDate:
			if (in.Pressed(kSquare) && m_status.reinstall)
			{
				m_updates->Reinstall();
				break;
			}
			[[fallthrough]];
		case State::NoRelease:
		case State::Failed:
			if (in.Pressed(kCross) || in.Pressed(kCircle))
				m_view = View::List;
			break;
		}
		return false;
	}

	void SystemUpdatesUI::Draw(Ctx& ctx, Theme& theme)
	{
		if (!m_open)
			return;
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		if (!m_changesOnly)
		{
			widget::PageBackground(ctx);
			widget::PageTitle(ctx, Icon::Download, "System Updates");
			ImFont* bold = ctx.F(Weight::SemiBold, 34.f);
			ImFont* small = ctx.F(Weight::Regular, theme.m.fontSmall);
			ImFont* value = ctx.F(Weight::SemiBold, theme.m.fontBody);
			const float smallSize = theme.S(theme.m.fontSmall), valueSize = theme.S(theme.m.fontBody);
			struct
			{
				const char* label;
				std::string text, value;
				bool news = false;
			} rows[kRows] = {{"Cemu PS5", m_updates->Version(), ""}, {"Community Patches", "", ""}, {"What's New", "What each version added, changed and fixed", ""}};
			switch (m_status.state)
			{
			case State::Idle: break;
			case State::Checking: rows[0].value = "Checking..."; break;
			case State::UpToDate: rows[0].value = "Up to date"; break;
			case State::NoRelease: rows[0].value = "No release yet"; break;
			case State::Failed: rows[0].value = "Could not check"; break;
			case State::Installed: rows[0].value = "Restart to finish"; break;
			default:
				rows[0].value = "v" + m_status.version + " is available";
				rows[0].news = true;
			}
			const std::string release = m_packs ? m_packs->DownloadedRelease() : "";
			rows[1].text = release.empty() ? "None downloaded" : release;
			rows[1].news = m_newPatches;
			if (m_newPatches)
				rows[1].value = "New";
			for (int i = 0; i < kRows; ++i)
			{
				const float y = kFirst + static_cast<float>(i) * kRowH;
				const Rect r = ctx.R(kX0, y, kX1, y + kRowH - 16.f);
				widget::Row(ctx, r, i, &m_focus);
				const float left = r.x0 + theme.S(32.f);
				kit::Text(dl, bold, theme.S(34.f), ImVec2(left, r.y0 + theme.S(14.f)), p.text, rows[i].label);
				kit::TextEllipsis(dl, small, smallSize, ImVec2(left, r.y0 + theme.S(62.f)), r.W() * 0.55f, p.textSecondary, rows[i].text.c_str());
				const ImVec2 size = kit::TextSize(value, valueSize, rows[i].value.c_str());
				const float x = r.x1 - theme.S(72.f) - size.x;
				kit::Text(dl, value, valueSize, ImVec2(x, r.Centre().y - size.y * 0.5f), rows[i].news ? p.accentText : p.textSecondary, rows[i].value.c_str());
				if (rows[i].news)
				{
					const float pulse = 0.5f + 0.5f * std::sin(ctx.time * 5.f);
					dl->AddCircleFilled(ImVec2(x - theme.S(26.f), r.Centre().y), theme.S(9.f), Fade(p.accent, 0.35f + 0.65f * pulse), 24);
				}
				DrawIcon(dl, Icon::ChevronRight, ImVec2(r.x1 - theme.S(36.f), r.Centre().y), theme.S(18.f), i == m_focus ? p.accent : p.disabled);
			}
			const char* help[] = {"Downloads new versions of Cemu PS5 from GitHub and installs them. Your settings, saves and games stay.", kPackDownloadHelp,
								  "The list of changes of this version and the ones before it."};
			kit::TextWrapped(dl, small, smallSize, theme.P(kX0 + 8.f, kFirst + kRows * kRowH + 12.f), theme.S(kX1 - kX0 - 16.f), p.textSecondary, help[m_focus]);
		}
		if (m_view == View::List)
			return;
		dl->AddRectFilled(ImVec2(0, 0), ImVec2(theme.OutputW(), theme.OutputH()), p.dim);
		if (m_view == View::Update)
			return DrawUpdate(ctx, theme);
		widget::Dialog(ctx, 360.f, 170.f, 1560.f, 860.f, "What's New");
		DrawNotes(ctx, theme, 410.f, 270.f, 1510.f, 836.f);
		widget::CloseBar(ctx, 960.f, 860.f, Glyph::Cross, "OK");
	}

	void SystemUpdatesUI::DrawUpdate(Ctx& ctx, Theme& theme)
	{
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		ImFont* regular = ctx.F(Weight::Regular, theme.m.fontBody);
		const float size = theme.S(theme.m.fontBody);
		if (m_status.state == State::Available)
		{
			widget::Dialog(ctx, 360.f, 170.f, 1560.f, 860.f, ("Cemu PS5 v" + m_status.version + " is available").c_str());
			DrawNotes(ctx, theme, 410.f, 270.f, 1510.f, 744.f);
			dl->AddLine(theme.P(410.f, 754.f), theme.P(1510.f, 754.f), p.hairline, std::max(1.f, theme.S(1.5f)));
			kit::TextCentred(dl, regular, size, theme.P(960.f, 790.f), p.text, "Download and install it? Your settings, saves and games stay.");
			widget::CloseBar(ctx, 750.f, 860.f, Glyph::Cross, "Yes");
			widget::CloseBar(ctx, 1170.f, 860.f, Glyph::Circle, "No");
			return;
		}
		constexpr float x0 = 460.f, x1 = 1460.f, y0 = 360.f, y1 = 720.f, textX = x0 + 50.f, textW = x1 - x0 - 100.f;
		std::string title = "Cemu PS5", text;
		float bar = -1.f;
		switch (m_status.state)
		{
		case State::Downloading:
			title = "Downloading v" + m_status.version + "...";
			text = Megabytes(static_cast<double>(m_status.done)) + " of " + Megabytes(static_cast<double>(m_status.total));
			if (m_status.speed > 0.)
				text += ", " + Megabytes(m_status.speed) + "/s";
			bar = m_status.total ? static_cast<float>(static_cast<double>(m_status.done) / static_cast<double>(m_status.total)) : 0.f;
			break;
		case State::Verifying: title = "Checking the download..."; break;
		case State::Ready:
			title = "Installing...";
			text = "Do not turn off the console.";
			break;
		case State::Installed:
			title = "Update Installed";
			text = "Cemu PS5 v" + m_status.version + " is installed. Cemu PS5 closes now; start it again from the home screen.";
			break;
		case State::UpToDate: text = "You have the newest version, " + m_updates->Version() + "."; break;
		case State::NoRelease: text = m_status.error; break;
		case State::Failed: title = "Error"; text = m_status.error; break;
		default: title = "Checking for updates..."; break;
		}
		widget::Dialog(ctx, x0, y0, x1, y1, title.c_str());
		kit::TextWrapped(dl, regular, size, theme.P(textX, y0 + 120.f), theme.S(textW), p.text, text.c_str());
		if (bar >= 0.f)
		{
			const Rect track = ctx.R(textX, y0 + 200.f, textX + textW, y0 + 220.f);
			kit::RoundedRect(dl, track, track.H() * 0.5f, p.chip);
			if (bar = std::min(bar, 1.f); bar > 0.f)
				kit::GradientRect(dl, Rect(track.x0, track.y0, track.x0 + track.W() * bar, track.y1), track.H() * 0.5f, p.accentLight, p.accentDeep, true);
		}
		if (m_status.state == State::UpToDate && m_status.reinstall)
		{
			widget::CloseBar(ctx, 750.f, y1, Glyph::Cross, "OK");
			widget::CloseBar(ctx, 1170.f, y1, Glyph::Square, "Install Again");
		}
		else if (m_status.state == State::Ready)
			return;
		else
		{
			const bool runs = m_status.state == State::Idle || m_status.state == State::Checking || bar >= 0.f || m_status.state == State::Verifying;
			widget::CloseBar(ctx, 960.f, y1, runs ? Glyph::Circle : Glyph::Cross, runs ? "Cancel" : m_status.state == State::Installed ? "Close Cemu PS5" : "OK");
		}
	}

	// The lines between y0 and y1, scrolled; a bar at the right when there are more.
	void SystemUpdatesUI::DrawNotes(Ctx& ctx, Theme& theme, float x0, float y0, float x1, float y1)
	{
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		const Rect view = ctx.R(x0, y0, x1, y1);
		const float unit = theme.S(1.f);
		dl->PushClipRect(ImVec2(view.x0, view.y0), ImVec2(view.x1, view.y1), true);
		float y = view.y0 - m_scroll * unit;
		const float top = y;
		for (const NoteLine& line : m_lines)
		{
			const bool version = line.kind == NoteLine::Kind::Version, section = line.kind == NoteLine::Kind::Section, item = line.kind == NoteLine::Kind::Item;
			const float logical = version ? theme.m.fontLarge : theme.m.fontBody;
			const float indent = theme.S(item ? 34.f : 0.f), width = view.W() - indent - theme.S(30.f);
			ImFont* font = ctx.F(version ? Weight::Bold : section ? Weight::SemiBold : Weight::Regular, logical);
			if (version && y > top)
				y += theme.S(26.f);
			else if (section)
				y += theme.S(8.f);
			const float height = font->CalcTextSizeA(theme.S(logical), 1e9f, width, line.text.c_str()).y;
			if (y + height > view.y0 && y < view.y1)
			{
				if (item)
					dl->AddCircleFilled(ImVec2(view.x0 + theme.S(14.f), y + theme.S(logical * 0.6f)), theme.S(4.5f), p.accent, 16);
				kit::TextWrapped(dl, font, theme.S(logical), ImVec2(view.x0 + indent, y), width, section ? p.accentText : p.text, line.text.c_str());
			}
			y += height + theme.S(8.f);
		}
		dl->PopClipRect();
		const float whole = y - top, shown = view.H();
		m_scrollEnd = std::max(0.f, (whole - shown) / unit);
		m_scroll = std::min(m_scroll, m_scrollEnd);
		if (whole > shown)
		{
			ctx.PointMore(view, m_scroll > 0.f, m_scroll < m_scrollEnd);
			const Rect track(view.x1 - theme.S(10.f), view.y0, view.x1, view.y1);
			const float length = shown * shown / whole, at = track.y0 + (shown - length) * (m_scroll / m_scrollEnd);
			kit::RoundedRect(dl, track, track.W() * 0.5f, p.chip);
			kit::RoundedRect(dl, Rect(track.x0, at, track.x1, at + length), track.W() * 0.5f, p.accent);
		}
	}

	void SystemUpdatesUI::Hints(Ctx& ctx, Theme& theme) const
	{
		if (!m_open || m_view != View::List)
			return;
		const float y = theme.P(0, theme.m.hintY).y;
		float x = theme.P(64.f, 0).x;
		const float gap = theme.S(40.f);
		auto hint = [&](Glyph g, const char* label) { x += widget::Hint(ctx, x, y, g, label, false) + gap; };
		hint(Glyph::DPad, "Navigate");
		hint(Glyph::Cross, m_focus == 1 ? "Check" : "Open");
		hint(Glyph::Circle, "Back");
	}
}
