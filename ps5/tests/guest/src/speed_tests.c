// Cemu-PS5 guest test - how fast translated code, library calls and thread changes run.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
//
// "speed=1" in the program's arguments runs these alone. Each does the same work 25 times once it has been
// compiled and prints the shortest time ("speed <name> <us> us") and a checksum of what it worked out, which must
// not depend on the build. The times compare two builds on one machine and say nothing about another machine.
//   calls     a game's shape: 4096 small functions in 1 MB of code, called through pointers in a mixed order
//   returns   4096 functions that each call four of 64 shared ones directly: these return to another place each time
//   objects   a list of 200000 objects of 256 bytes, spread over 48 MB, each with a small update
//   matrix    4x4 matrices times vectors in single precision, with a reciprocal square root
//   copies    small structures copied and compared word by word
//   library   library calls that do next to nothing
//   yield     OSYieldThread with no other thread to run
//   yield-low the same with a thread of a lower priority ready, which must not run
//   change    OSYieldThread between two threads of the same priority

#include "report.h"

#include <coreinit/core.h>
#include <coreinit/memdefaultheap.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>

#include <string.h>

#define STACK_SIZE (64 * 1024)

typedef struct Object
{
	struct Object* next;
	uint32_t state, count;
	float position[3], speed[3];
	uint32_t rest[54];
} Object;

typedef uint32_t (*Small)(uint32_t a, uint32_t* table);

// 4096 functions that are not the same one
#define SMALL(n)                                                                                      \
	__attribute__((noipa, aligned(256))) static uint32_t small_##n(uint32_t a, uint32_t* table)       \
	{                                                                                                 \
		const uint32_t v = table[(a ^ (0x##n * 7)) & 1023];                                           \
		if (v & 16)                                                                                   \
			table[(a + 0x##n) & 1023] = v + a;                                                        \
		return (v + 0x##n * 0x9e37u) ^ (a >> 3);                                                      \
	}
#define EACH16(M, p) M(p##0) M(p##1) M(p##2) M(p##3) M(p##4) M(p##5) M(p##6) M(p##7) M(p##8) M(p##9) M(p##a) M(p##b) M(p##c) M(p##d) M(p##e) M(p##f)
#define EACH256(M, p) EACH16(M, p##0) EACH16(M, p##1) EACH16(M, p##2) EACH16(M, p##3) EACH16(M, p##4) EACH16(M, p##5) EACH16(M, p##6) EACH16(M, p##7) \
	EACH16(M, p##8) EACH16(M, p##9) EACH16(M, p##a) EACH16(M, p##b) EACH16(M, p##c) EACH16(M, p##d) EACH16(M, p##e) EACH16(M, p##f)
#define EACH4096(M) EACH256(M, 0) EACH256(M, 1) EACH256(M, 2) EACH256(M, 3) EACH256(M, 4) EACH256(M, 5) EACH256(M, 6) EACH256(M, 7) \
	EACH256(M, 8) EACH256(M, 9) EACH256(M, a) EACH256(M, b) EACH256(M, c) EACH256(M, d) EACH256(M, e) EACH256(M, f)
EACH4096(SMALL)
#define ENTRY(n) small_##n,
static const Small s_small[4096] = {EACH4096(ENTRY)};

// 64 small functions that many others call
#define SHARED(p, n)                                                                       \
	__attribute__((noipa)) static uint32_t shared_##p##n(uint32_t a, const uint32_t* table) \
	{                                                                                      \
		return table[(a + 0x##p##n) & 1023] ^ (a >> 5);                                    \
	}
#define SHARED16(p) SHARED(p, 0) SHARED(p, 1) SHARED(p, 2) SHARED(p, 3) SHARED(p, 4) SHARED(p, 5) SHARED(p, 6) SHARED(p, 7) \
	SHARED(p, 8) SHARED(p, 9) SHARED(p, a) SHARED(p, b) SHARED(p, c) SHARED(p, d) SHARED(p, e) SHARED(p, f)
SHARED16(0) SHARED16(1) SHARED16(2) SHARED16(3)

// and 4096 that call them: abc calls 0b, 1c, 2a and 3b
#define CALLER(a, b, c)                                                                    \
	__attribute__((noipa)) static uint32_t caller_##a##b##c(uint32_t v, uint32_t* table)   \
	{                                                                                      \
		v = shared_0##b(v + 0x##a##b##c, table);                                           \
		v += shared_1##c(v, table);                                                        \
		v ^= shared_2##a(v, table);                                                        \
		return v + shared_3##b(v, table);                                                  \
	}
#define DIGITS(M, ...) M(__VA_ARGS__, 0) M(__VA_ARGS__, 1) M(__VA_ARGS__, 2) M(__VA_ARGS__, 3) M(__VA_ARGS__, 4) M(__VA_ARGS__, 5) M(__VA_ARGS__, 6) M(__VA_ARGS__, 7) \
	M(__VA_ARGS__, 8) M(__VA_ARGS__, 9) M(__VA_ARGS__, a) M(__VA_ARGS__, b) M(__VA_ARGS__, c) M(__VA_ARGS__, d) M(__VA_ARGS__, e) M(__VA_ARGS__, f)
#define DIGITS2(M, ...) M(__VA_ARGS__, 0) M(__VA_ARGS__, 1) M(__VA_ARGS__, 2) M(__VA_ARGS__, 3) M(__VA_ARGS__, 4) M(__VA_ARGS__, 5) M(__VA_ARGS__, 6) M(__VA_ARGS__, 7) \
	M(__VA_ARGS__, 8) M(__VA_ARGS__, 9) M(__VA_ARGS__, a) M(__VA_ARGS__, b) M(__VA_ARGS__, c) M(__VA_ARGS__, d) M(__VA_ARGS__, e) M(__VA_ARGS__, f)
#define CALLERS(a, b) DIGITS(CALLER, a, b)
#define CALLERS_OF(a) DIGITS2(CALLERS, a)
#define CALLER_ENTRY(a, b, c) caller_##a##b##c,
#define CALLER_ENTRIES(a, b) DIGITS(CALLER_ENTRY, a, b)
#define CALLER_ENTRIES_OF(a) DIGITS2(CALLER_ENTRIES, a)
#define EACH_DIGIT(M) M(0) M(1) M(2) M(3) M(4) M(5) M(6) M(7) M(8) M(9) M(a) M(b) M(c) M(d) M(e) M(f)
EACH_DIGIT(CALLERS_OF)
static const Small s_callers[4096] = {EACH_DIGIT(CALLER_ENTRIES_OF)};

static uint32_t s_table[1024];
static Object* s_objects;
static OSThread s_other __attribute__((aligned(16)));
static volatile uint32_t s_stop, s_otherRuns;

__attribute__((noipa)) static uint32_t run_calls(uint32_t rounds)
{
	uint32_t a = 1, at = 0;
	for (uint32_t i = 0; i < rounds; i++)
	{
		at = (at * 1229 + 577) & 4095; // every function once in 4096 calls
		a = s_small[at](a, s_table);
	}
	return a;
}

__attribute__((noipa)) static uint32_t run_returns(uint32_t rounds)
{
	uint32_t a = 1, at = 0;
	for (uint32_t i = 0; i < rounds; i++)
	{
		at = (at * 1229 + 577) & 4095;
		a = s_callers[at](a, s_table);
	}
	return a;
}

__attribute__((noipa)) static void update_object(Object* o, float step)
{
	for (int i = 0; i < 3; i++)
		o->position[i] += o->speed[i] * step;
	if (o->position[1] < 0.0f)
	{
		o->position[1] = -o->position[1];
		o->speed[1] = -o->speed[1];
		o->state ^= 1;
	}
	o->count++;
}

__attribute__((noipa)) static uint32_t run_objects(uint32_t rounds)
{
	uint32_t sum = 0;
	for (uint32_t i = 0; i < rounds; i++)
		for (Object* o = s_objects; o; o = o->next)
		{
			update_object(o, 0.25f);
			sum += o->state + gt_bits32(o->position[1]);
		}
	return sum;
}

__attribute__((noipa)) static void transform(float* out, const float* m, const float* v)
{
	for (int row = 0; row < 3; row++)
		out[row] = m[row * 4] * v[0] + m[row * 4 + 1] * v[1] + m[row * 4 + 2] * v[2] + m[row * 4 + 3];
}

__attribute__((noipa)) static void normalize(float* v)
{
	const float square = v[0] * v[0] + v[1] * v[1] + v[2] * v[2];
	double root;
	__asm__("frsqrte %0, %1" : "=f"(root) : "f"((double)square));
	const float half = 0.5f * (float)(root * (3.0 - (double)square * root * root));
	v[0] *= half;
	v[1] *= half;
	v[2] *= half;
}

__attribute__((noipa)) static uint32_t run_matrix(uint32_t rounds)
{
	const float m[12] = {0.8f, -0.6f, 0.0f, 0.25f, 0.6f, 0.8f, 0.0f, 0.5f, 0.0f, 0.0f, 1.0f, 0.125f};
	float v[3] = {1.0f, 0.5f, 0.25f}, w[3];
	uint32_t sum = 0;
	for (uint32_t i = 0; i < rounds; i++)
	{
		transform(w, m, v);
		normalize(w);
		memcpy(v, w, sizeof(v));
		sum = sum * 31 + gt_bits32(v[0]);
	}
	return sum;
}

typedef struct
{
	uint32_t word[16];
	uint16_t half[8];
	uint8_t byte[16];
} Block;

__attribute__((noipa)) static uint32_t run_copies(uint32_t rounds)
{
	static Block blocks[64];
	uint32_t sum = 0;
	for (uint32_t i = 0; i < rounds; i++)
	{
		Block* const to = &blocks[(i * 7) & 63];
		*to = blocks[(i * 13 + 5) & 63];
		to->word[i & 15] += i;
		to->half[i & 7] = (uint16_t)(to->half[(i + 3) & 7] + i);
		to->byte[i & 15] ^= (uint8_t)i;
		for (int k = 0; k < 16; k++)
			sum += to->word[k] ^ to->byte[k];
		sum += to->half[(sum >> 4) & 7];
	}
	return sum;
}

__attribute__((noipa)) static uint32_t run_library(uint32_t rounds)
{
	uint32_t sum = 0;
	for (uint32_t i = 0; i < rounds; i++)
		sum += OSGetCoreId() + OSGetThreadPriority(OSGetCurrentThread());
	return sum;
}

__attribute__((noipa)) static uint32_t run_yield(uint32_t rounds)
{
	uint32_t sum = 0;
	for (uint32_t i = 0; i < rounds; i++)
	{
		OSYieldThread();
		sum += i ^ (sum << 1);
	}
	return sum;
}

static int other(int argc, void* argv)
{
	(void)argc;
	(void)argv;
	while (!s_stop)
	{
		s_otherRuns++;
		OSYieldThread();
	}
	return 0;
}

static OSTime s_best;
static void run(const char* name, uint32_t (*work)(uint32_t), uint32_t rounds)
{
	uint32_t first = 0;
	s_best = 0;
	work(rounds / 8 + 1);
	OSSleepTicks(OSMillisecondsToTicks(400)); // the recompiler's threads catch up
	work(rounds / 8 + 1);
	OSSleepTicks(OSMillisecondsToTicks(100));
	for (int i = 0; i < 25; i++)
	{
		const OSTime from = OSGetTime();
		first = first * 31 + work(rounds);
		const OSTime took = OSGetTime() - from;
		if (i == 0 || took < s_best)
			s_best = took;
	}
	gt_value(name, first);
	gt_line("speed %s %lu us", name, (unsigned long)OSTicksToMicroseconds(s_best));
}

static int all(int argc, void* argv)
{
	(void)argc;
	(void)argv;
	enum { objects = 200000 };
	for (uint32_t i = 0; i < 1024; i++)
		s_table[i] = i * 0x01000193u;
	s_objects = MEMAllocFromDefaultHeapEx(objects * sizeof(Object), 64);
	gt_check("speed-memory", s_objects != NULL, "no room for the objects");
	if (!s_objects)
		return 0;
	memset(s_objects, 0, objects * sizeof(Object));
	uint32_t at = 0;
	for (uint32_t i = 0; i < objects; i++)
	{
		const uint32_t next = (at + 74093) % objects; // a step that visits every one
		Object* const o = &s_objects[at];
		o->next = i + 1 < objects ? &s_objects[next] : NULL;
		o->position[1] = (float)(i & 255);
		o->speed[0] = 1.0f;
		o->speed[1] = -(float)(i & 7);
		at = next;
	}
	run("calls", run_calls, 409600);
	run("returns", run_returns, 102400);
	run("objects", run_objects, 1);
	run("matrix", run_matrix, 200000);
	run("copies", run_copies, 100000);
	run("library", run_library, 200000);
	run("yield", run_yield, 40000);

	void* const stack = MEMAllocFromDefaultHeapEx(STACK_SIZE, 16);
	for (int same = 0; same < 2; same++)
	{
		s_stop = s_otherRuns = 0;
		memset(&s_other, 0, sizeof(s_other));
		if (!OSCreateThread(&s_other, other, 0, NULL, (uint8_t*)stack + STACK_SIZE, STACK_SIZE, same ? 16 : 20, OS_THREAD_ATTRIB_AFFINITY_CPU2))
			return 0;
		OSResumeThread(&s_other);
		run(same ? "change" : "yield-low", run_yield, 40000);
		const uint32_t ran = s_otherRuns; // between the measurements this thread sleeps, and the other runs
		OSYieldThread();
		const uint32_t after = s_otherRuns;
		run_yield(1000);
		if (same)
			gt_check("change", s_otherRuns >= after + 900, "the other thread did not get its turns");
		else
			gt_check("yield-low", s_otherRuns == ran, "a thread of lower priority ran");
		s_stop = 1;
		int result;
		OSJoinThread(&s_other, &result);
	}
	return 0;
}

// On core 2, which a game has for its own work (core 1 also looks after sound and alarms).
void gt_run_speed(void)
{
	static OSThread thread __attribute__((aligned(16)));
	void* const stack = MEMAllocFromDefaultHeapEx(STACK_SIZE, 16);
	if (!stack || !OSCreateThread(&thread, all, 0, NULL, (uint8_t*)stack + STACK_SIZE, STACK_SIZE, 16, OS_THREAD_ATTRIB_AFFINITY_CPU2))
	{
		gt_check("speed", 0, "no thread");
		return;
	}
	OSResumeThread(&thread);
	int result;
	OSJoinThread(&thread, &result);
}
