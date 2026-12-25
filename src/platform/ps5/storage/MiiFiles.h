// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the Wii U's four Mii resource files (a system title in the MLC), and what to do for the titles
// that stop with a null pointer when they are missing. Those titles never check that the Mii library
// started. With the files the game's code is left alone; without them GamePatch_scan writes the branch that
// Cemu's community patch for them writes: the same modules, addresses and instruction (cemu_graphic_packs,
// CC0, by Xalphenos). The module's checksum picks the address, so no other version is ever changed. No Cemu
// headers: the host tests build it (ps5/tests/folders).
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>

namespace ps5::mii
{
	constexpr const char* kFolder = "sys/title/0005001b/10056000/content"; // under the MLC
	constexpr const char* kFiles[] = {"FFLResHigh.dat", "FFLResHighLG.dat", "FFLResMiddle.dat", "FFLResMiddleLG.dat"};

	// the first bytes of each file, which the Mii library checks as well
	inline bool IsMiiResource(const void* data, size_t size) { return size > 4 && std::memcmp(data, "FFRA", 4) == 0; }

	inline bool HasMiiFile(const std::filesystem::path& file)
	{
		FILE* f = std::fopen(file.string().c_str(), "rb");
		if (!f)
			return false;
		char head[5];
		const size_t got = std::fread(head, 1, sizeof(head), f);
		std::fclose(f);
		return IsMiiResource(head, got);
	}

	inline bool HasMiiFiles(const std::filesystem::path& mlc)
	{
		for (const char* name : kFiles)
			if (!HasMiiFile(mlc / kFolder / name))
				return false;
		return true;
	}

	constexpr uint32_t kSkipMiiCheck = 0x480000E8; // b .+0xE8

	// The address of the check in the module with this checksum (RPLModule::patchCRC); 0: not one of them.
	constexpr uint32_t MiiCheckAddress(uint32_t moduleChecksum)
	{
		switch (moduleChecksum)
		{
		case 0x1049CED8:
		case 0x777D7B44: return 0x024D7394;
		case 0x6CAEA914:
		case 0xFA29C89F: return 0x024D71C4;
		case 0xA7A5ECF1:
		case 0xC7B938AD: return 0x024BDE70;
		case 0xA3705C0B:
		case 0xE71A8748: return 0x024D7158;
		default: return 0;
		}
	}
}
