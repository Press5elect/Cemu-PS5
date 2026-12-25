// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Cemu's SystemInfo (util/SystemInfo/SystemInfo.h) on the console, in place of
// SystemInfoUnix.cpp and SystemInfoLinux.cpp (no /proc, and times() is unproven on the console).
//   - RAM in use: the platform layer's heap in direct memory (ps5platform/heap.h ps5_heap_mapped),
//     where the link recipe's malloc wrap puts every allocation.
//   - Process and core times: not measured yet (zeros: Cemu's overlay then shows no CPU load).
//     M9 measures them with the TSC (sceKernelReadTsc, ps5platform/kernel.h) if wanted.

#include "util/SystemInfo/SystemInfo.h"

#include <ps5platform/heap.h>

#include <ctime>

uint64 QueryRamUsage()
{
	// Cemu's overlay asks once a second on the GPU thread: never ps5_heap_stats, which counts every block
	return ps5_heap_mapped(nullptr);
}

void QueryProcTime(uint64& out_now, uint64& out_user, uint64& out_kernel)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	out_now = static_cast<uint64>(now.tv_sec) * 1000000000ull + static_cast<uint64>(now.tv_nsec);
	out_user = 0;
	out_kernel = 0;
}

void QueryCoreTimes(uint32 count, std::vector<ProcessorTime>& out)
{
	for (uint32 i = 0; i < count && i < out.size(); ++i)
		out[i] = {};
}
