// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the threads' floating-point state (sys/threads.cpp).
#pragma once

#include <cstdint>

namespace ps5::threads
{
	// The calling thread's MXCSR.
	uint32_t Mxcsr();

	// Starts a thread through pthread_create (the platform layer's wrap) and returns the MXCSR it
	// started with, or 0xffffffff if no thread could be made.
	uint32_t NewThreadMxcsr();

	// The boot log's MXCSR lines: the value the console started the title with, the main thread's
	// now, and a new thread's.
	void LogMxcsr(const char* where);
}
