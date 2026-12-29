// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the order of Home's games as the player arranged them: title IDs in their places. Empty: by name, as the
// library gives them. A game that is not there now (its drive or share is away) keeps its place between its neighbours;
// one that is new comes at the end.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <vector>

namespace ps5::ui
{
	// Kept by the frontend's config; null in LauncherEnv: Home is by name and cannot be arranged.
	class IHomeOrder
	{
	public:
		virtual ~IHomeOrder() = default;
		virtual std::vector<uint64_t> Load() = 0;
		virtual bool Save(const std::vector<uint64_t>& arranged) = 0;
	};

	class HomeOrder
	{
	public:
		// Title IDs in their places; the games there now, and with a game moved also those that are not.
		std::vector<uint64_t> arranged;

		// Home's places for the library's games (`games`: their title IDs, by name): place -> index into `games`.
		std::vector<int> Places(const std::vector<uint64_t>& games) const
		{
			std::vector<int> places;
			std::vector<bool> has(games.size());
			for (const uint64_t id : arranged)
				if (const auto it = std::find(games.begin(), games.end(), id); it != games.end() && !has[static_cast<size_t>(it - games.begin())])
				{
					has[static_cast<size_t>(it - games.begin())] = true;
					places.push_back(static_cast<int>(it - games.begin()));
				}
			for (size_t i = 0; i < games.size(); ++i)
				if (!has[i])
					places.push_back(static_cast<int>(i));
			return places;
		}

		// The game at the place `from` goes to the place `to`; those between move up by one.
		void Move(const std::vector<uint64_t>& games, int from, int to)
		{
			const std::vector<int> places = Places(games);
			const int n = static_cast<int>(places.size());
			if (from == to || from < 0 || to < 0 || from >= n || to >= n)
				return;
			const auto id = [&](int place) { return games[static_cast<size_t>(places[static_cast<size_t>(place)])]; };
			for (int i = 0; i < n; ++i) // the first time all, later the new ones
				if (std::find(arranged.begin(), arranged.end(), id(i)) == arranged.end())
					arranged.push_back(id(i));
			const uint64_t moved = id(from), neighbour = id(to);
			std::erase(arranged, moved);
			auto at = std::find(arranged.begin(), arranged.end(), neighbour);
			arranged.insert(to > from ? at + 1 : at, moved);
		}
	};

	// In the config: the title IDs as hexadecimal numbers with a space between.
	inline std::string HomeOrderText(const std::vector<uint64_t>& arranged)
	{
		static constexpr char digits[] = "0123456789abcdef";
		std::string text;
		for (const uint64_t id : arranged)
		{
			if (!text.empty())
				text += ' ';
			for (int shift = 60; shift >= 0; shift -= 4)
				text += digits[(id >> shift) & 15];
		}
		return text;
	}

	inline std::vector<uint64_t> HomeOrderFrom(const std::string& text)
	{
		std::vector<uint64_t> arranged;
		const char* at = text.c_str();
		for (char* end = nullptr; *at; at = end)
		{
			const uint64_t id = std::strtoull(at, &end, 16);
			if (end == at)
				break;
			if (id && std::find(arranged.begin(), arranged.end(), id) == arranged.end())
				arranged.push_back(id);
		}
		return arranged;
	}
}
