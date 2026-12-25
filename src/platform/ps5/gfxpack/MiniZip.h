// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the ZIP reader the graphic packs' download needs. Cemu's DownloadGraphicPacksWindow
// extracts the community graphic packs' release (one ZIP file) with libzip; the console's build has no
// libzip, so this reads the same file: the central directory (no ZIP64: the release is a few megabytes),
// entries stored (method 0) or deflated (method 8, zlib's inflate), each checked against its CRC-32.
// Cemu's rules for the entries are kept: a name with "../" or "..\" is skipped (here also one that starts
// with "/" or holds a ':'), a folder entry ("name/") makes the folder, an empty file is skipped, and a
// file larger than 128 MiB is skipped. An encrypted entry is skipped. The archive is read from memory: it
// is downloaded into memory, as Cemu does, so it is never written to the console's storage.
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace ps5::gfxpack
{
	struct ZipEntry
	{
		std::string name;		// as stored ('/' separated)
		uint16_t method = 0;	// 0 stored, 8 deflated
		uint16_t flags = 0;
		uint32_t crc = 0;
		uint64_t compressedSize = 0;
		uint64_t size = 0;
		uint64_t localOffset = 0;
	};

	class ZipReader
	{
	public:
		// The archive in memory (kept by the caller while the reader is used). False and `error` when its
		// central directory cannot be read.
		bool Open(const uint8_t* data, size_t size, std::string& error);
		const std::vector<ZipEntry>& Entries() const { return m_entries; }
		// An entry's contents, checked against its CRC-32. False and `error` otherwise.
		bool Read(const ZipEntry& entry, std::vector<uint8_t>& out, std::string& error) const;

	private:
		const uint8_t* m_data = nullptr;
		size_t m_size = 0;
		std::vector<ZipEntry> m_entries;
	};

	// Whether an entry's name may be written under a folder (Cemu's "../" rule and the others above).
	bool SafeEntryName(const std::string& name);

	constexpr uint64_t kMaxEntrySize = 128ull * 1024 * 1024; // Cemu's limit

	struct ExtractResult
	{
		bool ok = false;
		std::string error;
		size_t files = 0;	   // written
		size_t skipped = 0;	   // by Cemu's rules (and encrypted ones)
		uint64_t bytes = 0;	   // written
	};

	// Every entry written under `folder` (made when missing). `progress` (0..1) is set as it goes; `cancel`
	// stops it between entries (ok false, error "cancelled"). A file that cannot be written ends it.
	ExtractResult ExtractZip(const uint8_t* data, size_t size, const std::filesystem::path& folder, std::atomic<float>* progress,
							 const std::atomic<bool>* cancel);
}
