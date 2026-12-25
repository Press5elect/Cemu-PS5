// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - what the title writes to the console's storage, counted (ARCHITECTURE.md 4.11).
//
// The console's internal NVMe wears with every write, so a normal start writes next to nothing:
// the boot log stays in memory unless Debug > Boot Log is Always, a test asked for it or something
// went wrong; settings.xml is saved when a setting changes; the title list cache when the list
// changes. To prove it, every byte the title's own code writes to a regular file is counted, by
// writer: write, pwrite, writev, fwrite, fputs, fprintf, vfprintf, fputc, putc_unlocked and
// fputwc are wrapped at the link (ps5/tools/link-title.sh; storage/WriteWraps.cpp), open and fopen
// note which file a descriptor is. A file saved through a temporary one (settings.xml_<n>.tmp,
// title_list_cache.xml__tmp) counts as the file. Writes inside the system's libc (its fwrite's own write) are not seen twice: they do not go
// through the title's names. Standard output and error (klog) are not storage.
#pragma once

#include <cstdint>

namespace ps5::storage
{
	enum class Writer : uint8_t
	{
		Other,
		BootLog,     // cemu-boot.log, crash reports
		Settings,    // settings.xml, network_services.xml, controller profiles
		TitleList,   // title_list_cache.xml
		Cache,       // shader and pipeline caches
		Saves,       // mlc01: saves, installed titles, accounts
		Keys,        // keys.txt (Cemu writes a template when there is none)
		DriverCache, // RADV's shader cache (cache/radv: Mesa's disk cache, database form)
		Diagnostics, // capabilities.txt, the test harness's screenshot
		Count
	};

	// The writer a path belongs to (by its name; any folder).
	Writer Classify(const char* path);
	const char* WriterName(Writer writer);

	// From the wraps: a descriptor opened for path (viaFile: by fopen, for a FILE); one closed, or made
	// again as a socket, a pipe or a read-only file (what was known of it is forgotten); one made as a
	// duplicate of another (dup, dup2, fcntl F_DUPFD, accept: it takes what is known of the original,
	// nothing for accept); a FILE made on a descriptor (fdopen); bytes written through one (raw: by
	// write, pwrite or writev, not through a FILE). Whether a descriptor is a regular file is asked once
	// (at open, or at its first write), not at every write.
	//
	// fclose closes its descriptor inside libc, where no wrap sees it, so a number a FILE had can be
	// taken by a descriptor made where no wrap sees it either (mkstemp, openat). A FILE's own bytes
	// never reach the raw wraps (libc writes them inside), so a raw write through a number marked as a
	// FILE's, or a FILE made on one (fdopen), is a new holder: what was known is found again.
	void NoteOpen(int fd, const char* path, bool viaFile = false);
	void NoteClosed(int fd);
	void NoteDuplicate(int from, int to);
	void NoteFileOnDescriptor(int fd);
	void CountWrite(int fd, uint64_t bytes, bool raw = false);

	uint64_t BytesWritten();
	uint64_t BytesWritten(Writer writer);
	// One boot-log line: the session's bytes written, in all and by writer.
	void LogTotals(const char* when);
}
