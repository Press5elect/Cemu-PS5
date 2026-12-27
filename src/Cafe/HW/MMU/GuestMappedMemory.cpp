// SPDX-License-Identifier: MPL-2.0
// From CemuExtend (https://github.com/CemuExtend/CemuExtend, commit 4792e9f), Copyright (C) its contributors. Changed for Cemu-PS5: taken out of MMU.h and MMU.cpp, MemMapper has no page protection to change.

#include "Cafe/HW/MMU/GuestMappedMemory.h"
#include "Cemu/Logging/CemuLogging.h"
#include "util/MemMapper/MemMapper.h"

namespace
{
	struct Record
	{
		uint32 requestedSize{};
		uint32 committedSize{};
	};

	std::mutex s_mutex;
	std::map<uint32, Record> s_allocations;
	std::atomic_bool s_ready{false};

	constexpr uint64 kArenaEnd = static_cast<uint64>(MEMORY_MAPPED_AREA_ADDR) + MEMORY_MAPPED_AREA_SIZE;
	static_assert(MEMORY_DATA_AREA_ADDR + MEMORY_DATA_AREA_SIZE < MEMORY_MAPPED_AREA_ADDR);
	static_assert(kArenaEnd == MEMORY_OVERLAY_AREA_OFFSET);

	uint64 AlignUp(uint64 value, uint64 alignment)
	{
		return (value + alignment - 1) & ~(alignment - 1);
	}

	bool IsPowerOfTwo(uint64 value)
	{
		return value != 0 && (value & (value - 1)) == 0;
	}

	void FreeAllLocked()
	{
		for (const auto& [address, record] : s_allocations)
			MemMapper::FreeMemory(memory_base + address, record.committedSize, true);
		s_allocations.clear();
	}
} // namespace

void memory_prepareMappedMemory()
{
	std::lock_guard lock(s_mutex);
	FreeAllLocked();
	s_ready = false;
	if (!memory_base)
		return;
	for (const auto* range : memory_getMMURanges())
	{
		if (MEMORY_MAPPED_AREA_ADDR < range->getEnd() && kArenaEnd > range->getBase())
		{
			cemuLog_log(LogType::Force, "cemod: no memory for mapped allocations, {} is there", range->getName());
			return;
		}
	}
	s_ready = true;
}

void memory_releaseMappedMemory()
{
	if (!s_ready)
		return;
	std::lock_guard lock(s_mutex);
	FreeAllLocked();
	s_ready = false;
}

bool memory_isMappedMemoryAccessible(uint32 address, uint32 size)
{
	const uint64 end = static_cast<uint64>(address) + size;
	if (!s_ready || size == 0 || address < MEMORY_MAPPED_AREA_ADDR || end > kArenaEnd)
		return false;
	std::lock_guard lock(s_mutex);
	auto found = s_allocations.upper_bound(address);
	if (found == s_allocations.begin())
		return false;
	--found;
	return end <= static_cast<uint64>(found->first) + found->second.requestedSize;
}

std::optional<GuestMappedMemoryAllocation> memory_allocateMappedMemory(uint32 size, uint32 alignment, bool writable, std::string& error)
{
	error.clear();
	if (size == 0 || !IsPowerOfTwo(alignment))
	{
		error = "mapped-memory size or alignment is invalid";
		return std::nullopt;
	}
	// The pages stay writable for a read-only allocation too: MemMapper has no call to change them.
	const uint64 pageSize = MemMapper::GetPageSize();
	const uint64 effectiveAlignment = std::max<uint64>(alignment, pageSize);
	const uint64 committedSize = AlignUp(size, pageSize);
	std::lock_guard lock(s_mutex);
	if (!s_ready)
	{
		error = "mapped-memory arena is not available for the current title";
		return std::nullopt;
	}
	uint64 candidate = AlignUp(MEMORY_MAPPED_AREA_ADDR, effectiveAlignment);
	for (const auto& [address, record] : s_allocations)
	{
		if (candidate + committedSize <= address)
			break;
		candidate = AlignUp(static_cast<uint64>(address) + record.committedSize, effectiveAlignment);
	}
	if (candidate + committedSize > kArenaEnd)
	{
		error = "Cemu mapped-memory arena is exhausted";
		return std::nullopt;
	}
	const auto address = static_cast<uint32>(candidate);
	if (!MemMapper::AllocateMemory(memory_base + address, committedSize, MemMapper::PAGE_PERMISSION::P_RW, true))
	{
		error = "unable to commit mapped-memory backing pages";
		return std::nullopt;
	}
	std::memset(memory_base + address, 0, committedSize);
	s_allocations.emplace(address, Record{size, static_cast<uint32>(committedSize)});
	return GuestMappedMemoryAllocation{address, memory_virtualToPhysical(address), size};
}

bool memory_freeMappedMemory(const GuestMappedMemoryAllocation& allocation, std::string& error)
{
	error.clear();
	std::lock_guard lock(s_mutex);
	const auto found = s_allocations.find(allocation.address);
	if (found == s_allocations.end() || allocation.physicalAddress != memory_virtualToPhysical(allocation.address) ||
		allocation.size != found->second.requestedSize)
	{
		error = "mapped-memory allocation does not match a live Cemu range";
		return false;
	}
	MemMapper::FreeMemory(memory_base + allocation.address, found->second.committedSize, true);
	s_allocations.erase(found);
	return true;
}
