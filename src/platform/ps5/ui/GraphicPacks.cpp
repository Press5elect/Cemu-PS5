// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the Graphic Packs page and the community graphic packs' download. See GraphicPacks.h.
#include "ui/GraphicPacks.h"

#include "ui/Icons.h"

#include <algorithm>
#include <cstdio>

namespace ps5::ui
{
	std::vector<PackRow> MakePackRows(const std::vector<PackInfo>& packs, bool withDownload)
	{
		std::vector<PackRow> rows;
		std::string folder = "\x01"; // no folder yet
		for (size_t i = 0; i < packs.size(); ++i)
		{
			const PackInfo& p = packs[i];
			if (p.folder != folder)
			{
				folder = p.folder;
				if (!folder.empty())
				{
					PackRow row;
					row.kind = PackRow::Kind::Folder;
					row.label = folder;
					rows.push_back(row);
				}
			}
			PackRow row;
			row.kind = PackRow::Kind::Pack;
			row.pack = static_cast<int>(i);
			row.label = p.name;
			row.value = p.enabled ? "On" : "Off";
			rows.push_back(row);
			if (!p.enabled)
				continue;
			for (size_t b = 0; b < p.presets.size(); ++b)
			{
				const PackPresetBox& box = p.presets[b];
				if (box.presets.empty())
					continue;
				PackRow preset;
				preset.kind = PackRow::Kind::Preset;
				preset.pack = static_cast<int>(i);
				preset.box = static_cast<int>(b);
				preset.label = box.category.empty() ? kPackActivePreset : box.category;
				preset.value = box.presets[static_cast<size_t>(std::clamp(box.active, 0, static_cast<int>(box.presets.size()) - 1))];
				rows.push_back(preset);
			}
		}
		if (withDownload)
		{
			PackRow row;
			row.kind = PackRow::Kind::Download;
			row.label = kPackDownloadLabel;
			rows.push_back(row);
		}
		return rows;
	}

	std::string PackRowHelp(const std::vector<PackInfo>& packs, const PackRow& row, bool gameRunning)
	{
		if (row.kind == PackRow::Kind::Download)
			return gameRunning ? kPackDownloadWhileRunning : kPackDownloadHelp;
		if (row.pack < 0 || row.pack >= static_cast<int>(packs.size()))
			return std::string();
		const PackInfo& p = packs[static_cast<size_t>(row.pack)];
		std::string help = p.description.empty() ? kPackNoDescription : p.description;
		for (char& c : help)
			if (c == '\n')
				c = ' ';
		if (row.kind == PackRow::Kind::Pack)
		{
			if (p.defaultEnabled)
				help += "  Cemu turns this pack on by default.";
			if (p.needsRestart)
				help += "  Changing it while the game runs needs a restart of the game.";
		}
		return help;
	}

	namespace
	{
		constexpr float kListX = 260.f;
		constexpr float kListW = 1400.f;
		constexpr float kRowH = 70.f;
		constexpr float kTopY = 130.f;
		constexpr float kFirstRow = 270.f;
		constexpr float kBottomY = 880.f;
		constexpr int kVisible = static_cast<int>((kBottomY - kFirstRow) / kRowH);

		int NextFocusable(const std::vector<PackRow>& rows, int from, int dir)
		{
			for (int i = from + dir; i >= 0 && i < static_cast<int>(rows.size()); i += dir)
				if (PackRowFocusable(rows[static_cast<size_t>(i)]))
					return i;
			return from;
		}
	}

	void GraphicPacksUI::Open(uint64_t titleId, const std::string& gameName)
	{
		if (!m_packs)
			return;
		m_open = true;
		m_downloadOnly = false;
		m_downloadShown = false;
		m_titleId = titleId;
		m_gameName = gameName;
		m_focus = m_scroll = 0;
		m_changed = false;
		m_download = {};
		m_message.clear();
		Reload();
		if (!m_rows.empty() && !PackRowFocusable(m_rows[0]))
			m_focus = NextFocusable(m_rows, 0, 1);
	}

	void GraphicPacksUI::OpenDownload()
	{
		if (!m_packs)
			return;
		m_open = true;
		m_downloadOnly = true;
		m_titleId = 0;
		m_list.clear();
		m_rows.clear();
		m_download = {};
		StartDownload();
	}

	void GraphicPacksUI::Reload()
	{
		m_list = m_packs->PacksFor(m_titleId);
		m_rows = MakePackRows(m_list, true);
		m_focus = std::clamp(m_focus, 0, std::max(0, static_cast<int>(m_rows.size()) - 1));
	}

	void GraphicPacksUI::Close()
	{
		if (m_changed)
			m_packs->Save();
		m_changed = false;
		m_open = false;
	}

	void GraphicPacksUI::StartDownload()
	{
		if (m_packs->GameRunning())
		{
			m_message = kPackDownloadWhileRunning;
			m_messageTime = 3.f;
			if (m_downloadOnly)
				m_open = false;
			return;
		}
		if (m_changed)
		{
			m_packs->Save(); // as Cemu saves the window's state before it downloads
			m_changed = false;
		}
		m_packs->StartDownload();
		m_download = m_packs->PollDownload();
		m_downloadShown = true;
	}

	void GraphicPacksUI::DownloadInput(const NavFrame& in)
	{
		m_download = m_packs->PollDownload();
		switch (m_download.stage)
		{
		case PackDownloadStage::Question:
			if (in.Pressed(kCross))
				m_packs->Answer(true);
			else if (in.Pressed(kCircle))
				m_packs->Answer(false);
			break;
		case PackDownloadStage::Checking:
		case PackDownloadStage::Downloading:
		case PackDownloadStage::Extracting:
			if (in.Pressed(kCircle))
				m_packs->CancelDownload();
			break;
		case PackDownloadStage::Finished:
		case PackDownloadStage::Failed:
		case PackDownloadStage::Idle:
			if (in.Pressed(kCross) || in.Pressed(kCircle))
			{
				m_downloadShown = false;
				if (m_downloadOnly)
				{
					m_open = false;
					return;
				}
				Reload(); // the packs are loaded again after a download
			}
			break;
		}
	}

	bool GraphicPacksUI::Input(const NavFrame& in, float dt)
	{
		if (!m_open)
			return false;
		m_messageTime = std::max(0.f, m_messageTime - dt);
		if (m_downloadShown)
		{
			DownloadInput(in);
			return m_open;
		}
		const int count = static_cast<int>(m_rows.size());
		if (in.Pressed(kCircle))
		{
			Close();
			return false;
		}
		if (count == 0)
			return true;
		if (in.Repeat(kDown))
			m_focus = NextFocusable(m_rows, m_focus, 1);
		if (in.Repeat(kUp))
			m_focus = NextFocusable(m_rows, m_focus, -1);
		const PackRow row = m_rows[static_cast<size_t>(m_focus)];
		if (row.kind == PackRow::Kind::Download)
		{
			if (in.Pressed(kCross))
				StartDownload();
			return true;
		}
		if (row.pack < 0)
			return true;
		const PackInfo& p = m_list[static_cast<size_t>(row.pack)];
		if (row.kind == PackRow::Kind::Pack && in.Pressed(kCross))
		{
			const bool now = m_packs->SetEnabled(p.id, !p.enabled);
			m_changed = true;
			if (!now)
			{
				m_message = kPackRestartRequired;
				m_messageTime = 3.f;
			}
			Reload();
		}
		else if (row.kind == PackRow::Kind::Preset && (in.Repeat(kLeft) || in.Repeat(kRight) || in.Pressed(kCross)))
		{
			const PackPresetBox& box = p.presets[static_cast<size_t>(row.box)];
			const int n = static_cast<int>(box.presets.size());
			const int dir = in.Repeat(kLeft) ? -1 : 1;
			const int next = (box.active + dir + n) % n;
			const bool now = m_packs->SetPreset(p.id, box.category, box.presets[static_cast<size_t>(next)]);
			m_changed = true;
			if (!now)
			{
				m_message = kPackRestartRequired;
				m_messageTime = 3.f;
			}
			Reload();
		}
		return true;
	}

	void GraphicPacksUI::Draw(Ctx& ctx, Theme& theme, Fonts& fonts, float dt)
	{
		(void)fonts;
		(void)dt;
		if (!m_open)
			return;
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		if (!m_downloadOnly) // the window alone stands over Home
			widget::PageBackground(ctx);
		ImFont* body = ctx.F(Weight::SemiBold, theme.m.fontBody);
		ImFont* regular = ctx.F(Weight::Regular, theme.m.fontBody);
		ImFont* small = ctx.F(Weight::Regular, theme.m.fontSmall);
		const float size = theme.S(theme.m.fontBody);
		const float smallSize = theme.S(theme.m.fontSmall);

		if (!m_downloadOnly)
		{
			// Cemu's window title, and the game it is for
			widget::PageTitle(ctx, Icon::Download, "Community Patches");
			kit::TextEllipsis(dl, small, smallSize, theme.P(kListX, kTopY + 66.f), theme.S(kListW), p.textSecondary, m_gameName.c_str());
			const int count = static_cast<int>(m_rows.size());
			if (m_focus < m_scroll + 1)
				m_scroll = std::max(0, m_focus - 1);
			if (m_focus >= m_scroll + kVisible)
				m_scroll = m_focus - kVisible + 1;
			if (m_list.empty())
				kit::TextWrapped(dl, regular, size, theme.P(kListX, kFirstRow - 60.f), theme.S(kListW), p.textSecondary,
								 "No community patches for this game are installed. Download latest community patches installs the "
								 "community's packs; packs in other folders are added under Settings > Folders > Community Patch Folders.");
			ctx.PointMore(ctx.R(kListX, kFirstRow, kListX + kListW, kFirstRow + kVisible * kRowH - 10.f), m_scroll > 0, m_scroll + kVisible < count);
			for (int i = m_scroll; i < std::min(count, m_scroll + kVisible); ++i)
			{
				const PackRow& row = m_rows[static_cast<size_t>(i)];
				const float y = kFirstRow + (i - m_scroll) * kRowH;
				const bool focused = i == m_focus;
				if (row.kind == PackRow::Kind::Folder)
				{
					kit::Text(dl, ctx.F(Weight::Bold, theme.m.fontSmall), smallSize, theme.P(kListX + 8.f, y + 22.f), p.textSecondary, row.label.c_str());
					continue;
				}
				const float indent = row.kind == PackRow::Kind::Preset ? 56.f : 0.f;
				const Rect r = ctx.R(kListX + indent, y, kListX + kListW, y + kRowH - 10.f);
				widget::Row(ctx, r, i, &m_focus);
				const PackInfo* pack = row.pack >= 0 ? &m_list[static_cast<size_t>(row.pack)] : nullptr;
				kit::TextEllipsis(dl, row.kind == PackRow::Kind::Preset ? regular : body, size, ImVec2(r.x0 + theme.S(28.f), r.Centre().y - size * 0.6f),
								  r.W() * 0.6f, p.text, row.label.c_str());
				std::string value = row.value;
				if (row.kind == PackRow::Kind::Preset && focused)
					value = "\xE2\x80\xB9  " + value + "  \xE2\x80\xBA";
				if (row.kind == PackRow::Kind::Download)
					value = m_packs->DownloadedRelease().empty() ? std::string("None downloaded") : m_packs->DownloadedRelease();
				const ImVec2 ts = kit::TextSize(regular, size, value.c_str());
				const bool on = pack && row.kind == PackRow::Kind::Pack && pack->enabled;
				kit::Text(dl, regular, size, ImVec2(r.x1 - theme.S(28.f) - ts.x, r.Centre().y - size * 0.6f), on ? p.accentText : p.textSecondary,
						  value.c_str());
			}
			if (count > 0)
			{
				const std::string help = PackRowHelp(m_list, m_rows[static_cast<size_t>(m_focus)], m_packs->GameRunning());
				kit::TextWrapped(dl, small, smallSize, theme.P(kListX, kBottomY + 10.f), theme.S(kListW), p.textSecondary, help.c_str());
			}
		}
		if (m_messageTime > 0.f && !m_message.empty())
		{
			const ImVec2 ts = kit::TextSize(body, size, m_message.c_str());
			const float w = ts.x + theme.S(90.f), h = theme.S(60.f);
			const ImVec2 c = theme.P(960.f, 200.f);
			const Rect r(c.x - w * 0.5f, c.y - h * 0.5f, c.x + w * 0.5f, c.y + h * 0.5f);
			widget::Message(ctx, r, std::min(1.f, m_messageTime));
			kit::Text(dl, body, size, ImVec2(r.x0 + theme.S(45.f), c.y - ts.y * 0.5f), Fade(p.text, std::min(1.f, m_messageTime)), m_message.c_str());
		}
		if (m_downloadShown)
			DrawDownload(ctx, theme);
	}

	void GraphicPacksUI::DrawDownload(Ctx& ctx, Theme& theme)
	{
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		ImFont* regular = ctx.F(Weight::Regular, theme.m.fontBody);
		const float size = theme.S(theme.m.fontBody);
		dl->AddRectFilled(ImVec2(0, 0), ImVec2(theme.OutputW(), theme.OutputH()), p.dim);
		const char* title = "Community Patches"; // Cemu's message boxes' title
		bool bar = false;
		switch (m_download.stage)
		{
		case PackDownloadStage::Idle:
		case PackDownloadStage::Checking: title = kPackCheckingTitle; break;
		case PackDownloadStage::Downloading: title = kPackDownloadingTitle; bar = true; break;
		case PackDownloadStage::Extracting: title = kPackExtractingTitle; bar = true; break;
		case PackDownloadStage::Failed: title = "Error"; break; // Cemu's message box
		default: break;
		}
		widget::Dialog(ctx, 510.f, 360.f, 1410.f, 720.f, title);
		std::string text;
		if (m_download.stage == PackDownloadStage::Question)
			text = kPackUpdateQuestion;
		else if (m_download.stage == PackDownloadStage::Finished || m_download.stage == PackDownloadStage::Failed)
			text = m_download.message;
		else if (!m_download.release.empty())
			text = m_download.release;
		kit::TextWrapped(dl, regular, size, theme.P(560.f, 470.f), theme.S(800.f), p.textSecondary, text.c_str());
		if (bar)
		{
			const Rect track = ctx.R(560.f, 600.f, 1360.f, 620.f);
			kit::RoundedRect(dl, track, track.H() * 0.5f, p.chip);
			const float f = std::clamp(m_download.progress, 0.f, 1.f);
			if (f > 0.f)
				kit::GradientRect(dl, Rect(track.x0, track.y0, track.x0 + track.W() * f, track.y1), track.H() * 0.5f, p.accentLight, p.accentDeep, true);
		}
		const PackDownloadStage stage = m_download.stage;
		const bool ended = stage == PackDownloadStage::Finished || stage == PackDownloadStage::Failed || stage == PackDownloadStage::Idle;
		if (stage == PackDownloadStage::Question) // Cemu's wxYES_NO
		{
			widget::CloseBar(ctx, 750.f, 720.f, Glyph::Cross, "Yes");
			widget::CloseBar(ctx, 1170.f, 720.f, Glyph::Circle, "No");
		}
		else
			widget::CloseBar(ctx, 960.f, 720.f, ended ? Glyph::Cross : Glyph::Circle, ended ? "OK" : "Cancel");
	}

	void GraphicPacksUI::Hints(Ctx& ctx, Theme& theme) const
	{
		if (!m_open || m_downloadShown || m_downloadOnly)
			return;
		const float y = theme.P(0, theme.m.hintY).y;
		float x = theme.P(64.f, 0).x;
		const float gap = theme.S(40.f);
		auto hint = [&](Glyph g, const char* label) { x += widget::Hint(ctx, x, y, g, label, false) + gap; };
		hint(Glyph::DPad, "Navigate");
		if (!m_rows.empty())
		{
			const PackRow& row = m_rows[static_cast<size_t>(m_focus)];
			if (row.kind == PackRow::Kind::Pack)
				hint(Glyph::Cross, row.value == "On" ? "Turn Off" : "Turn On");
			else if (row.kind == PackRow::Kind::Preset)
				hint(Glyph::Cross, "Change");
			else if (row.kind == PackRow::Kind::Download)
				hint(Glyph::Cross, "Download");
		}
		hint(Glyph::Circle, "Back");
	}
}
