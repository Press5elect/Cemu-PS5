// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - host test of the CPU test program's report reader (src/platform/ps5/frontend/GuestTestReport):
// the lines the console's log gives it (with Cemu's "[OSConsole] " in front), what counts as failed,
// and the clock drift from the marks.

#include "frontend/GuestTestReport.h"

#include <cstdio>
#include <string>

using ps5::frontend::GuestTestReport;

static unsigned s_checks = 0, s_failed = 0;

static void Check(bool ok, const char* what)
{
	++s_checks;
	if (!ok)
	{
		++s_failed;
		std::printf("  FAIL: %s\n", what);
	}
}

static constexpr uint64_t kSecond = 1000000000ull;

// A run as the PC's interpreter printed it (shortened), the clock at 62156250 Hz.
static void FeedGoodRun(GuestTestReport& r, double hostRate)
{
	r.Feed("[OSConsole] cemu-guest-test: begin 1", 0);
	r.Feed("cemu-guest-test: sum int-arith 622b64d5fd4ee598 (77520 results)", 1);
	r.Feed("cemu-guest-test: probe den-dmul 0000000000000000", 2);
	r.Feed("cemu-guest-test: value cores 3\r\n", 3);
	r.Feed("cemu-guest-test: check cores ok", 4);
	r.Feed("cemu-guest-test: elapsed int-arith 1234 us", 5);
	r.Feed("cemu-guest-test: timer alarm 100 95 101 ok", 6);
	r.Feed("cemu-guest-test: clock rate 62156250", 7);
	const uint64_t start = 0x00bbf409ae7e99cdull;
	for (unsigned i = 0; i <= 5; ++i)
	{
		char line[96];
		std::snprintf(line, sizeof(line), "cemu-guest-test: clock mark %u %016llx", i,
					  static_cast<unsigned long long>(start + static_cast<uint64_t>(62156250.0 * i * hostRate)));
		r.Feed(line, 10 * kSecond + i * kSecond);
	}
	r.Feed("cemu-guest-test: end checks 25 failed 0 checksum 830e6fe893cae4df", 20 * kSecond);
}

int main()
{
	{
		GuestTestReport r;
		Check(!r.Feed("some other line", 0), "a line without the prefix is not the test's");
		Check(!r.Passed(), "nothing printed: not passed");
		Check(r.Summary().find("printed nothing") != std::string::npos, "nothing printed: said so");
	}
	{
		GuestTestReport r;
		FeedGoodRun(r, 1.0);
		Check(r.Begun() && r.Ended(), "good run: begun and ended");
		Check(r.Checks() == 25 && r.Failed() == 0 && r.FailLines() == 0, "good run: 25 checks, none failed");
		Check(r.Checksum() == 0x830e6fe893cae4dfull, "good run: the checksum");
		Check(r.ClockRate() == 62156250, "good run: the clock rate");
		Check(r.Marks() == 6, "good run: 6 marks");
		Check(r.Deterministic().size() == 3, "good run: sum, probe and value lines kept; check, elapsed, timer and clock not");
		Check(r.Deterministic().size() == 3 && r.Deterministic()[2] == "value cores 3", "good run: line ends trimmed, prefix gone");
		Check(r.HasDrift() && r.DriftPpm() > -1.0 && r.DriftPpm() < 1.0, "good run: no drift");
		Check(r.MarkSeconds() > 4.99 && r.MarkSeconds() < 5.01, "good run: 5 s between the marks");
		Check(r.Passed(), "good run: passed");
		Check(r.Summary().rfind("passed", 0) == 0, "good run: the summary says passed");
	}
	{
		GuestTestReport r;
		FeedGoodRun(r, 1.002); // the guest's clock 2000 ppm fast
		Check(r.DriftPpm() > 1900 && r.DriftPpm() < 2100, "fast clock: about +2000 ppm");
		Check(!r.Passed(), "fast clock: over the limit, not passed");
	}
	{
		GuestTestReport r;
		FeedGoodRun(r, 0.9995); // 500 ppm slow: within the limit
		Check(r.DriftPpm() < -400 && r.DriftPpm() > -600, "slow clock: about -500 ppm");
		Check(r.Passed(), "slow clock within the limit: passed");
	}
	{
		GuestTestReport r;
		r.Feed("cemu-guest-test: begin 1", 0);
		r.Feed("cemu-guest-test: check mutex FAIL count 399999", 1);
		r.Feed("cemu-guest-test: timer alarm 80 95 101 FAIL", 2);
		r.Feed("cemu-guest-test: end checks 25 failed 0 checksum 0", 3);
		Check(r.FailLines() == 2, "failed lines counted");
		Check(!r.Passed(), "failed lines: not passed, even when the end line says 0");
	}
	{
		GuestTestReport r;
		r.Feed("cemu-guest-test: begin 1", 0);
		r.Feed("cemu-guest-test: end checks 25 failed 2 checksum 0", 1);
		Check(!r.Passed(), "the program's own failures: not passed");
	}
	{
		GuestTestReport r;
		r.Feed("cemu-guest-test: begin 1", 0);
		r.Feed("cemu-guest-test: sum int-arith 0 (1 results)", 1);
		Check(!r.Ended() && !r.Passed(), "no end line: not passed");
		Check(r.Summary().find("did not finish") != std::string::npos, "no end line: said so");
	}
	std::printf("guest report: %u checks, %u failed\n", s_checks, s_failed);
	return s_failed == 0 ? 0 : 1;
}
