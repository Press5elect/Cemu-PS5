// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the Data Folder page (Folders.h): where Cemu keeps its data, asked at the first start and
// changed in Settings > Folders, as OGBox asks for its own: the places with their free space, any other
// folder, then the question (move the data, or use the folder as it is), the move with its progress, and
// how it ended. The start opens it too when the folder's drive is not there.
#include "ui/Folders.h"

#include "ui/Icons.h"
#include "ui/Widgets.h"

#include <algorithm>
#include <cstdio>

namespace ps5::ui
{
	namespace
	{
		constexpr float kX = 320.f, kW = 1280.f;
		constexpr float kIntroY = 200.f, kRowsY = 392.f, kRowH = 96.f, kBottomY = 980.f;

		struct Row
		{
			std::string title, detail, right;
			Icon icon = Icon::Folder;
		};

		void DrawRow(Ctx& ctx, Theme& theme, const Row& row, float y, int index, int& focus)
		{
			const Palette& p = theme.colours;
			const Rect r = ctx.R(kX, y, kX + kW, y + kRowH - 12.f);
			widget::Row(ctx, r, index, &focus);
			DrawIcon(ctx.dl, row.icon, ImVec2(r.x0 + theme.S(48.f), r.Centre().y), theme.S(36.f), p.accent);
			ImFont* bold = ctx.F(Weight::SemiBold, theme.m.fontBody);
			ImFont* small = ctx.F(Weight::Regular, theme.m.fontSmall);
			const float body = theme.S(theme.m.fontBody), detail = theme.S(theme.m.fontSmall);
			const float x = r.x0 + theme.S(96.f);
			if (row.detail.empty())
				kit::TextEllipsis(ctx.dl, bold, body, ImVec2(x, r.Centre().y - body * 0.6f), r.W() * 0.7f, p.text, row.title.c_str());
			else
			{
				kit::TextEllipsis(ctx.dl, bold, body, ImVec2(x, r.y0 + theme.S(12.f)), r.W() * 0.7f, p.text, row.title.c_str());
				kit::TextEllipsis(ctx.dl, small, detail, ImVec2(x, r.y1 - theme.S(14.f) - detail), r.W() * 0.7f, p.textSecondary, row.detail.c_str());
			}
			if (!row.right.empty())
			{
				const ImVec2 ts = kit::TextSize(small, detail, row.right.c_str());
				kit::Text(ctx.dl, small, detail, ImVec2(r.x1 - theme.S(28.f) - ts.x, r.Centre().y - ts.y * 0.5f), p.textSecondary, row.right.c_str());
			}
		}

		bool Busy(DataFolderStage stage)
		{
			return stage == DataFolderStage::Checking || stage == DataFolderStage::Moving || stage == DataFolderStage::Removing ||
				   stage == DataFolderStage::Using || stage == DataFolderStage::Returned;
		}
		bool Ended(DataFolderStage stage) { return stage == DataFolderStage::Done || stage == DataFolderStage::Failed; }
	}

	std::string SizeText(uint64_t bytes)
	{
		char text[32];
		const double gb = static_cast<double>(bytes) / (1 << 30);
		if (gb >= 100.0)
			std::snprintf(text, sizeof(text), "%.0f GB", gb);
		else if (gb >= 1.0)
			std::snprintf(text, sizeof(text), "%.1f GB", gb);
		else
			std::snprintf(text, sizeof(text), "%.0f MB", static_cast<double>(bytes) / (1 << 20));
		return text;
	}

	// ------------------------------------------------------------------ the choice

	bool FoldersUI::OpenDataQuestion()
	{
		if (!m_services)
			return false;
		const DataFolderNow now = m_services->DataFolder();
		if (now.chosen && now.missing.empty())
			return false;
		Open(Page::DataFolder);
		m_dataAsked = true;
		return true;
	}

	DataFolderStatus FoldersUI::PollData()
	{
		return m_dataStates ? m_services->PollStateFolder() : m_services->PollDataFolder();
	}

	void FoldersUI::ReloadData()
	{
		m_dataNow = {};
		if (m_dataStates)
			m_dataNow.path = m_services->StateFolder(); // (one that is not there is said in the page's text)
		else
			m_dataNow = m_services->DataFolder();
		m_dataPlaces = m_dataStates ? m_services->StatePlaces() : m_services->DataPlaces();
		m_data = {};
		m_dataError.clear();
		m_dataFocus = 0;
	}

	// A missing folder's two rows (Try Again, Continue Without It), the places, Another Folder...
	int FoldersUI::DataRows() const
	{
		return (m_dataNow.missing.empty() ? 0 : 2) + static_cast<int>(m_dataPlaces.size()) + 1;
	}

	void FoldersUI::ChooseData(const std::string& path)
	{
		m_dataError.clear();
		m_dataFocus = 0;
		if (m_dataStates ? m_services->ChooseStateFolder(path, m_dataError) : m_services->CheckDataFolder(path, m_dataError))
			m_data = PollData();
		else if (m_dataError.empty())
			m_dataError = "This folder cannot be used now.";
	}

	void FoldersUI::InputData(const NavFrame& in, View& view)
	{
		if (m_data.stage != DataFolderStage::Idle && !Ended(m_data.stage))
			m_data = PollData();
		if (Ended(m_data.stage))
		{
			if (!in.Pressed(kCross) && !in.Pressed(kCircle))
				return;
			const bool done = m_data.stage == DataFolderStage::Done;
			ReloadData();
			if (done && m_dataAsked)
				Close(); // the start's question is answered
			return;
		}
		if (m_data.stage == DataFolderStage::Question)
		{
			if (in.Repeat(kDown) || in.Repeat(kUp))
				m_dataFocus = 1 - m_dataFocus;
			if (in.Pressed(kCross))
			{
				if (m_dataFocus == 0)
					m_services->MoveDataFolder();
				else
					m_services->UseDataFolder();
				m_data = PollData();
			}
			else if (in.Pressed(kCircle))
			{
				m_services->CancelDataFolder();
				m_data = {};
			}
			return;
		}
		if (Busy(m_data.stage))
		{
			if (in.Pressed(kCircle) && m_data.stage == DataFolderStage::Moving)
				m_dataStates ? m_services->CancelStateFolder() : m_services->CancelDataFolder();
			return;
		}

		const int rows = DataRows();
		if (in.Repeat(kDown))
			view.focus = std::min(view.focus + 1, rows - 1);
		if (in.Repeat(kUp))
			view.focus = std::max(view.focus - 1, 0);
		if (in.Pressed(kCircle) && !m_dataAsked)
		{
			m_stack.pop_back();
			return;
		}
		if (!in.Pressed(kCross))
			return;
		int row = view.focus;
		if (!m_dataNow.missing.empty())
		{
			if (row == 0)
			{
				if (m_services->RetryDataFolder())
					m_data = PollData();
				else
					m_dataError = m_dataNow.missing + " is still not there.";
				return;
			}
			if (row == 1)
			{
				m_services->DataFolderForNow();
				if (m_dataAsked)
					Close();
				else
					m_stack.pop_back();
				return;
			}
			row -= 2;
		}
		if (row < static_cast<int>(m_dataPlaces.size()))
			ChooseData(m_dataPlaces[static_cast<size_t>(row)].path);
		else
		{
			m_dataError.clear();
			PushBrowser("", true, m_dataStates ? "Choose the Save State Folder" : "Choose the Data Folder");
		}
	}

	// ------------------------------------------------------------------ drawing

	void FoldersUI::DrawData(Ctx& ctx, Theme& theme, View& view)
	{
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		ImFont* regular = ctx.F(Weight::Regular, theme.m.fontBody);
		const float body = theme.S(theme.m.fontBody);
		const bool missing = !m_dataNow.missing.empty();
		const bool first = m_dataAsked && !missing;
		auto title = [&](const char* text) { widget::PageTitle(ctx, Icon::Folder, text); };
		auto intro = [&](const std::string& text, ImU32 colour) { kit::TextWrapped(dl, regular, body, theme.P(kX, kIntroY), theme.S(kW), colour, text.c_str()); };

		if (m_data.stage == DataFolderStage::Question)
		{
			title("Move the Data?");
			intro("Cemu's data in " + m_dataNow.path + " is " + SizeText(m_data.have) + ". It can move to " + m_data.target + "." +
					  (m_data.there ? " That folder holds " + SizeText(m_data.there) + " of Cemu's data already." : ""),
				  p.textSecondary);
			DrawRow(ctx, theme, {"Move the Data There", m_data.there ? "What is in the folder already is kept beside it, renamed." : "The old copy is deleted once everything is there.", "", Icon::Folder},
					kRowsY, 0, m_dataFocus);
			DrawRow(ctx, theme, {m_data.there ? "Use the Data That Is There" : "Start There Empty", "The data in " + m_dataNow.path + " stays where it is.", "", Icon::Folder},
					kRowsY + kRowH, 1, m_dataFocus);
			return;
		}
		if (Busy(m_data.stage))
		{
			const bool removing = m_data.stage == DataFolderStage::Removing, moving = m_data.stage == DataFolderStage::Moving;
			title(removing ? "Deleting the Old Copy" : moving ? (m_dataStates ? "Moving the Save States" : "Moving the Data") : "One Moment");
			intro(removing ? "Everything is in " + m_data.target + " now. Do not turn the console off or pull a drive out yet."
				  : moving ? "To " + m_data.target + ". Do not turn the console off or pull a drive out."
						   : "Looking at " + m_data.target + ".",
				  p.textSecondary);
			if (!moving && !removing)
				return;
			const Rect track = ctx.R(kX, kRowsY, kX + kW, kRowsY + 20.f);
			kit::RoundedRect(dl, track, track.H() * 0.5f, p.chip);
			const float f = m_data.total ? std::clamp(static_cast<float>(static_cast<double>(m_data.bytes) / static_cast<double>(m_data.total)), 0.f, 1.f) : 0.f;
			if (f > 0.f)
				kit::GradientRect(dl, Rect(track.x0, track.y0, track.x0 + std::max(track.H(), track.W() * f), track.y1), track.H() * 0.5f, p.accentLight, p.accentDeep, true);
			ImFont* small = ctx.F(Weight::Regular, theme.m.fontSmall);
			const std::string counts = SizeText(m_data.bytes) + " of " + SizeText(m_data.total);
			kit::Text(dl, small, theme.S(theme.m.fontSmall), theme.P(kX, kRowsY + 36.f), p.text, counts.c_str());
			kit::TextEllipsis(dl, small, theme.S(theme.m.fontSmall), theme.P(kX, kRowsY + 70.f), theme.S(kW), p.textSecondary, m_data.file.c_str());
			return;
		}
		if (Ended(m_data.stage))
		{
			title(m_data.stage == DataFolderStage::Done ? (m_dataStates ? "Save State Folder" : "Data Folder") : m_dataStates ? "The Save State Folder Did Not Change" : "The Data Folder Did Not Change");
			intro(m_data.message, p.text);
			return;
		}

		if (missing)
		{
			title("The Data Folder Is Not There");
			intro(m_dataNow.missing + " holds your saves and shader caches. Is its drive connected, and Search USB Drives on? Connect it and choose Try Again, "
									  "go on without it for now, or choose another folder.",
				  p.textSecondary);
		}
		else if (m_dataStates)
		{
			title("Save State Folder");
			const std::string gone = m_services->MissingStateFolder();
			intro(gone.empty() ? "Now: " + m_dataNow.path + ". Choose another place and your save states are moved there."
							   : gone + " is not there now. Connect its drive or network share. Or choose another place: the save states that are there stay there.",
				  p.textSecondary);
		}
		else if (first)
		{
			title("Where Should Cemu Keep Its Data?");
			intro("The MLC with your saves, the shader caches, the community patches and the screenshots go there. Your settings and the games folder stay in "
				  "/data/cemu. You can change this later in Settings \xE2\x80\xBA Folders, and the data moves along.",
				  p.textSecondary);
		}
		else
		{
			title("Data Folder");
			intro("Now: " + m_dataNow.path + (m_dataNow.free.empty() ? "" : " (" + m_dataNow.free + ")") +
					  ". It holds the MLC with your saves, the shader caches, the community patches and the screenshots. Choose another place to move them there.",
				  p.textSecondary);
		}

		std::vector<Row> rows;
		if (missing)
		{
			rows.push_back({"Try Again", m_dataNow.missing, "", Icon::Folder});
			rows.push_back({"Continue Without It", "Uses " + m_dataNow.path + " until the next start", "", Icon::Folder});
		}
		for (const DataPlace& place : m_dataPlaces)
			rows.push_back({place.label, (place.path.empty() ? m_services->DataFolder().path : place.path) + (place.free.empty() ? "" : "   " + place.free), place.current && !first ? "In use" : "", Icon::Folder});
		rows.push_back({"Another Folder...", m_dataStates ? "On the console, a USB drive, the M.2 drive or a network share" : "On the console, a USB drive or the M.2 drive", "", Icon::Folder});
		const int count = static_cast<int>(rows.size());
		const int visible = static_cast<int>((kBottomY - 50.f - kRowsY) / kRowH);
		view.focus = std::clamp(view.focus, 0, count - 1);
		view.scroll = std::clamp(view.scroll, std::max(0, view.focus - visible + 1), view.focus);
		ctx.PointMore(ctx.R(kX, kRowsY, kX + kW, kRowsY + visible * kRowH - 12.f), view.scroll > 0, view.scroll + visible < count);
		for (int i = view.scroll; i < count && i < view.scroll + visible; ++i)
			DrawRow(ctx, theme, rows[static_cast<size_t>(i)], kRowsY + (i - view.scroll) * kRowH, i, view.focus);
		if (!m_dataError.empty())
			kit::TextEllipsis(dl, ctx.F(Weight::SemiBold, theme.m.fontBody), body, theme.P(kX, kBottomY - 34.f), theme.S(kW), p.bad, m_dataError.c_str());
	}

	void FoldersUI::HintsData(Ctx& ctx, Theme& theme) const
	{
		const float y = theme.P(0, theme.m.hintY).y;
		float x = theme.P(64.f, 0).x;
		auto hint = [&](Glyph g, const char* label) { x += widget::Hint(ctx, x, y, g, label, false) + theme.S(40.f); };
		if (Ended(m_data.stage))
			hint(Glyph::Cross, "OK");
		else if (m_data.stage == DataFolderStage::Moving)
			hint(Glyph::Circle, "Cancel");
		else if (!Busy(m_data.stage))
		{
			hint(Glyph::DPad, "Navigate");
			hint(Glyph::Cross, "Choose");
			if (!m_dataAsked || m_data.stage == DataFolderStage::Question)
				hint(Glyph::Circle, "Back");
		}
	}
}
