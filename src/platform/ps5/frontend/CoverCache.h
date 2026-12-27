// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the games' covers kept in a folder, so a start does not open every game for its picture.
//
// A game's cover (meta/iconTex.tga, 64 KB) is inside its disc image, its archive or its folder, often on a network
// share. The first time it is read it goes into <data>/covers/<title ID>-<what it is of>.tga, as the game has it,
// and is read from there from then on. "What it is of" is a number made of the game's place, its version and,
// for a file on this console, its size and date: another copy or version of the game gets its cover anew, and the
// one before goes. A cover is written once; one that cannot be read is the game's again.
#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

namespace ps5::frontend
{
	class CoverCache
	{
	public:
		explicit CoverCache(std::filesystem::path folder) : m_folder(std::move(folder)) {}

		// `local`: not on a share, where asking for size and date would be a round trip a game.
		static uint64_t Of(const std::filesystem::path& game, uint32_t version, bool local);
		bool Load(uint64_t titleId, uint64_t of, std::vector<uint8_t>& tga) const;
		// Whole or not at all; the title's other covers go.
		bool Keep(uint64_t titleId, uint64_t of, const std::vector<uint8_t>& tga) const;

	private:
		std::filesystem::path File(uint64_t titleId, uint64_t of) const;

		const std::filesystem::path m_folder;
	};
}
