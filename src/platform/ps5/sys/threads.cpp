// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the threads' floating-point state.
//
// MXCSR policy (ps5/docs/FEASIBILITY.md, ARCHITECTURE.md 4.1): PC parity. The title runs in the IEEE
// state (0x1f80: sys/crt.cpp calls ps5_fp_ieee() before any constructor), and every thread starts
// with its creator's MXCSR. The console's libkernel starts a new thread with FTZ/DAZ on, so the
// inheritance is done at thread creation: by the platform layer's pthread_create wrap
// (PS5_PayloadSDK platform/src/threads.c, "Every thread created through the wrap starts with its
// creator's MXCSR"), bound by PS5_Vulkan's link recipe (tools/radv-link.sh: --wrap=pthread_create).
// PSFlyCast's own wrap (shell/ps5/ps5_threads.cpp) does the same, with 2 MiB libkernel stacks; the
// platform layer's is used here so the rule lives in one place (platform gaps go to the platform
// layer). This file checks the result for the boot log: a thread that did not inherit is reported.
// Guest cores (FTZ on, DAZ off, as Cemu's coreinit_Thread.cpp sets on the PC) are M2.

#include "sys/threads.h"

#include "diag/bootlog.h"
#include "sys/crt.h"

#include <pthread.h>

namespace ps5::threads
{
	uint32_t Mxcsr()
	{
		uint32_t mxcsr;
		__asm__ volatile("stmxcsr %0" : "=m"(mxcsr));
		return mxcsr;
	}

	namespace
	{
		void* Probe(void* out)
		{
			*static_cast<uint32_t*>(out) = Mxcsr();
			return nullptr;
		}
	}

	uint32_t NewThreadMxcsr()
	{
		uint32_t seen = 0xffffffffu;
		pthread_t thread;
		if (pthread_create(&thread, nullptr, &Probe, &seen) != 0)
			return 0xffffffffu;
		pthread_join(thread, nullptr);
		return seen;
	}

	void LogMxcsr(const char* where)
	{
		const uint32_t main = Mxcsr();
		const uint32_t child = NewThreadMxcsr();
		ps5::bootlog::Line("mxcsr: %s: main thread 0x%04x (the console started it at 0x%04x), a new thread 0x%04x%s", where,
						   main, g_ps5_crt_mxcsr_at_start, child,
						   child == main ? " (inherited)" : child == 0xffffffffu ? " (no thread could be made)" : " (NOT INHERITED)");
	}
}
