// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - which processors a game's threads run on. The layout is Crux2's (ps5/frontend/ps5_thread_layout.h)
// and OGBox's ("GPU on separate cores"), both Press5elect's and both run on the console: the threads a game
// waits for each have a core of their own, and everything else is kept off them.
//
// The title has processors 0 to 12; 2n and 2n+1 are one core's two hardware threads:
//   0-1, 2-3, 4-5   the three Wii U cores (JitState.h, PlaceCoreThread)
//   6-7             Cemu's GPU thread (Latte), which feeds the graphics driver
//   8-12            everything else: the graphics driver's recorder and submit thread, shader and pipeline compiles, the recompiler, sound, files, the frontend
//
// Only while a game runs. While its stored shaders load, its cores have not started yet and the compile
// threads have all 13 processors.
#pragma once

#include <cstdint>

namespace ps5::cpu
{
	constexpr uint64_t kTitleProcessors = 0x1fff;
	constexpr uint64_t kGpuThreadProcessors = 0xc0;
	constexpr uint64_t CoreProcessors(int core) { return uint64_t{3} << (2 * core); }
	constexpr uint64_t kOtherProcessors = kTitleProcessors & ~(CoreProcessors(0) | CoreProcessors(1) | CoreProcessors(2) | kGpuThreadProcessors);
	static_assert(kOtherProcessors == 0x1f00);

	// The calling thread, and every thread it starts, on these processors. 0, or the error.
	int KeepThreadOn(uint64_t processors);
	// The processors the calling thread may use; 0 when the console does not say.
	uint64_t ThreadProcessors();

	// After the game (frontend/GameSession.cpp): every thread on any processor again.
	void EndLayout();

	// From each thread as it names itself: one started by a thread with a core of its own gets that core,
	// and moves to the others.
	void PlaceNamedThread(const char* name);

	// From the graphics driver's recorder (threaded recording, vulkan/RadvEnv.cpp) and its submit thread as
	// they start: the GPU thread's pictures wait for both, so they run before the compiles and the other
	// threads they share processors with. Not on the GPU thread's core: the recorder looks for work between
	// batches, and in Crux2 that slowed the thread next to it.
	void PlaceDriverThread(const char* name);
}

// LatteThread.cpp, on the GPU thread: the stored shaders are loaded and the game's cores start next.
void CemuPS5_BeginThreadLayout();
// VulkanPipelineCompiler.cpp: the calling thread runs only where no other thread wants to.
void CemuPS5_RunInBackground();
