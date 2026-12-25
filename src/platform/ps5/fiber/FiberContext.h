// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - what a fiber that is not running needs to go on, and the switch from one to another.
//
// Cemu runs each of the game's threads on a fiber and changes fibers at every guest thread switch. FiberUnix.cpp's
// swapcontext makes a system call at each of them for the signal mask, and the console's getcontext writes more than the
// libc's ucontext_t holds. The switch here is a function call: what the caller doesn't expect to survive one (System V ABI)
// it has saved itself, so six registers, the stack pointer and the two floating point control words are all there is.
#pragma once

#include <cstddef>
#include <cstdint>

namespace ps5::fiber
{
	struct SavedContext
	{
		uint64_t rsp = 0; // points at the address the fiber goes on at
		uint64_t rbp = 0, rbx = 0;
		uint64_t r12 = 0, r13 = 0, r14 = 0, r15 = 0;
		uint32_t mxcsr = 0;
		uint16_t x87Control = 0;
	};
	static_assert(offsetof(SavedContext, rbx) == 0x10 && offsetof(SavedContext, r15) == 0x30 && offsetof(SavedContext, mxcsr) == 0x38 &&
				  offsetof(SavedContext, x87Control) == 0x3c); // FiberContext.cpp's assembly

	// The context of a fiber that has not run: entry(argument) on the stack that ends at stackEnd, with a guest core's
	// MXCSR (cpu/fp_env.h), whatever the calling thread's is. entry must not return.
	SavedContext NewContext(void* stackEnd, void (*entry)(void*), void* argument);

	// FiberPS5.cpp: the stacks kept for the next fibers.
	unsigned PooledStacks();
}

// Saves the caller in `leaving` and goes on with `entering`; returns when something switches back. Both may be the same.
extern "C" void CemuPS5_FiberSwitch(ps5::fiber::SavedContext* leaving, const ps5::fiber::SavedContext* entering);
