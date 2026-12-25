// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - runs a Wii U program (an RPX) headless, start to exit: the CPU test's path.
//
// Upstream's own steps for a standalone RPX, as the PC runs `Cemu -g program.rpx`:
// CafeSystem::PrepareForegroundTitleFromStandaloneRPX, LaunchForegroundTitle, then the process's exit
// (CafeSystem's SystemImplementation::CafePPCProcessExit, which the wx GUI answers on the PC), then
// ShutdownTitle. Around them: the headless renderer when no renderer is installed (the GPU thread
// needs one; frontend/HeadlessRenderer.h), Cemu's --cos-argstr for the program's arguments, and a
// time limit. Guest threads run on the scheduler's core threads and fibers (coreinit), in the CPU mode
// Cemu picks (ActiveSettings::GetCPUMode: a game profile's, else CemuConfig's cpu_mode on the console).
// A title in the game list runs the same way from CafeSystem::PrepareForegroundTitle (its arguments
// then come from its cos.xml), for the Title Mount Test (frontend/TitleTest.h): a hook sees the title
// prepared and mounted, and may stop it there (CemuPS5_UnprepareForegroundTitle takes it down).
// A game started from the launcher runs the same way too (frontend/GameSession.h), with Cemu's
// VulkanRenderer installed by afterPrepare, no time limit, its play time and shader cache kept, and
// the frontend's poll asked about every 16 ms on the calling thread whether to stop it (the in-game
// menu's Return to Library, an error on the GPU thread).
// Used by the console title (Debug > CPU Test Program and Title Mount Test, frontend/App.cpp; a game,
// frontend/GameSession.cpp) and by the PC's driver (ps5/tests/guest/host), so all run one path.
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>

namespace ps5::frontend
{
	struct GuestRunOptions
	{
		std::string program;	  // the RPX's host path
		std::string arguments;	  // after the program's name ("clock=10")
		unsigned timeoutSeconds = 300; // 0: none
		uint64_t titleId = 0;	  // instead of program: a title in the game list, with its own arguments
		// With titleId: called once the title is prepared (mounted, its executable found); false: it is
		// not launched, and is taken down again.
		std::function<bool()> afterPrepare;
		// A test program: no play time recorded and no shader cache opened (CemuPS5_SetTestProgramRun).
		// False for a game.
		bool testProgram = true;
		// With no renderer installed, the headless one is made (the GPU thread needs one). False when
		// afterPrepare installs one (a game).
		bool headlessIfNone = true;
		// Asked on the calling thread about every 16 ms while the program runs: true stops it there
		// (the title is shut down as at the time limit).
		std::function<bool()> poll;
	};

	struct GuestRunResult
	{
		bool prepared = false;	   // the RPX loaded, or the title was prepared
		bool launched = false;
		int prepareStatus = 0;	   // CafeSystem::PREPARE_STATUS_CODE when not prepared
		bool exited = false;	   // the program ended by itself
		bool timedOut = false;
		bool stopped = false;	   // the poll asked for it
		uint64_t startsTitle = 0;  // the title it asked to start instead (the Wii U Menu a game, a game itself again); 0: none
		std::string launchError;   // the title's launch thread did not start it (an executable it could not load)
		std::optional<int> exitStatus;
		double seconds = 0.0;	   // from the launch to the exit (or the time limit)
		const char* cpuMode = "";  // the mode it ran in, in Cemu's words
	};

	// Runs the program; returns when it has exited or the time limit passed, with the title shut down
	// either way. Logs through Cemu's log ("guest run: ...").
	GuestRunResult RunGuestProgram(const GuestRunOptions& options);

	// Cemu's name for the CPU mode the next title runs in (GameProfileWindow's words).
	const char* CpuModeName();
}
