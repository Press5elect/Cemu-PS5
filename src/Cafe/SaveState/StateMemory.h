// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the guest's memory in save states. Most of it is the same in every state of a game, so the states of a
// folder share it: the memory is cut into parts of about 16 KiB where its content says so (a moved part is found again),
// and a part that a pack in the folder has already is only named. What is new goes into one more pack, shared<N>.pack.
// A pack is deleted when no state names it any more.
#pragma once
#include "Cafe/SaveState/SaveState.h"
#include "Cafe/SaveState/StateStream.h"

namespace SaveState
{
	bool WriteAll(const Storage& storage, const std::string& path, int file, uint64& offset, const void* data, uint64 size);
	bool PutInPlace(const Storage& storage, const fs::path& from, const fs::path& to);

	std::vector<std::pair<uint32, uint32>> MemoryRanges(); // address and size of what a state has of the memory

	class MemorySaver
	{
	  public:
		// `others`: the packs of the folder's other states, which stay; `own`: those of the state that is replaced
		MemorySaver(const fs::path& folder, const std::vector<PackName>& others, const std::vector<PackName>& own);
		~MemorySaver();
		void Collect(PS5StateStream& s); // while the title stands still
		uint64 NewBytes() const;		 // the new pack's size, 0: none is needed
		uint64 SharedBytes() const;		 // of the memory: what the packs had
		bool Write(const Storage& storage);
		std::vector<PackName> Packs() const; // after Collect

	  private:
		struct Data;
		std::unique_ptr<Data> d;
	};

	class MemoryLoader
	{
	  public:
		MemoryLoader();
		~MemoryLoader();
		// Everything is read and checked here; the title is not touched. Empty: done, else why not.
		std::string Read(const fs::path& folder, const std::vector<PackName>& packs, std::span<const uint8> part);
		bool Fits() const; // the memory of the title that runs
		void Write();	   // only what is different is written, and code that is different is translated again

	  private:
		struct Data;
		std::unique_ptr<Data> d;
	};
} // namespace SaveState
