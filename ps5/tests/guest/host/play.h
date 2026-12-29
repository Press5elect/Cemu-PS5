// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - cemu-guest-host --play: a title run for a while, on a phone and from a network share too. See play.cpp.
#pragma once

#include <cstdint>
#include <string>

namespace ps5::play
{
	bool Mount(const std::string& url);
	int Run(uint64_t titleId, unsigned seconds, const std::string& phoneKey, unsigned pauseAt, unsigned pauseFor, const std::string& loadingOut, const std::string& script, int state = 0, const std::string& patch = {});
}
