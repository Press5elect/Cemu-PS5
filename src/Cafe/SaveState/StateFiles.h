// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the files of the save states, wherever they are kept: on the console, on a drive, or on a network share, which
// std::filesystem does not know (platform/ps5/vfs/CemuVfs.h). Reading is FileStream's: it knows all of them.
#pragma once

#include "Cafe/SaveState/SaveState.h"

#include <functional>
#include <span>
#include <string>
#include <vector>

namespace SaveState::files
{
	struct Entry
	{
		std::string name;
		bool folder = false;
		uint64 size = 0;
	};
	bool List(const fs::path& folder, std::vector<Entry>& out); // false: it is not there, or cannot be read
	bool MakeFolders(const fs::path& folder);
	bool Remove(const fs::path& path, bool folder = false); // a folder: an empty one

	// `size` bytes of a file, asked for piece by piece; on a share again from an earlier place after a lost connection.
	using Source = std::function<bool(void* to, size_t size, uint64 offset)>;
	// Written beside `path`, looked at, and put there in place of what was there. False: `path` is as it was.
	bool Write(const Storage& storage, const fs::path& path, uint64 size, const Source& source);
	// The same of pieces of memory, one after the other.
	bool Write(const Storage& storage, const fs::path& path, std::span<const std::span<const uint8>> pieces);
	// A small file that is there gets another start (a figure's, that a game writes to); the rest of it stays.
	bool WriteStart(const fs::path& path, std::span<const uint8> start);
}
