// Cemu-PS5 guest test - guest threads, cores and synchronisation.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
//
// The counts are deterministic (value lines, compared); which core ran what is not and is only
// checked. Sections:
//   ping-pong   two threads pass a counter through two message queues 10000 times
//   mutex       four threads, one on each core plus one free, add 1 to a shared counter 100000 times each
//   cond        a producer and a consumer on a condition variable, 2000 items, checksummed in order
//   join        threads return values through OSJoinThread
//   cores       a thread pinned to each core reports OSGetCoreId

#include "report.h"

#include <coreinit/condition.h>
#include <coreinit/core.h>
#include <coreinit/memdefaultheap.h>
#include <coreinit/messagequeue.h>
#include <coreinit/mutex.h>
#include <coreinit/thread.h>

#include <stdio.h>
#include <string.h>

#define STACK_SIZE (64 * 1024)
#define MAX_THREADS 6

typedef struct
{
	OSThread thread;
	void* stack;
} Worker;

static Worker s_workers[MAX_THREADS] __attribute__((aligned(16)));

static int start(int index, OSThreadEntryPointFn entry, int argc, void* argv, OSThreadAttributes affinity)
{
	Worker* w = &s_workers[index];
	memset(&w->thread, 0, sizeof(w->thread));
	if (!w->stack)
		w->stack = MEMAllocFromDefaultHeapEx(STACK_SIZE, 16);
	if (!w->stack)
		return 0;
	// the stack argument is the top of the stack
	if (!OSCreateThread(&w->thread, entry, argc, argv, (uint8_t*)w->stack + STACK_SIZE, STACK_SIZE, 16, affinity))
		return 0;
	OSResumeThread(&w->thread);
	return 1;
}

static int join(int index)
{
	int result = -1;
	OSJoinThread(&s_workers[index].thread, &result);
	return result;
}

// ping-pong
static OSMessageQueue s_toB, s_toA;
static OSMessage s_toBBuffer[4], s_toABuffer[4];
#define PING_PONG_ROUNDS 10000

static int pong(int argc, void* argv)
{
	(void)argc;
	(void)argv;
	uint32_t coreMask = 0;
	for (;;)
	{
		OSMessage m;
		OSReceiveMessage(&s_toB, &m, OS_MESSAGE_FLAGS_BLOCKING);
		coreMask |= 1u << OSGetCoreId();
		if (m.args[0] == 0xffffffffu)
			break;
		m.args[0] += 1;
		m.args[1] = m.args[1] * 31 + m.args[0];
		OSSendMessage(&s_toA, &m, OS_MESSAGE_FLAGS_BLOCKING);
	}
	return (int)coreMask;
}

static void ping_pong(OSThreadAttributes where, const char* name)
{
	OSInitMessageQueue(&s_toB, s_toBBuffer, 4);
	OSInitMessageQueue(&s_toA, s_toABuffer, 4);
	if (!start(0, pong, 0, NULL, where))
	{
		gt_check(name, 0, "OSCreateThread failed");
		return;
	}
	OSMessage m;
	memset(&m, 0, sizeof(m));
	m.args[0] = 0;
	m.args[1] = 1;
	for (int i = 0; i < PING_PONG_ROUNDS; i++)
	{
		OSSendMessage(&s_toB, &m, OS_MESSAGE_FLAGS_BLOCKING);
		OSReceiveMessage(&s_toA, &m, OS_MESSAGE_FLAGS_BLOCKING);
		m.args[0] += 1;
	}
	OSMessage stop;
	memset(&stop, 0, sizeof(stop));
	stop.args[0] = 0xffffffffu;
	OSSendMessage(&s_toB, &stop, OS_MESSAGE_FLAGS_BLOCKING);
	join(0);
	char label[40];
	snprintf(label, sizeof(label), "%s-count", name);
	gt_value(label, m.args[0]);
	snprintf(label, sizeof(label), "%s-hash", name);
	gt_value(label, m.args[1]);
}

// mutex
static OSMutex s_mutex;
static volatile uint32_t s_counter;
static volatile uint32_t s_spread;
#define MUTEX_ROUNDS 100000

static int adder(int argc, void* argv)
{
	(void)argv;
	for (int i = 0; i < MUTEX_ROUNDS; i++)
	{
		OSLockMutex(&s_mutex);
		const uint32_t v = s_counter;
		// a read-modify-write that a missing lock would break
		s_spread = s_spread * 3 + (uint32_t)argc;
		s_counter = v + 1;
		OSUnlockMutex(&s_mutex);
	}
	return argc * 1000 + 7;
}

static void mutex_test(void)
{
	OSInitMutex(&s_mutex);
	s_counter = 0;
	static const OSThreadAttributes where[] = {OS_THREAD_ATTRIB_AFFINITY_CPU0, OS_THREAD_ATTRIB_AFFINITY_CPU1,
											   OS_THREAD_ATTRIB_AFFINITY_CPU2, OS_THREAD_ATTRIB_AFFINITY_ANY};
	int started = 0;
	for (int i = 0; i < 4; i++)
		started += start(i, adder, i + 1, NULL, where[i]);
	int sum = 0;
	for (int i = 0; i < started; i++)
		sum += join(i);
	gt_value("mutex-threads", (uint64_t)started);
	gt_value("mutex-count", s_counter);
	gt_value("join-sum", (uint64_t)sum);
}

// condition variable
static OSMutex s_condMutex;
static OSCondition s_notEmpty, s_notFull;
static uint32_t s_ring[8];
static int s_head, s_tail, s_fill;
#define COND_ITEMS 2000

static int producer(int argc, void* argv)
{
	(void)argc;
	(void)argv;
	uint32_t x = 12345;
	for (int i = 0; i < COND_ITEMS; i++)
	{
		x = x * 1103515245u + 12345u;
		OSLockMutex(&s_condMutex);
		while (s_fill == 8)
			OSWaitCond(&s_notFull, &s_condMutex);
		s_ring[s_head] = x;
		s_head = (s_head + 1) & 7;
		s_fill++;
		OSSignalCond(&s_notEmpty);
		OSUnlockMutex(&s_condMutex);
	}
	return 0;
}

static void cond_test(void)
{
	OSInitMutex(&s_condMutex);
	OSInitCond(&s_notEmpty);
	OSInitCond(&s_notFull);
	s_head = s_tail = s_fill = 0;
	if (!start(0, producer, 0, NULL, OS_THREAD_ATTRIB_AFFINITY_CPU2))
	{
		gt_check("cond", 0, "OSCreateThread failed");
		return;
	}
	GtHash h;
	gt_hash_init(&h);
	for (int i = 0; i < COND_ITEMS; i++)
	{
		OSLockMutex(&s_condMutex);
		while (s_fill == 0)
			OSWaitCond(&s_notEmpty, &s_condMutex);
		gt_hash_u32(&h, s_ring[s_tail]);
		s_tail = (s_tail + 1) & 7;
		s_fill--;
		OSSignalCond(&s_notFull);
		OSUnlockMutex(&s_condMutex);
	}
	join(0);
	gt_sum("thread-cond", &h);
}

// cores
static int report_core(int argc, void* argv)
{
	(void)argv;
	(void)argc;
	return (int)OSGetCoreId();
}

static void core_test(void)
{
	static const OSThreadAttributes where[] = {OS_THREAD_ATTRIB_AFFINITY_CPU0, OS_THREAD_ATTRIB_AFFINITY_CPU1,
											   OS_THREAD_ATTRIB_AFFINITY_CPU2};
	for (int i = 0; i < 3; i++)
	{
		if (!start(i, report_core, 0, NULL, where[i]))
		{
			gt_check("cores", 0, "OSCreateThread failed");
			return;
		}
		const int core = join(i);
		char detail[48];
		snprintf(detail, sizeof(detail), "pinned to core %d, ran on %d", i, core);
		gt_check("cores", core == i, detail);
	}
	gt_value("core-main", OSGetCoreId());
}

void gt_run_threads(void)
{
	ping_pong(OS_THREAD_ATTRIB_AFFINITY_CPU1, "pingpong-main-core");
	ping_pong(OS_THREAD_ATTRIB_AFFINITY_CPU0 | OS_THREAD_ATTRIB_AFFINITY_CPU2, "pingpong-other-core");
	mutex_test();
	cond_test();
	core_test();
}
