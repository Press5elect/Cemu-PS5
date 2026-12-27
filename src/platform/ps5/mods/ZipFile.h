// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a ZIP file read piece by piece, for mods: they can be larger than the console's memory, so
// neither the archive nor a file in it is held whole (gfxpack/MiniZip.h reads one that was downloaded into
// memory). Stored and deflated entries, ZIP64, each checked against its CRC-32.
#pragma once

#include "mods/Files.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ps5::mods
{
	struct ZipItem
	{
		std::string name; // '/' separated; a folder ends with one
		uint16_t method = 0, flags = 0;
		uint32_t crc = 0;
		uint64_t compressed = 0, size = 0, header = 0;
		static constexpr uint8_t kUnix = 3;
		uint8_t madeBy = 0; // the system it was packed on: with kUnix, `attributes` has the file's mode at its top
		uint32_t attributes = 0;
	};

	class ZipFile
	{
	public:
		// False with `error` (a sentence) when it is no ZIP file or its list of files is damaged.
		bool Open(std::unique_ptr<Reader> file, std::string& error);
		const std::vector<ZipItem>& Items() const { return m_items; }
		// The entry's bytes, handed on in order (`take` false stops it). False with `error` when it is damaged,
		// encrypted or packed in a way that is not known.
		bool Extract(const ZipItem& item, const std::function<bool(const uint8_t*, size_t)>& take, std::string& error) const;

	private:
		std::unique_ptr<Reader> m_file;
		std::vector<ZipItem> m_items;
	};
}
