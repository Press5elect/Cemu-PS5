// Cemu-PS5 guest test - results, checksums and the console protocol. See report.h.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later

#include "report.h"

#include <coreinit/debug.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <stdarg.h>
#include <stdio.h>

static GtHash s_total;
static GtHash s_quietSums;
static unsigned s_checks, s_failed;
int gt_quiet;

void gt_hash_init(GtHash* h)
{
	h->h = 0xcbf29ce484222325ull;
	h->count = 0;
}

static void hash_byte(GtHash* h, uint8_t b)
{
	h->h ^= b;
	h->h *= 0x100000001b3ull;
}

void gt_hash_u32(GtHash* h, uint32_t v)
{
	for (int i = 0; i < 4; i++)
		hash_byte(h, (uint8_t)(v >> (8 * i)));
	h->count++;
}

void gt_hash_u64(GtHash* h, uint64_t v)
{
	for (int i = 0; i < 8; i++)
		hash_byte(h, (uint8_t)(v >> (8 * i)));
	h->count++;
}

void gt_hash_f64(GtHash* h, double v)
{
	gt_hash_u64(h, gt_bits64(v));
}

void gt_hash_f32(GtHash* h, float v)
{
	gt_hash_u32(h, gt_bits32(v));
}

void gt_line(const char* format, ...)
{
	if (gt_quiet)
		return;
	char text[256];
	va_list args;
	va_start(args, format);
	vsnprintf(text, sizeof(text), format, args);
	va_end(args);
	OSReport("cemu-guest-test: %s\n", text);
}

int gt_wait_compiled(const void* function, void (*call)(void), unsigned seconds)
{
	static volatile uint32_t compiled;
	compiled = 0;
	const int quiet = gt_quiet;
	gt_quiet = 0;
	gt_line("compile wait function %08lx flag %08lx", (unsigned long)(uintptr_t)function, (unsigned long)(uintptr_t)&compiled);
	gt_quiet = quiet;
	const OSTime limit = OSGetTime() + (OSTime)OSSecondsToTicks(seconds);
	while (!compiled && OSGetTime() < limit)
	{
		for (int i = 0; i < 100; i++)
			call();
		OSSleepTicks(OSMillisecondsToTicks(5));
	}
	return compiled != 0;
}

uint64_t gt_quiet_sum(void)
{
	const uint64_t h = s_quietSums.h;
	gt_hash_init(&s_quietSums);
	return h;
}

void gt_sum(const char* section, const GtHash* h)
{
	if (gt_quiet)
	{
		gt_hash_u64(&s_quietSums, h->h);
		return;
	}
	gt_line("sum %s %016llx (%u results)", section, (unsigned long long)h->h, (unsigned)h->count);
	if (s_total.count == 0 && s_total.h == 0)
		gt_hash_init(&s_total);
	gt_hash_u64(&s_total, h->h);
	s_checks++;
}

void gt_probe32(const char* name, uint32_t bits)
{
	gt_line("probe %s %08lx", name, (unsigned long)bits);
}

void gt_probe64(const char* name, uint64_t bits)
{
	gt_line("probe %s %016llx", name, (unsigned long long)bits);
}

void gt_value(const char* name, uint64_t value)
{
	gt_line("value %s %llu", name, (unsigned long long)value);
}

void gt_timer(const char* name, uint64_t measured, uint64_t low, uint64_t high)
{
	const int ok = measured >= low && measured <= high;
	gt_line("timer %s %llu %llu %llu %s", name, (unsigned long long)measured, (unsigned long long)low, (unsigned long long)high,
			ok ? "ok" : "FAIL");
	s_checks++;
	if (!ok)
		s_failed++;
}

void gt_check(const char* name, int ok, const char* detail)
{
	if (gt_quiet)
		return;
	s_checks++;
	if (!ok)
	{
		s_failed++;
		gt_line("check %s FAIL %s", name, detail ? detail : "");
	}
}

void gt_end(void)
{
	gt_line("end checks %u failed %u checksum %016llx", s_checks, s_failed, (unsigned long long)s_total.h);
}
