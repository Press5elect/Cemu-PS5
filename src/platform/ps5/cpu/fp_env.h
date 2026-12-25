// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the floating-point state a guest core runs with (cpu/fp_env.cpp).
//
// A title's threads start with MXCSR 0x9fe0 (flush-to-zero and denormals-are-zero; PS5_PayloadSDK
// docs/PROBE.md), a PC's with 0x1f80. Cemu sets flush-to-zero for its guest cores
// (coreinit_Thread.cpp ConfigureHostFloatingPointEnvironment) and leaves denormals-are-zero clear,
// so a denormal input keeps its value as on the PC. On the console the same hook also clears DAZ,
// unless Debug > Denormals Are Zero is enabled (a test of the console's default). A guest thread is
// a fiber that carries its own MXCSR from switch to switch; a new one starts with the same value
// (fiber/FiberContext.cpp), not the creating thread's: CafeSystem makes the default threads on a
// host thread of its own, which on the console would hand them DAZ.
#pragma once

#include <cstdint>

namespace ps5::cpu
{
	// Debug > Denormals Are Zero (set at start from the settings).
	void SetDenormalsAreZero(bool enabled);
	bool DenormalsAreZero();
	// The MXCSR a guest core gets from the one its thread has (the first few calls are logged).
	uint32_t GuestCoreMxcsr(uint32_t mxcsr);
	// The same, not logged: what a new fiber (a guest thread) starts with (fiber/FiberContext.cpp).
	uint32_t GuestMxcsr(uint32_t mxcsr);
}
