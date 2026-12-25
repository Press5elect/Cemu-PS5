// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the file under Cemu's FileCache (the shader, pipeline and SPIR-V caches), in place of its
// FileStream: a write goes into memory, and a thread of its own writes what was gathered to the disk,
// in pieces of a megabyte or what is there after ten seconds, through the write helper.
//
// FileCache makes two small writes for each shader, on the thread that compiles it. The console's writes
// cost 3 ms each, and near a second once it holds the title's writes back (PS5_PayloadSDK
// platform/docs/PROBE.md), so every new shader waited for the disk.
//
// The file is sound whenever the title ends: an entry's data is written before the table that names it,
// and all of both before the header (offset 0, FileCache's FILECACHE_HEADER_RESV bytes) that names a new table.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace ps5::storage
{
	class CacheFile
	{
	public:
		static CacheFile* Open(const std::string& path);   // null: it is not there
		static CacheFile* Create(const std::string& path); // empty, whatever it held
		// Writes what is left, for at most kCloseSeconds: what is not written by then is let go.
		~CacheFile();
		CacheFile(const CacheFile&) = delete;
		CacheFile& operator=(const CacheFile&) = delete;

		// FileStream's names, for FileCache
		void SetPosition(uint64_t position) { m_position = position; }
		uint32_t readData(void* data, uint32_t length);
		bool readU32(uint32_t& v) { return readData(&v, sizeof(v)) == sizeof(v); }
		bool readU64(uint64_t& v) { return readData(&v, sizeof(v)) == sizeof(v); }
		int32_t writeData(const void* data, int32_t length);
		void writeU32(uint32_t v) { writeData(&v, sizeof(v)); }
		void writeU64(uint64_t v) { writeData(&v, sizeof(v)); }

		// Where FileCache's table is, for the order of the writes.
		void SetTable(uint64_t offset, uint64_t size);

		// Everything written so far is in the file. false: a write failed.
		bool Flush();

		static constexpr double kCloseSeconds = 5.0;

	private:
		friend struct CacheFileWriter;
		using Pieces = std::map<uint64_t, std::vector<unsigned char>>; // by offset; they do not touch
		struct Batch
		{
			Pieces data, table; // written in this order
			size_t bytes = 0;
			bool header = false;
		};
		CacheFile(int fd, std::string path);
		static CacheFile* Make(int fd, const std::string& path);
		static size_t Put(Pieces& pieces, uint64_t offset, const unsigned char* data, size_t length);
		bool WriteBatches();
		bool Due(double now);

		const int m_fd;
		const std::string m_path;
		uint64_t m_position = 0;
		std::mutex m_fileMutex; // one writer; taken before m_mutex
		std::mutex m_mutex;		// what follows
		std::list<std::shared_ptr<Batch>> m_batches; // oldest first; only the last one takes writes
		bool m_sealed = false;						 // ... unless it is being written
		size_t m_bytes = 0;
		double m_since = 0.0; // the oldest write not in the file
		uint64_t m_size = 0; // with what is not in the file yet
		uint64_t m_tableOffset = 0, m_tableEnd = 0;
		bool m_failed = false;
		std::atomic<double> m_deadline{1e18}; // set at the close
	};
}
