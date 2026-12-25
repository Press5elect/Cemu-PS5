// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the disc keys a keys.txt holds, read as Cemu's KeyCache reads them (KeyCache.cpp at the pin:
// text after '#' or ';' is a comment; spaces, tabs, '-' and '_' are dropped; a line of 32 hex digits is a
// key). The key on the commented keys.txt Cemu makes ("541b9889... # example key (can be deleted)") is not
// counted: a keys.txt with only that one holds none of the player's. Header-only, so the host tests use it.
#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace ps5::frontend
{
	inline constexpr std::string_view kCemuExampleKey = "541b9889519b27d363cd21604b97c67a";

	inline bool IsCemuExampleKey(std::string_view hex)
	{
		if (hex.size() != kCemuExampleKey.size())
			return false;
		for (size_t i = 0; i < hex.size(); ++i)
		{
			char c = hex[i];
			if (c >= 'A' && c <= 'F')
				c = static_cast<char>(c - 'A' + 'a');
			if (c != kCemuExampleKey[i])
				return false;
		}
		return true;
	}

	// The keys in the text that are not Cemu's example key.
	inline int CountUserKeys(std::string_view text)
	{
		int keys = 0;
		size_t at = 0;
		while (at < text.size())
		{
			size_t end = text.find('\n', at);
			if (end == std::string_view::npos)
				end = text.size();
			std::string line;
			for (size_t i = at; i < end; ++i)
			{
				const char c = text[i];
				if (c == '#' || c == ';')
					break;
				if (c == ' ' || c == '\t' || c == '-' || c == '_' || c == '\r')
					continue;
				line.push_back(c);
			}
			bool hex = line.size() == 32;
			for (const char c : line)
				hex = hex && ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'));
			if (hex && !IsCemuExampleKey(line))
				++keys;
			at = end + 1;
		}
		return keys;
	}
}
