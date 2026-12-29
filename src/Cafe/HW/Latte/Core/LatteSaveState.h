// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the GPU's part of a save state
#pragma once

class PS5StateStream;

// LatteThread.cpp: runs `work` on the GPU thread once the GPU has done every command it was given. False: it did not come
// to that in time, and the work is not done. With `vsync` the vsync goes on until then although the title is paused, and
// wakes threads: the caller must not hold the scheduler's lock.
bool LatteThread_ps5Run(const std::function<void()>& work, std::chrono::steady_clock::duration patience, bool vsync);

namespace LatteSaveState
{
	// On the GPU thread: everything the GPU owes the game's memory is in it. Empty: it is; otherwise why not.
	std::string Rest();
	// On the GPU thread: every texture and buffer it made from the game's memory is dropped.
	void Forget();
	// On the GPU thread: what it has drawn, in the size it was drawn in. Loading: Forget() was called, and the memory is the
	// state's.
	void Pictures(PS5StateStream& s);
	// The registers. The GPU rests, or waits for GX2Init.
	void State(PS5StateStream& s);
} // namespace LatteSaveState
