// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the profiler itself (src/platform/ps5/diag/Profiler.cpp), on the PC. Crux2's test
// (ps5/tests/profiler_test.cpp, Press5elect).
//
// The profiler's source is built for the PC as it is (it has Linux's names for the interrupted
// registers beside the console's) and run on threads whose work is known:
//
//   - the GPU thread that spends most of its time in one function called from another, and the
//     rest in a second: the profile has to name them, in that order, with the caller and the
//     thread's own function on the stack;
//   - a Wii U core's thread that works and sleeps in turns (a sampled thread's waits are interrupted
//     500 times a second and have to go on);
//   - pipeline compile threads that start and end every few milliseconds while the sampler runs (a thread
//     that ends takes itself off the sampler's list; the sampler must never signal one that
//     is gone, and a new thread takes over the slot).
//
// run-host-tests.sh builds it three ways: plain (the figures are checked), with the address
// sanitizer, and with the thread sanitizer (which delivers signals late, so only the absence of
// races and crashes is checked there: "relaxed").
//
// What this cannot show is the console's kernel doing the same: pthread_kill reaching a thread
// of a title, and the interrupted context holding the registers. PS5 RetroArch's sampler, which
// this mechanism is taken from, has shown that on a console.

#include "diag/Profiler.h"
#include "diag/bootlog.h"
#include "diag/crash.h"

#include <atomic>
#include <cerrno>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <pthread.h>
#include <signal.h>
#include <time.h>

static std::mutex s_log_mutex;
static std::vector<std::string> s_log;

void ps5::bootlog::Line(const char* format, ...)
{
	char text[512];
	va_list args;
	va_start(args, format);
	std::vsnprintf(text, sizeof(text), format, args);
	va_end(args);
	const std::lock_guard<std::mutex> lock(s_log_mutex);
	s_log.emplace_back(text);
}

// As the title's threads have one (diag/crash.cpp): the handler runs on it.
void ps5::crash::UseSignalStack()
{
	struct Stack
	{
		void* memory = nullptr;
		~Stack()
		{
			if (!memory)
				return;
			stack_t none{};
			none.ss_flags = SS_DISABLE;
			sigaltstack(&none, nullptr);
			std::free(memory);
		}
	};
	static thread_local Stack stack;
	if (stack.memory)
		return;
	stack.memory = std::malloc(128 * 1024);
	stack_t ss{};
	ss.ss_sp = stack.memory;
	ss.ss_size = 128 * 1024;
	sigaltstack(&ss, nullptr);
}

static std::atomic<bool> s_stop{false};
static std::atomic<unsigned long long> s_sink{0};

// The work: nothing the compiler can fold away or inline.
__attribute__((noinline)) unsigned long long test_hot_leaf(unsigned long long seed, unsigned rounds)
{
	unsigned long long value = seed;
	for (unsigned i = 0; i < rounds; i++)
		value = value * 6364136223846793005ull + 1442695040888963407ull + (value >> 29);
	return value;
}

__attribute__((noinline)) unsigned long long test_hot_parent(unsigned long long seed)
{
	unsigned long long value = seed;
	for (unsigned i = 0; i < 64; i++)
		value ^= test_hot_leaf(value + i, 2000);
	return value;
}

__attribute__((noinline)) unsigned long long test_side_leaf(unsigned long long seed, unsigned rounds)
{
	unsigned long long value = seed;
	for (unsigned i = 0; i < rounds; i++)
		value = (value ^ (value << 13)) + (value >> 7) + 0x9e3779b97f4a7c15ull;
	return value;
}

__attribute__((noinline)) void test_graphics_thread()
{
	ps5::profiler::ThreadNamed("LatteThread");
	unsigned long long value = 1;
	while (!s_stop.load(std::memory_order_relaxed))
	{
		// About four parts of the hot pair to one of the side function.
		value ^= test_hot_parent(value);
		value ^= test_side_leaf(value, 64 * 2000 / 4);
	}
	s_sink += value;
}

__attribute__((noinline)) void test_emulation_thread(std::atomic<unsigned>* sleeps_cut_short)
{
	ps5::profiler::ThreadNamed("OSSched[core=1]");
	unsigned long long value = 2;
	while (!s_stop.load(std::memory_order_relaxed))
	{
		value ^= test_side_leaf(value, 20000);
		// A sleep as the port's are (common/PS5Misc.cpp): what a signal cuts off is slept again.
		struct timespec left = {0, 3 * 1000 * 1000};
		while (nanosleep(&left, &left) != 0 && errno == EINTR)
			(*sleeps_cut_short)++;
	}
	s_sink += value;
}

static bool Has(const std::vector<std::string>& lines, const char* text)
{
	for (const std::string& line : lines)
	{
		if (line.find(text) != std::string::npos)
			return true;
	}
	return false;
}

// The share (percent) on the first line that holds `name` after the first line that holds
// `heading` and before the next heading; -1 if there is none.
static double Share(const std::vector<std::string>& lines, const char* thread, const char* heading, const char* name)
{
	const std::string prefix = std::string("profile: ") + thread + ":";
	bool inside = false;
	for (const std::string& line : lines)
	{
		if (line.compare(0, prefix.size(), prefix) != 0)
			continue;
		const std::string rest = line.substr(prefix.size());
		if (rest.find(heading) != std::string::npos)
		{
			inside = true;
			continue;
		}
		if (!inside)
			continue;
		if (rest.find('%') == std::string::npos || rest.find("  [") == std::string::npos)
		{
			if (rest.find(':') != std::string::npos && rest.find('[') == std::string::npos)
				inside = false; // the next heading
			continue;
		}
		if (rest.find(name) != std::string::npos)
			return std::atof(rest.c_str());
	}
	return -1.0;
}

int main(int argc, char** argv)
{
	if (argc < 2)
	{
		std::fprintf(stderr, "usage: %s <folder with this program's symbols.txt> [relaxed]\n", argv[0]);
		return 2;
	}
	const bool relaxed = (argc > 2 && std::strcmp(argv[2], "relaxed") == 0);
	unsigned failures = 0;
	const auto check = [&](bool condition, const char* what) {
		if (!condition)
		{
			failures++;
			std::fprintf(stderr, "FAILED: %s\n", what);
		}
	};

	// Named before the profiler runs: not a thread of its.
	ps5::profiler::ThreadNamed("LatteThread");

	ps5::profiler::Start(argv[1]);
	check(Has(s_log, "profile: the game's threads every 2 ms"), "the profiler starts");
	ps5::profiler::Start(argv[1]); // a second start changes nothing

	std::atomic<unsigned> sleeps_cut_short{0};
	std::thread graphics(test_graphics_thread);
	std::thread emulation(test_emulation_thread, &sleeps_cut_short);
	// A stand-in for recompiled code: this program's own hot function, given as a function of the game's.
	std::thread recompiler([]() {
		ps5::profiler::ThreadNamed("PPCRecompiler");
		ps5::profiler::GameFunctionMade(reinterpret_cast<const void*>(&test_side_leaf), 64, 0x02001000);
		unsigned long long value = 3;
		while (!s_stop.load(std::memory_order_relaxed))
			value ^= test_side_leaf(value, 1000);
		s_sink += value;
	});
	// A thread the profiler is not for.
	std::thread other([] { ps5::profiler::ThreadNamed("AXOut"); });
	other.join();

	// compile threads that come and go while the sampler signals: 150 of them in about 3 s.
	unsigned compile_threads = 0;
	const auto started = std::chrono::steady_clock::now();
	while (std::chrono::steady_clock::now() - started < std::chrono::milliseconds(3200))
	{
		std::thread vu([]() {
					ps5::profiler::ThreadNamed("compilePl");
			s_sink += test_side_leaf(4, 200000 + static_cast<unsigned>(s_sink.load() % 400000));
		});
		vu.join();
		compile_threads++;
	}

	s_stop.store(true);
	graphics.join();
	emulation.join();
	recompiler.join();
	// The sampler goes on with nothing to sample: one more window, with every thread gone.
	std::this_thread::sleep_for(std::chrono::milliseconds(CEMU_PROFILE_WINDOW_MS + 200));
	ps5::profiler::Stop();
	ps5::profiler::Stop(); // a second stop changes nothing

	std::vector<std::string> lines;
	{
		const std::lock_guard<std::mutex> lock(s_log_mutex);
		lines = s_log;
	}
	for (const std::string& line : lines)
	{
		if (line.find("profile: GPU thread:") == 0 || line.find("recompiled code") != std::string::npos || line.find("joins") != std::string::npos)
			std::printf("    %s\n", line.c_str());
	}

	check(Has(lines, "profile: the GPU thread joins (its stack is known)"), "the graphics thread joined, its stack known");
	check(Has(lines, "profile: the Wii U core 1 joins"), "the emulation thread joined");
	check(Has(lines, "profile: the pipeline compile joins"), "a compile thread joined");
	check(Has(lines, "profile: the recompiler joins"), "the recompiler's thread joined");
	check(!Has(lines, "AXOut"), "no other thread joined");
	check(Has(lines, "busiest functions: 02001000"), "the game's function has its samples");
	check(Has(lines, "profile: stopped"), "the profiler stops");
	check(compile_threads >= 20, "compile threads came and went");

	check(Has(lines, "profile: GPU thread: where: the emulator"), "the graphics thread was written up");
	check(Has(lines, "profile: Wii U core 1:") || relaxed, "the emulation thread was written up");
	check(Has(lines, "profile: recompiler: where:"), "the recompiler's thread was written up");
	if (!relaxed)
	{
		// The graphics thread: the hot leaf first (about 80% of its time, the side function
		// about 20%), the hot parent and the thread's own function on the stack of nearly
		// every sample, and all of it the program's own code.
		const double hot = Share(lines, "GPU thread", "running in", "test_hot_leaf");
		const double side = Share(lines, "GPU thread", "running in", "test_side_leaf");
		const double parent = Share(lines, "GPU thread", "on the stack", "test_hot_parent");
		const double thread = Share(lines, "GPU thread", "on the stack", "test_graphics_thread");
		std::printf("graphics thread: hot leaf %.1f%%, side leaf %.1f%%; on the stack: hot parent %.1f%%, the thread's function %.1f%%\n",
			hot, side, parent, thread);
		check(hot >= 60.0 && hot <= 95.0, "the hot leaf is where the graphics thread runs most");
		check(side >= 5.0 && side <= 40.0, "the side leaf has its share");
		check(hot > side, "the hot leaf is before the side leaf");
		check(parent >= 60.0, "the hot leaf's caller is on the stack");
		check(thread >= 90.0, "the thread's own function is on the stack of nearly every sample");
		check(parent >= hot - 3.0, "the caller is on the stack whenever the leaf runs");

		// The emulation thread sleeps most of the time: its sleeps were interrupted, and went on.
		check(sleeps_cut_short.load() > 50, "the sampled thread's sleeps were interrupted");
		const double waiting = Share(lines, "Wii U core 1", "outside the program", "test_emulation_thread");
		std::printf("emulation thread: %u sleeps cut short and gone on with; outside the program from its own function: %.1f%%\n",
			sleeps_cut_short.load(), waiting);
	}

	std::printf("profiler: %u compile threads, %zu log lines, %u failed\n", compile_threads, lines.size(), failures);
	return (failures == 0) ? 0 : 1;
}
