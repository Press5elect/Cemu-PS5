// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a ZIP file written piece by piece (mods/ZipFile.h reads them): deflated entries, names in UTF-8.
// No ZIP64: one that would need it is refused.
#pragma once

#include "mods/Files.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace ps5::saves
{
	class ZipWriter
	{
	public:
		// `fd` has `path` open, and stays the caller's. The entries get `when`, local time.
		ZipWriter(const ps5::mods::Files& files, std::string path, int fd, int64_t when);
		// A folder's name ends with '/'. False: it could not be written, or is too large.
		bool Folder(const std::string& name);
		bool Begin(const std::string& name);
		bool Write(const uint8_t* data, size_t size);
		bool End();
		bool Finish(); // the list of files

	private:
		struct Entry
		{
			std::string name;
			uint32_t crc = 0, compressed = 0, size = 0, header = 0;
		};
		bool Put(const void* data, size_t size);
		bool Deflate(const uint8_t* data, size_t size, bool last);
		std::string Header(const Entry& entry) const;

		const ps5::mods::Files& m_files;
		std::string m_path;
		int m_fd;
		uint16_t m_time = 0, m_date = 0;
		uint64_t m_at = 0;
		std::vector<Entry> m_entries;
		uint64_t m_size = 0, m_compressed = 0; // of the entry being written
		std::vector<uint8_t> m_in;
		struct Stream;
		struct StreamEnd { void operator()(Stream* s) const; };
		std::unique_ptr<Stream, StreamEnd> m_stream;
	};
}
