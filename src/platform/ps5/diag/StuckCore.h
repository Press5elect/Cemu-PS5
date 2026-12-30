// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - an emulated core that does not end its time slice (diag/StuckCore.cpp).
//
// The guest's threads are fibers, and a core only changes from one to the next, stops for the In-Game Menu
// or leaves at the title's end between two time slices. A loop that never gets there, in recompiled code or
// in a library function, takes the title's other threads with it (all of them in single-core mode), and the
// title's end would wait for that core for ever.
#pragma once

#include <array>
#include <atomic>
#include <cstdint>

namespace ps5::stuck
{
	inline constexpr int kCores = 3;

	// The time slices a core has ended, or its stops at the menu's pause (coreinit_Thread.cpp).
	// Each in a cache line of its own: a core writes its count at every time slice.
	struct alignas(128) SliceCount : std::atomic<uint64_t> {};
	inline SliceCount g_slices[kCores];
	inline void SliceEnded(int core) { g_slices[core].fetch_add(1, std::memory_order_relaxed); }

	// The core threads have started or have ended (the scheduler's own calls).
	void CoresStarted();
	void CoreLeft(int core);

	// The scheduler's end, before it joins its threads: waits for the cores to leave. One that has not after two
	// seconds is written up, and taken out of its loop when that is recompiled code. In a library function it cannot
	// be: after ten seconds more g_neverEnds is called, if there is one (the console closes the app).
	void EndCores();
	extern void (*g_neverEnds)();

	// A title's end as a whole (CafeSystem::ShutdownTitle has one of these, on the thread that ends the title). TitleEndStep writes a
	// line before each part that can wait for something. A part that takes longer than the limit is written up, with
	// where the thread is, and g_neverEnds is called: a closed app instead of one that shows its last picture for ever.
	class TitleEndWatch
	{
	public:
		TitleEndWatch();
		~TitleEndWatch();
		TitleEndWatch(const TitleEndWatch&) = delete;
		TitleEndWatch& operator=(const TitleEndWatch&) = delete;
	};
	void TitleEndStep(const char* what);
	inline std::atomic<int> g_titleEndLimitMs{20'000};
	inline void (*g_titleEndStepHook)(const char* what) = nullptr; // the PC's test

	// While a title runs, once a frame and not while it is paused.
	class Watch
	{
	public:
		void Restart() { *this = Watch(); }
		// A core that has been in one time slice for three seconds is written to the log, once: where it is, and in which
		// guest thread. In recompiled code its function is also compiled anew so that each way out of it looks
		// at the time slice, which ends a loop that never did. True when something was written.
		bool Look();

	private:
		struct Core
		{
			uint64_t slices = 0;
			uint64_t sinceNs = 0;
			bool told = false;
		};
		std::array<Core, kCores> m_cores{};
	};
}
