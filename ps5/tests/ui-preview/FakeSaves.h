// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a made-up ISaves for the PC preview: a game with two accounts' saves. The preview ends the work itself.
#pragma once

#include "ui/SavesPage.h"

namespace ps5::preview
{
	class FakeSaves final : public ps5::ui::ISaves
	{
	public:
		std::vector<ps5::ui::SaveRow> List(uint64_t) override { return rows; }
		std::vector<ps5::ui::AccountEntry> Accounts() override { return accounts; }
		void Copy(uint64_t, uint32_t from, uint32_t to) override { Begin("copy " + Id(from) + " " + Id(to)); }
		void Export(uint64_t, uint32_t account, const std::string& folder, const std::string& name) override { Begin("export " + Id(account) + " " + folder + " " + name); }
		void Import(uint64_t, uint32_t account, const std::string& source, bool anyGame) override { Begin("import " + Id(account) + " " + source + (anyGame ? " anyway" : "")); }
		void Delete(uint64_t, uint32_t account) override { Begin("delete " + Id(account)); }
		void CancelWork() override { ++cancels; }
		ps5::ui::SaveWork PollWork() override { return work; }

		std::vector<ps5::ui::SaveRow> rows{{0x80000001, 1468006, 9, {2026, 12, 26}}, {0x80000002, 1310720, 9, {2026, 11, 2}}, {0, 24576, 1, {2026, 12, 26}}};
		std::vector<ps5::ui::AccountEntry> accounts{{0x80000001, "Player", true}, {0x80000002, "Guest", false}, {0x80000003, "Family", false}};
		ps5::ui::SaveWork work;
		std::string did; // the last thing asked for
		int cancels = 0;

	private:
		static std::string Id(uint32_t account) { return std::to_string(account & 0xff); }
		void Begin(std::string what)
		{
			did = std::move(what);
			work = {ps5::ui::SaveWork::Stage::Working, 0.f, ""};
		}
	};
}
