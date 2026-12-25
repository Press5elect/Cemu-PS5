// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Debug > Title Mount Test: every game in the list mounted the way a launch mounts it.
//
// For each base title in Cemu's title list (after its scan has ended), CafeSystem::PrepareForegroundTitle
// mounts the base, its update and its DLC, the MLC and the save folders, exactly as a launch does;
// every mount and unmount is logged as it happens ("mount: ..." lines, from Cemu's file system through
// fsc.h's mount observer). The title's executable is then read through those mounts (its size, a
// checksum and its ELF header: a disc, NUS or archive title decrypted or unpacked correctly). The
// test titles of ps5/tests/titles (their cos.xml starts the guest test program) are then launched
// headless to their exit (frontend/GuestRun): the program reads each part's content and writes its
// save from inside the game, and its result is the title's. Any other title is only mounted and
// taken down again (a game is not run without a display). Titles the scan found and left out are
// listed with the reason ("not listed: ..."). The lines go to the caller (the boot log on the
// console, standard output on the PC's driver). Debug > Title Mount Test runs
// once: frontend/App.cpp turns it off and saves that before the test starts.
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>

namespace ps5::frontend
{
	class GuestTestReport;

	struct TitleTestOptions
	{
		unsigned timeoutSeconds = 180; // a test title's run, start to exit
		// Each line of the outcome ("title test: ...", "mount: ..."); Cemu's log gets them when unset.
		std::function<void(const std::string& line)> line;
		// While a test title runs: the report its console lines go to (nullptr once it ended).
		std::function<void(GuestTestReport* report)> attachReport;
	};

	struct TitleTestResult
	{
		unsigned titles = 0;	// base titles in the list
		unsigned mounted = 0;	// prepared, the executable read through the mounts
		unsigned launched = 0;	// test titles run
		unsigned passed = 0;	// test titles that ran to their end and passed
		unsigned notListed = 0; // found by the scan and left out
		unsigned mountLines = 0;
		bool Passed() const { return titles > 0 && mounted == titles && passed == launched; }
	};

	TitleTestResult RunTitleMountTest(const TitleTestOptions& options);

	// True for the argument string (cos.xml) of a test title of ps5/tests/titles.
	bool IsTestTitleArgStr(std::string_view argstr);
}
