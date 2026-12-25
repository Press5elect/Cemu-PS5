// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - what the process start (sys/crt.cpp) found, for the boot log.
#pragma once

#include <cstdint>

extern "C"
{
	extern uint32_t g_ps5_crt_mxcsr_at_start;   // MXCSR as the console started the title (before ps5_fp_ieee)
	extern uint64_t g_ps5_crt_bss_bytes;        // size of the BSS
	extern uint64_t g_ps5_crt_bss_dirty_bytes;  // BSS bytes that were not zero at _start (cleared)
}
