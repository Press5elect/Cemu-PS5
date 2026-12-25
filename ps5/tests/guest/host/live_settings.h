// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - cemu-guest-host --live: a setting changed while a title runs. See live_settings.cpp.
#pragma once

#include <cstdint>
#include <string>

namespace ps5::live
{
	// --live WHAT: "list" prints every setting's name; "none" measures the title once, "dump" writes its shaders too; "NAME=STEPS" changes the
	// setting NAME by STEPS choices in the middle of the run. Returns the process's exit status.
	int Run(uint64_t titleId, const std::string& what, const std::string& pictures);
}
