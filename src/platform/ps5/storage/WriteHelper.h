// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional terms (GPL-3.0 section 7(b)): keep the attributions "OGBox by Press5elect" (the helper, its
// messages and its start come from OGBox) and "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the shader caches' writes through the write helper (ps5/broker, write-helper.elf in the
// title folder).
//
// The console holds a title's writes back once it has written about 1.3 GiB: each write then takes
// near a second, whatever its size. The helper is a process of its own, which is not held back. It is
// started at the first write that needs it (a file on the console's storage, /data/), on the thread
// that writes. Without a payload loader, or when the helper fails, the title writes itself, as before.
//
// Only the threads that write the caches behind the game's back call this: a call waits for the disk.
#pragma once

#include <cstddef>
#include <cstdint>

namespace ps5::writehelper
{
	// Where write-helper.elf is. Without it every write is the title's own.
	void SetTitleFolder(const char* titleFolder);

	// All of the bytes at offset in the file path, which fd has open. The helper's when it can, else the
	// title's own pwrite. false: they were not written, or the helper may still be writing them.
	bool Write(const char* path, int fd, uint64_t offset, const void* data, size_t size);

	struct Totals
	{
		unsigned long long helperBytes, ownBytes;
		unsigned helperWrites, ownWrites, failures;
	};
	Totals Counted();

	// The PC test's: the loader's port, and the folder the test's helper puts before each path.
	void SetTestLoader(unsigned port, const char* root);
}
