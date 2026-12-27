// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - "What's New". See ChangeLog.h.
#include "updates/ChangeLog.h"
#include "updates/TitleUpdate.h"

#include <algorithm>
#include <cctype>

namespace ps5::updates
{
	namespace
	{
		std::string Trimmed(const std::string& text)
		{
			const size_t first = text.find_first_not_of(" \t\r");
			return first == std::string::npos ? "" : text.substr(first, text.find_last_not_of(" \t\r") - first + 1);
		}

		std::vector<std::string> Lines(const std::string& text)
		{
			std::vector<std::string> out;
			for (size_t at = 0; at < text.size();)
			{
				const size_t end = std::min(text.find('\n', at), text.size());
				out.push_back(text.substr(at, end - at));
				if (!out.back().empty() && out.back().back() == '\r')
					out.back().pop_back();
				at = end + 1;
			}
			return out;
		}

		constexpr const char* kSections[] = {"Added", "Changed", "Fixed", "Also"};
		struct Version
		{
			titleupdate::Version number;
			std::string heading;
			std::vector<std::string> sections[4]; // the last: what has none of the three words
		};
	}

	std::vector<NoteLine> Changes(const std::string& changelog, const std::string& since, const std::string& running, int* versions)
	{
		const titleupdate::Version after = titleupdate::ParseVersion(since), until = titleupdate::ParseVersion(running);
		std::vector<Version> found;
		bool keep = false;
		std::string* last = nullptr; // the bullet a wrapped line goes on with
		for (const std::string& line : Lines(changelog))
		{
			if (line.rfind("## ", 0) == 0) // "## v0.2.0 (2027-01-01)"
			{
				std::string title = Trimmed(line.substr(3));
				const titleupdate::Version number = titleupdate::ParseVersion(title);
				keep = number.valid && (!until.valid || CompareVersions(number, until) <= 0) && CompareVersions(number, after) > 0;
				last = nullptr;
				if (const size_t open = title.find(" ("); open != std::string::npos && title.back() == ')')
					title = title.substr(0, open) + ", " + title.substr(open + 2, title.size() - open - 3);
				if (keep)
					found.push_back({number, "Cemu PS5 " + title, {}});
				continue;
			}
			const std::string text = Trimmed(line);
			if (!keep || text.empty())
			{
				last = nullptr;
				continue;
			}
			if (text.rfind("- ", 0) != 0)
			{
				if (last)
					*last += " " + text;
				continue;
			}
			std::string item = Trimmed(text.substr(2));
			size_t section = 3;
			for (size_t s = 0; s < 3; ++s)
			{
				const std::string word = kSections[s];
				const size_t colon = item.find(':');
				if (item.rfind(word, 0) != 0 || colon == std::string::npos || (item[word.size()] != ':' && item[word.size()] != ' '))
					continue;
				section = s;
				// "Fixed (not confirmed yet): ..." keeps its bracket, at the end
				const std::string note = Trimmed(item.substr(word.size(), colon - word.size()));
				item = Trimmed(item.substr(colon + 1)) + (note.empty() ? "" : " " + note);
				break;
			}
			if (!item.empty())
				item[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(item[0])));
			found.back().sections[section].push_back(item);
			last = &found.back().sections[section].back();
		}
		std::stable_sort(found.begin(), found.end(), [](const Version& a, const Version& b) { return CompareVersions(a.number, b.number) > 0; });
		std::vector<NoteLine> out;
		for (const Version& version : found)
		{
			out.push_back({NoteLine::Kind::Version, version.heading});
			for (size_t s = 0; s < 4; ++s)
			{
				if (!version.sections[s].empty())
					out.push_back({NoteLine::Kind::Section, kSections[s]});
				for (const std::string& item : version.sections[s])
					out.push_back({NoteLine::Kind::Item, titleupdate::PlainText(item)});
			}
		}
		*versions = static_cast<int>(found.size());
		return out;
	}

	std::vector<NoteLine> FromNotes(const std::string& notes)
	{
		std::vector<NoteLine> out;
		const std::vector<std::string> lines = Lines(notes);
		for (size_t i = 0; i < lines.size(); ++i)
		{
			const std::string text = Trimmed(lines[i]);
			if (text.empty())
				continue;
			const bool beforeItem = i + 1 < lines.size() && Trimmed(lines[i + 1]).rfind("- ", 0) == 0;
			if (out.empty())
				out.push_back({NoteLine::Kind::Version, text});
			else if (text.rfind("- ", 0) == 0)
				out.push_back({NoteLine::Kind::Item, text.substr(2)});
			else
				out.push_back({beforeItem && text.size() < 40 ? NoteLine::Kind::Section : NoteLine::Kind::Text, text});
		}
		return out;
	}
}
