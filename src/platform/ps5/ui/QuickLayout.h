// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
// From Crux2's ps5/frontend/bigpicture/bp_quick_layout.h (keep the attribution "Crux2 by Press5elect"),
// which is from OGBox's quick menu (keep the attribution "OGBox by Press5elect"); GPL-3.0-or-later, the
// same author's.
//
// Cemu-PS5 - which entries the In-Game Menu's More shows, and in which order.
//
// More's entries have names ("profile", "overlay", "restart"). Triangle in the menu chooses which are
// shown and moves them; what was chosen is kept as one line in the launcher's config
// (<Launcher><QuickMenu>), the names shown in their order, empty for the menu as it comes. The tiles
// (Resume, Save States, the screen, Phone GamePad, Community Patches, Return to Library) are always there and are not in
// the line. Header-only and without drawing, so that the PC preview checks it.
#pragma once

#include <algorithm>
#include <string>
#include <vector>

namespace ps5::ui::quicklayout
{
	// More as it comes, in its order.
	inline const std::vector<std::string>& Defaults()
	{
		static const std::vector<std::string> ids = {"controls", "nfc", "profile", "layout", "overlay", "audio", "savelog", "capture", "restart"};
		return ids;
	}

	// The names shown, in order, from the kept line: empty is More as it comes; spaces, names given twice
	// and names More does not have (an older or newer build's) are left out.
	inline std::vector<std::string> Parse(const std::string& line)
	{
		if (line.find_first_not_of(" ,") == std::string::npos)
			return Defaults();
		std::vector<std::string> ids;
		size_t at = 0;
		while (at <= line.size())
		{
			const size_t comma = line.find(',', at);
			std::string id = line.substr(at, comma == std::string::npos ? std::string::npos : comma - at);
			id.erase(std::remove(id.begin(), id.end(), ' '), id.end());
			const auto& all = Defaults();
			if (!id.empty() && std::find(ids.begin(), ids.end(), id) == ids.end() && std::find(all.begin(), all.end(), id) != all.end())
				ids.push_back(id);
			if (comma == std::string::npos)
				break;
			at = comma + 1;
		}
		// "-" alone: nothing chosen to be shown (an empty line is More as it comes)
		return ids;
	}

	// The line kept for those names: empty when they are More as it comes, "-" when none is shown.
	inline std::string Serialise(const std::vector<std::string>& ids)
	{
		if (ids == Defaults())
			return std::string();
		if (ids.empty())
			return "-";
		std::string line;
		for (const std::string& id : ids)
			line += (line.empty() ? "" : ",") + id;
		return line;
	}

	// More being edited: every entry there can be, the shown ones first in their order, then the others in
	// theirs.
	struct Edit
	{
		struct Row
		{
			std::string id;
			bool shown = false;
		};
		std::vector<Row> rows;

		static Edit Of(const std::vector<std::string>& layout)
		{
			Edit e;
			for (const std::string& id : layout)
				e.rows.push_back({id, true});
			for (const std::string& id : Defaults())
				if (std::find(layout.begin(), layout.end(), id) == layout.end())
					e.rows.push_back({id, false});
			return e;
		}

		// Cross: shown or not.
		void Toggle(int i)
		{
			if (i >= 0 && i < static_cast<int>(rows.size()))
				rows[static_cast<size_t>(i)].shown = !rows[static_cast<size_t>(i)].shown;
		}

		// Left and right: the entry one place up (-1) or down (+1). Returns where it is now.
		int Move(int i, int dir)
		{
			const int j = i + dir;
			if (i < 0 || i >= static_cast<int>(rows.size()) || j < 0 || j >= static_cast<int>(rows.size()))
				return i;
			std::swap(rows[static_cast<size_t>(i)], rows[static_cast<size_t>(j)]);
			return j;
		}

		// The layout it makes: the shown ones in their order.
		std::vector<std::string> Layout() const
		{
			std::vector<std::string> ids;
			for (const Row& r : rows)
				if (r.shown)
					ids.push_back(r.id);
			return ids;
		}
	};
}
