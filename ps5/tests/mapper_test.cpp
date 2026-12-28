// Cemu-PS5 - GuestMapper (src/platform/ps5/memory) on the PC, against mock_platform.cpp.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// What Cemu does with its MemMapper, in the order it does it: the 4 GiB of guest memory reserved
// and MEM1 and MEM2 committed in it (MMU.cpp), the recompiler's 512 MiB jump table reserved and
// committed in blocks (PPCRecompiler.cpp), small ranges committed and given back
// (coreinit_MemoryMapping), and executable memory for the recompiler's code (BackendX64). What
// is checked: every range is outside the GPU windows, and one the layer puts in a window is
// given back and placed again; committed pages read and write as asked, decommitted ones have no
// access and come back zero; a decommit that covers part of a 64 KiB unit leaves the unit's other
// pages as they were; executable memory runs; the counts add up.
// Then the bug hunt's cases (round 1), on a mock that places ranges as the layer does (a hint
// whose space is taken is refused, and the range goes into the view area from 16 GiB):
//   - 40,000 fiber stacks reserved and given back one after another, and the jump table at 100
//     boots: the space given back is used again (it ran out after about 29.5k before);
//   - the platform heap's 16 GiB at PS5_HEAP_HINT, held: nothing is placed in it, and ranges go
//     on past it;
//   - a range right after guest memory held by someone else: the next reservation is placed
//     after it, never retried below 64 GiB (it climbed 1 GiB a try from 16 GiB before);
//   - a commit the layer fails part of the way is rolled back; a decommit it fails part of the
//     way leaves the table saying what is committed.
// Round 2: 64 MiB held right after guest memory, on both of the mock's models (a taken hint refused
// and placed elsewhere, or moved up past what is there, PROBE.md): the skip doubles at each miss.
// Round 3: a range the layer places a range or more above the hint does not mark the space between
// as held (only a move up by less than the range's size does).
// Built without the address sanitizer: its shadow memory covers the 64 GiB the console's ranges
// start at.
#include "host_check.h"
#include "memory/GuestMapper.h"
#include "mock_platform.h"

#include <ps5platform/heap.h>

#include <cstdarg>
#include <cstring>
#include <sys/mman.h>
#include <vector>

using namespace ps5::memory;

namespace
{
	constexpr size_t kGuestMemory = 0x100000000ull + 0x10000 + kPage; // MMU.cpp memory_init: 4 GiB and Cemu's guard space
	constexpr uintptr_t kAfterGuest = 0x1000000000ull + (kGuestMemory + kUnit - 1) / kUnit * kUnit;

	bool s_verbose = true;
	void Log(const char* format, ...)
	{
		if (!s_verbose)
			return;
		va_list args;
		va_start(args, format);
		std::printf("  ");
		std::vprintf(format, args);
		std::printf("\n");
		va_end(args);
	}

	// UBSan's function check reads a signature word before the function: generated code has none.
#if defined(__clang__)
	__attribute__((no_sanitize("function")))
#endif
	int CallCode(const void* code)
	{
		return reinterpret_cast<int (*)()>(const_cast<void*>(code))();
	}

	bool AllZero(const uint8_t* p, size_t n)
	{
		for (size_t i = 0; i < n; i++)
			if (p[i])
				return false;
		return true;
	}

	void CasePlaces()
	{
		CHECK(!IsCpuPlace(0x200000000ull, 0x10000), "the low GPU window");
		CHECK(!IsCpuPlace(0x2f0000000ull, 0x20000000), "crossing into the low GPU window's end");
		CHECK(!IsCpuPlace(0x3f00000000ull, 0x200000000ull), "crossing into the high GPU window");
		CHECK(!IsCpuPlace(0x7ff0000000ull, 0x10000), "inside the high GPU window");
		CHECK(!IsCpuPlace(0x10000000000ull, 0x10000), "at 1 TiB");
		CHECK(!IsCpuPlace(0x1000000ull, 0x10000), "low memory");
		CHECK(IsCpuPlace(0x1000000000ull, 0x100000000ull), "64 GiB");
		CHECK(IsCpuPlace(0x8000000000ull, 0x100000000ull), "after the high window");
	}

	uint8_t* s_guest;

	void CaseGuestMemory()
	{
		// MMU.cpp memory_init: 4 GiB, no base asked for.
		s_guest = (uint8_t*)Reserve(nullptr, kGuestMemory);
		CHECK(s_guest != nullptr, "the 4 GiB reservation");
		if (!s_guest)
			return;
		CHECK(IsCpuPlace((uintptr_t)s_guest, 0x100000000ull), "guest memory at %p", (void*)s_guest);
		CHECK(!CanRead(s_guest) && !CanRead(s_guest + 0xF4000000), "reserved memory has no access");

		// MEM2 (1 GiB at 0x10000000) and MEM1 (32 MiB at 0xF4000000), read-write.
		CHECK(Commit(s_guest + 0x10000000, 0x40000000, kRead | kWrite), "MEM2 committed");
		CHECK(Commit(s_guest + 0xF4000000, 0x2000000, kRead | kWrite), "MEM1 committed");
		CHECK(CanWrite(s_guest + 0x10000000) && CanWrite(s_guest + 0x4FFFFFFF), "MEM2's first and last byte");
		CHECK(CanWrite(s_guest + 0xF4000000) && CanWrite(s_guest + 0xF5FFFFFF), "MEM1's first and last byte");
		CHECK(!CanRead(s_guest + 0x0FFFFFFF) && !CanRead(s_guest + 0x50000000), "around MEM2 no access");
		CHECK(AllZero(s_guest + 0x10000000, 4096) && AllZero(s_guest + 0x4FFFF000, 4096), "MEM2 starts zero");
		const Stats stats = GetStats();
		CHECK(stats.committedBytes == 0x40000000ull + 0x2000000ull, "committed %llu", (unsigned long long)stats.committedBytes);

		// Given back at a title's end (memory_unmapForCurrentTitle) and committed again: zero.
		std::memset(s_guest + 0xF4000000, 0x5a, 0x10000);
		CHECK(Decommit(s_guest + 0xF4000000, 0x2000000), "MEM1 given back");
		CHECK(CanWrite(s_guest + 0xF4000000), "MEM1's blocks stay mapped");
		CHECK(GetStats().committedBytes == 0x40000000ull, "but are not committed");
		CHECK(Decommit(s_guest + 0xF4000000, 0x2000000) && GetStats().committedBytes == 0x40000000ull, "given back twice");
		const auto calls = mock_counts();
		CHECK(Commit(s_guest + 0xF4000000, 0x2000000, kRead | kWrite), "MEM1 again");
		CHECK(mock_counts().commits == calls.commits && mock_counts().decommits == calls.decommits, "without a call of the layer");
		CHECK(AllZero(s_guest + 0xF4000000, 0x10000), "MEM1 zero again");
		CHECK(GetStats().committedBytes == 0x40000000ull + 0x2000000ull, "and committed");

		// Kept blocks of which the next commit wants a part, or another protection.
		uint8_t* const mem1 = s_guest + 0xF4000000;
		std::memset(mem1, 0x5a, 0x2000000);
		CHECK(Decommit(mem1, 0x2000000), "MEM1 given back again");
		CHECK(Commit(mem1 + 0x4000, 0x4000, kRead | kWrite), "one page of a kept block");
		CHECK(!CanRead(mem1) && CanWrite(mem1 + 0x4000) && !CanRead(mem1 + 0x8000) && !CanRead(mem1 + kBlock - 1), "only that page has access");
		CHECK(AllZero(mem1 + 0x4000, 0x4000), "and is zero");
		CHECK(Commit(mem1 + kBlock, kBlock, kRead), "a kept block, read-only");
		CHECK(CanRead(mem1 + kBlock) && !CanWrite(mem1 + kBlock) && !CanWrite(mem1 + 2 * kBlock - 1) && AllZero(mem1 + kBlock, kBlock), "is read-only and zero");
		CHECK(Commit(mem1, 0x2000000, kRead | kWrite), "all of MEM1");
		CHECK(CanWrite(mem1) && CanWrite(mem1 + kBlock) && CanWrite(mem1 + 0x1FFFFFF) && AllZero(mem1, 0x2000000), "is writable and zero");
		CHECK(GetStats().committedBytes == 0x40000000ull + 0x2000000ull, "and counted once");
	}

	void CasePartialUnit()
	{
		if (!s_guest)
			return;
		// Three 16 KiB pages of one 64 KiB unit: read-only, read-write, read-write.
		uint8_t* unit = s_guest + 0x60000000;
		CHECK(Commit(unit, 0x4000, kRead | kWrite), "page 0");
		std::memset(unit, 0x11, 0x4000);
		CHECK(Commit(unit, 0x4000, kRead), "page 0 read-only");
		CHECK(Commit(unit + 0x4000, 0x8000, kRead | kWrite), "pages 1 and 2");
		std::memset(unit + 0x4000, 0x22, 0x8000);
		CHECK(CanRead(unit) && !CanWrite(unit), "page 0 read-only");
		CHECK(!CanRead(unit + 0xC000), "page 3 never committed");

		CHECK(Decommit(unit + 0x4000, 0x4000), "page 1 given back");
		CHECK(!CanRead(unit + 0x4000), "page 1 has no access (the layer leaves it read-write)");
		CHECK(CanRead(unit) && !CanWrite(unit), "page 0 still read-only");
		CHECK(CanWrite(unit + 0x8000) && unit[0x8000] == 0x22, "page 2 kept");
		CHECK(unit[0] == 0x11, "page 0 kept");
		CHECK(Commit(unit + 0x4000, 0x4000, kRead | kWrite), "page 1 again");
		CHECK(AllZero(unit + 0x4000, 0x4000), "page 1 zero again");

		// A range that ends inside a page: the page stays committed.
		CHECK(Decommit(unit + 0x8000, 0x2000), "half a page");
		CHECK(CanWrite(unit + 0x8000) && unit[0x8000] == 0x22, "a page partly given back is kept");
	}

	void CaseJumpTable()
	{
		// PPCRecompiler.cpp: sizeof(PPCRecompilerInstanceData_t), the jump table 0x10000000 / 4 * 8.
		const size_t size = 0x20000000;
		uint8_t* table = (uint8_t*)Reserve(nullptr, size);
		CHECK(table != nullptr && IsCpuPlace((uintptr_t)table, size), "the jump table at %p", (void*)table);
		if (!table)
			return;
		if (s_guest)
			CHECK(table >= s_guest + 0x100000000ull || table + size <= s_guest, "apart from guest memory");
		for (size_t block = 0; block < 64; block++)
			CHECK(Commit(table + block * 0x80000, 0x80000, kRead | kWrite), "block %zu", block);
		CHECK(CanWrite(table) && CanWrite(table + 64 * 0x80000 - 1) && !CanRead(table + 64 * 0x80000), "the blocks");
		CHECK(Release(table, size), "released");
	}

	void CaseRefusedPlace()
	{
		// The layer puts the range in the low GPU window: given back and placed again.
		const uint64_t before = GetStats().placementsRefused;
		mock_place_next(0x200000000ull);
		void* range = Reserve(nullptr, 0x1000000);
		CHECK(range && IsCpuPlace((uintptr_t)range, 0x1000000), "placed again at %p", range);
		CHECK(GetStats().placementsRefused == before + 1, "one placement given back");
		if (range)
			Release(range, 0x1000000);
		// And in the high one.
		mock_place_next(0x4000000000ull);
		range = Reserve(nullptr, 0x1000000);
		CHECK(range && IsCpuPlace((uintptr_t)range, 0x1000000), "placed again at %p", range);
		if (range)
			Release(range, 0x1000000);
	}

	void CaseExecutable()
	{
		// BackendX64: P_RWX, no reservation.
		uint8_t* code = (uint8_t*)AllocateStandalone(0x10000, kRead | kWrite | kExec);
		CHECK(code != nullptr, "executable memory");
		if (!code)
			return;
		const uint8_t body[] = {0xB8, 42, 0, 0, 0, 0xC3}; // mov eax, 42; ret
		std::memcpy(code, body, sizeof(body));
		const int answer = CallCode(code);
		CHECK(answer == 42, "the code ran: %d", answer);
		CHECK(GetStats().execRegions == 1, "one region");
		CHECK(FreeStandalone(code, 0x10000), "freed");
		CHECK(GetStats().execRegions == 0, "none");

		uint8_t* plain = (uint8_t*)AllocateStandalone(0x30000, kRead | kWrite);
		CHECK(plain && IsCpuPlace((uintptr_t)plain, 0x30000) && CanWrite(plain + 0x2FFFF), "read-write memory of its own");
		if (plain)
			CHECK(FreeStandalone(plain, 0x30000), "freed");
		CHECK(!FreeStandalone((void*)0x1234000, 0x1000), "an address it did not hand out");
	}

	void CaseRelease()
	{
		if (!s_guest)
			return;
		LogMap();
		CHECK(Release(s_guest, kGuestMemory), "guest memory released");
		const Stats stats = GetStats();
		CHECK(stats.reservations == 0 && stats.reservedBytes == 0 && stats.committedBytes == 0,
			  "nothing left: %llu ranges, %llu bytes, %llu committed", (unsigned long long)stats.reservations,
			  (unsigned long long)stats.reservedBytes, (unsigned long long)stats.committedBytes);
		const MockCounts counts = mock_counts();
		std::printf("  the layer: %llu reservations, %llu commits, %llu decommits, %llu units backed, %llu given back\n",
					(unsigned long long)counts.reserves, (unsigned long long)counts.commits,
					(unsigned long long)counts.decommits, (unsigned long long)counts.units_backed,
					(unsigned long long)counts.units_released);
	}
	// ---- bug hunt round 1 -----------------------------------------------------------------------
	constexpr size_t kFiberStack = 0x10000 + 0x200000; // FiberPS5.cpp: the guard unit and 2 MiB

	bool OutsideHeap(uintptr_t start, size_t size)
	{
		return start + size <= (uintptr_t)PS5_HEAP_HINT || start >= (uintptr_t)PS5_HEAP_HINT + PS5_HEAP_RANGE;
	}

	void CaseReuse()
	{
		s_verbose = false;
		void* first = nullptr;
		long failed = -1, moved = 0;
		for (long i = 0; i < 40000; i++)
		{
			void* p = Reserve(nullptr, kFiberStack, false);
			if (!p)
			{
				failed = i;
				break;
			}
			if (!first)
				first = p;
			moved += p != first;
			Release(p, kFiberStack);
		}
		CHECK(failed < 0, "a fiber stack refused at guest thread %ld", failed);
		CHECK(moved == 0, "%ld stacks placed elsewhere than the space given back", moved);
		// The jump table at each boot.
		void* table = nullptr;
		long tableMoved = 0;
		for (int boot = 0; boot < 100; boot++)
		{
			void* t = Reserve(nullptr, 0x20000000, false);
			CHECK(t != nullptr, "the jump table at boot %d", boot);
			if (!t)
				break;
			if (!table)
				table = t;
			tableMoved += t != table;
			Release(t, 0x20000000);
		}
		CHECK(tableMoved == 0, "the jump table moved %ld times in 100 boots", tableMoved);
		CHECK(GetStats().reservations == 0, "nothing left");
		s_verbose = true;
	}

	void CaseHeap()
	{
		// The platform heap holds its 16 GiB at PS5_HEAP_HINT (128 GiB) and says so.
		void* heap = mmap((void*)PS5_HEAP_HINT, PS5_HEAP_RANGE, PROT_NONE,
						  MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
		CHECK(heap == (void*)PS5_HEAP_HINT, "the heap's range held for the test at %p", heap);
		mock_heap_range(PS5_HEAP_HINT, PS5_HEAP_RANGE);
		s_verbose = false;
		const uint64_t refusedBefore = GetStats().placementsRefused;
		void* guest = Reserve(nullptr, kGuestMemory);
		void* table = Reserve(nullptr, 0x20000000);
		CHECK(guest && table, "guest memory and the jump table");
		// Space up to 100 stacks short of the heap, then 300 stacks: they go on past the heap.
		const uintptr_t fillFrom = (uintptr_t)table + 0x20000000;
		const size_t fill = (PS5_HEAP_HINT - fillFrom - 100 * kFiberStack) & ~(size_t)0xFFFF;
		void* filler = Reserve(nullptr, fill, false);
		CHECK(filler == (void*)fillFrom, "a range filling up to the heap at %p", filler);
		std::vector<void*> stacks;
		long inHeap = 0, bad = 0;
		for (int i = 0; i < 300; i++)
		{
			void* p = Reserve(nullptr, kFiberStack, false);
			if (!p)
			{
				bad++;
				break;
			}
			inHeap += !OutsideHeap((uintptr_t)p, kFiberStack);
			bad += !IsCpuPlace((uintptr_t)p, kFiberStack);
			stacks.push_back(p);
		}
		CHECK(stacks.size() == 300 && bad == 0, "300 stacks placed (%zu, %ld bad)", stacks.size(), bad);
		CHECK(inHeap == 0, "%ld stacks in the heap's range", inHeap);
		CHECK(!stacks.empty() && (uintptr_t)stacks.back() >= PS5_HEAP_HINT + PS5_HEAP_RANGE, "the last stack past the heap at %p",
			  stacks.empty() ? nullptr : stacks.back());
		CHECK(GetStats().placementsRefused == refusedBefore, "no placement given back here (%llu)",
			  (unsigned long long)(GetStats().placementsRefused - refusedBefore));
		for (void* p : stacks)
			Release(p, kFiberStack);
		Release(filler, fill);
		Release(table, 0x20000000);
		Release(guest, kGuestMemory);
		munmap(heap, PS5_HEAP_RANGE);
		CHECK(GetStats().reservations == 0, "nothing left");
		s_verbose = true;
	}

	void CaseHeldAfterGuest()
	{
		// Something else holds the 64 KiB right after guest memory: the layer refuses the hint and
		// places the range in the view area (16 GiB), which is given back; the next try is after
		// what is held, not 1 GiB a try up from 16 GiB. (CaseRefusedPlace's places were marked
		// held: the mock put them in a window whatever the hint.)
		ForgetHeldSpaces();
		void* guest = Reserve(nullptr, kGuestMemory);
		CHECK(guest == (void*)0x1000000000ull, "guest memory at 64 GiB: %p", guest);
		void* other = mmap((void*)kAfterGuest, 0x10000, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE,
						   -1, 0);
		CHECK(other == (void*)kAfterGuest, "the other mapping at %p", other);
		const uint64_t refusedBefore = GetStats().placementsRefused;
		void* p = Reserve(nullptr, kFiberStack, false);
		CHECK(p && IsCpuPlace((uintptr_t)p, kFiberStack), "placed at %p", p);
		// The space asked for is marked held whole (the layer does not say how much is held).
		CHECK((uintptr_t)p >= kAfterGuest + 0x10000 && (uintptr_t)p <= kAfterGuest + kFiberStack, "just after what is held: %p", p);
		CHECK(GetStats().placementsRefused == refusedBefore + 1, "one placement given back");
		void* q = Reserve(nullptr, kFiberStack, false);
		CHECK(q && IsCpuPlace((uintptr_t)q, kFiberStack), "the next at %p", q);
		CHECK(GetStats().placementsRefused == refusedBefore + 1, "the held space is not asked for again");
		// A large range whose hint is held: placed after the space marked held.
		void* big = Reserve(nullptr, 0x100000000ull);
		CHECK(big && IsCpuPlace((uintptr_t)big, 0x100000000ull), "4 GiB more at %p", big);
		Release(big, 0x100000000ull);
		Release(q, kFiberStack);
		Release(p, kFiberStack);
		munmap(other, 0x10000);
		// The space is free again: a range the layer places there is taken, and the mark forgotten.
		void* again = Reserve((void*)kAfterGuest, kFiberStack, false);
		CHECK(again && IsCpuPlace((uintptr_t)again, kFiberStack), "after the other mapping went: %p", again);
		Release(again, kFiberStack);
		Release(guest, kGuestMemory);
		CHECK(GetStats().reservations == 0, "nothing left");
	}

	// Round 2: a larger range held by someone else right after guest memory (64 MiB, 30 fiber stacks'
	// worth): the skip over it doubles at each miss, so the reservation is placed in a few tries
	// (it gave up after 16 tries of one stack each before). With each of the mock's models.
	void CaseLargeHeld(MockHints model, const char* name)
	{
		ForgetHeldSpaces();
		mock_hints(model);
		void* guest = Reserve(nullptr, kGuestMemory);
		CHECK(guest == (void*)0x1000000000ull, "%s: guest memory at 64 GiB: %p", name, guest);
		const size_t held = 64ull << 20;
		void* other = mmap((void*)kAfterGuest, held, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE,
						   -1, 0);
		CHECK(other == (void*)kAfterGuest, "%s: 64 MiB held by another at %p", name, other);
		const uint64_t refusedBefore = GetStats().placementsRefused, movedBefore = GetStats().placementsMoved;
		void* stacks[4] = {};
		for (int i = 0; i < 4; i++)
		{
			stacks[i] = Reserve(nullptr, kFiberStack, false);
			CHECK(stacks[i] && IsCpuPlace((uintptr_t)stacks[i], kFiberStack) && (uintptr_t)stacks[i] >= kAfterGuest + held,
				  "%s: stack %d after what is held: %p", name, i, stacks[i]);
		}
		const uint64_t refused = GetStats().placementsRefused - refusedBefore, moved = GetStats().placementsMoved - movedBefore;
		if (model == MockHints::PlacedElsewhere)
			CHECK(refused >= 1 && refused <= 8 && moved == 0, "%s: %llu placements given back (doubling skips), %llu moved", name,
				  (unsigned long long)refused, (unsigned long long)moved);
		else
			// Moved up by more than a stack: the kernel's place is taken, and the skip doubles (the space
			// below where it went is not marked held whole: bug hunt round 3).
			CHECK(refused == 0 && moved >= 1 && moved <= 4 && stacks[0] == (void*)(kAfterGuest + held),
				  "%s: the first moved up to %p, %llu moved, %llu given back", name, stacks[0], (unsigned long long)moved,
				  (unsigned long long)refused);
		for (void* stack : stacks)
			if (stack)
				Release(stack, kFiberStack);
		munmap(other, held);
		Release(guest, kGuestMemory);
		mock_hints(MockHints::PlacedElsewhere);
		CHECK(GetStats().reservations == 0, "%s: nothing left", name);
	}

	// Round 3: the layer places the range far above the hint (here 4 GiB): the space between is not
	// marked held whole, so the next range goes just after the hint's held space, below that place.
	void CasePlacedFarAbove()
	{
		ForgetHeldSpaces();
		void* guest = Reserve(nullptr, kGuestMemory);
		CHECK(guest == (void*)0x1000000000ull, "far above: guest memory at 64 GiB: %p", guest);
		void* other = mmap((void*)kAfterGuest, 0x10000, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE,
						   -1, 0);
		CHECK(other == (void*)kAfterGuest, "far above: the other mapping at %p", other);
		mock_place_next(0x1200000000ull);
		void* far = Reserve(nullptr, kFiberStack, false);
		CHECK(far == (void*)0x1200000000ull, "far above: the layer's place taken: %p", far);
		void* next = Reserve(nullptr, kFiberStack, false);
		CHECK(next && IsCpuPlace((uintptr_t)next, kFiberStack) && (uintptr_t)next >= kAfterGuest + 0x10000 && (uintptr_t)next < 0x1200000000ull,
			  "far above: the next range between the held space and that place: %p", next);
		Release(next, kFiberStack);
		Release(far, kFiberStack);
		munmap(other, 0x10000);
		Release(guest, kGuestMemory);
		CHECK(GetStats().reservations == 0, "far above: nothing left");
	}

	void CaseFailures()
	{
		uint8_t* range = (uint8_t*)Reserve(nullptr, 0x100000, false);
		CHECK(range != nullptr, "a 1 MiB range");
		if (!range)
			return;
		CHECK(Commit(range, 0x4000, kRead | kWrite), "page 0");
		std::memset(range, 0x33, 0x4000);
		const uint64_t committed = GetStats().committedBytes;
		// The layer backs units 1 and 2 newly, then fails on unit 3.
		mock_fail_commit_after(2);
		CHECK(!Commit(range, 0x80000, kRead | kWrite | kExec), "the commit fails");
		CHECK(GetStats().committedBytes == committed, "the table counts what it did before");
		CHECK(CanWrite(range) && range[0] == 0x33, "page 0 kept, read-write");
		CHECK(!CanRead(range + 0x4000), "page 1 (never committed) has no access");
		CHECK(!CanRead(range + 0x10000) && !CanRead(range + 0x20000), "units 1 and 2 given back");
		CHECK(Commit(range, 0x80000, kRead | kWrite), "the commit again");
		CHECK(AllZero(range + 0x10000, 0x20000), "units 1 and 2 zero");
		CHECK(range[0] == 0x33, "page 0 kept");

		// Whole blocks of 2 MiB are kept; the units at both ends go back.
		{
			uint8_t* const blocks = static_cast<uint8_t*>(Reserve(nullptr, 4 * kBlock));
			uint8_t* const first = reinterpret_cast<uint8_t*>((reinterpret_cast<uintptr_t>(blocks) + kBlock - 1) / kBlock * kBlock);
			CHECK(Commit(first + kUnit, 2 * kBlock, kRead | kWrite), "two blocks' size, a unit off");
			const auto calls = mock_counts().decommits;
			CHECK(Decommit(first + kUnit, 2 * kBlock), "decommitted");
			CHECK(mock_counts().decommits - calls == 31 + 1, "units at both ends alone: %lld calls",
				  (long long)(mock_counts().decommits - calls));
			CHECK(!CanRead(first + kUnit) && CanWrite(first + kBlock) && !CanRead(first + 2 * kBlock), "all but the block gone");
			CHECK(Release(blocks, 4 * kBlock), "released");
		}

		// The layer fails the second unit of a decommit: the table keeps it committed.
		std::memset(range + 0x10000, 0x44, 0x10000);
		const uint64_t before = GetStats().committedBytes;
		mock_fail_decommit_after(1);
		CHECK(!Decommit(range, 0x30000), "the decommit fails");
		CHECK(GetStats().committedBytes == before - 0x20000, "two units given back, one kept: %llu",
			  (unsigned long long)(before - GetStats().committedBytes));
		CHECK(!CanRead(range) && !CanRead(range + 0x20000), "units 0 and 2 given back");
		CHECK(CanWrite(range + 0x10000) && range[0x10000] == 0x44, "unit 1 still committed, as the table says");
		CHECK(Decommit(range + 0x10000, 0x10000), "unit 1 given back after");
		CHECK(Release(range, 0x100000), "released");
		CHECK(GetStats().reservations == 0 && GetStats().committedBytes == 0, "nothing left");
	}

	// Firmware 14: the program and the system's modules lie somewhere else at each start. Guest memory, the jump
	// table and the fibers' stacks find their places around them, wherever that is.
	void CaseRandomPrograms(MockHints model, const char* name)
	{
		mock_heap_range(0, 0);
		mock_hints(model);
		s_verbose = false;
		uint64_t seed = 14;
		const auto random = [&seed](uint64_t below) {
			seed = seed * 6364136223846793005ull + 1442695040888963407ull;
			return (seed >> 24) % below;
		};
		long failed = 0, wrong = 0, held = 0;
		constexpr int kStarts = 300;
		for (int start = 0; start < kStarts; ++start)
		{
			ForgetHeldSpaces();
			std::vector<std::pair<void*, size_t>> others;
			const auto hold = [&](uintptr_t from, uint64_t span, size_t size) {
				void* const at = mmap((void*)(from + random(span / kPage) * kPage), size, PROT_NONE,
									  MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
				if (at != MAP_FAILED)
					others.push_back({at, size});
			};
			if (start == 0) // where a console on 14.09 had the program
				hold(0x3056964000ull, kPage, 160ull << 20);
			else
				hold(0x1000000000ull, 0x3000000000ull, 160ull << 20); // anywhere from 64 to 256 GiB
			for (int module = 0; module < 6; ++module)
				hold(0x1000000000ull, start % 2 ? 0x200000000ull : 0x3000000000ull, 64 * kPage); // each second time close together
			held += (long)others.size();

			std::vector<std::pair<void*, size_t>> made;
			const auto reserve = [&](size_t size) {
				void* const at = Reserve(nullptr, size, false);
				failed += at == nullptr;
				if (!at)
					return;
				wrong += !IsCpuPlace((uintptr_t)at, size);
				for (const auto& [other, bytes] : others)
					wrong += (uintptr_t)at < (uintptr_t)other + bytes && (uintptr_t)other < (uintptr_t)at + size;
				made.push_back({at, size});
			};
			reserve(kGuestMemory);
			reserve(0x20000000);
			for (int stack = 0; stack < 20; ++stack)
				reserve(kFiberStack);
			for (const auto& [at, size] : made)
				Release(at, size);
			for (const auto& [at, size] : others)
				munmap(at, size);
		}
		ForgetHeldSpaces();
		mock_hints(MockHints::PlacedElsewhere);
		s_verbose = true;
		CHECK(failed == 0 && wrong == 0, "%s: %d starts with the program and modules at random (%ld in the way): %ld not placed, %ld wrong", name,
			  kStarts, held, failed, wrong);
		CHECK(GetStats().reservations == 0, "%s: nothing left", name);
	}
}

int main()
{
	SetLog(Log);
	CasePlaces();
	CaseGuestMemory();
	CasePartialUnit();
	CaseJumpTable();
	CaseRefusedPlace();
	CaseExecutable();
	CaseRelease();
	CaseReuse();
	CaseHeldAfterGuest();
	CaseLargeHeld(MockHints::PlacedElsewhere, "large held, placed elsewhere");
	CaseLargeHeld(MockHints::MovedUp, "large held, moved up");
	CasePlacedFarAbove();
	CaseHeap();
	CaseFailures();
	CaseRandomPrograms(MockHints::PlacedElsewhere, "random addresses, placed elsewhere");
	CaseRandomPrograms(MockHints::MovedUp, "random addresses, moved up");
	return CheckSummary("mapper");
}
