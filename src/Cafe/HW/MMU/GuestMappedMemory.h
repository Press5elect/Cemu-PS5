// SPDX-License-Identifier: MPL-2.0
// From CemuExtend (https://github.com/CemuExtend/CemuExtend, commit 4792e9f), Copyright (C) its contributors. Changed for Cemu-PS5: taken out of MMU.h and MMU.cpp, MemMapper has no page protection to change.

#pragma once

#include "Cafe/HW/MMU/MMU.h"

#include <optional>
#include <string>

#define MEMORY_MAPPED_AREA_ADDR (0x60000000)
#define MEMORY_MAPPED_AREA_SIZE (0x40000000)

// For .cemod mods. memory_requestExtraMem2 is taken by the next
// memory_mapForCurrentTitle; the mapped memory lies between MEM2 and the overlay area, in pages mapped one by one, and
// is there only once memory_prepareMappedMemory ran for the title.
void memory_requestExtraMem2(uint32 extraBytes);
struct GuestMappedMemoryAllocation
{
	uint32 address{};
	uint32 physicalAddress{};
	uint32 size{};
};
void memory_prepareMappedMemory();
void memory_releaseMappedMemory();
bool memory_isMappedMemoryAccessible(uint32 address, uint32 size);
std::optional<GuestMappedMemoryAllocation> memory_allocateMappedMemory(uint32 size, uint32 alignment, bool writable, std::string& error);
bool memory_freeMappedMemory(const GuestMappedMemoryAllocation& allocation, std::string& error);
