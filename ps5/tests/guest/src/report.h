// Cemu-PS5 guest test - results, checksums and the console protocol.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Every line the test prints starts with "cemu-guest-test: " and goes through OSReport, which Cemu
// writes to its log as an [OSConsole] line (on the console the boot log's "cemu: [OSConsole] ..."
// lines). The host side (src/platform/ps5/frontend/GuestTestReport.cpp, ps5/tests/guest/compare.py)
// reads them. Lines:
//   begin <version>                          the test started
//   sum <section> <16 hex digits>            a section's checksum (FNV-1a 64 over its results)
//   probe <name> <hex>                       one floating-point probe result, bit for bit
//   value <name> <decimal>                   a deterministic count (threads)
//   timer <name> <measured> <low> <high> ok|FAIL   a time measured on the guest's clock (not compared)
//   elapsed <section> <n> us                 how long a section took on the guest's clock (not compared)
//   clock rate <ticks a second>              the guest's timer clock (OSTimerClockSpeed)
//   clock mark <n> <ticks, 16 hex digits>    OSGetTime at mark n (the host notes its own time)
//   speed <name> <n> us                     how long a piece of work took ("speed=1"; not compared)
//   check <name> FAIL <detail>               a self-check that failed
//   system <name> <text>                     the system section's findings (not compared)
//   end checks <n> failed <n> checksum <16 hex digits>
#pragma once

#include <stdint.h>

#define GT_VERSION "1"

typedef struct
{
	uint64_t h;
	uint32_t count;
} GtHash;

void gt_hash_init(GtHash* h);
void gt_hash_u32(GtHash* h, uint32_t v);
void gt_hash_u64(GtHash* h, uint64_t v);
void gt_hash_f64(GtHash* h, double v);
void gt_hash_f32(GtHash* h, float v);

// While set, nothing is printed or counted (the runs before the reported one: "compiled=1", main.c).
extern int gt_quiet;
// One hash of the sums made while quiet since the last call.
uint64_t gt_quiet_sum(void);

// Calls call() until the recompiler has compiled function (which call() runs): prints "compile wait
// function F flag A" and goes on when the driver (cemu-guest-host) sets the word at A, at once in
// interpreter mode. Without that driver (the console) it goes on after seconds.
void gt_wait_compiled(const void* function, void (*call)(void), unsigned seconds);

// Prints "sum <section> <hash>" and folds it into the run's checksum.
void gt_sum(const char* section, const GtHash* h);
void gt_probe32(const char* name, uint32_t bits);
void gt_probe64(const char* name, uint64_t bits);
void gt_value(const char* name, uint64_t value);
// A measured time: ok when low <= measured <= high.
void gt_timer(const char* name, uint64_t measured, uint64_t low, uint64_t high);
void gt_check(const char* name, int ok, const char* detail);
void gt_line(const char* format, ...) __attribute__((format(printf, 1, 2)));
void gt_end(void);

static inline uint64_t gt_bits64(double d)
{
	union { double d; uint64_t u; } x;
	x.d = d;
	return x.u;
}
static inline uint32_t gt_bits32(float f)
{
	union { float f; uint32_t u; } x;
	x.f = f;
	return x.u;
}
static inline double gt_double(uint64_t u)
{
	union { double d; uint64_t u; } x;
	x.u = u;
	return x.d;
}
static inline float gt_float(uint32_t u)
{
	union { float f; uint32_t u; } x;
	x.u = u;
	return x.f;
}

// The sections.
void gt_run_integer(void);
void gt_run_float(void);
void gt_run_paired(void);
void gt_run_probe(void);
void gt_run_threads(void);
void gt_run_loops(const char* kind);
void gt_run_speed(void); // speed_tests.c
void gt_run_timers(unsigned clockSeconds);
void gt_run_system(int update, const char* aoc); // system_tests.c
void gt_run_crash(void); // crash_tests.c: a deliberate guest null read ("crash=1")
