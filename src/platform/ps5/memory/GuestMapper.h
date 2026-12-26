// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - address space and memory for Cemu's MemMapper (util/MemMapper/MemMapper.h) and the fibers' stacks.
//
// Only ps5platform/shm.h, exec.h and heap.h are under it, so ps5/tests/mapper_test.cpp runs the same code on the PC, on
// ps5/tests/mock_platform.cpp.
//
// Reservations. The console gives a range near where it is asked to, but some places must stay free: the two windows
// whose addresses the GPU shares ([8, 12) and [256, 512) GiB), and the platform heap's range. From 1 TiB on nothing is
// granted (PS5_PayloadSDK, platform/docs/PROBE.md). So a range is asked for at the lowest place from 64 GiB on that is free
// as far as is known here, and one that ends up in a wrong place is given back. A place that was asked for and not given is
// held by somebody else; it is passed over from then on, until nothing else is left. What is released is used again: a game
// can make threads, and Cemu their stacks, for as long as it likes.
//
// Pages. Direct memory comes in units of 64 KiB, Cemu commits and decommits 16 KiB pages, and a decommit that covers a unit
// in part leaves the platform layer's idea of the protection on all of it. What each page should be is therefore kept
// here, and put right after such a decommit: no access to the page that went, and its neighbours as they were.
//
// Whole blocks of 2 MiB that are decommitted stay mapped, for the next game: they are cleared when they are committed again.
//
// Executable memory is ps5_exec_allocate's, near the title's code; mmap gives none.
#pragma once

#include <cstddef>
#include <cstdint>

namespace ps5::memory
{
	enum : int // as ps5platform/shm.h's PS5_SHM_READ, PS5_SHM_WRITE and PS5_SHM_EXEC
	{
		kRead = 1,
		kWrite = 2,
		kExec = 4,
	};

	constexpr size_t kPage = 16 * 1024;
	constexpr size_t kUnit = 64 * 1024;
	constexpr size_t kBlock = 2 * 1024 * 1024; // what the layer takes in one piece when it is committed at once

	// Whether a range may be there: from 64 GiB to 1 TiB, outside the GPU's windows.
	bool IsCpuPlace(uintptr_t start, size_t size);

	// What is said goes to log (null: nowhere, which is the default).
	using LogFn = void (*)(const char* format, ...);
	void SetLog(LogFn log);

	// hint: tried first when it is a good place. log: whether a success is worth a line (a fiber's stack isn't).
	void* Reserve(void* hint, size_t size, bool log = true);
	bool Release(void* base, size_t size);
	// Pages of a reservation: Commit takes every page the bytes touch, Decommit those that lie in them whole.
	bool Commit(void* address, size_t size, int protection);
	bool Decommit(void* address, size_t size);

	// Memory that belongs to no reservation: executable with kExec, else a committed range of its own.
	void* AllocateStandalone(size_t size, int protection);
	bool FreeStandalone(void* base, size_t size);

	struct Stats
	{
		uint64_t reservations, reservedBytes;
		uint64_t committedBytes; // of all reservations, in pages
		uint64_t commits, decommits;
		uint64_t execRegions, execBytes;
		uint64_t placementsRefused; // given somewhere wrong, and given back
		uint64_t placementsMoved;	// given somewhere else than asked, and kept
		uint64_t heldSpaces;		// places somebody else holds, as far as is known
	};
	Stats GetStats();
	uint64_t CommittedBytesIn(const void* base, size_t size); // 0 when it isn't inside one reservation
	void ForgetHeldSpaces();								  // asks for them again from now on
	void LogMap();											  // a line for each reservation, and one for the sums
}
