// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the library's display helpers (Library.h).

#include "ui/Library.h"

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace ps5::ui
{
	void SortEntries(std::vector<LibraryEntry>& entries)
	{
		std::sort(entries.begin(), entries.end(), [](const LibraryEntry& a, const LibraryEntry& b) {
			const size_t n = std::min(a.name.size(), b.name.size());
			for (size_t i = 0; i < n; ++i)
			{
				const int ca = std::tolower(static_cast<unsigned char>(a.name[i]));
				const int cb = std::tolower(static_cast<unsigned char>(b.name[i]));
				if (ca != cb)
					return ca < cb;
			}
			if (a.name.size() != b.name.size())
				return a.name.size() < b.name.size();
			return a.titleId < b.titleId;
		});
	}

	const char* RegionShort(uint32_t region)
	{
		const uint32_t main = region & (kRegionJpn | kRegionUsa | kRegionEur);
		if (main == (kRegionJpn | kRegionUsa | kRegionEur))
			return "All regions";
		switch (region)
		{
		case kRegionJpn:
			return "JPN";
		case kRegionUsa:
			return "USA";
		case kRegionEur:
		case kRegionEur | kRegionAus:
			return "EUR";
		case kRegionAus:
			return "AUS";
		case kRegionChn:
			return "CHN";
		case kRegionKor:
			return "KOR";
		case kRegionTwn:
			return "TWN";
		case kRegionUsa | kRegionEur:
			return "USA/EUR";
		case 0:
			return "Unknown";
		default:
			return "Several";
		}
	}

	const char* FormatName(TitleFormat format)
	{
		switch (format)
		{
		case TitleFormat::Folder:
			return "Folder";
		case TitleFormat::Wud:
			return "WUD/WUX";
		case TitleFormat::Wua:
			return "WUA";
		case TitleFormat::Nus:
			return "NUS";
		case TitleFormat::Wuhb:
			return "WUHB";
		default:
			return "Invalid";
		}
	}

	const char* PartName(PartKind kind)
	{
		switch (kind)
		{
		case PartKind::Update: return "Update";
		case PartKind::Dlc: return "DLC";
		default: return "Base";
		}
	}

	void FormatBytes(uint64_t bytes, char* out, size_t size)
	{
		if (bytes >= 1024ull * 1024 * 1024)
			std::snprintf(out, size, "%.1f GB", static_cast<double>(bytes) / (1024.0 * 1024 * 1024));
		else if (bytes >= 1024ull * 1024)
			std::snprintf(out, size, "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024));
		else if (bytes >= 1024)
			std::snprintf(out, size, "%llu KB", static_cast<unsigned long long>((bytes + 1023) / 1024));
		else
			std::snprintf(out, size, "%llu bytes", static_cast<unsigned long long>(bytes));
	}

	void FormatPlayTime(uint32_t minutes, char* out, size_t size)
	{
		if (minutes == 0)
			std::snprintf(out, size, "Not played yet");
		else if (minutes < 60)
			std::snprintf(out, size, "%u min", minutes);
		else if (minutes % 60 == 0)
			std::snprintf(out, size, "%u h", minutes / 60);
		else
			std::snprintf(out, size, "%u h %02u min", minutes / 60, minutes % 60);
	}

	void FormatDate(const PlayDate& date, char* out, size_t size)
	{
		if (date.year == 0)
			std::snprintf(out, size, "Never");
		else
			std::snprintf(out, size, "%04u-%02u-%02u", date.year, date.month, date.day);
	}
}
