// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a made-up IMods for the PC preview: a game with a few mods. The preview ends the work itself.
#pragma once

#include "ui/ModsPage.h"

#include <utility>

namespace ps5::preview
{
	class FakeMods final : public ps5::ui::IMods
	{
	public:
		std::vector<ps5::ui::ModRow> List(uint64_t) override { return rows; }
		bool Notes(uint64_t, std::vector<std::string>& out) override
		{
			out.clear();
			for (const ps5::ui::ModRow& row : rows)
				out.push_back(row.name == "HD Textures" ? "412 files, 1.8 GB. 6 are replaced by Orchestral Music, which is higher in the list." : "38 files, 214 MB.");
			return true;
		}
		bool SetEnabled(uint64_t, const std::string& name, bool on, std::string&) override
		{
			for (ps5::ui::ModRow& row : rows)
				if (row.name == name)
					row.enabled = on;
			return true;
		}
		bool Move(uint64_t, const std::string& name, int by, std::string&) override
		{
			for (size_t i = 0; i < rows.size(); ++i)
				if (rows[i].name == name)
				{
					std::swap(rows[i], rows[i + static_cast<size_t>(by)]);
					return true;
				}
			return false;
		}
		void Add(uint64_t, const std::string& source) override
		{
			added = source;
			work = {ps5::ui::ModWork::Stage::Adding, 0.f, ""};
		}
		void Delete(uint64_t, const std::string& name) override
		{
			std::erase_if(rows, [&](const ps5::ui::ModRow& row) { return row.name == name; });
			work = {ps5::ui::ModWork::Stage::Done, 0.f, ""};
		}
		void CancelWork() override { ++cancels; }
		ps5::ui::ModWork PollWork() override { return work; }

		std::vector<ps5::ui::ModRow> rows{{"Orchestral Music", true}, {"HD Textures", true}, {"Winter Season", false}};
		ps5::ui::ModWork work;
		std::string added;
		int cancels = 0;
	};
}
