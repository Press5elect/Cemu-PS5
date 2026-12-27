// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a ZIP file written piece by piece. See ZipWriter.h.
#include "saves/ZipWriter.h"

#include <algorithm>
#include <ctime>

#include <zlib.h>

namespace ps5::saves
{
	namespace
	{
		constexpr uint64_t kMax = 0xfffffffeull; // what 32 bits hold, less the mark for ZIP64
		void P16(std::string& out, uint32_t v)
		{
			out += static_cast<char>(v & 0xff);
			out += static_cast<char>(v >> 8 & 0xff);
		}
		void P32(std::string& out, uint32_t v)
		{
			P16(out, v & 0xffff);
			P16(out, v >> 16);
		}
	}

	struct ZipWriter::Stream
	{
		z_stream z{};
	};
	void ZipWriter::StreamEnd::operator()(Stream* s) const
	{
		deflateEnd(&s->z);
		delete s;
	}

	ZipWriter::ZipWriter(const ps5::mods::Files& files, std::string path, int fd, int64_t when) : m_files(files), m_path(std::move(path)), m_fd(fd)
	{
		const std::time_t t = static_cast<std::time_t>(when);
		std::tm tm{};
		if (localtime_r(&t, &tm) && tm.tm_year >= 80)
		{
			m_time = static_cast<uint16_t>(tm.tm_hour << 11 | tm.tm_min << 5 | tm.tm_sec / 2);
			m_date = static_cast<uint16_t>((tm.tm_year - 80) << 9 | (tm.tm_mon + 1) << 5 | tm.tm_mday);
		}
		else
			m_date = 1 << 5 | 1;
	}

	bool ZipWriter::Put(const void* data, size_t size)
	{
		if (m_at + size > kMax || !m_files.write(m_path.c_str(), m_fd, m_at, data, size))
			return false;
		m_at += size;
		return true;
	}

	// The part a file's own header and the list have in common: from "version needed" to the name's length.
	std::string ZipWriter::Header(const Entry& entry) const
	{
		std::string out;
		P16(out, 20);
		P16(out, 0x0800); // the name is UTF-8
		P16(out, entry.name.back() == '/' ? 0 : 8);
		P16(out, m_time);
		P16(out, m_date);
		P32(out, entry.crc);
		P32(out, entry.compressed);
		P32(out, entry.size);
		P16(out, static_cast<uint32_t>(entry.name.size()));
		P16(out, 0);
		return out;
	}

	bool ZipWriter::Folder(const std::string& name)
	{
		Entry entry;
		entry.name = name;
		entry.header = static_cast<uint32_t>(m_at);
		const std::string head = "PK\3\4" + Header(entry) + name;
		m_entries.push_back(std::move(entry));
		return Put(head.data(), head.size());
	}

	bool ZipWriter::Begin(const std::string& name)
	{
		Entry entry;
		entry.name = name;
		entry.header = static_cast<uint32_t>(m_at);
		entry.crc = static_cast<uint32_t>(crc32(0, nullptr, 0));
		m_size = m_compressed = 0;
		m_stream.reset();
		auto stream = std::make_unique<Stream>();
		if (deflateInit2(&stream->z, 6, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY) != Z_OK)
			return false;
		m_stream.reset(stream.release());
		const std::string head = "PK\3\4" + Header(entry) + name; // again in End, with the sizes
		m_entries.push_back(std::move(entry));
		return Put(head.data(), head.size());
	}

	bool ZipWriter::Deflate(const uint8_t* data, size_t size, bool last)
	{
		z_stream& z = m_stream->z;
		z.next_in = const_cast<Bytef*>(data);
		z.avail_in = static_cast<uInt>(size);
		m_in.resize(1u << 20);
		int state = Z_OK;
		do
		{
			z.next_out = m_in.data();
			z.avail_out = static_cast<uInt>(m_in.size());
			state = deflate(&z, last ? Z_FINISH : Z_NO_FLUSH);
			if (state == Z_STREAM_ERROR)
				return false;
			const size_t got = m_in.size() - z.avail_out;
			if (got > 0 && !Put(m_in.data(), got))
				return false;
			m_compressed += got;
		} while (last ? state != Z_STREAM_END : z.avail_in > 0 || z.avail_out == 0);
		return true;
	}

	bool ZipWriter::Write(const uint8_t* data, size_t size)
	{
		constexpr size_t kPart = 1u << 24;
		for (size_t at = 0; at < size; at += kPart)
		{
			const size_t part = std::min(kPart, size - at);
			m_entries.back().crc = static_cast<uint32_t>(crc32(m_entries.back().crc, data + at, static_cast<uInt>(part)));
			m_size += part;
			if (m_size > kMax || !Deflate(data + at, part, false))
				return false;
		}
		return true;
	}

	bool ZipWriter::End()
	{
		if (!Deflate(nullptr, 0, true))
			return false;
		m_stream.reset();
		Entry& entry = m_entries.back();
		entry.size = static_cast<uint32_t>(m_size);
		entry.compressed = static_cast<uint32_t>(m_compressed);
		const std::string head = Header(entry);
		return m_files.write(m_path.c_str(), m_fd, entry.header + 4, head.data(), head.size());
	}

	bool ZipWriter::Finish()
	{
		if (m_entries.size() > 0xfffe)
			return false;
		const uint64_t from = m_at;
		std::string list;
		for (const Entry& entry : m_entries)
		{
			list += "PK\1\2";
			P16(list, 20); // made by
			list += Header(entry);
			P16(list, 0); // comment
			P16(list, 0); // disk
			P16(list, 0);
			P32(list, entry.name.back() == '/' ? 0x10 : 0); // a folder, as MS-DOS marks it
			P32(list, entry.header);
			list += entry.name;
		}
		const uint32_t size = static_cast<uint32_t>(list.size());
		list += "PK\5\6";
		P32(list, 0);
		P16(list, static_cast<uint32_t>(m_entries.size()));
		P16(list, static_cast<uint32_t>(m_entries.size()));
		P32(list, size);
		P32(list, static_cast<uint32_t>(from));
		P16(list, 0);
		return Put(list.data(), list.size());
	}
}
