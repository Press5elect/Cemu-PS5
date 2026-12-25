// Cemu-PS5 guest test - a deliberate guest null read, for the crash report (never in a normal run).
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
//
// "crash=1" in the program's arguments: a thread named "crash test" calls three functions deep a
// reader of a structure's field at offset 0x18 through a real structure, then once through a null
// pointer: the guest reads address 0x18, where Cemu maps nothing, and the host faults there.
// Cemu's recompiler compiles on its own host thread, which a busy machine can hold up for any time, so
// the program calls the reader until it is compiled (gt_wait_compiled, report.h).
// ps5/tests/run-host-tests.sh runs it with cemu-guest-host --crash-report and checks the report's
// guest lines (the thread, the guest address, IP's module, the backchain).

#include "report.h"

#include <coreinit/memdefaultheap.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>

#include <string.h>

#define CRASH_STACK_SIZE (64 * 1024)

typedef struct
{
	uint32_t words[8]; // the field read is words[6], at offset 0x18
} CrashRecord;

static volatile uint32_t s_sink;
static CrashRecord s_record = {{1, 2, 3, 4, 5, 6, 7, 8}};
static OSThread s_thread __attribute__((aligned(16)));

__attribute__((noinline)) static uint32_t crash_read_field(const volatile CrashRecord* record)
{
	return record->words[6];
}

__attribute__((noinline)) static uint32_t crash_level3(const volatile CrashRecord* record)
{
	const uint32_t v = crash_read_field(record);
	s_sink += v;
	return v + 3;
}

__attribute__((noinline)) static uint32_t crash_level2(const volatile CrashRecord* record)
{
	const uint32_t v = crash_level3(record);
	s_sink ^= v;
	return v + 2;
}

__attribute__((noinline)) static uint32_t crash_level1(const volatile CrashRecord* record)
{
	const uint32_t v = crash_level2(record);
	s_sink += v;
	return v + 1;
}

static void read_real(void)
{
	s_sink += crash_level1(&s_record);
}

static int crash_thread(int argc, void* argv)
{
	(void)argc;
	(void)argv;
	gt_wait_compiled((const void*)&crash_read_field, read_real, 30);
	gt_line("crash reading a field at offset 0x18 through a null pointer");
	const volatile CrashRecord* record = NULL;
	__asm__ volatile("" : "+r"(record)); // the compiler does not see the null
	s_sink += crash_level1(record);
	gt_line("crash FAIL the null read did not stop the program");
	return 0;
}

void gt_run_crash(void)
{
	void* stack = MEMAllocFromDefaultHeapEx(CRASH_STACK_SIZE, 16);
	if (!stack)
	{
		gt_line("check crash FAIL no stack");
		return;
	}
	memset(&s_thread, 0, sizeof(s_thread));
	if (!OSCreateThread(&s_thread, crash_thread, 0, NULL, (uint8_t*)stack + CRASH_STACK_SIZE, CRASH_STACK_SIZE, 16,
						OS_THREAD_ATTRIB_AFFINITY_CPU1))
	{
		gt_line("check crash FAIL OSCreateThread");
		return;
	}
	OSSetThreadName(&s_thread, "crash test");
	OSResumeThread(&s_thread);
	int result = 0;
	OSJoinThread(&s_thread, &result);
}
