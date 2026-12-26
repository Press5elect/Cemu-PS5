// Cemu-PS5 guest test - a Wii U program that checks the CPU emulation.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Runs the integer, floating-point, paired-single, probe, thread and timer sections and prints
// the results through OSReport (see report.h), then returns, which ends the process.
// Arguments: "clock=N" sets how many seconds of clock marks to take (default 10, 0 for none);
// "system=1" adds the system section (the title's mounts and save: system_tests.c), with "update=1"
// when an update is installed and "aoc=<16 hex digits>" for the DLC's title ID; the test titles of
// ps5/tests/titles pass them in their cos.xml. "crash=1" runs only the crash section (crash_tests.c): a
// guest null read that stops the program, for the crash report's test.
// "compiled=1" runs the integer, floating-point, paired-single and probe sections unreported until the
// recompiler has compiled them, then reports them: Cemu compiles on its own thread while the interpreter
// runs the code, so without it the results are the interpreter's, or some of each on a busy machine.
// "laps=N" (with compiled=1) then runs those sections for N guest seconds more, each lap's results against
// the first's: something for a pause, or anything else from outside, to fall into.
// "loops=KIND" runs only one of the loops of loop_tests.c.
// "speed=1" runs only the measured work of speed_tests.c.
// This program is a test tool: it is never part of a release.

#include "report.h"

#include <coreinit/time.h>

#include <stdlib.h>
#include <string.h>

// How long a section took on the guest's clock: shows which CPU mode ran (never compared).
static void timed(const char* name, void (*section)(void))
{
	const OSTime start = OSGetTime();
	section();
	gt_line("elapsed %s %llu us", name, (unsigned long long)OSTicksToMicroseconds(OSGetTime() - start));
}

// One new function per run, the last the run puts in the recompiler's queue: the queue is worked in
// order, so once it is compiled everything the run called is too.
static volatile uint32_t s_sink;
#define LAST(n)                                            \
	__attribute__((noipa)) static uint32_t last##n(uint32_t x) \
	{                                                      \
		return x * (2 * n + 3) + n;                        \
	}                                                      \
	static void call##n(void)                              \
	{                                                      \
		s_sink = last##n(s_sink);                          \
	}
LAST(0)
LAST(1)
LAST(2)
LAST(3)

// More than one run: Cemu skips queueing a function while its recompiler's lock is taken, and compiling
// a function sends others in the same range back to the interpreter until they are called again.
static void compile_sections(void)
{
	static const struct
	{
		const void* function;
		void (*call)(void);
	} last[] = {{(const void*)&last0, call0}, {(const void*)&last1, call1}, {(const void*)&last2, call2}, {(const void*)&last3, call3}};
	gt_quiet = 1;
	for (unsigned run = 0; run < sizeof(last) / sizeof(last[0]); run++)
	{
		gt_run_integer();
		gt_run_float();
		gt_run_paired();
		gt_run_probe();
		gt_wait_compiled(last[run].function, last[run].call, 3);
	}
	gt_quiet = 0;
}

static void run_laps(unsigned seconds)
{
	const OSTime limit = OSGetTime() + (OSTime)OSSecondsToTicks(seconds);
	unsigned laps = 0, different = 0;
	uint64_t first = 0;
	gt_quiet = 1;
	(void)gt_quiet_sum();
	while (laps < 2 || OSGetTime() < limit)
	{
		gt_run_integer();
		gt_run_float();
		gt_run_paired();
		const uint64_t sum = gt_quiet_sum();
		if (laps++ == 0)
			first = sum;
		else if (sum != first)
			different++;
	}
	gt_quiet = 0;
	gt_line("laps %u, %u different", laps, different);
	gt_check("laps", different == 0, "a lap's results differ from the first's");
}

int main(int argc, char** argv)
{
	unsigned clockSeconds = 10, laps = 0;
	int system = 0, update = 0, crash = 0, compiled = 0, speed = 0;
	const char* aoc = NULL;
	const char* loops = NULL;
	for (int i = 1; i < argc; i++)
	{
		if (!argv[i])
			continue;
		if (strncmp(argv[i], "clock=", 6) == 0)
			clockSeconds = (unsigned)strtoul(argv[i] + 6, NULL, 10);
		else if (strncmp(argv[i], "laps=", 5) == 0)
			laps = (unsigned)strtoul(argv[i] + 5, NULL, 10);
		else if (strcmp(argv[i], "system=1") == 0)
			system = 1;
		else if (strcmp(argv[i], "update=1") == 0)
			update = 1;
		else if (strcmp(argv[i], "crash=1") == 0)
			crash = 1;
		else if (strcmp(argv[i], "compiled=1") == 0)
			compiled = 1;
		else if (strcmp(argv[i], "speed=1") == 0)
			speed = 1;
		else if (strncmp(argv[i], "aoc=", 4) == 0)
			aoc = argv[i] + 4;
		else if (strncmp(argv[i], "loops=", 6) == 0)
			loops = argv[i] + 6;
	}

	gt_line("begin " GT_VERSION);
	if (crash)
	{
		gt_run_crash();
		return 1;
	}
	if (loops)
	{
		gt_run_loops(loops);
		gt_end();
		return 0;
	}
	if (speed)
	{
		gt_run_speed();
		gt_end();
		return 0;
	}
	if (compiled)
		compile_sections();
	if (compiled && laps)
		run_laps(laps);
	timed("integer", gt_run_integer);
	timed("float", gt_run_float);
	timed("paired", gt_run_paired);
	gt_run_probe();
	timed("threads", gt_run_threads);
	gt_run_timers(clockSeconds);
	if (system)
		gt_run_system(update, aoc);
	gt_end();
	return 0;
}
