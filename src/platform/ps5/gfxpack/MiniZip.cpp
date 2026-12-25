// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the ZIP reader. See MiniZip.h. The format: PKWARE's APPNOTE.TXT (the end of central
// directory record, the central directory's file headers, the local file headers).

#include "gfxpack/MiniZip.h"

#include <zlib.h>

#include <cstdio>
#include <cstring>

namespace ps5::gfxpack
{
	namespace
	{
		uint16_t U16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
		uint32_t U32(const uint8_t* p) { return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24); }

		constexpr uint32_t kEndOfDirectory = 0x06054b50;
		constexpr uint32_t kDirectoryHeader = 0x02014b50;
		constexpr uint32_t kLocalHeader = 0x04034b50;
	}

	bool ZipReader::Open(const uint8_t* data, size_t size, std::string& error)
	{
		m_data = data;
		m_size = size;
		m_entries.clear();
		if (!data || size < 22)
		{
			error = "the file is too short to be a ZIP file";
			return false;
		}
		// The end of central directory record: the last 22 bytes, or before a comment of up to 64 KiB.
		size_t end = SIZE_MAX;
		const size_t lowest = size > 22 + 65535 ? size - 22 - 65535 : 0;
		for (size_t at = size - 22 + 1; at-- > lowest;)
			if (U32(data + at) == kEndOfDirectory && at + 22 + U16(data + at + 20) == size)
			{
				end = at;
				break;
			}
		if (end == SIZE_MAX)
		{
			error = "no end of central directory record";
			return false;
		}
		const uint16_t count = U16(data + end + 10);
		const uint32_t dirSize = U32(data + end + 12);
		const uint32_t dirOffset = U32(data + end + 16);
		if (count == 0xFFFF || dirSize == 0xFFFFFFFF || dirOffset == 0xFFFFFFFF)
		{
			error = "a ZIP64 file (not read here)";
			return false;
		}
		if (static_cast<uint64_t>(dirOffset) + dirSize > end)
		{
			error = "the central directory lies outside the file";
			return false;
		}
		size_t at = dirOffset;
		for (uint16_t i = 0; i < count; ++i)
		{
			if (at + 46 > end || U32(data + at) != kDirectoryHeader)
			{
				error = "a damaged central directory";
				m_entries.clear();
				return false;
			}
			ZipEntry e;
			e.flags = U16(data + at + 8);
			e.method = U16(data + at + 10);
			e.crc = U32(data + at + 16);
			e.compressedSize = U32(data + at + 20);
			e.size = U32(data + at + 24);
			const uint16_t nameLen = U16(data + at + 28), extraLen = U16(data + at + 30), commentLen = U16(data + at + 32);
			e.localOffset = U32(data + at + 42);
			if (at + 46 + nameLen + extraLen + commentLen > end)
			{
				error = "a damaged central directory";
				m_entries.clear();
				return false;
			}
			e.name.assign(reinterpret_cast<const char*>(data + at + 46), nameLen);
			m_entries.push_back(std::move(e));
			at += 46 + static_cast<size_t>(nameLen) + extraLen + commentLen;
		}
		return true;
	}

	bool ZipReader::Read(const ZipEntry& e, std::vector<uint8_t>& out, std::string& error) const
	{
		out.clear();
		if (e.flags & 1)
		{
			error = "encrypted";
			return false;
		}
		if (e.size > kMaxEntrySize)
		{
			error = "larger than 128 MiB";
			return false;
		}
		const uint64_t lh = e.localOffset;
		if (lh + 30 > m_size || U32(m_data + lh) != kLocalHeader)
		{
			error = "no local header";
			return false;
		}
		const uint64_t start = lh + 30 + U16(m_data + lh + 26) + U16(m_data + lh + 28);
		if (start + e.compressedSize > m_size)
		{
			error = "its data lies outside the file";
			return false;
		}
		const uint8_t* in = m_data + start;
		out.resize(static_cast<size_t>(e.size));
		if (e.method == 0)
		{
			if (e.compressedSize != e.size)
			{
				error = "a stored entry whose sizes differ";
				return false;
			}
			if (e.size)
				std::memcpy(out.data(), in, static_cast<size_t>(e.size));
		}
		else if (e.method == 8)
		{
			z_stream z{};
			if (inflateInit2(&z, -MAX_WBITS) != Z_OK)
			{
				error = "inflate could not start";
				return false;
			}
			z.next_in = const_cast<Bytef*>(in);
			z.avail_in = static_cast<uInt>(e.compressedSize);
			z.next_out = out.data();
			z.avail_out = static_cast<uInt>(out.size());
			const int r = inflate(&z, Z_FINISH);
			const uint64_t produced = z.total_out;
			inflateEnd(&z);
			if (r != Z_STREAM_END || produced != e.size)
			{
				error = "its deflated data is damaged";
				return false;
			}
		}
		else
		{
			char why[64];
			std::snprintf(why, sizeof(why), "compression method %u (not read here)", e.method);
			error = why;
			return false;
		}
		const uLong crc = crc32(crc32(0L, Z_NULL, 0), out.data(), static_cast<uInt>(out.size()));
		if (static_cast<uint32_t>(crc) != e.crc)
		{
			error = "its CRC-32 does not match";
			return false;
		}
		return true;
	}

	bool SafeEntryName(const std::string& name)
	{
		if (name.empty() || name[0] == '/' || name[0] == '\\')
			return false;
		if (name.find("../") != std::string::npos || name.find("..\\") != std::string::npos || name == ".." ||
			(name.size() >= 3 && name.compare(name.size() - 3, 3, "/..") == 0))
			return false;
		return name.find(':') == std::string::npos && name.find('\0') == std::string::npos;
	}

	ExtractResult ExtractZip(const uint8_t* data, size_t size, const std::filesystem::path& folder, std::atomic<float>* progress,
							 const std::atomic<bool>* cancel)
	{
		ExtractResult result;
		ZipReader zip;
		if (!zip.Open(data, size, result.error))
			return result;
		std::error_code ec;
		std::filesystem::create_directories(folder, ec);
		if (ec)
		{
			result.error = "the folder could not be made: " + ec.message();
			return result;
		}
		const auto& entries = zip.Entries();
		std::vector<uint8_t> contents;
		for (size_t i = 0; i < entries.size(); ++i)
		{
			if (progress)
				progress->store(static_cast<float>(i) / static_cast<float>(entries.size()));
			if (cancel && cancel->load())
			{
				result.error = "cancelled";
				return result;
			}
			const ZipEntry& e = entries[i];
			if (!SafeEntryName(e.name))
			{
				++result.skipped;
				continue;
			}
			const std::filesystem::path path = folder / std::filesystem::path(std::u8string(e.name.begin(), e.name.end()));
			if (e.name.back() == '/')
			{
				std::filesystem::create_directories(path, ec);
				continue;
			}
			if (e.size == 0 || e.size > kMaxEntrySize || (e.flags & 1))
			{
				++result.skipped;
				continue;
			}
			std::string why;
			if (!zip.Read(e, contents, why))
			{
				result.error = e.name + ": " + why;
				return result;
			}
			std::filesystem::create_directories(path.parent_path(), ec);
			FILE* f = std::fopen(path.string().c_str(), "wb");
			if (!f)
			{
				result.error = e.name + ": could not be written";
				return result;
			}
			const bool wrote = std::fwrite(contents.data(), 1, contents.size(), f) == contents.size();
			const bool closed = std::fclose(f) == 0;
			if (!wrote || !closed)
			{
				result.error = e.name + ": could not be written whole (is the storage full?)";
				return result;
			}
			++result.files;
			result.bytes += contents.size();
		}
		if (progress)
			progress->store(1.f);
		result.ok = true;
		return result;
	}
}
