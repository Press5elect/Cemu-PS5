// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a ZIP file read piece by piece. See ZipFile.h.
#include "mods/ZipFile.h"

#include <algorithm>
#include <cstring>

#include <zlib.h>

namespace ps5::mods
{
	namespace
	{
		uint16_t U16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | p[1] << 8); }
		uint32_t U32(const uint8_t* p) { return static_cast<uint32_t>(U16(p)) | static_cast<uint32_t>(U16(p + 2)) << 16; }
		uint64_t U64(const uint8_t* p) { return static_cast<uint64_t>(U32(p)) | static_cast<uint64_t>(U32(p + 4)) << 32; }
		constexpr uint64_t kMaxList = 256ull << 20; // the list of files: far more than any mod's
		constexpr const char* kDamaged = "The ZIP file is damaged.";
	}

	bool ZipFile::Open(std::unique_ptr<Reader> file, std::string& error)
	{
		m_file = std::move(file);
		m_items.clear();
		const uint64_t size = m_file ? m_file->Size() : 0;
		uint8_t magic[4] = {};
		if (size < 22 || !m_file->Read(magic, 4, 0) || magic[0] != 'P' || magic[1] != 'K')
		{
			error = "Only ZIP files can be opened here. Unpack this one on a PC and choose its folder.";
			return false;
		}
		// the end record, with a comment of up to 64 KiB after it
		std::vector<uint8_t> tail(static_cast<size_t>(std::min<uint64_t>(size, 22 + 65535)));
		const uint64_t tailAt = size - tail.size();
		error = kDamaged;
		if (!m_file->Read(tail.data(), tail.size(), tailAt))
			return false;
		size_t end = tail.size() - 22 + 1;
		while (end-- > 0)
			if (U32(&tail[end]) == 0x06054b50 && end + 22u + U16(&tail[end + 20]) <= tail.size())
				break;
		if (end == static_cast<size_t>(-1))
			return false;
		uint64_t count = U16(&tail[end + 10]), listSize = U32(&tail[end + 12]), listAt = U32(&tail[end + 16]);
		const uint64_t endAt = tailAt + end;
		if (count == 0xffff || listSize == 0xffffffff || listAt == 0xffffffff)
		{
			uint8_t locator[20], record[56];
			if (endAt >= 20 && m_file->Read(locator, 20, endAt - 20) && U32(locator) == 0x07064b50)
			{
				const uint64_t at = U64(locator + 8);
				if (at > size - 56 || !m_file->Read(record, 56, at) || U32(record) != 0x06064b50)
					return false;
				count = U64(record + 32);
				listSize = U64(record + 40);
				listAt = U64(record + 48);
			}
		}
		if (listSize > kMaxList || listSize > size || listAt > size - listSize)
			return false;
		std::vector<uint8_t> list(static_cast<size_t>(listSize));
		if (!list.empty() && !m_file->Read(list.data(), list.size(), listAt))
			return false;
		size_t at = 0;
		for (uint64_t i = 0; i < count; ++i)
		{
			if (list.size() - at < 46 || U32(&list[at]) != 0x02014b50)
				return false;
			const uint8_t* p = &list[at];
			const size_t nameSize = U16(p + 28), extraSize = U16(p + 30), commentSize = U16(p + 32);
			if (list.size() - at - 46 < nameSize + extraSize + commentSize)
				return false;
			ZipItem item;
			item.flags = U16(p + 8);
			item.method = U16(p + 10);
			item.crc = U32(p + 16);
			item.compressed = U32(p + 20);
			item.size = U32(p + 24);
			item.header = U32(p + 42);
			item.madeBy = p[5];
			item.attributes = U32(p + 38);
			item.name.assign(reinterpret_cast<const char*>(p + 46), nameSize);
			std::replace(item.name.begin(), item.name.end(), '\\', '/');
			// the ZIP64 field: the numbers that did not fit, in this order
			const uint8_t* extra = p + 46 + nameSize;
			for (size_t e = 0; e + 4 <= extraSize;)
			{
				const size_t length = U16(extra + e + 2);
				if (length > extraSize - e - 4)
					break;
				if (U16(extra + e) == 1)
				{
					const uint8_t* value = extra + e + 4;
					size_t left = length;
					for (uint64_t* field : {&item.size, &item.compressed, &item.header})
						if (*field == 0xffffffff)
						{
							if (left < 8)
								return false;
							*field = U64(value);
							value += 8;
							left -= 8;
						}
				}
				e += 4 + length;
			}
			m_items.push_back(std::move(item));
			at += 46 + nameSize + extraSize + commentSize;
		}
		error.clear();
		return true;
	}

	bool ZipFile::Extract(const ZipItem& item, const std::function<bool(const uint8_t*, size_t)>& take, std::string& error) const
	{
		error = kDamaged;
		if (item.flags & 1)
		{
			error = "The ZIP file is protected with a password.";
			return false;
		}
		if (item.method != 0 && item.method != 8)
		{
			error = "The ZIP file is packed in a way Cemu PS5 cannot read. Pack it again as an ordinary ZIP file.";
			return false;
		}
		uint8_t header[30];
		const uint64_t size = m_file->Size();
		if (item.header > size || size - item.header < 30 || !m_file->Read(header, 30, item.header) || U32(header) != 0x04034b50)
			return false;
		uint64_t from = item.header + 30 + U16(header + 26) + U16(header + 28);
		uint64_t left = item.compressed;
		if (from > size || left > size - from || (item.method == 0 && item.size != item.compressed))
			return false;

		std::vector<uint8_t> in(1u << 20), out(item.method == 8 ? 4u << 20 : 0);
		uint32_t crc = 0;
		uint64_t made = 0;
		bool stopped = false;
		const auto hand = [&](const uint8_t* data, size_t length) {
			made += length;
			if (made > item.size)
				return false;
			for (size_t at = 0; at < length;) // zlib's length is 32 bits
			{
				const size_t part = std::min<size_t>(length - at, 1u << 30);
				crc = static_cast<uint32_t>(crc32(crc, data + at, static_cast<uInt>(part)));
				at += part;
			}
			stopped = !take(data, length);
			return !stopped;
		};
		bool ok = true;
		if (item.method == 0)
		{
			while (ok && left > 0)
			{
				const size_t part = static_cast<size_t>(std::min<uint64_t>(left, in.size()));
				ok = m_file->Read(in.data(), part, from) && hand(in.data(), part);
				from += part;
				left -= part;
			}
		}
		else
		{
			z_stream z{};
			if (inflateInit2(&z, -MAX_WBITS) != Z_OK)
				return false;
			int state = Z_OK;
			while (ok && state != Z_STREAM_END)
			{
				if (z.avail_in == 0 && left > 0)
				{
					const size_t part = static_cast<size_t>(std::min<uint64_t>(left, in.size()));
					if (!(ok = m_file->Read(in.data(), part, from)))
						break;
					from += part;
					left -= part;
					z.next_in = in.data();
					z.avail_in = static_cast<uInt>(part);
				}
				z.next_out = out.data();
				z.avail_out = static_cast<uInt>(out.size());
				state = inflate(&z, Z_NO_FLUSH);
				const size_t got = out.size() - z.avail_out;
				if ((state != Z_OK && state != Z_STREAM_END) || (got == 0 && z.avail_in == 0 && left == 0 && state != Z_STREAM_END))
					ok = false;
				else if (got > 0)
					ok = hand(out.data(), got);
			}
			inflateEnd(&z);
		}
		if (stopped)
			error.clear(); // the taker knows why
		if (!ok || made != item.size || crc != item.crc)
			return false;
		error.clear();
		return true;
	}
}
