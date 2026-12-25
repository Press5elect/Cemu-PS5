// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the console harness's one-shot request (frontend/TestRequest.cpp).
//
// Every switch a test needs is a setting (Debug in the launcher's Settings, saved in settings.xml);
// the owner never edits a file. For a run the harness drives, the PC tool (ps5/tools/run.sh --setting
// NAME=VALUE) puts the same switch for one run into <title folder>/test-run.txt, which the title reads
// at start and deletes before anything else: the next start is a normal one. A run asked for this way
// also writes its boot log (the tool fetches it) and closes the title by itself (testing.seconds).
//
//   testing.selftest=platform     Debug > Platform Self-Test, for this run
//   testing.bootlog=always        Debug > Boot Log: Always, for this run
//   testing.denormals=zero        Debug > Denormals Are Zero, for this run
//   testing.capability_dump=1     Debug > Capability Dump, for this run
//   testing.display=1080p         Graphics > Display Resolution (2160p, 1440p or 1080p), for this run
//   testing.refresh=60            Graphics > Refresh Rate (60 or 120), for this run
//   testing.vrr=1                 Graphics > Variable Refresh Rate (VRR) (1 or 0), for this run
//   testing.seconds=N             the launcher closes the title after N seconds (1-3600; a test run's
//                                 default is 20, or 40 with the self-test)
//   testing.screenshot=1          the last frame shown, as cemu-screenshot.png in the title folder
//   testing.cpu=MODE              CPU > Mode for this run: interpreter, singlecore, multicore or auto
//   testing.cpu_test=1            Debug > CPU Test Program, for this run
//   testing.cpu_test_clock=N      the CPU test's seconds of clock marks (1-3600; default 10)
//   testing.title_test=1          Debug > Title Mount Test, for this run
//   testing.gfx_test=1            Debug > Graphics Test Program, for this run
#pragma once

namespace ps5::frontend
{
	struct TestRequest
	{
		bool present = false;
		bool platformSelfTest = false;
		bool bootLogAlways = false;
		bool denormalsAreZero = false;
		bool capabilityDump = false;	// testing.capability_dump=1
		int display = -1;				// testing.display=2160p|1440p|1080p: the Display Resolution choice; -1: the setting's
		int refresh = -1;				// testing.refresh=60|120: the Refresh Rate choice (0: 60 Hz, 1: 120 Hz); -1: the setting's
		int vrr = -1;					// testing.vrr=0|1: Variable Refresh Rate (VRR); -1: the setting's
		int seconds = 0;				// testing.seconds=N: the launcher closes the title after N seconds (0: the default for a test run)
		bool screenshot = false;		// testing.screenshot=1: cemu-screenshot.png of the last frame shown
		int cpuMode = -1;				// testing.cpu=...: Cemu's CPUMode value (0, 1, 3, 4); -1: the setting's
		bool cpuTest = false;			// testing.cpu_test=1
		int cpuTestClock = 0;			// testing.cpu_test_clock=N (0: the default)
		bool guestCrash = false;		// testing.guest_crash=1 (Debug > Guest Crash Test for one run)
		bool titleTest = false;			// testing.title_test=1
		bool gfxTest = false;			// testing.gfx_test=1
	};

	// Reads and deletes <titleFolder>/test-run.txt; logs what it asked for.
	TestRequest TakeTestRequest(const char* titleFolder);
}
