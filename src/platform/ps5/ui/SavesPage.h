// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a game's Saves page, opened from Library > Saves and from the game's menu: each account's save, which
// can be copied to another account, exported to a ZIP file (PC Cemu's), or deleted, and one imported from a ZIP
// file or a folder. Whatever replaces or deletes a save asks first. ISaves does the work
// (frontend/SaveServices.cpp, a fake in the PC preview).
#pragma once

#include "ui/DrawKit.h"
#include "ui/Input.h"
#include "ui/Library.h"
#include "ui/Theme.h"
#include "ui/Widgets.h" // Ctx

#include <cstdint>
#include <string>
#include <vector>

namespace ps5::ui
{
	class FoldersUI;

	struct SaveRow
	{
		uint32_t account = 0; // the persistent id; 0: the files all accounts share
		uint64_t bytes = 0;
		size_t files = 0;
		PlayDate changed;
	};

	struct SaveWork
	{
		// OtherGame: an import that did nothing, since the save says it is another game's; it can be asked for again.
		enum class Stage : uint8_t { Idle, Working, Done, Failed, OtherGame } stage = Stage::Idle;
		float progress = 0.f; // Working
		std::string message;  // the others
	};

	class ISaves
	{
	public:
		virtual ~ISaves() = default;
		virtual std::vector<SaveRow> List(uint64_t titleId) = 0;
		virtual std::vector<AccountEntry> Accounts() = 0;
		// Each on a thread of its own; PollWork follows it, and gives its end once.
		virtual void Copy(uint64_t titleId, uint32_t from, uint32_t to) = 0;
		virtual void Export(uint64_t titleId, uint32_t account, const std::string& folder, const std::string& name) = 0;
		virtual void Import(uint64_t titleId, uint32_t account, const std::string& source, bool anyGame) = 0;
		virtual void Delete(uint64_t titleId, uint32_t account) = 0;
		virtual void CancelWork() = 0;
		virtual SaveWork PollWork() = 0;
	};

	class SavesUI
	{
	public:
		void Bind(ISaves* saves, FoldersUI* browser) { m_saves = saves; m_browser = browser; }
		void Open(uint64_t titleId, const std::string& gameName);
		bool Active() const { return m_open; }
		void Input(const NavFrame& in);
		void Draw(Ctx& ctx, Theme& theme);
		void Hints(Ctx& ctx, Theme& theme) const;

	private:
		enum class Page : uint8_t { Saves, Actions, CopyTo, ImportTo };
		enum class Box : uint8_t { None, Delete, Replace, OtherGame, Working, Result };
		enum class Work : uint8_t { Copy, Export, Import, Delete };
		struct Line
		{
			std::string label, value, help;
			bool dim = false;
		};
		void Reload();
		void Go(Page page, int focus);
		std::vector<Line> Lines() const;
		std::string AccountName(uint32_t account) const;
		const SaveRow* SaveOf(uint32_t account) const; // nullptr: it has none, or an empty one
		void Choose();
		void Start(Work work, bool anyGame = false);

		ISaves* m_saves = nullptr;
		FoldersUI* m_browser = nullptr;
		bool m_open = false;
		Page m_page = Page::Saves;
		Box m_box = Box::None;
		uint64_t m_titleId = 0;
		std::string m_gameName;
		std::vector<SaveRow> m_rows; // then "Import Save..."
		std::vector<AccountEntry> m_accounts;
		int m_focus = 0, m_scroll = 0;
		uint32_t m_account = 0; // of the save that was chosen
		uint32_t m_target = 0;	// where a copy or an import goes
		std::string m_source;	// what is imported, or the folder exported to
		Work m_kind = Work::Copy;
		SaveWork m_work;
	};
}
