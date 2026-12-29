// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - --play's --script FILE: what a player would do, a line for each: "SECONDS WORD ...", counted from the
// title's first picture and in order. The seconds do not go on while a state is made or loaded.
//   12 press 0 300      button 0 of DualSense 1 (input/PadMath.h's PadButton) held for 300 ms
//   20 shot FILE.png    the TV's picture (the game's own, without an overlay)
//   21 save 1           a save state to slot 1, as the In-Game Menu does it (frontend/StateSlots.h): paused, then on again
//   30 load 1           the same with loading and deleting ("delete 1"); a "!" at the end: it must be refused
//   40 end              the run ends well
#pragma once

#include <memory>
#include <string>

namespace ps5::play
{
	class Script
	{
	public:
		Script(const std::string& file, uint64_t titleId);
		~Script();
		bool Poll();	   // from the host's main thread; true ends the run
		bool Right() const;

	private:
		struct Data;
		std::unique_ptr<Data> d;
	};
}
