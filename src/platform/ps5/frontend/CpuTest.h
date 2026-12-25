// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Debug > CPU Test Program: the CPU test (ps5/tests/guest) on the console.
//
// Runs <data folder>/tests/cemu-guest-test.rpx through frontend/GuestRun (headless, before the
// launcher), in the CPU mode CPU > Mode gives (or the harness's testing.cpu for one run). The
// program's lines reach the boot log as Cemu's coreinit log ("cemu: [OSConsole] cemu-guest-test:
// ..."; LogType::CoreinitLogging is on for the run); diag/cemu_log.cpp also hands each one to the
// report here, with the host's time the line reached Cemu's log (the clock marks' times). Boot-log
// lines "cpu test: ..." say the outcome, and "jit: ..." lines (cpu/JitState.h) the recompiler's state
// at the program's first and last line. Storage gets nothing from the run but the boot log (when it
// is written): the program's placeholder title records no play time and opens no shader cache
// (frontend/GuestRun.h). Debug > CPU Test Program runs once: frontend/App.cpp turns it off and saves
// that before the program starts.
#pragma once

#include <cstdint>

namespace ps5::frontend
{
	struct CpuTestOptions
	{
		const char* dataFolder = "/data/cemu";
		unsigned clockSeconds = 10; // how long the program takes clock marks (testing.cpu_test_clock)
		unsigned timeoutSeconds = 0; // 0: clockSeconds + 300
		// Debug > Guest Crash Test: the program's "crash=1" (ps5/tests/guest/src/crash_tests.c), a guest
		// thread's null read; the title stops on it and the crash report (diag/crash.cpp) is the result
		bool guestCrash = false;
	};

	// True when the program ran to its end and passed.
	bool RunCpuTest(const CpuTestOptions& options);

	// The report the guest test program's lines go to while a test title runs (Debug > Title Mount
	// Test, frontend/TitleTest.h), with Cemu's coreinit log on; nullptr ends it.
	class GuestTestReport;
	void AttachGuestReport(GuestTestReport* report);
}

// diag/cemu_log.cpp: the time for a line of Cemu's log (0 when no test runs), and the line with it.
uint64_t CemuPS5_CpuTestClock();
void CemuPS5_CpuTestLogLine(const char* line, unsigned length, uint64_t hostNanoseconds);
