// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - "What's New": the title folder's CHANGELOG.md as lines for the screen (after Crux2's).
#pragma once

#include <string>
#include <vector>

namespace ps5::updates
{
	struct NoteLine
	{
		enum class Kind : unsigned char
		{
			Version, // "Cemu PS5 v0.2.0, 2027-01-01"
			Section, // "Added"
			Item,	 // a bullet, without its mark
			Text,
		} kind = Kind::Text;
		std::string text;
	};

	// The versions after `since` (all of them when it is "") up to `running`, newest first, each with what it
	// added, changed and fixed. `versions`: how many there are. A heading without a version is not shown.
	std::vector<NoteLine> Changes(const std::string& changelog, const std::string& since, const std::string& running, int* versions);
	// The updater's plain text of newer releases' notes (titleupdate::ReleaseNotes) as the same lines: the first
	// line its version, "- " a bullet, a short line right before bullets a section.
	std::vector<NoteLine> FromNotes(const std::string& notes);
}
