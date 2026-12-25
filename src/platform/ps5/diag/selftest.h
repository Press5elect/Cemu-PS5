// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the platform self-test (Debug > Platform Self-Test; ROADMAP M2's console acceptance).
//
// Run after the headless init, it writes "selftest:" lines to the boot log: the guest memory's and
// the jump table's reservations and where they lie, MEM1 and MEM2 committed and given back with their
// times, executable memory running, a million fiber switches with MXCSR and the x87 control word
// checked on both sides, the counter's rate and the clocks against each other, the title list
// scanned from games/ and the save list, and the bytes the session wrote. The last line is
// "selftest: end (N checks, M failed)".
#pragma once

namespace ps5::diag
{
	// Returns the number of failed checks.
	unsigned RunPlatformSelfTest();
}
