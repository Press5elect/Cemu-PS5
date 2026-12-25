// Cemu-PS5 guest test - the guest's clock, sleeps and alarms.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Times are measured on the guest's own clock (OSGetTime), so these lines are checked against
// limits, not compared between runs. The clock marks let the host compare the guest's clock with
// its own: the host notes when each "clock mark" line arrives and works out the drift.
//   sleep      OSSleepTicks(500 ms) takes 500 ms to 550 ms
//   alarm      a periodic 10 ms OSAlarm fires 95 to 101 times in 1 s
//   clock      one mark a second for N seconds (argument "clock=N", default 10)

#include "report.h"

#include <coreinit/alarm.h>
#include <coreinit/atomic.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>

static volatile int32_t s_alarmCount;

static void on_alarm(OSAlarm* alarm, OSContext* context)
{
	(void)alarm;
	(void)context;
	OSAddAtomic(&s_alarmCount, 1);
}

void gt_run_timers(unsigned clockSeconds)
{
	const uint64_t clock = OSTimerClockSpeed;
	gt_line("clock rate %llu", (unsigned long long)clock);

	const uint64_t ms = clock / 1000;
	OSTime before = OSGetTime();
	OSSleepTicks(OSMillisecondsToTicks(500));
	OSTime after = OSGetTime();
	gt_timer("sleep-500ms-us", (uint64_t)(after - before) * 1000 / ms, 500000, 550000);

	static OSAlarm alarm;
	s_alarmCount = 0;
	OSCreateAlarm(&alarm);
	before = OSGetTime();
	OSSetPeriodicAlarm(&alarm, OSMillisecondsToTicks(10), OSMillisecondsToTicks(10), on_alarm);
	OSSleepTicks(OSMillisecondsToTicks(1000) + OSMillisecondsToTicks(5));
	OSCancelAlarm(&alarm);
	after = OSGetTime();
	gt_timer("alarm-10ms-count", (uint64_t)s_alarmCount, 95, 101);
	gt_timer("alarm-window-us", (uint64_t)(after - before) * 1000 / ms, 1005000, 1060000);

	// clock marks on whole seconds from the first one
	const OSTime start = OSGetTime();
	gt_line("clock mark 0 %016llx", (unsigned long long)start);
	for (unsigned n = 1; n <= clockSeconds; n++)
	{
		const OSTime target = start + (OSTime)(clock * n);
		OSTime now = OSGetTime();
		if (target > now)
			OSSleepTicks(target - now);
		now = OSGetTime();
		gt_line("clock mark %u %016llx", n, (unsigned long long)now);
	}
}
