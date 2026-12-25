// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - reads the CPU test program's results (ps5/tests/guest, its protocol in src/report.h).
//
// Fed one console line at a time with the host's monotonic time when the line arrived. It keeps
// the lines that must be the same on every run and every CPU mode (sum, probe, value: the
// "deterministic" lines compare.py compares), counts what failed (check and timer lines, and the
// program's own end line), and works out the guest clock's drift against the host's from the clock
// marks (the guest's ticks between the first and last mark against the host's time between their
// arrival). Used on the console (frontend/GuestRun, from Cemu's log) and on the PC (the headless
// driver, from the guest's standard output); no Cemu code, so the host tests build it alone.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace ps5::frontend
{
	class GuestTestReport
	{
	public:
		static constexpr std::string_view kPrefix = "cemu-guest-test: ";
		static constexpr double kDriftLimitPpm = 1000.0; // 0.1 %

		// One line of the guest's console. Anything before the prefix ("[OSConsole] ", a log's own
		// prefix) is ignored; a line without the prefix is not the test's. Returns true for a test line.
		bool Feed(std::string_view line, uint64_t hostNanoseconds);

		bool Begun() const { return m_begun; }
		bool Ended() const { return m_ended; }
		unsigned Checks() const { return m_checks; }	   // from the end line
		unsigned Failed() const { return m_failed; }	   // from the end line
		unsigned FailLines() const { return m_failLines; } // check/timer lines that said FAIL
		uint64_t Checksum() const { return m_checksum; }
		uint64_t ClockRate() const { return m_clockRate; }
		unsigned Marks() const { return static_cast<unsigned>(m_marks.size()); }
		// Drift of the guest clock in parts per million (positive: the guest's clock runs fast); valid
		// with two marks at least.
		bool HasDrift() const;
		double DriftPpm() const;
		double MarkSeconds() const; // the host time between the first and last mark
		// Ended, nothing failed and (with two marks or more) the drift within kDriftLimitPpm.
		bool Passed() const;
		// The lines to compare, without the prefix, in order.
		const std::vector<std::string>& Deterministic() const { return m_deterministic; }
		// One line: "passed|FAILED: N checks, N failed, checksum ..., drift ...".
		std::string Summary() const;

	private:
		struct Mark
		{
			uint64_t guestTicks;
			uint64_t hostNanoseconds;
		};
		bool m_begun = false, m_ended = false;
		unsigned m_checks = 0, m_failed = 0, m_failLines = 0;
		uint64_t m_checksum = 0, m_clockRate = 0;
		std::vector<Mark> m_marks;
		std::vector<std::string> m_deterministic;
	};
}
