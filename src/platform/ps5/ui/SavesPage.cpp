// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a game's Saves page. See SavesPage.h.
#include "ui/SavesPage.h"

#include "ui/Folders.h"
#include "ui/Icons.h"

#include <algorithm>
#include <cstdio>

namespace ps5::ui
{
	namespace
	{
		constexpr float kListX = 260.f, kListW = 1400.f, kRowH = 70.f, kTopY = 150.f, kFirstRow = 270.f, kBottomY = 850.f;
		constexpr int kVisible = static_cast<int>((kBottomY - kFirstRow) / kRowH);
		constexpr const char* kShared = "Shared by All Accounts";

		std::string SizeAndDate(const SaveRow& row)
		{
			if (row.files == 0)
				return "Empty";
			char size[32], date[32];
			FormatBytes(row.bytes, size, sizeof(size));
			FormatDate(row.changed, date, sizeof(date));
			return std::string(size) + ", " + date;
		}
	}

	void SavesUI::Open(uint64_t titleId, const std::string& gameName)
	{
		if (!m_saves)
			return;
		m_open = true;
		m_box = Box::None;
		m_titleId = titleId;
		m_gameName = gameName;
		Reload();
		Go(Page::Saves, 0);
	}

	void SavesUI::Reload()
	{
		m_rows = m_saves->List(m_titleId);
		m_accounts = m_saves->Accounts();
	}

	void SavesUI::Go(Page page, int focus)
	{
		m_page = page;
		m_scroll = 0;
		m_focus = std::clamp(focus, 0, std::max(0, static_cast<int>(Lines().size()) - 1));
	}

	std::string SavesUI::AccountName(uint32_t account) const
	{
		if (account == 0)
			return kShared;
		for (const AccountEntry& entry : m_accounts)
			if (entry.persistentId == account && !entry.miiName.empty())
				return entry.miiName;
		char id[24];
		std::snprintf(id, sizeof(id), "Account %08x", account);
		return id;
	}

	const SaveRow* SavesUI::SaveOf(uint32_t account) const
	{
		for (const SaveRow& row : m_rows)
			if (row.account == account && row.files > 0)
				return &row;
		return nullptr;
	}

	std::vector<SavesUI::Line> SavesUI::Lines() const
	{
		std::vector<Line> lines;
		const auto targets = [&](bool shared) {
			for (const AccountEntry& entry : m_accounts)
			{
				if (m_page == Page::CopyTo && entry.persistentId == m_account)
					continue;
				const SaveRow* save = SaveOf(entry.persistentId);
				lines.push_back({AccountName(entry.persistentId), save ? SizeAndDate(*save) : "No Save", save ? "This account has a save of this game. It is replaced." : "This account has no save of this game yet."});
			}
			if (shared)
				lines.push_back({kShared, SaveOf(0) ? SizeAndDate(*SaveOf(0)) : "No Save", "Some games keep a part of their save, or all of it, in one place for every account."});
		};
		switch (m_page)
		{
		case Page::Saves:
			for (const SaveRow& row : m_rows)
				lines.push_back({AccountName(row.account), SizeAndDate(row), row.account ? "Copy it to another account, export it to a ZIP file, or delete it." : "Files of this game that are the same for every account. Export them to a ZIP file, or delete them."});
			lines.push_back({"Import Save...", "", "Choose a ZIP file that Cemu exported, here or on a PC, or a folder with a save's files. A backup made on a Wii U works too."});
			break;
		case Page::Actions:
		{
			const bool any = SaveOf(m_account) != nullptr;
			if (m_account)
			{
				const bool other = std::any_of(m_accounts.begin(), m_accounts.end(), [&](const AccountEntry& entry) { return entry.persistentId != m_account; });
				lines.push_back({"Copy to Another Account...", "", !any ? "There are no files in this save." : other ? "The other account gets the same save. This one stays as it is." : "There is only one account. Make another in Settings > General > Active account.", !any || !other});
			}
			lines.push_back({"Export...", "", any ? "Writes the save to a ZIP file, in a folder you choose on the console or on a USB drive. Cemu on a PC can import it." : "There are no files in this save.", !any});
			lines.push_back({"Delete", "", "The save is gone for good. Export it first if you may want it back."});
			break;
		}
		case Page::CopyTo: targets(false); break;
		case Page::ImportTo: targets(true); break;
		}
		return lines;
	}

	void SavesUI::Start(Work work, bool anyGame)
	{
		m_kind = work;
		switch (work)
		{
		case Work::Copy: m_saves->Copy(m_titleId, m_account, m_target); break;
		case Work::Export: m_saves->Export(m_titleId, m_account, m_source, m_gameName + " - " + AccountName(m_account)); break;
		case Work::Import: m_saves->Import(m_titleId, m_target, m_source, anyGame); break;
		case Work::Delete: m_saves->Delete(m_titleId, m_account); break;
		}
		m_work = m_saves->PollWork();
		m_box = Box::Working;
	}

	// Cross on a line.
	void SavesUI::Choose()
	{
		const std::vector<Line> lines = Lines();
		const size_t at = static_cast<size_t>(m_focus);
		if (at >= lines.size() || lines[at].dim)
			return;
		switch (m_page)
		{
		case Page::Saves:
			if (at < m_rows.size())
			{
				m_account = m_rows[at].account;
				Go(Page::Actions, 0);
			}
			else if (m_browser)
				m_browser->OpenPicker(".zip", [this](const std::string& path) {
					m_source = path;
					int active = 0;
					for (size_t i = 0; i < m_accounts.size(); ++i)
						if (m_accounts[i].active)
							active = static_cast<int>(i);
					Go(Page::ImportTo, active);
				});
			break;
		case Page::Actions:
		{
			const size_t action = at + (m_account ? 0 : 1); // the shared files are not copied
			if (action == 0)
				Go(Page::CopyTo, 0);
			else if (action == 1 && m_browser)
				m_browser->OpenPicker("", [this](const std::string& path) {
					m_source = path;
					Start(Work::Export);
				});
			else if (action == 2)
				m_box = Box::Delete;
			break;
		}
		case Page::CopyTo:
		case Page::ImportTo:
		{
			std::vector<uint32_t> targets;
			for (const AccountEntry& entry : m_accounts)
				if (m_page == Page::ImportTo || entry.persistentId != m_account)
					targets.push_back(entry.persistentId);
			targets.push_back(0);
			m_target = targets[at];
			m_kind = m_page == Page::CopyTo ? Work::Copy : Work::Import;
			if (SaveOf(m_target))
				m_box = Box::Replace;
			else
				Start(m_kind);
			break;
		}
		}
	}

	void SavesUI::Input(const NavFrame& in)
	{
		if (!m_open)
			return;
		const bool yes = in.Pressed(kCross), no = in.Pressed(kCircle);
		switch (m_box)
		{
		case Box::None:
		{
			const int count = static_cast<int>(Lines().size());
			if (no)
			{
				if (m_page == Page::Saves)
					m_open = false;
				else if (m_page == Page::CopyTo)
					Go(Page::Actions, 0);
				else
					Go(Page::Saves, m_page == Page::ImportTo ? static_cast<int>(m_rows.size()) : 0);
				return;
			}
			if (in.Repeat(kDown))
				m_focus = std::min(m_focus + 1, count - 1);
			if (in.Repeat(kUp))
				m_focus = std::max(m_focus - 1, 0);
			if (yes)
				Choose();
			break;
		}
		case Box::Delete:
		case Box::Replace:
			if (no)
				m_box = Box::None;
			else if (yes)
				Start(m_box == Box::Delete ? Work::Delete : m_kind);
			break;
		case Box::OtherGame:
			if (no)
				m_box = Box::None;
			else if (yes)
				Start(Work::Import, true);
			break;
		case Box::Working:
			if (no && m_kind != Work::Delete)
				m_saves->CancelWork();
			m_work = m_saves->PollWork();
			if (m_work.stage == SaveWork::Stage::Working)
				break;
			if (m_work.stage == SaveWork::Stage::OtherGame)
			{
				m_box = Box::OtherGame;
				break;
			}
			Reload();
			m_box = m_work.message.empty() ? Box::None : Box::Result;
			if (m_kind != Work::Import || m_work.stage == SaveWork::Stage::Done)
				Go(m_kind == Work::Export ? Page::Actions : Page::Saves, m_kind == Work::Export && m_account ? 1 : 0);
			break;
		case Box::Result:
			if (yes || no)
				m_box = Box::None;
			break;
		}
	}

	void SavesUI::Draw(Ctx& ctx, Theme& theme)
	{
		if (!m_open)
			return;
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		ImFont* body = ctx.F(Weight::SemiBold, theme.m.fontBody);
		ImFont* regular = ctx.F(Weight::Regular, theme.m.fontBody);
		ImFont* small = ctx.F(Weight::Regular, theme.m.fontSmall);
		const float size = theme.S(theme.m.fontBody), smallSize = theme.S(theme.m.fontSmall);
		const char* titles[] = {"Saves", "Saves", "Copy to Another Account", "Import Save"};
		std::string below = m_gameName;
		if (m_page == Page::Actions || m_page == Page::CopyTo)
			below += "  \xE2\x80\xA2  " + AccountName(m_account);
		else if (m_page == Page::ImportTo)
			below += "  \xE2\x80\xA2  " + m_source;
		widget::PageBackground(ctx);
		widget::PageTitle(ctx, Icon::Folder, titles[static_cast<size_t>(m_page)]);
		kit::TextEllipsis(dl, small, smallSize, theme.P(kListX, kTopY + 66.f), theme.S(kListW), p.textSecondary, below.c_str());

		const std::vector<Line> lines = Lines();
		const int count = static_cast<int>(lines.size());
		m_scroll = std::clamp(m_scroll, std::max(0, m_focus - kVisible + 1), std::max(0, m_focus));
		m_scroll = std::min(m_scroll, std::max(0, count - kVisible));
		ctx.PointMore(ctx.R(kListX, kFirstRow, kListX + kListW, kFirstRow + kVisible * kRowH - 10.f), m_scroll > 0, m_scroll + kVisible < count);
		for (int i = m_scroll; i < std::min(count, m_scroll + kVisible); ++i)
		{
			const Line& line = lines[static_cast<size_t>(i)];
			const float y = kFirstRow + static_cast<float>(i - m_scroll) * kRowH;
			const Rect r = ctx.R(kListX, y, kListX + kListW, y + kRowH - 10.f);
			widget::Row(ctx, r, i, &m_focus);
			const float textY = r.Centre().y - size * 0.6f;
			kit::TextEllipsis(dl, body, size, ImVec2(r.x0 + theme.S(28.f), textY), r.W() * 0.66f, line.dim ? p.disabled : p.text, line.label.c_str());
			kit::Text(dl, regular, size, ImVec2(r.x1 - theme.S(28.f) - kit::TextSize(regular, size, line.value.c_str()).x, textY), p.textSecondary, line.value.c_str());
		}
		if (m_focus < count)
			kit::TextWrapped(dl, small, smallSize, theme.P(kListX, kBottomY + 14.f), theme.S(kListW), p.textSecondary, lines[static_cast<size_t>(m_focus)].help.c_str());

		if (m_box == Box::None)
			return;
		dl->AddRectFilled(ImVec2(0, 0), ImVec2(theme.OutputW(), theme.OutputH()), p.dim);
		constexpr float x0 = 460.f, x1 = 1460.f, y0 = 340.f, y1 = 740.f, textX = x0 + 50.f, textW = x1 - x0 - 100.f;
		const char* const working[] = {"Copying the save...", "Exporting the save...", "Importing the save...", "Deleting the save..."};
		const char* const failed[] = {"Nothing Was Copied", "Nothing Was Exported", "Nothing Was Imported", "Delete Save"};
		std::string title, text;
		switch (m_box)
		{
		case Box::None: break;
		case Box::Delete:
			title = "Delete Save";
			text = m_account ? "Delete " + AccountName(m_account) + "'s save of this game? It cannot be brought back."
							 : "Delete the files of this game that all accounts share? They cannot be brought back.";
			break;
		case Box::Replace:
			title = "Replace Save";
			text = m_target ? AccountName(m_target) + " already has a save of this game. Replace it? The save that is there now is deleted."
							: "There are already files that all accounts share. Replace them? The ones that are there now are deleted.";
			break;
		case Box::OtherGame:
			title = "Another Game's Save";
			text = m_work.message + " Import it anyway?";
			break;
		case Box::Working: title = working[static_cast<size_t>(m_kind)]; break;
		case Box::Result:
			title = m_work.stage == SaveWork::Stage::Failed ? failed[static_cast<size_t>(m_kind)] : "Saves";
			text = m_work.message;
			break;
		}
		widget::Dialog(ctx, x0, y0, x1, y1, title.c_str());
		kit::TextWrapped(dl, regular, size, theme.P(textX, y0 + 120.f), theme.S(textW), p.text, text.c_str());
		if (m_box == Box::Working && m_kind != Work::Delete)
		{
			const Rect track = ctx.R(textX, y0 + 200.f, textX + textW, y0 + 220.f);
			kit::RoundedRect(dl, track, track.H() * 0.5f, p.chip);
			if (const float f = std::clamp(m_work.progress, 0.f, 1.f); f > 0.f)
				kit::GradientRect(dl, Rect(track.x0, track.y0, track.x0 + track.W() * f, track.y1), track.H() * 0.5f, p.accentLight, p.accentDeep, true);
			widget::CloseBar(ctx, 960.f, y1, Glyph::Circle, "Cancel");
		}
		else if (m_box == Box::Result)
			widget::CloseBar(ctx, 960.f, y1, Glyph::Cross, "OK");
		else if (m_box != Box::Working)
		{
			widget::CloseBar(ctx, 750.f, y1, Glyph::Cross, m_box == Box::Delete ? "Delete" : m_box == Box::Replace ? "Replace" : "Import");
			widget::CloseBar(ctx, 1170.f, y1, Glyph::Circle, "Cancel");
		}
	}

	void SavesUI::Hints(Ctx& ctx, Theme& theme) const
	{
		if (!m_open || m_box != Box::None)
			return;
		const float y = theme.P(0, theme.m.hintY).y;
		float x = theme.P(64.f, 0).x;
		const float gap = theme.S(40.f);
		auto hint = [&](Glyph g, const char* label) { x += widget::Hint(ctx, x, y, g, label, false) + gap; };
		hint(Glyph::DPad, "Navigate");
		hint(Glyph::Cross, "Confirm");
		hint(Glyph::Circle, "Back");
	}
}
