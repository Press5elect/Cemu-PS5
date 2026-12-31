// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - which processors a game's threads run on (ThreadLayout.h). The affinity calls are Crux2's
// (ps5/frontend/ps5_thread_layout.cpp, Press5elect): the set at the sizes the console's kernel takes (8,
// 16, then sizeof(cpuset_t); a larger one can be refused with ERANGE).

#include "cpu/ThreadLayout.h"

#include "diag/bootlog.h"
#include "diag/Profiler.h"

#include <atomic>
#include <cerrno>
#include <cstring>

#include <pthread.h>
#include <sched.h>
#include <sys/types.h>
#include <sys/param.h>
#include <sys/cpuset.h>

namespace
{
	std::atomic<bool> s_on{false};

	int SetAffinity(cpuwhich_t which, uint64_t mask)
	{
		cpuset_t set;
		CPU_ZERO(&set);
		for (int c = 0; c < 64; c++)
			if ((mask >> c) & 1u)
				CPU_SET(c, &set);
		int error = ERANGE;
		for (const size_t size : {size_t{8}, size_t{16}, sizeof(set)})
		{
			error = cpuset_setaffinity(CPU_LEVEL_WHICH, which, -1, size, &set) == 0 ? 0 : errno;
			if (error != ERANGE)
				break;
		}
		return error;
	}

	// The calling thread's priority; 0, or the error. Every thread starts at 700 (256 to 767, the lower number
	// runs first), and the console gives a processor to the better priority strictly.
	int SetPriority(int priority, int& before)
	{
		int policy = 0;
		sched_param param{};
		const int error = pthread_getschedparam(pthread_self(), &policy, &param);
		before = param.sched_priority;
		if (error != 0)
			return error;
		param.sched_priority = priority;
		return pthread_setschedparam(pthread_self(), policy, &param);
	}
}

namespace ps5::cpu
{
	int KeepThreadOn(uint64_t processors)
	{
		return SetAffinity(CPU_WHICH_TID, processors & kTitleProcessors);
	}

	uint64_t ThreadProcessors()
	{
		cpuset_t set;
		for (const size_t size : {size_t{8}, size_t{16}, sizeof(set)})
		{
			CPU_ZERO(&set);
			if (cpuset_getaffinity(CPU_LEVEL_WHICH, CPU_WHICH_TID, -1, size, &set) == 0)
			{
				uint64_t mask = 0;
				for (int c = 0; c < 64; c++)
					if (CPU_ISSET(c, &set))
						mask |= uint64_t{1} << c;
				return mask;
			}
			if (errno != ERANGE)
				break;
		}
		return 0;
	}

	void EndLayout()
	{
		if (!s_on.exchange(false))
			return;
		if (const int error = SetAffinity(CPU_WHICH_PID, kTitleProcessors))
			ps5::bootlog::Line("cpu: the title's threads could not be given all processors again (errno %d)", error);
	}

	void PlaceNamedThread(const char* name)
	{
		// The real GamePad's radio and link, and what is sent at its time: each needs microseconds, but at once. The GamePad gives
		// up a console that is silent while others compile.
		int before = 0;
		for (const char* const radio : {"PadRadio", "PadRadioCare", "GamePad", "GamePadSend"})
			if (std::strcmp(name, radio) == 0)
				(void)SetPriority(690, before);
		if (std::strcmp(name, "GamePadVideo") == 0) // its pictures take a millisecond each; started by one of those
			(void)SetPriority(700, before);
		// The Wii U's cores place themselves (JitState.cpp), the GPU thread did as the layout began.
		if (!s_on.load() || std::strncmp(name, "OSSched", 7) == 0 || std::strcmp(name, "LatteThread") == 0)
			return;
		(void)KeepThreadOn(kOtherProcessors);
	}

	void PlaceDriverThread(const char* name)
	{
		int before = 0;
		const int error = SetPriority(690, before);
		ps5::bootlog::Line("cpu: the graphics driver's thread \"%s\": priority %d -> 690%s", name, before, error == 0 ? "" : ": REFUSED");
	}
}

// Cemu's SetThreadName (util/helpers/helpers.cpp): the calling thread has its name.
void CemuPS5_ThreadNamed(const char* name)
{
	ps5::cpu::PlaceNamedThread(name);
	ps5::profiler::ThreadNamed(name);
}

void CemuPS5_BeginThreadLayout()
{
	using namespace ps5::cpu;
	// The whole title first (it sets every thread's processors), then this thread's own.
	const int others = SetAffinity(CPU_WHICH_PID, kOtherProcessors);
	const int own = KeepThreadOn(kGpuThreadProcessors);
	s_on.store(true);
	ps5::bootlog::Line("cpu: the GPU thread has a core of its own (processors 0x%llx%s); the title's other threads run on 0x%llx%s",
					   static_cast<unsigned long long>(ThreadProcessors()), own == 0 ? "" : ", NOT SET", static_cast<unsigned long long>(kOtherProcessors),
					   others == 0 ? "" : ", NOT SET");
	if (own != 0 || others != 0)
		ps5::bootlog::Line("cpu: cpuset_setaffinity failed (errno %d for the title, %d for the GPU thread)", others, own);
}

void CemuPS5_RunInBackground()
{
	int before = 0;
	const int error = SetPriority(730, before); // Crux2's and OGBox's for work in the background
	static std::atomic<bool> said{false};
	if (error != 0 || !said.exchange(true))
		ps5::bootlog::Line("cpu: a pipeline compile thread's priority %d -> 730%s", before, error == 0 ? "" : ": REFUSED");
}

// The threads that compile the stored shaders and pipelines at a title's start stay behind for good.
// The recompiler's second and third thread compile before the pipeline compiles and behind sound and the game's own work.
// Only the compile itself: the recompiler's lock is one the game's cores spin on, so whoever holds it must not wait for them.
void CemuPS5_RunBehindGame(bool behind)
{
	int before = 0;
	const int error = SetPriority(behind ? 720 : 700, before);
	static std::atomic<bool> said{false};
	if (error != 0 ? !said.exchange(true) : behind && !said.exchange(true))
		ps5::bootlog::Line("cpu: a thread that compiles behind the game: priority %d -> 720%s", before, error == 0 ? "" : ": REFUSED");
}
