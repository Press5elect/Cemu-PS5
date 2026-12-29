// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a game on the display (ROADMAP M6): Play in the launcher, the game on Cemu's own
// VulkanRenderer, and back to the launcher when it ends.
//
// The hand-over (ARCHITECTURE 4.6, one renderer at a time): the launcher's renderer is shut down and
// released (frontend/LauncherDisplay.cpp) before this runs. The game then runs as Cemu's PC frontend
// runs one, through the same path as the CPU test (frontend/GuestRun.h): CafeSystem::PrepareForegroundTitle;
// once it is prepared, a new VulkanRenderer made on the main thread with the display's surface
// (InitializeSurface; the GPU thread initializes it, as on the PC); LaunchForegroundTitle; the main thread
// then polls the pads every 16 ms for the in-game menu (ui/InGameMenu.h). The game's end: it exits by
// itself, or Return to Library, or an error on the GPU thread; CafeSystem::ShutdownTitle ends the title
// and the GPU thread deletes the renderer (LatteThread_Exit), and the launcher makes its own again.
// One process plays any number of games this way (RISKS R14: ten runs in one process on the PC).
//
// Cemu's own behaviour is kept: its settings (asynchronous shader compiling on, as Cemu's default), its
// shader cache and play time, its shader-loading screen and its "compiling shaders" notification. The
// controllers do not reach the game yet (M7); the in-game menu reads them.
//
// The display's pacing (vulkan/Refresh.h): at 119.88 Hz, from the game's first picture, VideoOut holds
// each picture for two refreshes (SetGuestPacing(59.94)); back to one at the game's end. At 59.94 Hz
// nothing changes: one refresh a picture, as Cemu on a 60 Hz screen.
//
// The GPU thread's errors (LatteThread.cpp's PS5 hunk: VulkanRenderer::UnrecoverableError, a failed
// present, a lost device): the renderer stops submitting and waiting, the title is shut down, the boot
// log is written out, and the launcher comes back with a message. A command buffer the GPU has not
// finished after 10 s also writes the boot log out (the wait goes on: RISKS R08).
//
// What it logs (the boot log, "game:" lines): the request, the preparation, the renderer, the first
// picture and its time, the pacing, every 60 s the pictures and the memory, the in-game menu's choices,
// the end and why, the time and pictures in all.
//
// The graphics test (Debug > Graphics Test Program) runs its program the same way, with a picture saved
// as a PNG (the TV picture Cemu's screenshot takes, at the game's own size).
#pragma once

#include <cstdint>
#include <string>

namespace ps5::ui
{
	class PadHubPS5;
}

namespace ps5::frontend
{
	struct GameRequest
	{
		uint64_t titleId = 0;		 // a game from the game list
		std::string program;		 // or a Wii U program (an RPX's host path): the graphics test
		std::string arguments;		 // the program's arguments
		std::string name;			 // for the menu and the log (the game list's name)
		int state = -1;				 // the save state's slot it starts from, with the Community Patches it was made with; -1: the beginning
		unsigned timeoutSeconds = 0; // 0: none (a game)
		bool testProgram = false;	 // no play time recorded, no shader cache, shaders compiled before their draws
		unsigned capturePicture = 0; // this TV picture (from 1) saved as captureFile (PNG)
		std::string captureFile;
		bool menu = true;			 // the in-game menu (not for a test program)
	};

	struct GameResult
	{
		bool prepared = false;	 // mounted, its executable found
		bool launched = false;
		bool exited = false;	 // it ended by itself
		bool returned = false;	 // Return to Library (or Restart Game)
		bool restart = false;	 // Restart Game: the same game is started again
		int startsState = -1;	 // with restart: from this save state's slot
		uint64_t startsTitle = 0; // the game to start next: this one asked for it (the Wii U Menu), 0 for none
		bool faulted = false;	 // an error on the GPU thread
		bool timedOut = false;
		bool captured = false;	 // capturePicture was written
		uint64_t pictures = 0;	 // TV pictures shown
		double seconds = 0.0;
		// For the launcher: a message to show when it comes back ("" for none).
		std::string messageTitle;
		std::string message;
	};

	// width, height: the display's output size (the launcher's). Returns with the title shut down and the
	// renderer gone.
	GameResult RunGame(const GameRequest& request, ps5::ui::PadHubPS5& hub, int width, int height);

	// Debug > Graphics Test Program (or testing.gfx_test=1): <dataFolder>/tests/cemu-gfx-test.rpx
	// (ps5/tests/guest/build.sh makes it) in its 2D and 3D scenes, 90 frames each, with TV picture 60 of
	// each saved as <titleFolder>/gfx-2d.png and gfx-3d.png, to compare with the PC's reference pictures
	// (ps5/tests/guest/run-gfx-test.py --compare). Logs "gfx test:" lines; true when both pictures were
	// written and both runs ended by themselves.
	bool RunGraphicsTest(ps5::ui::PadHubPS5& hub, const char* dataFolder, const char* titleFolder, int width, int height);
}
