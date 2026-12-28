// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - address space and memory for Cemu's MemMapper and the fibers' stacks. See GuestMapper.h.

#include "memory/GuestMapper.h"

#include <ps5platform/exec.h>
#include <ps5platform/heap.h>
#include <ps5platform/kernel.h>
#include <ps5platform/shm.h>

#include <algorithm>
#include <cstring>
#include <iterator>
#include <map>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace ps5::memory
{
	namespace
	{
		constexpr uintptr_t GiB = uintptr_t{1} << 30;

		uintptr_t Down(uintptr_t value, size_t step) { return value / step * step; }
		uintptr_t Up(uintptr_t value, size_t step) { return Down(value + step - 1, step); }

		struct Span
		{
			uintptr_t begin = 0, end = 0;
			bool Touches(uintptr_t at, size_t size) const { return at < end && begin < at + size; }
		};
		constexpr Span kRanges{64 * GiB, 1024 * GiB}; // where reservations go
		constexpr Span kGpuWindows[] = {{8 * GiB, 12 * GiB}, {256 * GiB, 512 * GiB}};

		// A 64 KiB unit of a reservation: four bits for each of its pages.
		struct Unit
		{
			static constexpr unsigned kPages = kUnit / kPage;
			static constexpr unsigned kThere = 8; // committed; the other three bits are its protection
			uint16_t bits = 0;
			bool backed = false; // the layer has memory in it, if only for a page that has since been decommitted
			bool kept = false;	 // of a block of 2 MiB that was decommitted whole: readable and writable, for the next commit

			unsigned Page(unsigned page) const { return bits >> page * 4 & 15; }
			void SetPage(unsigned page, unsigned state) { bits = static_cast<uint16_t>((bits & ~(15u << page * 4)) | state << page * 4); }
		};

		struct Reservation
		{
			uintptr_t base = 0;
			size_t size = 0;
			uint64_t committedPages = 0;
			std::vector<Unit> units;

			uintptr_t End() const { return base + size; }

			// Calls each(unit, its address, first page, page after the last) for the units [begin, end) touches.
			template<typename Each>
			void ForUnits(uintptr_t begin, uintptr_t end, Each each)
			{
				for (uintptr_t at = Down(begin, kUnit); at < end; at += kUnit)
				{
					const auto first = static_cast<unsigned>((std::max(at, begin) - at) / kPage);
					const auto last = static_cast<unsigned>((std::min(at + kUnit, end) - at) / kPage);
					each(units[(at - base) / kUnit], at, first, last);
				}
			}
		};

		void Silence(const char*, ...) {}

		// Everything below is under s_mutex.
		std::mutex s_mutex;
		LogFn s_say = Silence;
		std::map<uintptr_t, Reservation> s_reservations; // by their start
		std::vector<Span> s_held;						 // by somebody else, the oldest first
		Span s_heap;									 // the platform heap's range, once it has one
		std::unordered_map<uintptr_t, size_t> s_plain, s_executable; // the standalone ones, with their size
		Stats s_stats{};

		const char* UsedFor(size_t size)
		{
			// Cemu's memory_init reserves a guard space behind the 4 GiB
			return size >= 4 * GiB && size < 4 * GiB + kBlock ? "guest memory" : size >= GiB / 4 ? "recompiler jump table" : "a range";
		}

		// Where the zone ends that must stay free and that the range would touch; 0: it touches none.
		uintptr_t ZoneEnd(uintptr_t at, size_t size)
		{
			if (s_heap.end == 0) // it gets its range once, and keeps it
			{
				struct ps5_heap_stats heap{};
				ps5_heap_stats(&heap);
				if (heap.range_bytes != 0)
					s_heap = {static_cast<uintptr_t>(heap.range_base), static_cast<uintptr_t>(heap.range_base + heap.range_bytes)};
			}
			const auto wished = static_cast<uintptr_t>(PS5_HEAP_HINT);
			for (const Span& zone : {kGpuWindows[0], kGpuWindows[1], Span{wished, wished + static_cast<uintptr_t>(PS5_HEAP_RANGE)}, s_heap})
				if (zone.Touches(at, size))
					return zone.end;
			return 0;
		}

		// The same for everything that is in the way: zones, reservations and what others hold.
		uintptr_t ObstacleEnd(uintptr_t at, size_t size)
		{
			if (const uintptr_t end = ZoneEnd(at, size))
				return end;
			const auto after = s_reservations.lower_bound(at + size);
			if (after != s_reservations.begin())
				if (const Reservation& before = std::prev(after)->second; before.End() > at)
					return before.End();
			for (const Span& held : s_held)
				if (held.Touches(at, size))
					return held.end;
			return 0;
		}

		uintptr_t LowestFree(size_t size) // 0: none
		{
			uintptr_t at = kRanges.begin;
			while (at < kRanges.end && size <= kRanges.end - at)
			{
				const uintptr_t end = ObstacleEnd(at, size);
				if (end == 0)
					return at;
				at = Up(end, kUnit);
			}
			return 0;
		}

		void SetHeld(std::vector<Span> held)
		{
			s_held = std::move(held);
			s_stats.heldSpaces = s_held.size();
		}

		void AddHeld(Span span)
		{
			constexpr size_t kMost = 256;
			std::vector<Span> held = std::move(s_held);
			if (held.size() == kMost)
				held.erase(held.begin());
			held.push_back(span);
			SetHeld(std::move(held));
		}

		// The reservation the range lies in; null: none, or not whole.
		Reservation* Around(uintptr_t begin, uintptr_t end)
		{
			const auto after = s_reservations.upper_bound(begin);
			if (after == s_reservations.begin())
				return nullptr;
			Reservation& found = std::prev(after)->second;
			return end <= found.End() ? &found : nullptr;
		}

		// Gives a unit's pages the protection they should have. 0, or the kernel's error.
		int Protect(const Unit& unit, uintptr_t at, unsigned first, unsigned last)
		{
			while (first < last)
			{
				unsigned next = first + 1;
				while (next < last && unit.Page(next) == unit.Page(first))
					++next;
				const int protection = static_cast<int>(unit.Page(first) & (kRead | kWrite | kExec));
				if (const int error = sceKernelMprotect(reinterpret_cast<const void*>(at + first * kPage), (next - first) * kPage, protection))
					return error;
				first = next;
			}
			return 0;
		}

		// A block of 2 MiB that is decommitted whole stays mapped as it is, readable and writable, and the next commit clears
		// it: giving back and taking gigabytes again at each game costs time, and a change of protection may cost the block its
		// large page.
		bool Keep(Reservation& in, uintptr_t at)
		{
			constexpr unsigned kWhole = (Unit::kThere | kRead | kWrite) * 0x1111u;
			Unit* const units = &in.units[(at - in.base) / kUnit];
			if (!std::all_of(units, units + kBlock / kUnit, [](const Unit& unit) { return unit.backed && unit.bits == kWhole; }))
				return false;
			for (Unit* unit = units; unit != units + kBlock / kUnit; ++unit)
			{
				unit->bits = 0;
				unit->kept = true;
			}
			return true;
		}

		// The kept blocks that [begin, end) touches, before it is committed: cleared. One that is not used whole, or not as it
		// is, becomes a block whose pages have no access, like any other that was decommitted. 0, or the kernel's error.
		int TakeKept(Reservation& in, uintptr_t begin, uintptr_t end, int protection)
		{
			for (uintptr_t at = Down(begin, kBlock); at < end; at += kBlock)
			{
				if (at < in.base || at + kBlock > in.End())
					continue;
				Unit* const units = &in.units[(at - in.base) / kUnit];
				if (!units->kept)
					continue;
				std::memset(reinterpret_cast<void*>(at), 0, kBlock);
				if (at < begin || at + kBlock > end || protection != (kRead | kWrite))
					if (const int error = sceKernelMprotect(reinterpret_cast<const void*>(at), kBlock, 0))
						return error;
				for (Unit* unit = units; unit != units + kBlock / kUnit; ++unit)
					unit->kept = false;
			}
			return 0;
		}

		// Commits in the layer, but for the blocks that were kept as they are wanted.
		int CommitInLayer(Reservation& in, uintptr_t begin, uintptr_t end, int protection)
		{
			const auto isKept = [&](uintptr_t at) {
				return at % kBlock == 0 && at + kBlock <= end && protection == (kRead | kWrite) && in.units[(at - in.base) / kUnit].kept;
			};
			std::vector<Span> rest;
			for (uintptr_t at = begin; at < end;)
			{
				if (isKept(at))
				{
					at += kBlock;
					continue;
				}
				const uintptr_t from = at;
				while (at < end && !isKept(at))
					at = std::min(Down(at, kBlock) + kBlock, end);
				rest.push_back({from, at});
			}
			if (const int error = TakeKept(in, begin, end, protection))
				return error;
			for (const Span& span : rest)
				if (const int error = ps5_vrange_commit(reinterpret_cast<void*>(span.begin), span.end - span.begin, protection))
					return error;
			return 0;
		}

		void CountPages(Reservation& in, int64_t pages)
		{
			in.committedPages += static_cast<uint64_t>(pages);
			s_stats.committedBytes += static_cast<uint64_t>(pages * static_cast<int64_t>(kPage));
		}
	}

	bool IsCpuPlace(uintptr_t start, size_t size)
	{
		if (start < kRanges.begin || start >= kRanges.end || size > kRanges.end - start)
			return false;
		return std::none_of(std::begin(kGpuWindows), std::end(kGpuWindows), [&](const Span& window) { return window.Touches(start, size); });
	}

	void SetLog(LogFn log)
	{
		std::lock_guard lock(s_mutex);
		s_say = log ? log : Silence;
	}

	void* Reserve(void* hint, size_t size, bool log)
	{
		constexpr int kTries = 16;
		const size_t bytes = Up(size, kUnit);
		std::lock_guard lock(s_mutex);

		auto want = reinterpret_cast<uintptr_t>(hint);
		if (want % kUnit != 0 || !IsCpuPlace(want, bytes) || ObstacleEnd(want, bytes) != 0)
			want = 0;
		unsigned elsewhere = 0; // times in a row that it was put somewhere else
		for (int tries = 0; tries < kTries; ++tries, want = 0)
		{
			if (want == 0)
				want = LowestFree(bytes);
			if (want == 0 && !s_held.empty())
			{
				SetHeld({}); // some of it may be free by now
				want = LowestFree(bytes);
			}
			if (want == 0)
				break;

			void* given = nullptr;
			if (const int error = ps5_vrange_reserve(bytes, reinterpret_cast<void*>(want), kUnit, &given))
			{
				s_say("memory: reserving %zu MiB for %s at 0x%llx failed (0x%08x)", bytes >> 20, UsedFor(bytes), static_cast<unsigned long long>(want),
					  static_cast<unsigned>(error));
				return nullptr;
			}
			const auto at = reinterpret_cast<uintptr_t>(given);
			if (at != want)
			{
				// Something is in the way at `want`. The kernel moves a range up to the first place it fits: when that is
				// less than its own size away, everything below it is taken. Otherwise nothing tells how much is, and each
				// time in a row this happens twice as much is passed over, or one large range would use up every try.
				const bool next = at > want && at - want < bytes;
				AddHeld({want, next ? at : want + (static_cast<uintptr_t>(bytes) << std::min(elsewhere, 24u))});
				++elsewhere;
			}
			if (!IsCpuPlace(at, bytes) || ZoneEnd(at, bytes) != 0)
			{
				ps5_vrange_release(given, bytes);
				++s_stats.placementsRefused;
				s_say("memory: %zu MiB placed at 0x%llx (asked at 0x%llx), in a GPU window, the heap or outside the CPU's place: given back",
					  bytes >> 20, static_cast<unsigned long long>(at), static_cast<unsigned long long>(want));
				continue;
			}

			s_stats.placementsMoved += at != want;
			std::vector<Span> held = s_held; // what was thought to be held here is not
			std::erase_if(held, [&](const Span& span) { return span.Touches(at, bytes); });
			SetHeld(std::move(held));
			Reservation made;
			made.base = at;
			made.size = bytes;
			made.units.resize(bytes / kUnit);
			s_reservations.insert_or_assign(at, std::move(made));
			++s_stats.reservations;
			s_stats.reservedBytes += bytes;
			if (log)
			{
				const bool large = bytes >> 20 != 0;
				s_say("memory: reserved %zu %s for %s at 0x%llx-0x%llx (outside the GPU windows)", large ? bytes >> 20 : bytes >> 10,
					  large ? "MiB" : "KiB", UsedFor(bytes), static_cast<unsigned long long>(at), static_cast<unsigned long long>(at + bytes));
			}
			return given;
		}
		s_say("memory: no place outside the GPU windows for %zu MiB (%llu reservations live, %zu spaces held by others)", bytes >> 20,
			  static_cast<unsigned long long>(s_stats.reservations), s_held.size());
		return nullptr;
	}

	bool Release(void* base, size_t)
	{
		std::lock_guard lock(s_mutex);
		const auto found = s_reservations.find(reinterpret_cast<uintptr_t>(base));
		if (found == s_reservations.end())
			return false;
		const size_t size = found->second.size;
		CountPages(found->second, -static_cast<int64_t>(found->second.committedPages));
		s_reservations.erase(found);
		--s_stats.reservations;
		s_stats.reservedBytes -= size;
		return ps5_vrange_release(base, size) == 0;
	}

	bool Commit(void* address, size_t size, int protection)
	{
		if (!address || size == 0)
			return false;
		const uintptr_t begin = Down(reinterpret_cast<uintptr_t>(address), kPage);
		const uintptr_t end = Up(reinterpret_cast<uintptr_t>(address) + size, kPage);
		protection &= kRead | kWrite | kExec;

		std::lock_guard lock(s_mutex);
		Reservation* const in = Around(begin, end);
		if (!in)
		{
			s_say("memory: commit of %zu KiB at %p outside every reservation", size >> 10, address);
			return false;
		}
		if (const int error = CommitInLayer(*in, begin, end, protection))
		{
			// It may have come part of the way. Units that had nothing before go back; the others get their pages' protection again.
			bool whole = true;
			in->ForUnits(begin, end, [&](Unit& unit, uintptr_t at, unsigned first, unsigned last) {
				whole &= (unit.backed ? Protect(unit, at, first, last) : ps5_vrange_decommit(reinterpret_cast<void*>(at), kUnit)) == 0;
			});
			s_say("memory: committing %zu KiB at %p failed (0x%08x); rolled back%s", size >> 10, address, static_cast<unsigned>(error), whole ? "" : " in part");
			return false;
		}
		int64_t added = 0;
		in->ForUnits(begin, end, [&](Unit& unit, uintptr_t, unsigned first, unsigned last) {
			unit.backed = true;
			for (unsigned page = first; page < last; ++page)
			{
				added += (unit.Page(page) & Unit::kThere) == 0;
				unit.SetPage(page, Unit::kThere | static_cast<unsigned>(protection));
			}
		});
		CountPages(*in, added);
		++s_stats.commits;
		return true;
	}

	bool Decommit(void* address, size_t size)
	{
		if (!address || size == 0)
			return false;
		const uintptr_t begin = Up(reinterpret_cast<uintptr_t>(address), kPage);
		const uintptr_t end = Down(reinterpret_cast<uintptr_t>(address) + size, kPage);
		if (begin >= end)
			return true; // no whole page

		std::lock_guard lock(s_mutex);
		Reservation* const in = Around(begin, end);
		if (!in)
			return false;
		// A unit at a time, so that what is kept here stays true when one of them fails.
		int failed = 0, unprotected = 0;
		int64_t gone = 0;
		// But whole blocks of 2 MiB first: they are kept, or the layer gets one back only when it is asked for all of it at once.
		for (uintptr_t at = Up(begin, kBlock); at + kBlock <= end; at += kBlock)
		{
			if (in->units[(at - in->base) / kUnit].kept)
				continue;
			if (Keep(*in, at))
			{
				gone += kBlock / kPage;
				continue;
			}
			if (const int error = ps5_vrange_decommit(reinterpret_cast<void*>(at), kBlock))
			{
				failed = error;
				break;
			}
			in->ForUnits(at, at + kBlock, [&](Unit& unit, uintptr_t, unsigned first, unsigned last) {
				for (unsigned page = first; page < last; ++page)
				{
					gone += (unit.Page(page) & Unit::kThere) != 0;
					unit.SetPage(page, 0);
				}
				unit.backed = false;
			});
		}
		in->ForUnits(begin, end, [&](Unit& unit, uintptr_t at, unsigned first, unsigned last) {
			if (!unit.backed || unit.kept)
				return;
			if (const int error = ps5_vrange_decommit(reinterpret_cast<void*>(at + first * kPage), (last - first) * kPage))
			{
				failed = error;
				return;
			}
			for (unsigned page = first; page < last; ++page)
			{
				gone += (unit.Page(page) & Unit::kThere) != 0;
				unit.SetPage(page, 0);
			}
			if (last - first == Unit::kPages)
				unit.backed = false;
			else if (const int error = Protect(unit, at, first, last))
				unprotected = error;
		});
		CountPages(*in, -gone);
		++s_stats.decommits;
		if (failed == 0 && unprotected == 0)
			return true;
		s_say("memory: decommitting %zu KiB at %p failed (0x%08x, 0x%08x)", size >> 10, address, static_cast<unsigned>(failed), static_cast<unsigned>(unprotected));
		return false;
	}

	void* AllocateStandalone(size_t size, int protection)
	{
		if (size == 0)
			return nullptr;
		if (protection & kExec)
		{
			void* const code = ps5_exec_allocate(size, reinterpret_cast<uintptr_t>(&AllocateStandalone)); // near this function
			std::lock_guard lock(s_mutex);
			if (!code)
			{
				s_say("memory: executable memory of %zu KiB refused by the platform layer", size >> 10);
				return nullptr;
			}
			s_executable[reinterpret_cast<uintptr_t>(code)] = size;
			++s_stats.execRegions;
			s_stats.execBytes += Up(size, kPage);
			return code;
		}
		void* const range = Reserve(nullptr, size, false);
		if (!range)
			return nullptr;
		if (!Commit(range, size, protection))
		{
			Release(range, size);
			return nullptr;
		}
		std::lock_guard lock(s_mutex);
		s_plain[reinterpret_cast<uintptr_t>(range)] = size;
		return range;
	}

	bool FreeStandalone(void* base, size_t)
	{
		std::unique_lock lock(s_mutex);
		if (const auto code = s_executable.extract(reinterpret_cast<uintptr_t>(base)))
		{
			--s_stats.execRegions;
			s_stats.execBytes -= Up(code.mapped(), kPage);
			lock.unlock();
			return ps5_exec_release(base) == 0;
		}
		const auto range = s_plain.extract(reinterpret_cast<uintptr_t>(base));
		lock.unlock();
		return range && Release(base, range.mapped());
	}

	void ForgetHeldSpaces()
	{
		std::lock_guard lock(s_mutex);
		SetHeld({});
	}

	Stats GetStats()
	{
		std::lock_guard lock(s_mutex);
		return s_stats;
	}

	uint64_t CommittedBytesIn(const void* base, size_t size)
	{
		const auto begin = reinterpret_cast<uintptr_t>(base);
		std::lock_guard lock(s_mutex);
		Reservation* const in = Around(begin, begin + size);
		uint64_t pages = 0;
		if (in)
			in->ForUnits(Down(begin, kPage), Up(begin + size, kPage), [&](Unit& unit, uintptr_t, unsigned first, unsigned last) {
				for (unsigned page = first; page < last; ++page)
					pages += (unit.Page(page) & Unit::kThere) != 0;
			});
		return pages * kPage;
	}

	void LogMap()
	{
		std::lock_guard lock(s_mutex);
		for (const auto& [base, in] : s_reservations)
			s_say("memory: range 0x%llx-0x%llx (%zu MiB, %s): %llu MiB committed", static_cast<unsigned long long>(base),
				  static_cast<unsigned long long>(in.End()), in.size >> 20, UsedFor(in.size), static_cast<unsigned long long>(in.committedPages * kPage >> 20));
		s_say("memory: %llu reservations, %llu MiB reserved, %llu MiB committed, %llu executable regions (%llu KiB), %llu placements given back",
			  static_cast<unsigned long long>(s_stats.reservations), static_cast<unsigned long long>(s_stats.reservedBytes >> 20),
			  static_cast<unsigned long long>(s_stats.committedBytes >> 20), static_cast<unsigned long long>(s_stats.execRegions),
			  static_cast<unsigned long long>(s_stats.execBytes >> 10), static_cast<unsigned long long>(s_stats.placementsRefused));
	}
}
