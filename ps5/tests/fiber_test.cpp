// Cemu-PS5 - Cemu's fibers on the PS5 (src/platform/ps5/fiber), on the PC.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// FiberPS5.cpp and FiberContext.cpp as the title builds them, their stacks from GuestMapper on
// mock_platform.cpp. What is checked: a million switches between a thread and a fiber, each side
// finding its own MXCSR and x87 control word after every one (the title's threads start with
// 0x9fe0, flush-to-zero and denormals-are-zero; a guest core runs with its own); RBX, RBP and
// R12-R15 kept across a switch to a fiber that changes them all; the fiber's stack 16-byte aligned
// at its entry; the unit below the stack has no access; fibers on several threads at once; 40,000
// guest threads made and ended (more than the 29.5k that used up the address space before the
// stacks were pooled and the mapper reused ranges given back), with 40 alive at a time; a new fiber
// starting with a guest core's MXCSR (cpu/fp_env.cpp: flush-to-zero, DAZ only with the Debug
// setting), not its creator's.
// Built without the address sanitizer: it does not follow a switch of stacks.
#include "host_check.h"
#include "cpu/fp_env.h"
#include "fiber/FiberContext.h"
#include "memory/GuestMapper.h"
#include "util/Fiber/Fiber.h"

#include <chrono>
#include <cstdarg>
#include <cstdint>
#include <cstdlib>
#include <thread>
#include <vector>

// What FiberPS5.cpp calls besides: the boot log and the crash reporter's signal stack.
namespace ps5::bootlog
{
	void Line(const char* format, ...)
	{
		va_list args;
		va_start(args, format);
		std::vprintf(format, args);
		std::printf("\n");
		va_end(args);
	}
	bool WriteOut(const char*)
	{
		return true;
	}
}
namespace ps5::crash
{
	void UseSignalStack() {}
}

namespace
{
	uint32_t GetMxcsr()
	{
		uint32_t v;
		asm volatile("stmxcsr %0" : "=m"(v));
		return v;
	}
	void SetMxcsr(uint32_t v)
	{
		asm volatile("ldmxcsr %0" : : "m"(v));
	}
	uint16_t GetFpuCw()
	{
		uint16_t v;
		asm volatile("fnstcw %0" : "=m"(v));
		return v;
	}
	void SetFpuCw(uint16_t v)
	{
		asm volatile("fldcw %0" : : "m"(v));
	}

	constexpr uint32_t kThreadMxcsr = 0x9fe0; // the console's at main(): FTZ, DAZ, all masked
	constexpr uint32_t kFiberMxcsr = 0x5f80;  // round up, all masked, no FTZ/DAZ
	constexpr uint16_t kThreadCw = 0x037f;
	constexpr uint16_t kFiberCw = 0x0b7f; // round down

	// ---- a million switches -----------------------------------------------------------------
	struct PingPong
	{
		Fiber* thread;
		Fiber* fiber;
		long switches;
		long badFiberState;
		uintptr_t entryStack;
		uintptr_t localAddress;
		uint32_t entryMxcsr;
	};
	PingPong s_pp;

	void PingPongEntry(void* param)
	{
		auto* pp = static_cast<PingPong*>(param);
		// The frame address is where the entry saved RBP, 8 below its stack pointer at entry.
		pp->entryStack = (uintptr_t)__builtin_frame_address(0) + 8;
		volatile int local = 0;
		pp->localAddress = (uintptr_t)&local;
		pp->entryMxcsr = GetMxcsr();
		SetMxcsr(kFiberMxcsr);
		SetFpuCw(kFiberCw);
		for (;;)
		{
			Fiber::Switch(*pp->thread);
			if (GetMxcsr() != kFiberMxcsr || GetFpuCw() != kFiberCw)
				pp->badFiberState++;
			pp->switches++;
		}
	}

	void CaseMillion()
	{
		SetMxcsr(kThreadMxcsr);
		SetFpuCw(kThreadCw);
		int privateData = 7;
		s_pp.thread = Fiber::PrepareCurrentThread(&privateData);
		s_pp.fiber = new Fiber(PingPongEntry, &s_pp, nullptr);
		CHECK(Fiber::GetFiberPrivateData() == &privateData, "the thread's private data");
		long badThreadState = 0;
		constexpr long kSwitches = 1000000;
		const auto start = std::chrono::steady_clock::now();
		for (long i = 0; i < kSwitches; i++)
		{
			Fiber::Switch(*s_pp.fiber);
			if (GetMxcsr() != kThreadMxcsr || GetFpuCw() != kThreadCw)
				badThreadState++;
		}
		const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
		std::printf("  %ld round trips (%ld switches): %.1f ns a switch\n", kSwitches, 2 * kSwitches, ns / (2 * kSwitches));
		CHECK(s_pp.switches == kSwitches - 1, "the fiber resumed %ld times", s_pp.switches);
		CHECK(badThreadState == 0, "the thread's MXCSR or x87 control word changed %ld times", badThreadState);
		CHECK(s_pp.badFiberState == 0, "the fiber's MXCSR or x87 control word changed %ld times", s_pp.badFiberState);
		CHECK(GetMxcsr() == kThreadMxcsr, "MXCSR 0x%x after", GetMxcsr());
		CHECK(s_pp.entryMxcsr == 0x9fa0, "a new fiber made on a 0x9fe0 thread started with MXCSR 0x%x (want 0x9fa0: FTZ, no DAZ)",
			  s_pp.entryMxcsr);
		CHECK((s_pp.entryStack & 15) == 8, "the entry's stack pointer 0x%lx is 8 mod 16 (after a call)", (unsigned long)s_pp.entryStack);

		// The stack's top is a 64 KiB boundary; 2 MiB below it, the guard unit.
		const uintptr_t top = (s_pp.localAddress + 0xFFFF) & ~uintptr_t(0xFFFF);
		CHECK(CanWrite((void*)(top - 0x200000)), "the stack's lowest byte");
		CHECK(!CanRead((void*)(top - 0x200000 - 1)), "the guard unit below the stack has no access");
		delete s_pp.fiber;
		// Debug > Denormals Are Zero: a new fiber keeps DAZ
		ps5::cpu::SetDenormalsAreZero(true);
		SetMxcsr(0x1f80);
		s_pp.fiber = new Fiber(PingPongEntry, &s_pp, nullptr);
		Fiber::Switch(*s_pp.fiber);
		CHECK(s_pp.entryMxcsr == 0x9fc0, "with Denormals Are Zero, a new fiber made on a 0x1f80 thread started with MXCSR 0x%x (want 0x9fc0)",
			  s_pp.entryMxcsr);
		ps5::cpu::SetDenormalsAreZero(false);
		delete s_pp.fiber;
		SetMxcsr(0x1f80);
	}

	// ---- callee-saved registers ---------------------------------------------------------------
	ps5::fiber::SavedContext s_main;
	ps5::fiber::SavedContext s_clobber;

	// Loads every callee-saved register with a known value, switches to the clobbering fiber
	// and back, and counts the registers that changed.
	long SwitchKeepsRegisters()
	{
		long changed;
		asm volatile(
			"push %%rbp\n"
			"mov $0x1111111111111111, %%rbx\n"
			"mov $0x2222222222222222, %%rbp\n"
			"mov $0x3333333333333333, %%r12\n"
			"mov $0x4444444444444444, %%r13\n"
			"mov $0x5555555555555555, %%r14\n"
			"mov $0x6666666666666666, %%r15\n"
			"lea %[from], %%rdi\n"
			"lea %[to], %%rsi\n"
			"call CemuPS5_FiberSwitch\n"
			"xor %%eax, %%eax\n"
			"mov $0x1111111111111111, %%rcx\n cmp %%rcx, %%rbx\n setne %%cl\n movzbl %%cl, %%ecx\n add %%rcx, %%rax\n"
			"mov $0x2222222222222222, %%rcx\n cmp %%rcx, %%rbp\n setne %%cl\n movzbl %%cl, %%ecx\n add %%rcx, %%rax\n"
			"mov $0x3333333333333333, %%rcx\n cmp %%rcx, %%r12\n setne %%cl\n movzbl %%cl, %%ecx\n add %%rcx, %%rax\n"
			"mov $0x4444444444444444, %%rcx\n cmp %%rcx, %%r13\n setne %%cl\n movzbl %%cl, %%ecx\n add %%rcx, %%rax\n"
			"mov $0x5555555555555555, %%rcx\n cmp %%rcx, %%r14\n setne %%cl\n movzbl %%cl, %%ecx\n add %%rcx, %%rax\n"
			"mov $0x6666666666666666, %%rcx\n cmp %%rcx, %%r15\n setne %%cl\n movzbl %%cl, %%ecx\n add %%rcx, %%rax\n"
			"pop %%rbp\n"
			: "=a"(changed), [from] "+m"(s_main), [to] "+m"(s_clobber)
			:
			: "rbx", "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "r11", "r12", "r13", "r14", "r15", "memory", "cc",
			  "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7", "xmm8", "xmm9", "xmm10", "xmm11",
			  "xmm12", "xmm13", "xmm14", "xmm15");
		return changed;
	}

	void ClobberEntry(void*)
	{
		for (;;)
		{
			asm volatile("mov $0xdead, %%rbx\n mov $0xdead, %%r12\n mov $0xdead, %%r13\n"
						 "mov $0xdead, %%r14\n mov $0xdead, %%r15\n"
						 :
						 :
						 : "rbx", "r12", "r13", "r14", "r15");
			CemuPS5_FiberSwitch(&s_clobber, &s_main);
		}
	}

	void CaseRegisters()
	{
		std::vector<uint8_t> stack(256 * 1024);
		s_clobber = ps5::fiber::NewContext(stack.data() + stack.size(), ClobberEntry, nullptr);
		long changed = 0;
		for (int i = 0; i < 1000; i++)
			changed += SwitchKeepsRegisters();
		CHECK(changed == 0, "%ld callee-saved registers changed across a switch", changed);
	}

	// ---- several threads ----------------------------------------------------------------------
	struct Worker
	{
		Fiber* thread;
		Fiber* fiber;
		long count;
		uint32_t mxcsr;
	};

	void WorkerEntry(void* param)
	{
		auto* w = static_cast<Worker*>(param);
		for (;;)
		{
			w->count++;
			Fiber::Switch(*w->thread);
		}
	}

	void CaseThreads()
	{
		constexpr int kThreads = 8;
		std::vector<Worker> workers(kThreads);
		std::vector<std::thread> threads;
		for (int t = 0; t < kThreads; t++)
			threads.emplace_back([&workers, t] {
				Worker& w = workers[t];
				const uint32_t mine = 0x1f80 | (uint32_t(t & 3) << 13); // each its own rounding
				SetMxcsr(mine);
				w.thread = Fiber::PrepareCurrentThread(nullptr);
				w.fiber = new Fiber(WorkerEntry, &w, nullptr);
				for (int i = 0; i < 100000; i++)
					Fiber::Switch(*w.fiber);
				w.mxcsr = GetMxcsr() == mine ? 0 : GetMxcsr();
				delete w.fiber;
			});
		for (auto& thread : threads)
			thread.join();
		for (int t = 0; t < kThreads; t++)
		{
			CHECK(workers[t].count == 100000, "thread %d: %ld", t, workers[t].count);
			CHECK(workers[t].mxcsr == 0, "thread %d: MXCSR 0x%x", t, workers[t].mxcsr);
		}
		const auto stats = ps5::memory::GetStats();
		CHECK(stats.reservations == ps5::fiber::PooledStacks(), "%llu stacks left, %u kept for reuse",
			  (unsigned long long)stats.reservations, ps5::fiber::PooledStacks());
	}

	// ---- a session's guest threads -------------------------------------------------------------
	void NothingEntry(void*)
	{
		for (;;)
			std::abort(); // never switched to
	}

	void CaseManyThreads()
	{
		const auto before = ps5::memory::GetStats();
		constexpr int kCycles = 40000, kAlive = 40;
		std::vector<Fiber*> alive;
		for (int i = 0; i < kCycles; i++)
		{
			alive.push_back(new Fiber(NothingEntry, nullptr, nullptr));
			if ((int)alive.size() == kAlive || i == kCycles - 1)
			{
				for (Fiber* f : alive)
					delete f;
				alive.clear();
			}
		}
		const auto after = ps5::memory::GetStats();
		CHECK(after.reservations <= 8, "%llu stacks left after %d guest threads", (unsigned long long)after.reservations, kCycles);
		CHECK(after.reservations == ps5::fiber::PooledStacks(), "every stack left is in the pool");
		std::printf("  %d guest threads, %d at a time: %llu stack commits, %llu stacks kept\n", kCycles, kAlive,
					(unsigned long long)(after.commits - before.commits), (unsigned long long)after.reservations);
	}
}

int main()
{
	CaseMillion();
	CaseRegisters();
	CaseThreads();
	CaseManyThreads();
	return CheckSummary("fiber");
}
