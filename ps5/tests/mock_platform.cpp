// Cemu-PS5 - the platform layer's calls on Linux, for the host tests.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// The PS5_PayloadSDK fork's ps5platform/shm.h, exec.h and kernel.h calls the port uses, with the
// rules its src/shm.c keeps, on mmap:
//   - a reservation is address space with no access, at the hint when it is free (the console
//     places ranges at 64 GiB and up; MAP_FIXED_NOREPLACE does the same here);
//   - committing backs whole 64 KiB units: a unit backed newly is zero and its pages outside the
//     range have no access; committing what is backed changes the protection only, and records
//     it as the unit's protection;
//   - decommitting gives back the units wholly inside (zero at their next commit); the part of a
//     unit only partly inside is zeroed and re-protected with the unit's last protection (the
//     layer's behaviour GuestMapper corrects);
//   - executable memory is read, write and execute.
// Placement follows the layer's ps5p_reserve_placed (src/placement.c) and docs/PROBE.md "Virtual
// space": the hint exactly, refused when its space is taken; then the view area from 16 GiB in
// 4 GiB steps up to 1 TiB, skipping the low GPU window. A refused hint is never moved.
// mock_hints(MockHints::MovedUp) follows the kernel's rule instead (PROBE.md: a hint inside space
// already taken is moved upward): the range goes to the first free space above the hint that fits.
// mock_place_next() hands the next reservation a given place (a GPU window, to see it refused);
// mock_heap_range() is what ps5_heap_stats reports; mock_fail_commit_after() makes a commit fail
// after backing that many new units, as the layer stops when direct memory runs out;
// mock_fail_decommit_after() makes the decommit after that many fail.
#include "mock_platform.h"

#include <ps5platform/exec.h>
#include <ps5platform/heap.h>
#include <ps5platform/kernel.h>
#include <ps5platform/shm.h>

#include <cstring>
#include <map>
#include <mutex>
#include <sys/mman.h>

namespace
{
	constexpr uintptr_t kUnit = 0x10000, kPage = 0x4000;
	std::mutex s_lock;
	std::map<uintptr_t, size_t> s_ranges;
	std::map<uintptr_t, int> s_units; // backed unit -> its last protection
	std::map<uintptr_t, size_t> s_exec;
	uintptr_t s_place_next;
	MockHints s_hints = MockHints::PlacedElsewhere;
	uintptr_t s_heap_base;
	size_t s_heap_bytes;
	long s_commit_units_left = -1;
	long s_decommit_calls_left = -1;
	MockCounts s_counts;

	int Prot(int p)
	{
		return (p & PS5_SHM_READ ? PROT_READ : 0) | (p & PS5_SHM_WRITE ? PROT_WRITE : 0) | (p & PS5_SHM_EXEC ? PROT_EXEC : 0);
	}
	uintptr_t RoundUp(uintptr_t v, uintptr_t to)
	{
		return (v + to - 1) & ~(to - 1);
	}
}

void mock_place_next(uintptr_t address)
{
	std::lock_guard lock(s_lock);
	s_place_next = address;
}

void mock_hints(MockHints model)
{
	std::lock_guard lock(s_lock);
	s_hints = model;
}

void mock_heap_range(uintptr_t base, size_t bytes)
{
	std::lock_guard lock(s_lock);
	s_heap_base = base;
	s_heap_bytes = bytes;
}

void mock_fail_commit_after(long units)
{
	std::lock_guard lock(s_lock);
	s_commit_units_left = units;
}

void mock_fail_decommit_after(long calls)
{
	std::lock_guard lock(s_lock);
	s_decommit_calls_left = calls;
}

MockCounts mock_counts()
{
	std::lock_guard lock(s_lock);
	return s_counts;
}

extern "C" {

int ps5_vrange_reserve(size_t bytes, void* hint, size_t alignment, void** base)
{
	std::lock_guard lock(s_lock);
	if (!bytes || !base || (alignment && alignment % kUnit))
		return PS5_SHM_BAD_REQUEST;
	const size_t rounded = RoundUp(bytes, kUnit);
	const uintptr_t asked = s_place_next ? s_place_next : (uintptr_t)hint;
	s_place_next = 0;
	constexpr uintptr_t kViewArea = 0x400000000ull, kStep = 0x100000000ull, kEnd = 0x10000000000ull;
	constexpr uintptr_t kGpuLow = 0x200000000ull, kGpuHigh = 0x300000000ull;
	if (asked && s_hints == MockHints::MovedUp)
	{
		// The first free space at or above the hint (in 64 KiB steps), below 1 TiB.
		for (uintptr_t want = RoundUp(asked, kUnit); want + rounded <= kEnd; want += kUnit)
		{
			void* at = mmap((void*)want, rounded, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
			if (at == MAP_FAILED)
				continue;
			if ((uintptr_t)at != want)
			{
				munmap(at, rounded);
				continue;
			}
			s_ranges[want] = rounded;
			s_counts.reserves++;
			*base = at;
			return 0;
		}
		return PS5_SHM_NO_PLACE;
	}
	const unsigned candidates = (unsigned)((kEnd - kViewArea) / kStep);
	for (unsigned attempt = 0; attempt <= candidates; attempt++)
	{
		const uintptr_t want = attempt == 0 && asked ? asked : kViewArea + (uintptr_t)(attempt - (asked ? 1u : 0u)) * kStep;
		if (!(want >= kGpuHigh || want + rounded <= kGpuLow) && want != asked)
			continue;
		void* at = mmap((void*)want, rounded, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED_NOREPLACE, -1, 0);
		if (at == MAP_FAILED)
			continue;
		if ((uintptr_t)at != want) // a kernel without MAP_FIXED_NOREPLACE: treat as taken
		{
			munmap(at, rounded);
			continue;
		}
		s_ranges[(uintptr_t)at] = rounded;
		s_counts.reserves++;
		*base = at;
		return 0;
	}
	return PS5_SHM_NO_PLACE;
}

int ps5_vrange_reserve_at(void* address, size_t bytes)
{
	void* base = nullptr;
	const int r = ps5_vrange_reserve(bytes, address, kUnit, &base);
	if (r == 0 && base != address)
	{
		ps5_vrange_release(base, bytes);
		return PS5_SHM_NO_PLACE;
	}
	return r;
}

int ps5_vrange_release(void* base, size_t bytes)
{
	std::lock_guard lock(s_lock);
	const uintptr_t low = (uintptr_t)base, high = low + RoundUp(bytes, kPage);
	for (auto it = s_units.lower_bound(low); it != s_units.end() && it->first < high;)
		it = s_units.erase(it);
	s_ranges.erase(low);
	return munmap(base, high - low) == 0 ? 0 : -1;
}

int ps5_vrange_commit(void* address, size_t bytes, int protection)
{
	if (!address || !bytes)
		return PS5_SHM_BAD_REQUEST;
	std::lock_guard lock(s_lock);
	s_counts.commits++;
	const uintptr_t begin = (uintptr_t)address, end = begin + bytes;
	const uintptr_t page_low = begin & ~(kPage - 1), page_high = RoundUp(end, kPage);
	for (uintptr_t at = begin & ~(kUnit - 1); at < RoundUp(end, kUnit); at += kUnit)
	{
		auto unit = s_units.find(at);
		if (unit != s_units.end())
		{
			unit->second = protection;
			continue;
		}
		if (s_commit_units_left == 0)
		{
			s_commit_units_left = -1;
			return PS5_SHM_NO_PLACE; // as the layer: units backed before stay backed
		}
		if (s_commit_units_left > 0)
			s_commit_units_left--;
		// A fresh anonymous mapping: zero, as the layer's fill makes a new unit.
		if (mmap((void*)at, kUnit, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED, -1, 0) == MAP_FAILED)
			return PS5_SHM_NO_PLACE;
		s_units[at] = protection;
		s_counts.units_backed++;
	}
	return mprotect((void*)page_low, page_high - page_low, Prot(protection)) == 0 ? 0 : -1;
}

int ps5_vrange_commit_copy(void* address, size_t bytes, int protection, const void* contents)
{
	const int r = ps5_vrange_commit(address, bytes, PS5_SHM_READ | PS5_SHM_WRITE);
	if (r == 0)
	{
		memcpy(address, contents, bytes);
		mprotect(address, bytes, Prot(protection));
	}
	return r;
}

int ps5_vrange_decommit(void* address, size_t bytes)
{
	if (!address || !bytes)
		return PS5_SHM_BAD_REQUEST;
	std::lock_guard lock(s_lock);
	if (s_decommit_calls_left == 0)
	{
		s_decommit_calls_left = -1;
		return PS5_SHM_NO_PLACE;
	}
	if (s_decommit_calls_left > 0)
		s_decommit_calls_left--;
	s_counts.decommits++;
	const uintptr_t begin = (uintptr_t)address, end = begin + bytes;
	for (uintptr_t at = begin & ~(kUnit - 1); at < RoundUp(end, kUnit); at += kUnit)
	{
		auto unit = s_units.find(at);
		if (unit == s_units.end())
			continue;
		if (at >= begin && at + kUnit <= end)
		{
			mmap((void*)at, kUnit, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0);
			s_units.erase(unit);
			s_counts.units_released++;
			continue;
		}
		const uintptr_t low = at > begin ? at : begin, high = at + kUnit < end ? at + kUnit : end;
		const uintptr_t pl = low & ~(kPage - 1), ph = RoundUp(high, kPage);
		mprotect((void*)pl, ph - pl, PROT_READ | PROT_WRITE);
		memset((void*)low, 0, high - low);
		mprotect((void*)pl, ph - pl, Prot(unit->second));
	}
	return 0;
}

void ps5_shm_live(struct ps5_shm_stats* stats)
{
	std::lock_guard lock(s_lock);
	memset(stats, 0, sizeof(*stats));
	stats->ranges = s_ranges.size();
	for (auto& r : s_ranges)
		stats->range_bytes += r.second;
	stats->committed_bytes = s_units.size() * kUnit;
}

void* ps5_exec_allocate(size_t bytes, uintptr_t anchor)
{
	(void)anchor;
	const size_t rounded = RoundUp(bytes, kPage);
	void* at = mmap(nullptr, rounded, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (at == MAP_FAILED)
		return nullptr;
	std::lock_guard lock(s_lock);
	s_exec[(uintptr_t)at] = rounded;
	return at;
}

int ps5_exec_release(void* base)
{
	std::lock_guard lock(s_lock);
	auto it = s_exec.find((uintptr_t)base);
	if (it == s_exec.end())
		return PS5_EXEC_BAD_REQUEST;
	munmap(base, it->second);
	s_exec.erase(it);
	return 0;
}

void ps5_heap_stats(struct ps5_heap_stats* stats)
{
	std::lock_guard lock(s_lock);
	memset(stats, 0, sizeof(*stats));
	stats->range_base = s_heap_base;
	stats->range_bytes = s_heap_bytes;
}

size_t ps5_heap_mapped(size_t* peak)
{
	if (peak)
		*peak = 0;
	return 0;
}

int32_t sceKernelMprotect(const void* address, size_t length, int protection)
{
	return mprotect(const_cast<void*>(address), length, Prot(protection)) == 0 ? 0 : -1;
}

} // extern "C"
