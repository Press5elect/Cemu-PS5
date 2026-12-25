// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the file under Cemu's FileCache (CacheFile.h).

#include "storage/CacheFile.h"

#include "diag/bootlog.h"
#include "storage/WriteHelper.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <thread>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace ps5::storage
{
	namespace
	{
		constexpr uint64_t kHeader = 128;				 // FILECACHE_HEADER_RESV
		constexpr size_t kPiece = size_t(1) << 20;		 // written once this much is gathered
		constexpr size_t kMostAtOnce = size_t(4) << 20; // so that a close is not held long by one write
		constexpr double kAge = 10.0;					 // ... or once it is this old
		constexpr size_t kMost = size_t(128) << 20;		 // gathered in one file: then the writer of more waits

		double Seconds()
		{
			return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}
	}

	// The thread that writes the open files' gathered pieces. It runs while a file is open.
	struct CacheFileWriter
	{
		std::mutex mutex; // the list; held while a file is looked after, so a file closes after its write
		std::condition_variable wake;
		std::vector<CacheFile*> files;
		std::thread thread;

		static CacheFileWriter& Get()
		{
			static CacheFileWriter writer;
			return writer;
		}

		void Add(CacheFile* file)
		{
			std::lock_guard lock(mutex);
			files.push_back(file);
			if (!thread.joinable())
				thread = std::thread([this] { Main(); });
		}

		// file is no longer written behind; the last one ends the thread
		void Remove(CacheFile* file)
		{
			std::thread ended;
			{
				std::lock_guard lock(mutex);
				std::erase(files, file);
				if (files.empty())
					ended.swap(thread);
			}
			wake.notify_all();
			if (ended.joinable())
				ended.join();
		}

		void Main()
		{
			const std::thread::id self = std::this_thread::get_id();
			std::unique_lock lock(mutex);
			while (thread.get_id() == self)
			{
				wake.wait_for(lock, std::chrono::milliseconds(500));
				for (size_t i = 0; i < files.size() && thread.get_id() == self; ++i)
				{
					CacheFile* file = files[i];
					if (!file->Due(Seconds()))
						continue;
					// The file's own lock keeps it from closing; the list is free meanwhile.
					std::unique_lock busy(file->m_fileMutex);
					lock.unlock();
					(void)file->WriteBatches();
					busy.unlock();
					lock.lock();
					break; // the list may have changed: from the start, at the next turn
				}
			}
		}
	};

	CacheFile::CacheFile(int fd, std::string path) : m_fd(fd), m_path(std::move(path))
	{
		struct stat st{};
		if (fstat(m_fd, &st) == 0)
			m_size = static_cast<uint64_t>(st.st_size);
	}

	CacheFile* CacheFile::Make(int fd, const std::string& path)
	{
		if (fd < 0)
			return nullptr;
		auto* file = new CacheFile(fd, path);
		CacheFileWriter::Get().Add(file);
		return file;
	}

	CacheFile* CacheFile::Open(const std::string& path)
	{
		return Make(open(path.c_str(), O_RDWR | O_CLOEXEC), path);
	}

	CacheFile* CacheFile::Create(const std::string& path)
	{
		const int fd = open(path.c_str(), O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
		if (fd >= 0)
			(void)fchmod(fd, 0666); // readable over FTP, whatever the umask
		return Make(fd, path);
	}

	CacheFile::~CacheFile()
	{
		const double began = Seconds();
		m_deadline.store(began + kCloseSeconds);
		CacheFileWriter::Get().Remove(this);
		{
			std::lock_guard file(m_fileMutex);
			(void)WriteBatches();
		}
		if (m_failed || m_bytes != 0)
			ps5::bootlog::Line("cache file: %s: closed after %.1f s with %zu KB not written%s", m_path.c_str(), Seconds() - began, m_bytes >> 10,
							   m_failed ? " (a write failed)" : " (the disk was too slow); they are made again another time");
		close(m_fd);
	}

	void CacheFile::SetTable(uint64_t offset, uint64_t size)
	{
		std::lock_guard lock(m_mutex);
		m_tableOffset = offset;
		m_tableEnd = offset + size;
	}

	// Into the pieces, over what they hold there; pieces that touch become one. Returns the bytes gained.
	size_t CacheFile::Put(Pieces& pieces, uint64_t offset, const unsigned char* data, size_t length)
	{
		const uint64_t end = offset + length;
		auto at = pieces.upper_bound(offset);
		if (at != pieces.begin() && std::prev(at)->first + std::prev(at)->second.size() >= offset)
			--at;
		else
			at = pieces.emplace_hint(at, offset, std::vector<unsigned char>());
		std::vector<unsigned char>& piece = at->second;
		const size_t start = static_cast<size_t>(offset - at->first);
		size_t gained = 0;
		if (start + length > piece.size())
		{
			gained = start + length - piece.size();
			piece.resize(start + length);
		}
		std::memcpy(piece.data() + start, data, length);
		// the pieces it now reaches: what lies past the end is kept
		for (auto next = std::next(at); next != pieces.end() && next->first <= end; next = pieces.erase(next))
		{
			const size_t covered = std::min<size_t>(static_cast<size_t>(end - next->first), next->second.size());
			piece.insert(piece.end(), next->second.begin() + static_cast<ptrdiff_t>(covered), next->second.end());
			gained -= covered;
		}
		return gained;
	}

	int32_t CacheFile::writeData(const void* data, int32_t length)
	{
		if (length <= 0)
			return 0;
		const bool header = m_position < kHeader;
		size_t gathered;
		{
			std::lock_guard lock(m_mutex);
			if (m_bytes == 0)
				m_since = Seconds();
			// The header after all that came before it, and what comes after it after the header.
			if (m_batches.empty() || m_sealed || m_batches.back()->header != header)
			{
				m_batches.push_back(std::make_shared<Batch>());
				m_batches.back()->header = header;
				m_sealed = false;
			}
			Batch& batch = *m_batches.back();
			const bool table = m_position >= m_tableOffset && m_position < m_tableEnd;
			const size_t gained = Put(table ? batch.table : batch.data, m_position, static_cast<const unsigned char*>(data), static_cast<size_t>(length));
			batch.bytes += gained;
			m_bytes += gained;
			m_size = std::max(m_size, m_position + static_cast<uint64_t>(length));
			gathered = m_failed ? 0 : m_bytes;
		}
		m_position += static_cast<uint64_t>(length);
		if (gathered > kMost)
			(void)Flush();
		return length;
	}

	uint32_t CacheFile::readData(void* data, uint32_t length)
	{
		auto* out = static_cast<unsigned char*>(data);
		const uint64_t from = m_position;
		uint64_t to = from;
		// What is not in the file yet, taken first: whatever is written meanwhile is the same bytes.
		std::vector<std::pair<uint64_t, std::vector<unsigned char>>> newer;
		{
			std::lock_guard lock(m_mutex);
			to = std::max(from, std::min(from + length, m_size));
			const auto take = [&](const Pieces& pieces) {
				auto at = pieces.upper_bound(from);
				if (at != pieces.begin())
					--at;
				for (; at != pieces.end() && at->first < to; ++at)
				{
					const uint64_t a = std::max(from, at->first), b = std::min<uint64_t>(to, at->first + at->second.size());
					if (a < b)
						newer.emplace_back(a, std::vector<unsigned char>(at->second.begin() + static_cast<ptrdiff_t>(a - at->first),
																		at->second.begin() + static_cast<ptrdiff_t>(b - at->first)));
				}
			};
			for (const auto& batch : m_batches)
			{
				take(batch->data);
				take(batch->table);
			}
		}
		if (!(newer.size() == 1 && newer[0].second.size() == to - from))
		{
			uint64_t reached = from;
			while (reached < to)
			{
				const ssize_t got = pread(m_fd, out + (reached - from), static_cast<size_t>(to - reached), static_cast<off_t>(reached));
				if (got < 0 && errno == EINTR)
					continue;
				if (got <= 0)
					break;
				reached += static_cast<uint64_t>(got);
			}
			std::memset(out + (reached - from), 0, static_cast<size_t>(to - reached)); // a gap before a piece to come
		}
		for (const auto& [offset, bytes] : newer)
			std::memcpy(out + (offset - from), bytes.data(), bytes.size());
		m_position = to;
		return static_cast<uint32_t>(to - from);
	}

	bool CacheFile::Due(double now)
	{
		std::lock_guard lock(m_mutex);
		return !m_failed && m_bytes != 0 && (m_bytes >= kPiece || now - m_since >= kAge);
	}

	// The batches there are now, oldest first. With m_fileMutex held.
	bool CacheFile::WriteBatches()
	{
		size_t left;
		{
			std::lock_guard lock(m_mutex);
			left = m_batches.size();
			m_sealed = true;
		}
		for (; left != 0; --left)
		{
			std::shared_ptr<Batch> batch;
			{
				std::lock_guard lock(m_mutex);
				if (m_failed)
					return false;
				batch = m_batches.front();
			}
			for (const Pieces* pieces : {&batch->data, &batch->table})
				for (const auto& [offset, bytes] : *pieces)
					for (size_t done = 0; done < bytes.size();)
					{
						if (Seconds() > m_deadline.load())
							return false;
						const size_t n = std::min(bytes.size() - done, kMostAtOnce);
						if (!ps5::writehelper::Write(m_path.c_str(), m_fd, offset + done, bytes.data() + done, n))
						{
							std::lock_guard lock(m_mutex);
							m_failed = true;
							return false;
						}
						done += n;
					}
			std::lock_guard lock(m_mutex);
			m_bytes -= batch->bytes;
			m_batches.pop_front();
			m_since = Seconds();
		}
		return true;
	}

	bool CacheFile::Flush()
	{
		std::lock_guard file(m_fileMutex);
		return WriteBatches();
	}
}
