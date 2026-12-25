// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the console harness's one-shot request. See TestRequest.h.

#include "frontend/TestRequest.h"

#include "diag/bootlog.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <unistd.h>

namespace ps5::frontend
{
	TestRequest TakeTestRequest(const char* titleFolder)
	{
		TestRequest request;
		char path[224];
		std::snprintf(path, sizeof(path), "%s/test-run.txt", titleFolder);
		FILE* file = std::fopen(path, "r");
		if (!file)
			return request;
		request.present = true;
		char line[256];
		while (std::fgets(line, sizeof(line), file))
		{
			line[std::strcspn(line, "\r\n")] = '\0';
			if (line[0] == '\0' || line[0] == '#')
				continue;
			if (std::strcmp(line, "testing.selftest=platform") == 0)
				request.platformSelfTest = true;
			else if (std::strcmp(line, "testing.bootlog=always") == 0)
				request.bootLogAlways = true;
			else if (std::strcmp(line, "testing.denormals=zero") == 0)
				request.denormalsAreZero = true;
			else if (std::strcmp(line, "testing.capability_dump=1") == 0)
				request.capabilityDump = true;
			else if (std::strcmp(line, "testing.display=2160p") == 0)
				request.display = 0;
			else if (std::strcmp(line, "testing.display=1440p") == 0)
				request.display = 1;
			else if (std::strcmp(line, "testing.display=1080p") == 0)
				request.display = 2;
			else if (std::strcmp(line, "testing.refresh=60") == 0)
				request.refresh = 0;
			else if (std::strcmp(line, "testing.refresh=120") == 0)
				request.refresh = 1;
			else if (std::strcmp(line, "testing.vrr=0") == 0)
				request.vrr = 0;
			else if (std::strcmp(line, "testing.vrr=1") == 0)
				request.vrr = 1;
			else if (std::strncmp(line, "testing.seconds=", 16) == 0 && std::atoi(line + 16) > 0 && std::atoi(line + 16) <= 3600)
				request.seconds = std::atoi(line + 16);
			else if (std::strcmp(line, "testing.screenshot=1") == 0)
				request.screenshot = true;
			else if (std::strcmp(line, "testing.cpu=interpreter") == 0)
				request.cpuMode = 0; // CPUMode::SinglecoreInterpreter
			else if (std::strcmp(line, "testing.cpu=singlecore") == 0)
				request.cpuMode = 1; // CPUMode::SinglecoreRecompiler
			else if (std::strcmp(line, "testing.cpu=multicore") == 0)
				request.cpuMode = 3; // CPUMode::MulticoreRecompiler
			else if (std::strcmp(line, "testing.cpu=auto") == 0)
				request.cpuMode = 4; // CPUMode::Auto
			else if (std::strcmp(line, "testing.cpu_test=1") == 0)
				request.cpuTest = true;
			else if (std::strcmp(line, "testing.guest_crash=1") == 0)
				request.guestCrash = true;
			else if (std::strcmp(line, "testing.title_test=1") == 0)
				request.titleTest = true;
			else if (std::strcmp(line, "testing.gfx_test=1") == 0)
				request.gfxTest = true;
			else if (std::strncmp(line, "testing.cpu_test_clock=", 23) == 0 && std::atoi(line + 23) > 0 && std::atoi(line + 23) <= 3600)
				request.cpuTestClock = std::atoi(line + 23);
			else
			{
				ps5::bootlog::Line("test request: \"%s\" is not a switch this build knows", line);
				continue;
			}
			ps5::bootlog::Line("test request: %s (this run only)", line);
		}
		std::fclose(file);
		const bool removed = unlink(path) == 0;
		ps5::bootlog::Line("test request: read from %s, %s; the boot log is written for this run", path,
						   removed ? "deleted" : "NOT DELETED (the next start repeats it)");
		return request;
	}
}
