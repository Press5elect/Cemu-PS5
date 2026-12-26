// Cemu-PS5 guest test - loops and library calls that must not keep a core for themselves.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
//
// "loops=KIND" in the program's arguments runs one of these alone. In Cemu's single-core mode one host
// thread runs all three cores, and a guest thread only makes room for the others at the end of its time
// slice: a loop that never gets there stops the title for good.
//   jump     waits for a flag another thread sets, in a loop whose only way back is a jump through CTR to
//            code below it (a switch whose cases lie before it), compiled by the recompiler
//   return   the same with BLR as the way back
//   release  releases spin locks that another thread holds, and that nobody holds
//   patched  a function that a community patch (run-loops-test.sh writes it) gives a call right in front of its
//            return: the return would jump to itself for ever
//   entered  a function entered at a conditional branch, whose two ways both lead into a loop that uses more registers
//            than the PC's processor has: the recompiler's thread never came back from giving them out, and the
//            title's end waited for that thread
//   sound    waits for AXUserBegin to succeed while the sound thread is in the middle of a frame

#include "report.h"

#include <coreinit/memdefaultheap.h>
#include <coreinit/spinlock.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <sndcore2/core.h>
#include <sndcore2/device.h>
#include <sndcore2/voice.h>

#include <string.h>

#define STACK_SIZE (64 * 1024)

int32_t AXUserBegin(void); // in libsndcore2, not in wut's header
int32_t AXUserEnd(void);

static OSThread s_thread __attribute__((aligned(16)));
static volatile uint32_t s_flag;
static OSSpinLock s_lock, s_deafLock;
static volatile uint32_t s_held;

// Counts its rounds until the flag is set. The cases (1:) lie before the loop's head (2:).
__attribute__((noipa)) static uint32_t wait_jump(const volatile uint32_t* flag)
{
	uint32_t rounds = 0, value, target;
	__asm__ volatile("lis %[target], 1f@ha\n"
					 "addi %[target], %[target], 1f@l\n"
					 "b 2f\n"
					 "1: addi %[rounds], %[rounds], 1\n"
					 "b 2f\n"
					 "2: lwz %[value], 0(%[flag])\n"
					 "cmpwi %[value], 0\n"
					 "bne 3f\n"
					 "mtctr %[target]\n"
					 "nop\n"
					 "bctr\n"
					 "3:\n"
					 : [rounds] "+r"(rounds), [value] "=&r"(value), [target] "=&b"(target)
					 : [flag] "b"(flag)
					 : "ctr", "cr0", "memory");
	return rounds;
}

__attribute__((noipa)) static uint32_t wait_return(const volatile uint32_t* flag)
{
	uint32_t rounds = 0, value, target, lr;
	__asm__ volatile("mflr %[lr]\n"
					 "lis %[target], 1f@ha\n"
					 "addi %[target], %[target], 1f@l\n"
					 "b 2f\n"
					 "1: addi %[rounds], %[rounds], 1\n"
					 "b 2f\n"
					 "2: lwz %[value], 0(%[flag])\n"
					 "cmpwi %[value], 0\n"
					 "bne 3f\n"
					 "mtlr %[target]\n"
					 "nop\n"
					 "blr\n"
					 "3: mtlr %[lr]\n"
					 : [rounds] "+r"(rounds), [value] "=&r"(value), [target] "=&b"(target), [lr] "=&r"(lr)
					 : [flag] "b"(flag)
					 : "lr", "cr0", "memory");
	return rounds;
}

static const volatile uint32_t s_set = 1;
static volatile uint32_t s_sink;

// A few rounds at a time, so that the code behind the jump is reached, and compiled, too: a thread of its own
// ends each wait.
static int set_flag(int argc, void* argv)
{
	(void)argc;
	(void)argv;
	OSSleepTicks(OSMillisecondsToTicks(2));
	s_flag = 1;
	return 0;
}

static int start(OSThreadEntryPointFn entry)
{
	static void* stack;
	if (!stack)
		stack = MEMAllocFromDefaultHeapEx(STACK_SIZE, 16);
	memset(&s_thread, 0, sizeof(s_thread));
	if (!stack || !OSCreateThread(&s_thread, entry, 0, NULL, (uint8_t*)stack + STACK_SIZE, STACK_SIZE, 16, OS_THREAD_ATTRIB_AFFINITY_CPU1))
		return 0;
	OSResumeThread(&s_thread);
	return 1;
}

static uint32_t (*s_wait)(const volatile uint32_t* flag);

static void call_wait(void)
{
	int result;
	s_flag = 0;
	if (!start(set_flag))
		return;
	s_sink += s_wait(&s_flag);
	OSJoinThread(&s_thread, &result);
}

static void run_wait(const char* name, uint32_t (*wait)(const volatile uint32_t*))
{
	s_wait = wait;
	s_sink += wait(&s_set);
	gt_wait_compiled((const void*)wait, call_wait, 5);
	int slow = 0;
	for (int i = 0; i < 50; i++)
	{
		const OSTime from = OSGetTime();
		call_wait();
		if (OSGetTime() - from > (OSTime)OSMillisecondsToTicks(500))
			slow++;
	}
	gt_check(name, slow == 0, "a wait took longer than half a second");
}

// The patch puts "bla" into the lfs's place, to code that loads the second value; the function keeps no return address.
float gt_patched(const volatile float* value);
__asm__(".section .text.gt_patched,\"ax\",@progbits\n"
		".globl gt_patched\n"
		".type gt_patched, @function\n"
		"gt_patched: lfs 1, 0(3)\n"
		"blr\n"
		".size gt_patched, .-gt_patched\n"
		".previous\n");
static volatile float s_values[2] = {1.0f, 2.0f}; // the function's own, and the one the patch takes
static volatile float s_got;

static void call_patched(void)
{
	s_got = gt_patched(s_values);
}

static void run_patched(void)
{
	gt_line("calling the patched function");
	call_patched();
	gt_check("patched first", s_got == 2.0f, "not the patch's value");
	gt_wait_compiled((const void*)gt_patched, call_patched, 5);
	for (int i = 0; i < 1000; i++)
		call_patched();
	gt_check("patched", s_got == 2.0f, "not the patch's value");
}

static int owned(const OSSpinLock* lock, const OSThread* by)
{
	return *(OSThread* const volatile*)lock == by; // its first word
}

static int hold_lock(int argc, void* argv)
{
	(void)argc;
	(void)argv;
	OSAcquireSpinLock(&s_lock);
	OSUninterruptibleSpinLock_Acquire(&s_deafLock);
	s_held = 1;
	while (s_held == 1)
		OSSleepTicks(OSMillisecondsToTicks(1)); // a lock's holder has the highest priority: no yield lets the others run
	OSUninterruptibleSpinLock_Release(&s_deafLock);
	OSReleaseSpinLock(&s_lock);
	return 0;
}

static void run_release(void)
{
	int result;
	OSInitSpinLock(&s_lock);
	OSInitSpinLock(&s_deafLock);
	gt_line("releasing a lock nobody holds");
	OSReleaseSpinLock(&s_lock);
	OSUninterruptibleSpinLock_Release(&s_deafLock);
	gt_check("release free", owned(&s_lock, NULL) && owned(&s_deafLock, NULL), "the lock has an owner now");
	if (!start(hold_lock))
		return;
	while (!s_held)
		OSYieldThread();
	gt_line("releasing another thread's lock");
	OSReleaseSpinLock(&s_lock);
	OSUninterruptibleSpinLock_Release(&s_deafLock);
	gt_check("release other", owned(&s_lock, &s_thread) && owned(&s_deafLock, &s_thread), "it lost its owner");
	s_held = 2;
	OSJoinThread(&s_thread, &result);
	// and they still work
	OSAcquireSpinLock(&s_lock);
	OSUninterruptibleSpinLock_Acquire(&s_deafLock);
	gt_check("release after", owned(&s_lock, OSGetCurrentThread()) && owned(&s_deafLock, OSGetCurrentThread()), "not taken");
	OSUninterruptibleSpinLock_Release(&s_deafLock);
	OSReleaseSpinLock(&s_lock);
	gt_check("release own", owned(&s_lock, NULL) && owned(&s_deafLock, NULL), "not released");
}

// The sound thread's callback is in the middle of its frame, and waits for something there.
static void sound_frame(void* data)
{
	(void)data;
	s_flag = 1;
	OSSleepTicks(OSMicrosecondsToTicks(200));
}

static void run_sound(void)
{
	AXInitParams params;
	memset(&params, 0, sizeof(params));
	params.renderer = AX_INIT_RENDERER_48KHZ;
	AXInitWithParams(&params);
	AXRegisterDeviceFinalMixCallback(AX_DEVICE_TYPE_TV, sound_frame);
	int waited = 0;
	int slow = 0;
	OSTime longest = 0, all = 0;
	const OSTime until = OSGetTime() + (OSTime)OSSecondsToTicks(3);
	while (OSGetTime() < until)
	{
		s_flag = 0;
		while (!s_flag)
			OSYieldThread();
		const OSTime from = OSGetTime();
		int32_t got = AXUserBegin();
		if (got < 0)
			waited++;
		while (got < 0)
			got = AXUserBegin();
		AXUserEnd();
		const OSTime took = OSGetTime() - from;
		all += took;
		if (took > (OSTime)OSMillisecondsToTicks(2))
			slow++;
		if (took > longest)
			longest = took;
	}
	AXQuit();
	gt_line("elapsed sound longest %llu us, all %llu us, %d waits, %d over 2 ms", (unsigned long long)OSTicksToMicroseconds(longest), (unsigned long long)OSTicksToMicroseconds(all), waited, slow);
	gt_check("sound waits", waited != 0, "no wait fell into a frame");
	// Not the longest: a busy PC stops the emulator for some ms now and then. Before the fix every wait was over 2 ms.
	gt_check("sound", slow * 20 < waited, "one wait in 20 or more took longer than 2 ms");
}

// The recompiler finds the entry (it is in the data, after a NOP) and compiles from there on, as it does where a game gets into
// a function at that place. EXTRA: more registers for the loop. What they hold is not known, so nothing of them gets into the
// result.
#define ENTERED(NAME, EXTRA) \
	uint32_t NAME(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e, uint32_t f, uint32_t g, uint32_t rounds); \
	__asm__(".section .text\n" \
			".global " #NAME "\n" #NAME ":\n" \
			"mtctr 10\n" \
			"cmpwi 10, 5\n" \
			"nop\n" \
			"3: beq 2f\n" \
			"xori 3, 3, 0\n" \
			"2: add 3, 3, 4\n" \
			"add 4, 4, 5\n" \
			"add 5, 5, 6\n" \
			"add 6, 6, 7\n" \
			"add 7, 7, 8\n" \
			"add 8, 8, 9\n" \
			"add 9, 9, 3\n" EXTRA \
			"bdnz 2b\n" \
			"blr\n" \
			".section .data\n" \
			".balign 4\n" \
			".long 3b\n" \
			".previous\n");

ENTERED(gt_entered0, "")
ENTERED(gt_entered1, "add 11, 11, 3\n")
ENTERED(gt_entered2, "add 11, 11, 12\n")
ENTERED(gt_entered3, "add 11, 11, 12\nadd 0, 0, 11\n")
ENTERED(gt_entered4, "add 11, 11, 12\nadd 0, 0, 1\n")
ENTERED(gt_entered5, "add 11, 11, 12\nadd 0, 0, 1\nadd 12, 12, 13\n")
ENTERED(gt_entered6, "add 11, 11, 12\nadd 0, 0, 1\nadd 12, 12, 13\nadd 11, 11, 2\n")

static void run_entered(void)
{
	static uint32_t (*const functions[])(uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) = {
		gt_entered0, gt_entered1, gt_entered2, gt_entered3, gt_entered4, gt_entered5, gt_entered6};
	uint32_t r[7] = {1, 2, 3, 4, 5, 6, 7};
	for (int round = 0; round < 1000; round++)
	{
		for (int i = 0; i < 6; i++)
			r[i] += r[i + 1];
		r[6] += r[0];
	}
	int wrong = 0;
	const OSTime until = OSGetTime() + (OSTime)OSSecondsToTicks(2); // the recompiler has them well before that
	while (OSGetTime() < until)
		for (unsigned i = 0; i < sizeof(functions) / sizeof(functions[0]); i++)
			if (functions[i](1, 2, 3, 4, 5, 6, 7, 1000) != r[0])
				wrong++;
	gt_check("entered", wrong == 0, "a wrong result");
}

void gt_run_loops(const char* kind)
{
	gt_line("loops %s; the patched function is at %08x", kind, (unsigned)(uintptr_t)gt_patched);
	if (strcmp(kind, "jump") == 0)
		run_wait("jump", wait_jump);
	else if (strcmp(kind, "return") == 0)
		run_wait("return", wait_return);
	else if (strcmp(kind, "patched") == 0)
		run_patched();
	else if (strcmp(kind, "release") == 0)
		run_release();
	else if (strcmp(kind, "entered") == 0)
		run_entered();
	else if (strcmp(kind, "sound") == 0)
		run_sound();
	else
		gt_check("loops", 0, "no such kind");
}
