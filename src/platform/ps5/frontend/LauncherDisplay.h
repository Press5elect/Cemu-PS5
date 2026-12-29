// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher on the display (ROADMAP M3): Cemu's own VulkanRenderer, made by the frontend
// on the main thread, one renderer at a time (ARCHITECTURE 4.6), shows the launcher at the display's
// rate (FIFO: 59.94 Hz, or 119.88 Hz with Graphics > Refresh Rate at 120 Hz) with the controllers live
// (PadHubPS5).
//
// At the title's start, before the self-test and the CPU test (frontend/App.cpp): the pad hub is
// opened and read once (ReadStartPads). L1 and R1 held while the title starts skip the CPU test for
// this start and, here before the renderer is made (VideoOut opens with it, and its rate is fixed
// then), set Graphics > Refresh Rate to 60 Hz, for this start and the following ones, with a message
// on the launcher (Crux2's safety net for a TV that shows nothing at 120 Hz:
// ps5/frontend/bigpicture/bp_pcsx2.cpp; Crux2 reads it in its first frames, for the next start, since
// its display is open by then). Then the driver is asked for the rate (vulkan/Refresh.h).
//
// What it logs (the boot log, "display:" lines): the rate asked for, declared and granted; the mode and
// the swapchain; the intervals between frames every 600 frames (minimum, median, 99th percentile,
// maximum, late frames, against the display's actual rate) with where the driver's acquires waited;
// direct memory and the heap after the renderer is made, every 60 seconds and at the end, with the
// change since the renderer was made. With the self-test: the display checks ("selftest: display"
// lines: the mode and its rate, the spread of 600 frames against that rate, a change of mode and back,
// the memory before and after). With Debug > Capability Dump: capabilities.txt
// (vulkan/CapabilityDump.h).
//
// It ends when the main menu's Quit is chosen, or Play (the game's title id is returned: frontend/App.cpp
// runs the game, frontend/GameSession.h, and shows the launcher again), or, for a run the test harness
// asked for, after its seconds; the renderer is shut down and released before it returns.
//
// PrepareDisplay runs once, before the first renderer: the safety net, the rate asked of the driver,
// the output size and the window system. The self-test, the capability dump, the harness's seconds
// and screenshot belong to the first showing only; a showing after a game starts without the splash,
// on the screen and the title Play was chosen from, with the game's message if there is one.
#pragma once

#include <cstdint>
#include <string>

namespace ps5::ui
{
	class ILibrary;
	class PadHubPS5;
}

namespace ps5::frontend
{
	struct DisplayOptions
	{
		const char* titleFolder = "/app0";
		int resolution = 0;			// Graphics > Display Resolution's choice
		bool refresh120 = false;	// Graphics > Refresh Rate is 120 Hz (or the test asked for it)
		bool vrr = false;			// Graphics > Variable Refresh Rate (VRR)
		const char* refreshWhy = "Graphics > Refresh Rate"; // where the choice came from, for the log
		bool selfTest = false;		// the display checks of the platform self-test
		bool capabilityDump = false;
		bool screenshot = false;	// cemu-screenshot.png of the last frame
		int seconds = 0;			// 0: until Quit
		const char* version = "";
		const char* buildIdentity = "";
		const char* titleId = "";
		const char* platformNote = "";
		// Set by PrepareDisplay: the message for L1 and R1 held at start ("" for none).
		const char* startNotice = "";
		// After a game (not the first showing): where Play was chosen, and the game's message.
		bool firstShow = true;
		uint8_t startTab = 0;
		uint64_t focusTitle = 0;
		std::string messageTitle;
		std::string message;
	};

	struct DisplayResult
	{
		bool shown = false;			 // the renderer was made and frames were presented
		unsigned selfTestChecks = 0;
		unsigned selfTestFailed = 0;
		uint64_t playTitle = 0; // Play was chosen for this title (0: Quit, the test's time, or no renderer)
		int playState = -1;		// the save state's slot it starts from, -1 for the beginning
		uint8_t playTab = 0;	// the screen it was chosen from (a ps5::ui::Tab)
	};

	// The controllers as the title starts (the safety net), read once.
	struct StartPads
	{
		bool open = false;	   // the pad library started
		bool answered = false; // a controller answered
		bool held = false;	   // L1 and R1 were held
		int waitedMs = 0;
	};
	// Opens the hub and reads it until a controller answers (half a second at most); logs the
	// "display: controllers at start" line.
	StartPads ReadStartPads(ps5::ui::PadHubPS5& hub);

	// Once, before the first renderer: L1 and R1 held at start set 60 Hz (and options.startNotice), the
	// rate is asked of the driver, the output size set and the window system made. False when Vulkan
	// did not start (nothing can be shown).
	bool PrepareDisplay(const StartPads& start, DisplayOptions& options);

	// The output size PrepareDisplay set (Graphics > Display Resolution), for a game's renderer.
	void OutputSize(int& width, int& height);

	// hub: opened by ReadStartPads, and kept open for the life of the title.
	DisplayResult RunLauncherOnDisplay(ps5::ui::ILibrary& library, ps5::ui::PadHubPS5& hub, const StartPads& start, const DisplayOptions& options);
}
