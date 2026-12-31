// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Cemu's spin lock where a processor goes to the better priority strictly, as on the console: a title's start with
// more compile threads than processors, which hold the spin lock while they allocate, and two threads of a lower priority
// (the recompiler's) that allocate too. Whoever waits for the spin lock has to sleep now and then, or the thread that has
// the heap's lock never runs again and everything stands still.
//   clang++ -std=c++20 -O2 -DCEMU_GUEST_TEST_HOST -Isrc ps5/tests/spinlock_priority_test.cpp -pthread
// Needs the right to set SCHED_FIFO (root); without it the test says so and passes.
#include <immintrin.h>
#include "util/helpers/fspinlock.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <mutex>
#include <thread>

#include <pthread.h>
#include <sched.h>
#include <unistd.h>

using namespace std::chrono;

static bool Priority(int priority)
{
	sched_param param{};
	param.sched_priority = priority;
	return pthread_setschedparam(pthread_self(), SCHED_FIFO, &param) == 0;
}

static void Work(microseconds time)
{
	const auto end = steady_clock::now() + time;
	while (steady_clock::now() < end) {}
}

int main()
{
	if (!Priority(30)) // the one that watches runs before all others
	{
		std::puts("spin lock and priorities: SKIPPED, no real-time priorities here");
		return 0;
	}
	static FSpinlock spin;
	static std::mutex heap;
	static std::atomic<long> front{0}, behind{0};
	const unsigned compilers = std::thread::hardware_concurrency() + 2;
	for (int i = 0; i < 2; ++i)
		std::thread([] {
			Priority(10);
			for (;; ++behind)
			{
				{
					std::lock_guard lock(heap);
					Work(microseconds(30));
				}
				Work(microseconds(50));
			}
		}).detach();
	for (unsigned i = 0; i < compilers; ++i)
		std::thread([i] {
			Priority(20);
			for (unsigned n = i;; ++n, ++front)
			{
				spin.lock();
				{
					std::lock_guard lock(heap);
					Work(microseconds(5));
				}
				spin.unlock();
				Work(microseconds(300));
				if (n % 4 == 0)
					::usleep(200);
			}
		}).detach();
	long before = 0;
	int still = 0, longest = 0; // tenths of a second
	for (int i = 0; i < 50 && still < 20; ++i)
	{
		::usleep(100'000);
		const long now = front;
		still = now == before ? still + 1 : 0;
		longest = std::max(longest, still);
		before = now;
	}
	std::printf("spin lock and priorities: %u compile threads made %ld pieces, the threads behind them %ld; nothing moved for %.1f s at most: %s\n",
				compilers, front.load(), behind.load(), longest / 10.0, longest < 5 ? "ok" : "FAILED");
	std::fflush(stdout);
	::_exit(longest < 5 ? 0 : 1);
}
