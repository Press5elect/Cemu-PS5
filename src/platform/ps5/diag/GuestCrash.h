// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the guest's part of the crash report (diag/GuestCrash.cpp): what the emulated Wii U was
// doing when the host faulted. Called by the crash report (diag/crash.cpp) on the console and by the
// PC's test driver (ps5/tests/guest/host/main.cpp, --crash-report) with the same lines.
#pragma once

#include <cstddef>
#include <cstdint>

namespace ps5::crash
{
	// One line of the report, ending in '\n' (not terminated). Called from a signal handler.
	using LineWriter = void (*)(const char* text, size_t length);

	struct HostFault
	{
		uintptr_t faultAddress = 0; // si_addr (meaningful for SIGSEGV and SIGBUS)
		bool hasFaultAddress = false;
		uintptr_t rip = 0;          // the host instruction that faulted
	};

	// Writes the guest's state, each line starting "  guest: ": the PPC core and OSThread on this
	// thread, the guest address that faulted, whether the host was in recompiled code (and which guest
	// function), IP and LR with their module and offset, the general registers (upstream's
	// ExceptionHandler_LogGeneralInfo layout), the backchain from r1, the instructions around IP and before
	// the first return addresses, what the registers point at, the thread's last library calls with their
	// results, Cemu's list of PPC threads and the last files the title opened or did not find.
	// Writes one line when this thread runs no PPC core and the fault is not in guest memory.
	// Nothing here allocates, takes a lock that can block, or reads guest memory that is not mapped.
	void ReportGuest(const HostFault& fault, LineWriter write);

	// Not after a crash: a title runs but does next to nothing (perf::IdleWatch). Writes each of its
	// threads, the library function a thread is in, the callers of those that wait, and the last files the
	// title opened. Not for a signal handler.
	void ReportWaiting(LineWriter write);
}
