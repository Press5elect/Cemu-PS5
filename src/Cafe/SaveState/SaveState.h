// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - save states (ps5/docs/research/08-save-states.md). A state has a title's memory, threads,
// clock, open files, sound, controllers, the GPU's registers and queue, and what the GPU has drawn.
// A title that uses what a state cannot have (a video, the network, the camera...) is refused, with the reason.
#pragma once
#include "Cafe/GraphicPack/GraphicPack2.h"

namespace SaveState
{
	// A file beside the states with memory they share (StateMemory.h): shared<number>.pack
	struct PackName
	{
		uint32 number;
		uint32 crc; // of its lists
	};

	// What a list of states shows. It stands first in the file, so that a list reads no more than this of each.
	struct Info
	{
		uint64 time = 0; // when it was made, in seconds since 1970
		sint32 width = 0, height = 0;
		std::vector<uint8> picture; // RGB, row by row; none when both are 0
		// the rest is Save's
		std::vector<PackName> packs;
		std::vector<GraphicPack2::ps5Choice> patches; // the Community Patches that were on, for GraphicPack2::ps5UseChoices
		std::vector<std::string> patchesFit;		  // what of them must be the same (GraphicPack2::ps5DescribeActive)
		// from Describe alone
		bool known = false;		// `packs` is right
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

	// What identifies this build, said once at the start: a state is offered only to the build that made it. (Loading also
	// compares where each library function is; which of them there are is known only while a game runs.)
	void SetBuild(std::string_view identity);

	std::optional<Info> Describe(const fs::path& file);

	std::string Delete(const fs::path& file); // and what only it needed. Empty: done
	uint64 SpaceOf(const fs::path& folder);	  // all the states of a folder together

	// The running title has other Community Patches than the state: Load refuses it until the title was started with the state's.
	bool OtherPatches(const Info& info);

	// The next title stops where its own code would begin, paused, and waits there for Load.
	void HoldNextTitle(bool hold = true); // false: not any more
	bool TitleWaits();
	void TitleStarted(); // coreinit_start, at its end
} // namespace SaveState
