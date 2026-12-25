// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the recompiler's state in the boot log, and where the guest core threads run.
//
// "jit:" lines: the CPU mode, the host-call thunks made (cpu/AbiThunks.h), the executable memory the
// memory layer holds (code and thunks, memory/GuestMapper.h), the recompiler jump table's committed
// bytes (512 MiB reserved, committed by range as code is mapped: PPCRecompiler.cpp), and each guest
// core thread's MXCSR and processors. Logged while a title runs (the jump table is given back at its
// shutdown): the CPU test logs it at its first and last line (frontend/GuestRun's console path).
#pragma once

#include <cstdint>

namespace ps5::cpu
{
	void LogJitState(const char* when);

	// coreinit_Thread.cpp (PS5: OSSchedulerCoreEmulationThread): a guest core thread starts. Keeps
	// core i on processors 2i and 2i+1 (one physical core, both of its hardware threads; the title's
	// 13 processors are 0-12) and notes the MXCSR it runs guest code with.
	void PlaceCoreThread(int coreIndex);
}

// The C name coreinit_Thread.cpp declares.
void CemuPS5_PlaceCoreThread(int coreIndex);
