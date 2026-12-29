// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - save states (ps5/docs/research/08-save-states.md). A state has a title's memory, threads,
// clock, open files, sound, controllers and the GPU's registers and queue. Pictures only the GPU has drawn are not in it yet.
// A title that uses what a state cannot have (a video, the network, the camera...) is refused, with the reason.
#pragma once

namespace SaveState
{
	// From a host thread, while a title runs or is paused; it is left as it was. Empty: done. Otherwise why there is no
	// state, in words; a file that was there before is then still there.
	// A title that is inside a library call which cannot be described goes on for a moment, for up to `patienceMs`.
	std::string Save(const fs::path& file, uint32 patienceMs = 5000);

	// The same the other way: the running title goes on from the state. When it is refused the title goes on as it was.
	std::string Load(const fs::path& file, uint32 patienceMs = 5000);

	// The next title stops where its own code would begin, paused, and waits there for Load.
	void HoldNextTitle();
	bool TitleWaits();
	void TitleStarted(); // coreinit_start, at its end
} // namespace SaveState
