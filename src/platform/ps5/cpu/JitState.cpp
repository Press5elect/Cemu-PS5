// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the recompiler's state in the boot log, and the guest core threads' processors. See
// JitState.h, and ThreadLayout.h for where the other threads run.

#include "cpu/JitState.h"

#include "cpu/AbiThunks.h"
#include "cpu/ThreadLayout.h"
#include "diag/bootlog.h"
#include "frontend/GuestRun.h"
#include "memory/GuestMapper.h"

#include "Cafe/HW/Espresso/Recompiler/PPCRecompiler.h"

#include <atomic>

namespace
{
	std::atomic<uint32_t> s_coreMxcsr[3];
	std::atomic<uint64_t> s_coreProcessors[3];
	std::atomic<int> s_coreError[3];
}

namespace ps5::cpu
{
	void PlaceCoreThread(int coreIndex)
	{
		if (coreIndex < 0 || coreIndex > 2)
			return;
		uint32_t mxcsr;
		asm volatile("stmxcsr %0" : "=m"(mxcsr));
		s_coreMxcsr[coreIndex].store(mxcsr);
		const uint64_t processors = CoreProcessors(coreIndex);
		const int error = KeepThreadOn(processors);
		s_coreProcessors[coreIndex].store(error == 0 ? processors : 0);
		s_coreError[coreIndex].store(error);
		ps5::bootlog::Line("cpu: guest core %d runs on processors 0x%llx%s, MXCSR 0x%04x", coreIndex,
						   static_cast<unsigned long long>(processors), error == 0 ? "" : " NOT SET (left to the system)", mxcsr);
		if (error != 0)
			ps5::bootlog::Line("cpu: cpuset_setaffinity for guest core %d failed (errno %d)", coreIndex, error);
	}

	void LogJitState(const char* when)
	{
		const AbiThunkStats thunks = GetAbiThunkStats();
		const ps5::memory::Stats memory = ps5::memory::GetStats();
		uint64_t jumpTable = 0;
		if (ppcRecompilerInstanceData)
			jumpTable = ps5::memory::CommittedBytesIn(ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable,
													  sizeof(ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable));
		ps5::bootlog::Line("jit: %s: CPU mode %s; %u host-call thunks in %u chunks (%llu KiB executable, %llu lookups)", when,
						   ps5::frontend::CpuModeName(), thunks.thunks, thunks.chunks, static_cast<unsigned long long>(thunks.execBytes >> 10),
						   static_cast<unsigned long long>(thunks.lookups));
		ps5::bootlog::Line("jit: %s: executable memory %llu regions, %llu KiB; jump table %s, %llu KiB committed of %llu MiB", when,
						   static_cast<unsigned long long>(memory.execRegions), static_cast<unsigned long long>(memory.execBytes >> 10),
						   ppcRecompilerInstanceData ? "reserved" : "not reserved (the interpreter)", static_cast<unsigned long long>(jumpTable >> 10),
						   static_cast<unsigned long long>(sizeof(ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable) >> 20));
		for (int core = 0; core < 3; ++core)
		{
			const uint32_t mxcsr = s_coreMxcsr[core].load();
			if (mxcsr)
				ps5::bootlog::Line("jit: %s: guest core %d: processors 0x%llx, MXCSR 0x%04x", when, core,
								   static_cast<unsigned long long>(s_coreProcessors[core].load()), mxcsr);
		}
	}
}

void CemuPS5_PlaceCoreThread(int coreIndex)
{
	ps5::cpu::PlaceCoreThread(coreIndex);
}
