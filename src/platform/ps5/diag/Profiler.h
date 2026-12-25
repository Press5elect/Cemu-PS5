// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the sampling profiler (Debug > CPU Profiler): Profiler.cpp has how it works.
#pragma once

#include <cstddef>
#include <cstdint>

namespace ps5::profiler
{
	// Before a game's threads start (frontend/GameSession.cpp). `folder` holds the build's symbols.txt.
	void Start(const char* folder);
	// After they have ended.
	void Stop();

	// From a thread as it names itself: the ones the profiler is for join it.
	void ThreadNamed(const char* name);
	// From the recompiler: the code it made of the game's function at `address`.
	void GameFunctionMade(const void* code, size_t size, uint32_t address);
}
