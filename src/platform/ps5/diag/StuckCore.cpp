// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - an emulated core that does not end its time slice (diag/StuckCore.h).
//
// Only the core's own thread knows where it is, so it is interrupted with a signal, the one the CPU Profiler
// takes its samples with (diag/Profiler.cpp), whose handler gets the profiler's own signals passed on. The
// handler writes the crash report's guest lines (diag/GuestCrash.cpp) into a buffer, for which it takes no lock
// and allocates nothing; the thread that asked waits for it and writes the lines to the log.
//
// Recompiled code holds no lock of Cemu's, and what its fiber's stack holds is not needed once the title
// ends: there the handler can have the thread go on in LeaveCore, which switches to the thread's first fiber as
// the end of a time slice does. In a library function that may be in the middle of anything it does not.

#include "diag/StuckCore.h"

#include "Cafe/HW/Espresso/Recompiler/PPCRecompiler.h"
#include "Cafe/OS/libs/coreinit/coreinit_Thread.h"
#include "Cemu/Logging/CemuLogging.h"
#include "diag/GuestCrash.h"
#include "diag/PerfStats.h"
#include "util/helpers/helpers.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string_view>
#include <thread>

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <ucontext.h>

extern "C" const char __executable_start[] __attribute__((weak));

#if defined(__PROSPERO__)
#define STUCK_RIP(mc) ((mc).mc_rip)
#define STUCK_RSP(mc) ((mc).mc_rsp)
#define STUCK_RBP(mc) ((mc).mc_rbp)
#define STUCK_FLAGS(mc) ((mc).mc_rflags)
#else
#define STUCK_RIP(mc) ((mc).gregs[REG_RIP])
#define STUCK_RSP(mc) ((mc).gregs[REG_RSP])
#define STUCK_RBP(mc) ((mc).gregs[REG_RBP])
#define STUCK_FLAGS(mc) ((mc).gregs[REG_EFL])
#endif

namespace coreinit
{
	std::vector<std::thread::native_handle_type>& OSGetSchedulerThreads();
	[[noreturn]] void OSPS5LeaveCore();
}

namespace ps5::stuck
{
	void (*g_neverEnds)() = nullptr;

	namespace
	{
		using namespace std::chrono_literals;

		constexpr int kSignal = SIGUSR2;

		enum class Ask : int
		{
			Nothing,
			Report,
			Leave,
		};

		std::atomic<bool> s_left[kCores];

		struct sigaction s_before; // the profiler's, or none
		pthread_t s_thread{};	   // who is asked
		std::atomic<Ask> s_ask{Ask::Nothing};
		std::atomic<bool> s_answered{false};
		// the answer
		uint32 s_function = 0, s_functionSize = 0; // the guest function whose recompiled code it was in; size 0: none
		bool s_leaves = false;
		char s_text[96 * 1024];
		size_t s_textSize = 0;

		void Append(const char* text, size_t length)
		{
			length = std::min(length, sizeof(s_text) - s_textSize);
			std::memcpy(s_text + s_textSize, text, length);
			s_textSize += length;
		}

		void HostLine(const char* what, uintptr_t address)
		{
			char text[96];
			const uintptr_t base = reinterpret_cast<uintptr_t>(&__executable_start[0]);
			const int n = base != 0 && address >= base && address - base < 0x40000000u
							  ? std::snprintf(text, sizeof(text), "  host: %s program + 0x%llx\n", what, static_cast<unsigned long long>(address - base))
							  : std::snprintf(text, sizeof(text), "  host: %s 0x%llx\n", what, static_cast<unsigned long long>(address));
			Append(text, static_cast<size_t>(n));
		}

		__attribute__((no_sanitize("address", "undefined"))) void HostCallers(uintptr_t frame, uintptr_t stack)
		{
			// what follows a stack may not be mapped: no further than the 16 KiB page it is in
			const uintptr_t limit = (stack | 0x3fff) + 1;
			for (int depth = 0; depth < 24; depth++)
			{
				if ((frame & 7) != 0 || frame < stack || frame >= limit || limit - frame < 16)
					return;
				const uintptr_t* const words = reinterpret_cast<const uintptr_t*>(frame);
				if (words[1] == 0)
					return;
				HostLine("called from", words[1]);
				if (words[0] <= frame)
					return;
				frame = words[0];
			}
		}

		void OnSignal(int signal, siginfo_t* info, void* contextPointer)
		{
			const Ask ask = s_ask.load(std::memory_order_acquire);
			if (ask == Ask::Nothing || !pthread_equal(pthread_self(), s_thread))
			{
				if ((s_before.sa_flags & SA_SIGINFO) && s_before.sa_sigaction)
					s_before.sa_sigaction(signal, info, contextPointer);
				return;
			}
			const int savedErrno = errno;
			s_ask.store(Ask::Nothing, std::memory_order_relaxed);
			mcontext_t& registers = static_cast<ucontext_t*>(contextPointer)->uc_mcontext;
			const uintptr_t rip = static_cast<uintptr_t>(STUCK_RIP(registers));
			uintptr_t code = 0;
			size_t codeSize = 0;
			s_function = s_functionSize = 0;
			s_leaves = false;
			const bool recompiled = PPCRecompiler_ps5FindFunctionByHostAddress(rip, &s_function, &s_functionSize, &code, &codeSize) == 1;
			if (!recompiled)
				s_functionSize = 0;
			if (ask == Ask::Report)
			{
				HostLine("at", rip);
				if (!recompiled)
					HostCallers(static_cast<uintptr_t>(STUCK_RBP(registers)), static_cast<uintptr_t>(STUCK_RSP(registers)));
				ps5::crash::HostFault where;
				where.rip = rip;
				ps5::crash::ReportGuest(where, &Append);
			}
			else if (recompiled)
			{
				// a function's entry: the stack 8 off 16, clear of the red zone; no string instruction runs backwards
				STUCK_RSP(registers) = ((STUCK_RSP(registers) - 256) & ~15ll) - 8;
				STUCK_RBP(registers) = 0;
				STUCK_FLAGS(registers) &= ~0x400ll;
				STUCK_RIP(registers) = static_cast<decltype(+STUCK_RIP(registers))>(reinterpret_cast<uintptr_t>(&coreinit::OSPS5LeaveCore));
				s_leaves = true;
			}
			s_answered.store(true, std::memory_order_release);
			errno = savedErrno;
		}

		// False: the thread did not answer within a second (it is not in user code, or ends).
		bool AskThread(pthread_t thread, Ask ask)
		{
			struct sigaction now;
			if (sigaction(kSignal, nullptr, &now) != 0)
				return false;
			if (now.sa_sigaction != &OnSignal)
			{
				s_before = now;
				struct sigaction mine;
				std::memset(&mine, 0, sizeof(mine));
				sigemptyset(&mine.sa_mask);
				mine.sa_sigaction = &OnSignal;
				mine.sa_flags = SA_SIGINFO | SA_RESTART | SA_ONSTACK;
				if (sigaction(kSignal, &mine, nullptr) != 0)
					return false;
			}
			s_thread = thread;
			s_textSize = 0;
			s_answered = false;
			s_ask.store(ask, std::memory_order_release);
			if (pthread_kill(thread, kSignal) != 0)
			{
				s_ask = Ask::Nothing;
				return false;
			}
			for (int ms = 0; ms < 1000 && !s_answered.load(std::memory_order_acquire); ++ms)
				std::this_thread::sleep_for(1ms);
			// The handler stays: one more signal of the profiler's may be on its way, and without a handler it would end
			// the program. The profiler puts its own in its place when it starts.
			return s_answered.load(std::memory_order_acquire) || s_ask.exchange(Ask::Nothing) == Ask::Nothing;
		}

		void WriteAnswer()
		{
			std::string_view rest(s_text, s_textSize);
			while (!rest.empty())
			{
				const size_t end = rest.find('\n');
				cemuLog_log(LogType::Force, "{}", rest.substr(0, end));
				rest = end == std::string_view::npos ? std::string_view() : rest.substr(end + 1);
			}
		}

		// the title's end
		std::mutex s_endLock;
		std::condition_variable s_endChanged;
		std::thread s_endThread;
		bool s_ending = false;
		const char* s_endStep = "";
		uint32 s_endSteps = 0;
		pthread_t s_endsOn{};

		void WatchEnd()
		{
			SetThreadName("TitleEndWatch");
			std::unique_lock lock(s_endLock);
			while (s_ending)
			{
				const uint32 step = s_endSteps;
				const int limit = g_titleEndLimitMs.load();
				if (s_endChanged.wait_for(lock, std::chrono::milliseconds(limit), [&] { return !s_ending || s_endSteps != step; }))
					continue;
				cemuLog_log(LogType::Force, "==== title's end: {} s without an end in: {} ====", limit / 1000, s_endStep);
				if (AskThread(s_endsOn, Ask::Report))
					WriteAnswer();
				else
					cemuLog_log(LogType::Force, "  its thread does not answer: it is in the kernel");
				cemuLog_log(LogType::Force, "==== end of the report ====");
				if (g_neverEnds)
					g_neverEnds();
				return;
			}
		}

		void WriteReport(int core, const char* when)
		{
			const auto& threads = coreinit::OSGetSchedulerThreads();
			cemuLog_log(LogType::Force, "==== Wii U core {}: {} ====", core, when);
			if (static_cast<size_t>(core) >= threads.size() || !AskThread(threads[core], Ask::Report))
			{
				cemuLog_log(LogType::Force, "  its thread does not answer");
				s_functionSize = 0;
			}
			else
				WriteAnswer();
			cemuLog_log(LogType::Force, "==== end of the report ====");
		}

		int CoreCount()
		{
			return static_cast<int>(std::min<size_t>(coreinit::OSGetSchedulerThreads().size(), kCores));
		}
	}

	TitleEndWatch::TitleEndWatch()
	{
		{
			std::lock_guard lock(s_endLock);
			s_ending = true;
			s_endStep = "the cores and the GPU thread";
			s_endsOn = pthread_self();
		}
		s_endThread = std::thread(WatchEnd);
	}

	TitleEndWatch::~TitleEndWatch()
	{
		{
			std::lock_guard lock(s_endLock);
			s_ending = false;
		}
		s_endChanged.notify_all();
		s_endThread.join();
	}

	void TitleEndStep(const char* what)
	{
		cemuLog_log(LogType::Force, "title's end: {}", what);
		{
			std::lock_guard lock(s_endLock);
			s_endStep = what;
			++s_endSteps;
		}
		s_endChanged.notify_all();
		if (g_titleEndStepHook)
			g_titleEndStepHook(what);
	}

	void CoresStarted()
	{
		for (auto& left : s_left)
			left = false;
	}

	void CoreLeft(int core)
	{
		s_left[core].store(true, std::memory_order_release);
	}

	void EndCores()
	{
		const int cores = CoreCount();
		const auto start = std::chrono::steady_clock::now();
		const auto passed = [&] { return std::chrono::steady_clock::now() - start; };
		const auto left = [&] { return std::all_of(s_left, s_left + cores, [](const auto& l) { return l.load(std::memory_order_acquire); }); };
		while (!left() && passed() < 2s)
			std::this_thread::sleep_for(200us);
		if (left())
			return;
		for (int core = 0; core < cores; ++core)
			if (!s_left[core])
				WriteReport(core, "it does not stop at the title's end");
		while (!left() && passed() < 12s)
		{
			for (int core = 0; core < cores; ++core)
				if (!s_left[core] && AskThread(coreinit::OSGetSchedulerThreads()[core], Ask::Leave) && s_leaves)
					cemuLog_log(LogType::Force, "Wii U core {}: taken out of the recompiled function {:08x}", core, s_function);
			std::this_thread::sleep_for(10ms);
		}
		if (left())
			return;
		cemuLog_log(LogType::Force, "a Wii U core stays in a library function and cannot be stopped");
		if (g_neverEnds)
			g_neverEnds();
	}

	bool Watch::Look()
	{
		bool written = false;
		const uint64_t now = ps5::perf::NowNs();
		for (int core = 0; core < CoreCount(); ++core)
		{
			Core& c = m_cores[core];
			const uint64_t slices = g_slices[core].load(std::memory_order_relaxed);
			const bool idle = ps5::perf::g_coreIdleSince[core].load(std::memory_order_relaxed) != 0;
			if (c.sinceNs == 0 || idle || slices != c.slices)
			{
				c = {slices, now, false};
				continue;
			}
			if (c.told || now - c.sinceNs < 3'000'000'000)
				continue;
			c.told = written = true;
			WriteReport(core, "in one time slice for 3 seconds: the game's other threads on it wait");
			if (s_functionSize != 0 && PPCRecompiler_ps5CheckEveryJump(s_function))
				cemuLog_log(LogType::Force, "Wii U core {}: the function {:08x} is compiled again, with a look at the time slice at each jump", core, s_function);
		}
		return written;
	}
}
