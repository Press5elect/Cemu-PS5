// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - when the running game counts as saving (src/platform/ps5/saves/SaveWatch.h), with time told, not waited for.
#include "saves/SaveWatch.h"

#include <chrono>
#include <cstdio>
#include <optional>
#include <thread>

using namespace ps5::savewatch;

static int s_failed = 0, s_checks = 0;
static void Check(bool ok, const char* what)
{
	++s_checks;
	s_failed += !ok;
	std::printf("save watch: %s   %s\n", ok ? "ok" : "FAILED", what);
}

int main()
{
	int file = 0, other = 0, content = 0;
	std::optional<Gate> gate;
	std::string said;
	gate.emplace("/nowhere", 0x0005000012345678, [&](const std::string& line) { said = line; });
	const auto play = [&](double seconds, bool running = true) {
		for (double t = 0; t < seconds - 0.001; t += 0.016)
			gate->Look(0.016, running);
	};
	// what goes to the disk is on a thread of its own: real time for it, none of the game's
	const auto disk = [&] {
		for (int i = 0; i < 500 && gate->Saving(); ++i)
		{
			gate->Look(0.0, true);
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
	};
	play(5);
	Check(!gate->Saving(), "nothing written: not saving");
	Opened(&content, "/vol/external01/log.txt", true);
	Wrote(&content);
	Check(!Watched(&content), "a file outside the saves is not watched");
	Opened(&other, "/vol/save/80000001/settings.sav", false);
	play(0.1);
	Check(!gate->Saving(), "a save opened and not changed: not saving");
	Closed(&other);
	play(0.1);
	Check(!gate->Saving(), "nor when it is closed");

	Opened(&file, "/vol/save/80000001/game.sav", true);
	play(0.02);
	Check(gate->Saving(), "a save emptied to be written: saving");
	play(2.5);
	Wrote(&file);
	play(2.5);
	Check(gate->Saving(), "2.5 s between two writes of an open file: still saving");
	Closed(&file);
	play(0.8);
	Check(gate->Saving(), "just closed: another file may follow");
	Changed("/vol/save/80000001/game.bak");
	play(0.8);
	Check(gate->Saving(), "a rename keeps it saving");
	play(60, false);
	Check(gate->Saving(), "a minute of pause does not count");
	play(0.4);
	disk();
	Check(!gate->Saving() && said.find("the game saved") != std::string::npos, "a second without a change: complete, and the log says so");

	{
		const Request slow(true);
		play(20);
		Check(gate->Saving(), "a request the disk takes 20 s for: saving all along");
	}
	play(1.2);
	disk();
	Check(!gate->Saving(), "and complete after it");

	Opened(&file, "/vol/save/80000001/game.sav", true);
	play(3.2);
	disk();
	Check(!gate->Saving(), "a file left open and alone for 3 s holds nothing up");
	for (int i = 0; i < 25 * 10; ++i)
		Wrote(&file), play(0.1);
	Check(gate->Saving(), "28 s of writes: saving");
	for (int i = 0; i < 6 * 10; ++i)
		Wrote(&file), play(0.1);
	Check(!gate->Saving(), "a game that writes without an end is let go");
	{
		const Request now(true);
		Check(gate->Saving(), "but not in the middle of a write");
	}
	Closed(&file);
	play(1.2);
	for (int i = 0; i < 500; ++i)
	{
		gate->Look(0.0, true);
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
	Changed("/vol/storage_mlc01/usr/save/00050000/12345678/user/common/x");
	play(0.02);
	Check(gate->Saving(), "its next save counts again");

	Check(IsSave("/VOL/SAVE/common/a") && !IsSave("/vol/save/") && !IsSave("/vol/content/save/x"), "the save folders' paths");
	Check(HostPath("/vol/save/common/a", "/m", 0x0005000E12345678) == "/m/usr/save/00050002/12345678/user/common/a", "a mounted save's file, as nn_acp mounts it");
	Check(HostPath("/vol/storage_mlc01/usr/save/00050000/1/meta/meta.xml", "/m", 1) == "/m/usr/save/00050000/1/meta/meta.xml", "a save's file by its whole path");
	std::printf("save watch: %d checks, %d failed\n", s_checks, s_failed);
	return s_failed ? 1 : 0;
}
