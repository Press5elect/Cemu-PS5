// Cemu-PS5 - a module with code of its own that the save state program (state/state_main.c) loads and releases while it
// runs: built twice, as statelib1.rpl and statelib2.rpl (NUMBER).
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
#include <coreinit/dynload.h>
#include <coreinit/thread.h>
#include <stdint.h>

static uint32_t s_sum = 0x1234567 * NUMBER; // each load begins with this again
static uint32_t s_calls;
static const uint32_t s_table[4] = {3 * NUMBER, 5, 7, 11};
static const uint32_t* const s_pointer = s_table; // (an address in it, set when it is linked)

uint32_t statelib_next(uint32_t value)
{
	if (OSGetCurrentThread()) // a function of a library
		s_calls++;
	s_sum = s_sum * 31 + s_pointer[value & 3] + value;
	return s_sum ^ s_calls;
}

int rpl_entry(OSDynLoad_Module module, OSDynLoad_EntryReason reason)
{
	if (reason == OS_DYNLOAD_LOADED)
		s_sum += NUMBER;
	return 0;
}
