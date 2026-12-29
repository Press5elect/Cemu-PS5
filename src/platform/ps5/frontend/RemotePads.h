// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - real Wii Remotes on the frontend's pages (the launcher, the In-Game Menu, the keyboards), beside the pads:
// A is Cross, B is Circle, 1 is Square, 2 is Triangle, + and - turn the pages, HOME is the menu, and the Remote whose
// button was pressed last has the cursor. While only the MotionPlus moves it, 2 puts it in the middle again.
#pragma once

#include "ui/Input.h"

namespace ps5::frontend
{
	// Adds the Remotes to what the pads' hub said. `cursor`: a page is there to point at.
	void AddRemotes(ps5::ui::PadState& pad, float dt, bool cursor = true);
	// The Remote with the cursor rumbles for a moment, when its player has rumble on.
	void RemoteTick();
	void RemotePadsTick(); // ends that
	void SetRemoteRumble(int place, bool on);
	// Its cursor is wanted and the sensor bar is not seen: its MotionPlus is turned on.
	bool PointerWantsGyro(int place);
}
