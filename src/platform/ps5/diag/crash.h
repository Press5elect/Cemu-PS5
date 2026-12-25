// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the crash reporter (diag/crash.cpp).
#pragma once

namespace ps5::crash
{
	// Signal handlers for the fatal signals and a signal stack for the calling thread. Each report
	// goes into the boot log (written out at once) with program-relative addresses.
	void Install();

	// A signal stack for the calling thread (once a thread), so a report is written even when the
	// thread ran off its stack: the threads that run Cemu's fibers call it.
	void UseSignalStack();

	// Testing › Crash now: a deliberate fault, to check the report (ROADMAP M1 acceptance 4).
	[[noreturn]] void CrashNow();
}
