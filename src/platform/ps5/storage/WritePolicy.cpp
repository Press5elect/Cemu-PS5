// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - what the title writes to the console's storage, counted. See WritePolicy.h.

#include "storage/WritePolicy.h"

#include <atomic>
#include <cstdio>
#include <cstring>

#include <sys/stat.h>

#ifndef CEMU_PS5_HOST_TEST
#include "diag/bootlog.h"
#endif

namespace
{
	constexpr int kDescriptors = 4096;
	// A descriptor's state: its writer (the low bits) and what kind of file it is, found once (fstat at
	// open, or at the first write through a descriptor not seen opening) instead of at every write.
	// Cleared when it is closed or made again (a read-only open, socket, pipe, accept), copied by dup, dup2
	// and fcntl F_DUPFD (storage/WriteWraps.cpp).
	constexpr uint8_t kWriterMask = 0x0f;
	constexpr uint8_t kViaFile = 0x20; // opened by fopen: its FILE writes inside libc (fclose is not seen)
	constexpr uint8_t kRegular = 0x40; // a regular file: counted
	constexpr uint8_t kNotFile = 0x80; // socket, pipe, device: not storage
	static_assert(static_cast<int>(ps5::storage::Writer::Count) <= kWriterMask + 1, "the writer fits the low bits");
	std::atomic<uint8_t> s_class[kDescriptors];
	std::atomic<uint64_t> s_bytes[static_cast<int>(ps5::storage::Writer::Count)];

	bool EndsWith(const char* text, size_t length, const char* suffix)
	{
		const size_t n = std::strlen(suffix);
		return length >= n && std::memcmp(text + length - n, suffix, n) == 0;
	}

	uint8_t Kind(int fd)
	{
		struct stat st;
		return fstat(fd, &st) == 0 && S_ISREG(st.st_mode) ? kRegular : kNotFile;
	}
}

namespace ps5::storage
{
	Writer Classify(const char* path)
	{
		if (!path)
			return Writer::Other;
		const size_t length = std::strlen(path);
		const char* slash = std::strrchr(path, '/');
		const char* file = slash ? slash + 1 : path;
		// A file saved through a temporary one counts as the file: XMLConfig's
		// "settings.xml_<n>.tmp" and the title list's "title_list_cache.xml__tmp".
		char name[256];
		std::snprintf(name, sizeof(name), "%s", file);
		size_t nameLength = std::strlen(name);
		if (EndsWith(name, nameLength, "__tmp"))
			name[nameLength - 5] = '\0';
		else if (EndsWith(name, nameLength, ".tmp"))
		{
			size_t at = nameLength - 4;
			while (at > 0 && name[at - 1] >= '0' && name[at - 1] <= '9')
				at--;
			if (at > 0 && at < nameLength - 4 && name[at - 1] == '_')
				name[at - 1] = '\0';
		}
		if (std::strncmp(name, "cemu-boot", 9) == 0 || std::strncmp(name, "cemu-crash", 10) == 0)
			return Writer::BootLog;
		if (std::strstr(path, "/mlc01/") || EndsWith(path, length, "/mlc01"))
			return Writer::Saves;
		if (std::strcmp(name, "title_list_cache.xml") == 0)
			return Writer::TitleList;
		if (std::strcmp(name, "keys.txt") == 0)
			return Writer::Keys;
		if (std::strcmp(name, "settings.xml") == 0 || std::strcmp(name, "network_services.xml") == 0 ||
			std::strstr(path, "/controllerProfiles/") || std::strstr(path, "/gameProfiles/") ||
			std::strstr(path, "/gameSettings/"))
			return Writer::Settings;
		if (std::strcmp(name, "capabilities.txt") == 0 || std::strncmp(name, "cemu-screenshot", 15) == 0)
			return Writer::Diagnostics;
		if (std::strstr(path, "/cache/radv/"))
			return Writer::DriverCache;
		if (std::strstr(path, "/cache/") || std::strstr(path, "/shaderCache/"))
			return Writer::Cache;
		return Writer::Other;
	}

	const char* WriterName(Writer writer)
	{
		switch (writer)
		{
		case Writer::BootLog: return "boot log";
		case Writer::Settings: return "settings";
		case Writer::TitleList: return "title list cache";
		case Writer::Cache: return "caches";
		case Writer::Saves: return "mlc01";
		case Writer::Keys: return "keys.txt";
		case Writer::DriverCache: return "driver cache";
		case Writer::Diagnostics: return "diagnostics";
		default: return "other";
		}
	}

	void NoteOpen(int fd, const char* path, bool viaFile)
	{
		if (fd >= 0 && fd < kDescriptors)
			s_class[fd].store(static_cast<uint8_t>(static_cast<uint8_t>(Classify(path)) | Kind(fd) | (viaFile ? kViaFile : 0)),
							  std::memory_order_relaxed);
	}

	void NoteFileOnDescriptor(int fd)
	{
		// A FILE on a number marked as another FILE's: that one was closed by fclose (unseen).
		if (fd >= 0 && fd < kDescriptors && (s_class[fd].load(std::memory_order_relaxed) & kViaFile))
			s_class[fd].store(0, std::memory_order_relaxed);
	}

	void NoteClosed(int fd)
	{
		if (fd >= 0 && fd < kDescriptors)
			s_class[fd].store(0, std::memory_order_relaxed);
	}

	void NoteDuplicate(int from, int to)
	{
		if (to < 0 || to >= kDescriptors)
			return;
		const uint8_t state = from >= 0 && from < kDescriptors ? s_class[from].load(std::memory_order_relaxed) : 0;
		s_class[to].store(state, std::memory_order_relaxed);
	}

	void CountWrite(int fd, uint64_t bytes, bool raw)
	{
		if (fd <= 2 || bytes == 0)
			return; // standard output and error: klog, not storage
		uint8_t state;
		if (fd < kDescriptors)
		{
			state = s_class[fd].load(std::memory_order_relaxed);
			if (raw && (state & kViaFile))
			{
				// A FILE's number written bare: a new holder took it after an fclose. Found again (once).
				state = 0;
				s_class[fd].store(0, std::memory_order_relaxed);
			}
			if (!(state & (kRegular | kNotFile)))
			{
				// First seen here (not opened through the wraps): its kind, once.
				const uint8_t kind = Kind(fd);
				state = static_cast<uint8_t>(s_class[fd].fetch_or(kind, std::memory_order_relaxed) | kind);
			}
		}
		else
			state = Kind(fd); // beyond the table: asked each time, counted as "other"
		if (!(state & kRegular))
			return; // sockets, pipes, devices
		s_bytes[state & kWriterMask].fetch_add(bytes, std::memory_order_relaxed);
	}

	uint64_t BytesWritten()
	{
		uint64_t total = 0;
		for (auto& bytes : s_bytes)
			total += bytes.load(std::memory_order_relaxed);
		return total;
	}

	uint64_t BytesWritten(Writer writer)
	{
		return s_bytes[static_cast<int>(writer)].load(std::memory_order_relaxed);
	}

#ifndef CEMU_PS5_HOST_TEST
	void LogTotals(const char* when)
	{
		char detail[256] = "";
		size_t at = 0;
		for (int w = 0; w < static_cast<int>(Writer::Count); w++)
		{
			const uint64_t bytes = s_bytes[w].load(std::memory_order_relaxed);
			if (bytes == 0)
				continue;
			const int k = std::snprintf(detail + at, sizeof(detail) - at, "%s%s %llu", at ? ", " : "",
										WriterName(static_cast<Writer>(w)), static_cast<unsigned long long>(bytes));
			if (k < 0 || static_cast<size_t>(k) >= sizeof(detail) - at)
				break;
			at += static_cast<size_t>(k);
		}
		const uint64_t total = BytesWritten();
		ps5::bootlog::Line("storage: %s: the session wrote %llu bytes (%.1f KiB)%s%s%s", when,
						   static_cast<unsigned long long>(total), total / 1024.0, at ? " (" : "", detail, at ? ")" : "");
	}
#endif
}
