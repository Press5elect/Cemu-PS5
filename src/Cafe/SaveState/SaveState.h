// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - save states (ps5/docs/research/08-save-states.md). A state has a title's memory, threads,
// clock, open files, sound, controllers, the GPU's registers and queue, and what the GPU has drawn.
// A title that uses what a state cannot have (a video, the network, the camera...) is refused, with the reason.
#pragma once

namespace SaveState
{
	// What a list of states shows. It stands first in the file, so that a list reads no more than this of each.
	struct Info
	{
		uint64 time = 0; // when it was made, in seconds since 1970
		sint32 width = 0, height = 0;
		std::vector<uint8> picture; // RGB, row by row; none when both are 0
		// from Describe alone
		uint64 size = 0;		// the file's
		bool thisBuild = false; // else it cannot be loaded: a state fits the version of Cemu PS5 that made it
	};

	// How the console's rules for files are kept (frontend/StateSlots.cpp); each may be left empty.
	struct Storage
	{
		std::function<bool(const char* path, int fd, uint64 offset, const void* data, size_t size)> write; // else pwrite
		std::function<bool(const fs::path& from, const fs::path& to)> replace; // a file put over another, else a rename
		std::function<bool(const fs::path& folder, uint64& bytes)> free;	   // else the space is not looked at
	};

	// From a host thread, while a title runs or is paused; it is left as it was. Empty: done. Otherwise why there is no
	// state, in words; a file that was there before is then still there.
	// A title that is inside a library call which cannot be described goes on for a moment, for up to `patienceMs`.
	std::string Save(const fs::path& file, uint32 patienceMs = 5000, Info info = {}, const Storage& storage = {});

	// The same the other way: the running title goes on from the state. When it is refused the title goes on as it was.
	std::string Load(const fs::path& file, uint32 patienceMs = 5000);

	std::optional<Info> Describe(const fs::path& file);

	// The next title stops where its own code would begin, paused, and waits there for Load.
	void HoldNextTitle();
	bool TitleWaits();
	void TitleStarted(); // coreinit_start, at its end
} // namespace SaveState
