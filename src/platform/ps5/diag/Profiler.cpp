// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a sampling profiler for the emulator's threads (Debug > CPU Profiler). Crux2's
// (ps5/frontend/ps5_profiler.cpp, Press5elect), whose mechanism is PS5 RetroArch's sampler's
// (src/sampler_ps5.cpp, Copyright (C) 2026 Mihawk, GPL-3.0-or-later), which has run on a console:
// a thread of its own interrupts the profiled threads every two milliseconds with a signal, whose
// handler notes the interrupted instruction and return addresses from the stack; every thirty
// seconds each thread's notes are folded into functions (ProfileFold.h) and written to the boot log
// as "profile: ..." lines.
//
// The "perf:" lines (PerfStats.h) say what the GPU thread waits for; this says what each busy thread
// works at: the GPU thread, the three Wii U cores (the game's functions by their address), the
// recompiler and the pipeline and shader compile threads. A game's threads start with it and join as
// they name themselves (SetThreadName, util/helpers/helpers.cpp).

#include "diag/Profiler.h"

#include "diag/ProfileFold.h"
#include "diag/bootlog.h"
#include "diag/crash.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <memory>
#include <mutex>
#include <new>
#include <string>
#include <vector>

#include <pthread.h>

#include <signal.h>
#include <ucontext.h>
#include <unistd.h>

#if defined(__linux__)
// The PC-side test (ps5/tests/profiler_test.cpp) builds this file as it is: the same signals,
// handler, registration and sampler, with Linux's names for the interrupted registers and for
// a thread's stack.
#define PROFILE_RIP(mc) ((mc).gregs[REG_RIP])
#define PROFILE_RSP(mc) ((mc).gregs[REG_RSP])
#define PROFILE_RBP(mc) ((mc).gregs[REG_RBP])
#define PROFILE_THREAD_ATTRIBUTES(thread, attributes) pthread_getattr_np(thread, attributes)
#else
#include <pthread_np.h>
// Refuses to build against an SDK whose ucontext_t is not the console's layout.
#include <ps5platform/context.h>
#define PROFILE_RIP(mc) ((mc).mc_rip)
#define PROFILE_RSP(mc) ((mc).mc_rsp)
#define PROFILE_RBP(mc) ((mc).mc_rbp)
#define PROFILE_THREAD_ATTRIBUTES(thread, attributes) pthread_attr_get_np(thread, attributes)
#endif

// A test builds with a shorter window.
#ifndef CEMU_PROFILE_WINDOW_MS
#define CEMU_PROFILE_WINDOW_MS 30000
#endif

// The first byte of the program's image (the linker script places it).
extern "C" const char __executable_start[] __attribute__((weak));

namespace
{
	constexpr int SAMPLE_SIGNAL = SIGUSR2;
	constexpr long SAMPLE_INTERVAL_NS = 2 * 1000 * 1000;
	constexpr uint64_t WINDOW_NS = CEMU_PROFILE_WINDOW_MS * 1000000ull;
	// A window's samples, with room: 15,000 at the interval above.
	constexpr uint32_t RING_SIZE = 16384;
	// A thread less busy than this over a window is not written up: the interface, a paused game.
	constexpr double QUIET_PERCENT = 15.0;
	// Windows written per thread and game: ten minutes of a busy thread.
	constexpr unsigned MAX_WINDOWS = 20;
	constexpr unsigned MAX_THREADS = 12; // the GPU thread, three cores, the recompiler, three pipeline and two shader compile threads, the driver's recorder and submit thread

	struct ProfiledThread
	{
		// Set and cleared under s_mutex; read by the handler, which runs on the thread itself.
		std::atomic<bool> used{false};
		pthread_t handle{};
		char name[20] = "";
		// The thread's stack, [base, top); both 0 when the console did not say.
		uint64_t stack_base = 0;
		uint64_t stack_top = 0;
		PS5ProfileSample* ring = nullptr;
		// Samples written so far: stored after the sample, so a reader never sees half of one.
		std::atomic<uint32_t> head{0};
		// The sampler thread's own.
		uint32_t reported = 0;
		uint32_t sent = 0; // interruptions since the last report
		uint64_t cpu_reported = 0; // the thread's processor time at the last report
		unsigned windows = 0;
		bool quiet_noted = false;
	};

	std::atomic<bool> s_running{false};
	std::string s_folder; // where symbols.txt is
	pthread_t s_sampler{};
	std::mutex s_mutex; // registration against the sampler's signals; never taken by the handler
	ProfiledThread s_threads[MAX_THREADS];
	PS5ProfileSymbols s_symbols;
	uint64_t s_base = 0;
	uint64_t s_end = 0; // the end of the program's code, as an address

	// The game's functions the recompiler has made: where the code of each is, and the address it was made from.
	// Added by the threads that recompile, read by the sampler thread when it writes a window up (never by
	// the signal handler).
	struct GameFunction
	{
		uint64_t start;
		uint32_t size;
		uint32_t address;
	};
	std::mutex s_functions_lock;
	std::vector<GameFunction> s_functions;

	// The window's samples in recompiled code, by the game's function: the busiest ones as a line.
	void GameFunctionLine(const std::vector<PS5ProfileSample>& samples, const char* prefix)
	{
		std::vector<GameFunction> functions;
		{
			const std::lock_guard<std::mutex> lock(s_functions_lock);
			functions = s_functions;
		}
		std::sort(functions.begin(), functions.end(), [](const GameFunction& a, const GameFunction& b) { return a.start < b.start; });
		std::vector<std::pair<uint32_t, uint32_t>> counts; // the function's place in the list, samples
		uint32_t in_functions = 0;
		for (const PS5ProfileSample& sample : samples)
		{
			const auto next = std::upper_bound(functions.begin(), functions.end(), sample.rip, [](uint64_t at, const GameFunction& f) { return at < f.start; });
			if (next == functions.begin() || sample.rip >= (next - 1)->start + (next - 1)->size)
				continue;
			++in_functions;
			const uint32_t index = static_cast<uint32_t>(next - 1 - functions.begin());
			const auto found = std::find_if(counts.begin(), counts.end(), [index](const auto& c) { return c.first == index; });
			if (found != counts.end())
				++found->second;
			else
				counts.emplace_back(index, 1u);
		}
		if (in_functions == 0)
			return;
		std::sort(counts.begin(), counts.end(), [](const auto& a, const auto& b) { return a.second != b.second ? a.second > b.second : a.first < b.first; });
		const double total = static_cast<double>(samples.size());
		char part[80];
		std::snprintf(part, sizeof(part), " the game's own recompiled code %.1f%%; its busiest functions:", 100.0 * in_functions / total);
		std::string line = prefix;
		line += part;
		for (size_t i = 0; i < counts.size() && i < 12; i++)
		{
			std::snprintf(part, sizeof(part), "%s %08x %.1f%%", i ? "," : "", functions[counts[i].first].address, 100.0 * counts[i].second / total);
			line += part;
		}
		ps5::bootlog::Line("%s", line.c_str());
	}

	bool InProgram(uint64_t address)
	{
		return address >= s_base && address < s_end;
	}

	uint64_t NowNs()
	{
		struct timespec ts;
		clock_gettime(CLOCK_MONOTONIC, &ts);
		return static_cast<uint64_t>(ts.tv_sec) * 1000000000ull + static_cast<uint64_t>(ts.tv_nsec);
	}

	// On the interrupted thread. Nothing here allocates, takes a lock or formats.
	// (It reads the interrupted stack word by word, other functions' frames with it: a
	// sanitizer build, which the PC-side test is, must not take those reads for errors.)
	__attribute__((no_sanitize("address", "thread", "undefined"))) void OnSample(int, siginfo_t*, void* context_pointer)
	{
		if (!context_pointer || !s_running.load(std::memory_order_acquire))
			return;

		const pthread_t self = pthread_self();
		ProfiledThread* thread = nullptr;
		for (ProfiledThread& candidate : s_threads)
		{
			if (candidate.used.load(std::memory_order_acquire) && pthread_equal(candidate.handle, self))
				thread = &candidate;
		}
		if (!thread)
			return;

		const int saved_errno = errno;
		const mcontext_t& registers = static_cast<const ucontext_t*>(context_pointer)->uc_mcontext;
		const uint32_t at = thread->head.load(std::memory_order_relaxed);
		PS5ProfileSample& sample = thread->ring[at & (RING_SIZE - 1)];

		sample.rip = static_cast<uint64_t>(PROFILE_RIP(registers));
		struct timespec cpu;
		sample.cpu_us = (clock_gettime(CLOCK_THREAD_CPUTIME_ID, &cpu) == 0) ?
							(static_cast<uint64_t>(cpu.tv_sec) * 1000000ull + static_cast<uint64_t>(cpu.tv_nsec) / 1000ull) :
							0;

		// The stack that may be read: from the interrupted stack pointer to the top of the
		// thread's stack when the pointer is on that stack, else (the stack is not known, or the
		// thread was interrupted on another: its signal stack, inside another handler) to the end
		// of the 16 KiB page the pointer is in. What follows a stack may not be mapped: the crash
		// report's sampler was ended by reading on, on the first console run to show the interface.
		const uint64_t rsp = static_cast<uint64_t>(PROFILE_RSP(registers));
		const uint64_t rbp = static_cast<uint64_t>(PROFILE_RBP(registers));
		unsigned depth = 0;
		unsigned scanned = 0; // how many of the entries come from looking through the stack
		if (rsp != 0 && (rsp & 7) == 0 && rsp < UINT64_MAX - 0x8000)
		{
			uint64_t limit = (rsp | 0x3fffull) + 1;
			if (rsp >= thread->stack_base && rsp < thread->stack_top)
				limit = thread->stack_top;

			// Is the frame pointer one? The program's functions that call others keep frame
			// pointers (the emulator's and the driver's: the compiler's default for the console);
			// those that call nothing do not, nor may the system's libraries, and then it is
			// either still the frame of the function that called them, or any other value. (No
			// "rbp + 16" in these tests: a value near the top of the address space would wrap and
			// pass.)
			const bool frame_valid = (rbp & 7) == 0 && rbp >= rsp && rbp < limit && limit - rbp >= 16;

			// First what lies between the stack pointer and that frame: the return address of
			// code without a frame (a function that calls nothing, the program's caller of a
			// system function), nearest first, among whatever else the stack holds there. Which
			// of these words count is decided when the samples are folded, by the function that
			// was interrupted (ps5_profile_fold.h).
			constexpr uint64_t SCAN_BYTES = 2048;
			constexpr unsigned SCAN_ENTRIES = PS5ProfileSample::CHAIN / 2;
			const uint64_t scan_end = std::min({frame_valid ? rbp : limit, rsp + SCAN_BYTES, limit});
			// (With a frame, half of the entries are kept for the frames above it.)
			const unsigned scan_entries = frame_valid ? SCAN_ENTRIES : PS5ProfileSample::CHAIN;
			for (uint64_t word = rsp; word + 8 <= scan_end && depth < scan_entries; word += 8)
			{
				const uint64_t value = *reinterpret_cast<const uint64_t*>(word);
				if (InProgram(value))
					sample.chain[depth++] = value;
			}

			scanned = depth;

			// Then the frames.
			uint64_t frame = rbp;
			while (frame_valid && depth < PS5ProfileSample::CHAIN)
			{
				if ((frame & 7) != 0 || frame < rsp || frame >= limit || limit - frame < 16)
					break;
				const uint64_t* const pair = reinterpret_cast<const uint64_t*>(frame);
				if (pair[1] == 0)
					break;
				sample.chain[depth++] = pair[1];
				if (pair[0] <= frame)
					break;
				frame = pair[0];
			}
		}
		sample.scanned = scanned;
		sample.reserved = 0;
		for (; depth < PS5ProfileSample::CHAIN; depth++)
			sample.chain[depth] = 0;

		thread->head.store(at + 1, std::memory_order_release);
		errno = saved_errno;
	}

	// The calling thread's stack, [base, top). False when the console does not say, or says
	// something this function's own frame does not lie in.
	bool OwnStack(uint64_t* base, uint64_t* top)
	{
		pthread_attr_t attributes;
		if (pthread_attr_init(&attributes) != 0)
			return false;
		void* stack = nullptr;
		size_t size = 0;
		const bool known = PROFILE_THREAD_ATTRIBUTES(pthread_self(), &attributes) == 0 &&
						   pthread_attr_getstack(&attributes, &stack, &size) == 0 && stack != nullptr && size != 0;
		pthread_attr_destroy(&attributes);
		if (!known)
			return false;

		const uint64_t low = reinterpret_cast<uint64_t>(stack), here = reinterpret_cast<uint64_t>(__builtin_frame_address(0));
		if (size > 1024ull * 1024 * 1024 || low + size < low || here < low || here >= low + size)
			return false;
		*base = low;
		*top = low + size;
		return true;
	}

	// A thread that ends takes itself off the list first, so the sampler never signals a thread
	// that is gone.
	struct Registration
	{
		int slot = -1;
		~Registration()
		{
			if (slot < 0)
				return;
			// A signal already on its way stays pending until the thread is gone.
			sigset_t set;
			sigemptyset(&set);
			sigaddset(&set, SAMPLE_SIGNAL);
			pthread_sigmask(SIG_BLOCK, &set, nullptr);
			const std::lock_guard<std::mutex> lock(s_mutex);
			s_threads[slot].used.store(false, std::memory_order_release);
		}
	};

	void Report(ProfiledThread& thread, double seconds, std::vector<PS5ProfileSample>& copy, std::vector<std::string>& lines)
	{
		// The slot's ring and name are given under the lock (a thread joining); once given they stay.
		PS5ProfileSample* ring;
		char name[sizeof(thread.name)];
		{
			const std::lock_guard<std::mutex> lock(s_mutex);
			ring = thread.ring;
			std::memcpy(name, thread.name, sizeof(name));
		}
		if (!ring || thread.windows >= MAX_WINDOWS)
			return;

		const uint32_t head = thread.head.load(std::memory_order_acquire);
		uint32_t from = thread.reported;
		const uint32_t sent = thread.sent;
		thread.reported = head;
		thread.sent = 0;
		if (head - from > RING_SIZE)
			from = head - RING_SIZE;
		if (head == from)
			return;

		copy.clear();
		for (uint32_t at = from; at != head; at++)
			copy.push_back(ring[at & (RING_SIZE - 1)]);

		// The thread's processor time over the whole window: from the last sample of the window
		// before, when there was one (and the thread is the same one: its clock did not go back).
		const uint64_t cpu_last = copy.back().cpu_us;
		const uint64_t cpu_before = (thread.cpu_reported != 0 && thread.cpu_reported <= copy.front().cpu_us) ? thread.cpu_reported : 0;
		thread.cpu_reported = cpu_last;

		// A thread that mostly waited is not written up (the interface, a paused game).
		const uint64_t cpu_first = (cpu_before != 0) ? cpu_before : copy.front().cpu_us;
		if (cpu_first != 0 && cpu_last >= cpu_first &&
			static_cast<double>(cpu_last - cpu_first) / (seconds * 10000.0) < QUIET_PERCENT)
		{
			if (!thread.quiet_noted)
			{
				thread.quiet_noted = true;
				ps5::bootlog::Line("profile: %s: under %.0f%% busy, not written up (nor are later windows like it)", name, QUIET_PERCENT);
			}
			return;
		}

		char prefix[40];
		std::snprintf(prefix, sizeof(prefix), "profile: %s:", name);
		lines.clear();
		PS5ProfileFold(copy.data(), copy.size(), s_symbols, s_base, seconds, prefix, lines, sent, cpu_before, 20, 20, 6, 3);
		for (const std::string& line : lines)
			ps5::bootlog::Line("%s", line.c_str());
		GameFunctionLine(copy, prefix);

		if (++thread.windows == MAX_WINDOWS)
			ps5::bootlog::Line("profile: %s: %u windows written, no more are (the thread is left alone from here on)", name, MAX_WINDOWS);
	}

	void* SamplerMain(void*)
	{
		// This thread takes no samples itself, whatever thread the process's signals go to.
		sigset_t set;
		sigemptyset(&set);
		sigaddset(&set, SAMPLE_SIGNAL);
		pthread_sigmask(SIG_BLOCK, &set, nullptr);

		std::vector<PS5ProfileSample> copy;
		std::vector<std::string> lines;
		copy.reserve(RING_SIZE);
		uint64_t window_start = NowNs();
		while (s_running.load(std::memory_order_acquire))
		{
			const struct timespec interval = {0, SAMPLE_INTERVAL_NS};
			nanosleep(&interval, nullptr);

			{
				const std::lock_guard<std::mutex> lock(s_mutex);
				for (ProfiledThread& thread : s_threads)
				{
					// (A thread whose windows are all written is no longer interrupted.)
					if (thread.used.load(std::memory_order_acquire) && thread.windows < MAX_WINDOWS &&
						pthread_kill(thread.handle, SAMPLE_SIGNAL) == 0)
					{
						thread.sent++;
					}
				}
			}

			const uint64_t now = NowNs();
			if (now - window_start < WINDOW_NS)
				continue;
			const double seconds = static_cast<double>(now - window_start) / 1e9;
			window_start = now;
			for (ProfiledThread& thread : s_threads)
				Report(thread, seconds, copy, lines);
		}
		return nullptr;
	}

	bool ReadWholeFile(const char* path, std::string& text)
	{
		std::FILE* const file = std::fopen(path, "rb");
		if (!file)
			return false;
		char block[65536];
		size_t got;
		while ((got = std::fread(block, 1, sizeof(block), file)) > 0)
			text.append(block, got);
		const bool ok = !std::ferror(file);
		std::fclose(file);
		return ok;
	}
} // namespace

namespace ps5::profiler
{
	void Start(const char* folder)
	{
		if (s_running.load(std::memory_order_acquire))
			return;
		if (s_symbols.Count() == 0 || s_folder != folder)
		{
			s_folder = folder;
			std::string text;
			if (!ReadWholeFile((s_folder + "/symbols.txt").c_str(), text) || !s_symbols.Load(text))
			{
				ps5::bootlog::Line("profile: not started: symbols.txt in the title folder is missing or cut short (it comes with the build)");
				return;
			}
		}
		s_base = reinterpret_cast<uint64_t>(&__executable_start[0]);
		if (s_base == 0)
		{
			ps5::bootlog::Line("profile: not started: the program's own address is not known");
			return;
		}
		s_end = s_base + s_symbols.End();

		struct sigaction action;
		std::memset(&action, 0, sizeof(action));
		sigemptyset(&action.sa_mask);
		action.sa_sigaction = &OnSample;
		// On the thread's signal stack (diag/crash gives each thread one), so that the stacks of the game's
		// threads and of recompiled code are left alone. Interrupted system calls start again, sleeps
		// excepted: std::this_thread::sleep_for goes on for what is left.
		action.sa_flags = SA_SIGINFO | SA_RESTART | SA_ONSTACK;
		if (sigaction(SAMPLE_SIGNAL, &action, nullptr) != 0)
		{
			ps5::bootlog::Line("profile: not started: the signal could not be set up (errno %d)", errno);
			return;
		}
		for (ProfiledThread& thread : s_threads)
		{
			thread.windows = 0;
			thread.quiet_noted = false;
			thread.cpu_reported = 0;
			thread.sent = 0;
			thread.reported = thread.head.load();
		}
		{
			const std::lock_guard<std::mutex> lock(s_functions_lock);
			s_functions.clear();
		}
		s_running.store(true, std::memory_order_release);
		if (pthread_create(&s_sampler, nullptr, &SamplerMain, nullptr) != 0)
		{
			s_running.store(false, std::memory_order_release);
			ps5::bootlog::Line("profile: not started: its thread could not be created");
			return;
		}
		ps5::bootlog::Line("profile: the game's threads every %ld ms, written up every %.0f s while busy; %zu functions known, the program is at %p",
						   SAMPLE_INTERVAL_NS / 1000000, static_cast<double>(WINDOW_NS) / 1e9, s_symbols.Count(), static_cast<const void*>(&__executable_start[0]));
	}

	void Stop()
	{
		if (!s_running.exchange(false))
			return;
		pthread_join(s_sampler, nullptr);
		ps5::bootlog::Line("profile: stopped");
	}

	void GameFunctionMade(const void* code, size_t size, uint32_t address)
	{
		if (!s_running.load(std::memory_order_acquire) || !code || !size)
			return;
		const std::lock_guard<std::mutex> lock(s_functions_lock);
		s_functions.push_back({reinterpret_cast<uint64_t>(code), static_cast<uint32_t>(size), address});
	}

	void ThreadNamed(const char* name)
	{
		if (!name || !s_running.load(std::memory_order_acquire))
			return;
		// The name, what the lines call it, and how many of them at most (ten more shader compile threads run
		// while the stored shaders load: they must not take the places of the threads that start later).
		struct Known
		{
			const char *name, *label;
			unsigned most;
		};
		static constexpr Known kThreads[] = {
			{"LatteThread", "GPU thread", 1},
			{"OSSched[core=0]", "Wii U core 0", 1},
			{"OSSched[core=1]", "Wii U core 1", 1},
			{"OSSched[core=2]", "Wii U core 2", 1},
			{"PPCRecompiler", "recompiler", 1},
			{"compilePl", "pipeline compile", 3},
			{"vkShaderComp", "shader compile", 2},
			{"RADV recorder", "graphics driver", 1},
			{"RADV submit", "driver submit", 1},
		};
		const char* label = nullptr;
		unsigned most = 0;
		for (const Known& thread : kThreads)
			if (std::strcmp(name, thread.name) == 0)
			{
				label = thread.label;
				most = thread.most;
			}
		if (!label)
			return;

		static thread_local Registration registration;
		if (registration.slot >= 0)
			return;
		ps5::crash::UseSignalStack(); // the handler runs on it

		uint64_t stack_base = 0, stack_top = 0;
		const bool stack_known = OwnStack(&stack_base, &stack_top);
		const std::lock_guard<std::mutex> lock(s_mutex);
		unsigned known = 0;
		for (const ProfiledThread& thread : s_threads)
			known += thread.ring && std::strcmp(thread.name, label) == 0;
		for (unsigned slot = 0; slot < MAX_THREADS; slot++)
		{
			ProfiledThread& thread = s_threads[slot];
			if (!thread.ring && known >= most)
				continue;
			if (thread.used.load(std::memory_order_acquire))
				continue;
			// A slot keeps its ring when a thread of the same name takes it again (the next game's)
			if (thread.ring && std::strcmp(thread.name, label) != 0)
				continue;
			if (!thread.ring)
			{
				thread.ring = static_cast<PS5ProfileSample*>(std::calloc(RING_SIZE, sizeof(PS5ProfileSample)));
				if (!thread.ring)
					return;
				std::snprintf(thread.name, sizeof(thread.name), "%s", label);
			}
			thread.handle = pthread_self();
			thread.stack_base = stack_base;
			thread.stack_top = stack_top;
			thread.used.store(true, std::memory_order_release);
			registration.slot = static_cast<int>(slot);
			ps5::bootlog::Line("profile: the %s joins (its stack is %s)", label, stack_known ? "known" : "not known");
			return;
		}
	}
}
