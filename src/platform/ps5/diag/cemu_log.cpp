// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Cemu's log (Cemu/Logging/CemuLogging.cpp) into the boot log.
//
// On the PC cemuLog_writeLineToLog queues text for log.txt's writer thread. On the console there is
// no log.txt (write policy, ARCHITECTURE.md 4.11): CemuLogging.cpp hands the text here, and each
// whole line becomes a boot-log line "cemu: ...", so one file explains a run. A caller that writes
// a line in parts (new_line false) is kept per thread until the line ends. While the CPU test runs,
// each line also goes to its report (frontend/CpuTest.h) with the time the text arrived here, taken
// before the boot log's own work (its clock marks are timed by it).

#include "diag/bootlog.h"
#include "frontend/CpuTest.h"

#include <string>
#include <string_view>

void CemuPS5_LogText(std::string_view text, bool newLine)
{
	const uint64_t arrived = CemuPS5_CpuTestClock(); // 0 unless the CPU test runs
	thread_local std::string pending;
	pending.append(text.data(), text.size());
	if (!newLine && pending.size() < 4096)
		return;
	size_t start = 0;
	while (start <= pending.size())
	{
		const size_t end = pending.find('\n', start);
		const std::string_view line = std::string_view(pending).substr(start, end == std::string::npos ? std::string::npos : end - start);
		if (!line.empty())
		{
			ps5::bootlog::Line("cemu: %.*s", static_cast<int>(line.size()), line.data());
			if (arrived)
				CemuPS5_CpuTestLogLine(line.data(), static_cast<unsigned>(line.size()), arrived); // Debug > CPU Test Program
		}
		if (end == std::string::npos)
			break;
		start = end + 1;
	}
	pending.clear();
}
