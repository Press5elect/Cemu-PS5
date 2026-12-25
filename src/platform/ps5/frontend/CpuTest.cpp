// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Debug > CPU Test Program. See CpuTest.h.

#include "frontend/CpuTest.h"

#include "cpu/JitState.h"
#include "diag/bootlog.h"
#include "frontend/GuestRun.h"
#include "frontend/GuestTestReport.h"

#include "Cemu/Logging/CemuLogging.h"
#include "config/ActiveSettings.h"

#include <atomic>
#include <chrono>
#include <mutex>
#include <string>

#include <sys/stat.h>

namespace
{
	std::mutex s_lock;
	ps5::frontend::GuestTestReport* s_report = nullptr; // while a run is on
	std::atomic<bool> s_active{false};

	uint64_t NowNs()
	{
		return static_cast<uint64_t>(
			std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
	}
}

uint64_t CemuPS5_CpuTestClock()
{
	return s_active.load(std::memory_order_relaxed) ? NowNs() : 0;
}

void CemuPS5_CpuTestLogLine(const char* line, unsigned length, uint64_t now)
{
	if (!s_active.load(std::memory_order_relaxed))
		return;
	const std::string_view text(line, length);
	if (text.find(ps5::frontend::GuestTestReport::kPrefix) == std::string_view::npos)
		return;
	bool begun = false, ended = false;
	{
		std::lock_guard lock(s_lock);
		if (!s_report)
			return;
		const bool wasBegun = s_report->Begun();
		s_report->Feed(text, now);
		begun = !wasBegun && s_report->Begun();
		ended = s_report->Ended();
	}
	// The recompiler's state while the program runs (it is given back at the title's shutdown).
	if (begun)
		ps5::cpu::LogJitState("program start");
	if (ended)
		ps5::cpu::LogJitState("program end");
}

namespace ps5::frontend
{
	void AttachGuestReport(GuestTestReport* report)
	{
		static uint64_t s_flags = 0;
		if (report)
		{
			{
				std::lock_guard lock(s_lock);
				s_report = report;
			}
			s_flags = s_loggingFlagMask;
			cemuLog_setActiveLoggingFlags(s_flags | cemuLog_getFlag(LogType::CoreinitLogging));
			s_active.store(true);
			return;
		}
		s_active.store(false);
		cemuLog_setActiveLoggingFlags(s_flags);
		std::lock_guard lock(s_lock);
		s_report = nullptr;
	}

	bool RunCpuTest(const CpuTestOptions& options)
	{
		const std::string program = std::string(options.dataFolder) + "/tests/cemu-guest-test.rpx";
		struct stat st;
		if (stat(program.c_str(), &st) != 0)
		{
			ps5::bootlog::Line("cpu test: %s is not there (ps5/tests/guest/build.sh makes it; copy it there over FTP)", program.c_str());
			return false;
		}
		GuestTestReport report;
		{
			std::lock_guard lock(s_lock);
			s_report = &report;
		}
		const uint64_t flags = s_loggingFlagMask;
		cemuLog_setActiveLoggingFlags(flags | cemuLog_getFlag(LogType::CoreinitLogging));
		s_active.store(true);

		GuestRunOptions run;
		run.program = program;
		run.arguments = "clock=" + std::to_string(options.clockSeconds) + (options.guestCrash ? " crash=1" : "");
		// The recompiler's results, not the interpreter's that runs while it compiles; the interpreter's own need no wait.
		if (!options.guestCrash && ActiveSettings::GetCPUMode() != CPUMode::SinglecoreInterpreter)
			run.arguments += " compiled=1";
		run.timeoutSeconds = options.timeoutSeconds ? options.timeoutSeconds : options.clockSeconds + 300;
		ps5::bootlog::Line("cpu test: %s (%llu bytes), CPU mode %s, %u s of clock marks", program.c_str(),
						   static_cast<unsigned long long>(st.st_size), CpuModeName(), options.clockSeconds);
		if (options.guestCrash)
			ps5::bootlog::Line("cpu test: Debug > Guest Crash Test: the program reads a null pointer's field on a guest thread "
							   "(\"crash test\"); Cemu stops and the crash report follows");
		const GuestRunResult result = RunGuestProgram(run);

		s_active.store(false);
		cemuLog_setActiveLoggingFlags(flags);
		bool passed = false;
		{
			std::lock_guard lock(s_lock);
			s_report = nullptr;
			passed = result.exited && report.Passed();
			// The lines to compare with the PC's (ps5/tests/guest/compare.py reads them from the boot log).
			for (const std::string& line : report.Deterministic())
				ps5::bootlog::Line("cpu test: result %s", line.c_str());
			ps5::bootlog::Line("cpu test: %s in %.1f s, mode %s; %s", !result.prepared ? "did not load" : result.exited ? "exited" : "TIME LIMIT",
							   result.seconds, result.cpuMode, report.Summary().c_str());
		}
		ps5::bootlog::Line("cpu test: %s", passed ? "PASSED" : "FAILED");
		return passed;
	}
}
