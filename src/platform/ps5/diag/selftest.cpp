// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the platform self-test. See selftest.h.

#include "diag/selftest.h"

#include "Cafe/HW/Espresso/PPCState.h"
#include "Cafe/HW/Espresso/Recompiler/PPCRecompiler.h"
#include "Cafe/HW/MMU/MMU.h"
#include "Cafe/TitleList/SaveList.h"
#include "Cafe/TitleList/TitleList.h"
#include "util/Fiber/Fiber.h"
#include "util/MemMapper/MemMapper.h"
#include "util/highresolutiontimer/HighResolutionTimer.h"

#include "diag/bootlog.h"
#include "memory/GuestMapper.h"
#include "storage/WritePolicy.h"
#include "sys/clock.h"

#include <chrono>
#include <cstring>
#include <thread>

#include <ps5platform/kernel.h>

extern uint64 _rdtscFrequency; // Cafe/HW/Espresso/PPCTimer.cpp
// The kernel's own clock_gettime (the title's name is wrapped by sys/clock.c: ps5/tools/link-title.sh).
extern "C" int __real_clock_gettime(clockid_t clock, struct timespec* now);

namespace
{
	unsigned s_checks, s_failed;

	void Check(bool ok, const char* what)
	{
		s_checks++;
		if (!ok)
			s_failed++;
		ps5::bootlog::Line("selftest: %s: %s", ok ? "ok" : "FAILED", what);
	}

	double Ms(std::chrono::steady_clock::time_point since)
	{
		return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - since).count();
	}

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

	// ---- memory ---------------------------------------------------------------------------------
	void Memory()
	{
		const uintptr_t guest = reinterpret_cast<uintptr_t>(memory_base);
		Check(memory_base && ps5::memory::IsCpuPlace(guest, 0x100000000ull),
			  "the 4 GiB of guest memory lie outside the GPU windows (memory_base)");
		ps5::bootlog::Line("selftest: guest memory at 0x%llx-0x%llx", (unsigned long long)guest,
						   (unsigned long long)(guest + 0x100000000ull));

		// The recompiler's instance data (its jump table), reserved as PPCRecompiler_init does.
		const size_t tableSize = sizeof(PPCRecompilerInstanceData_t);
		uint8* table = (uint8*)MemMapper::ReserveMemory(nullptr, tableSize, MemMapper::PAGE_PERMISSION::P_RW);
		Check(table && ps5::memory::IsCpuPlace((uintptr_t)table, tableSize), "the recompiler's jump table lies outside the GPU windows");
		if (table)
		{
			ps5::bootlog::Line("selftest: jump table %zu MiB at 0x%llx", tableSize >> 20, (unsigned long long)(uintptr_t)table);
			const auto t0 = std::chrono::steady_clock::now();
			bool ok = true;
			for (int block = 0; block < 16; block++)
			{
				uint8* at = table + block * 0x100000;
				ok = ok && MemMapper::AllocateMemory(at, 0x100000, MemMapper::PAGE_PERMISSION::P_RW, true) == at;
				if (ok)
					std::memset(at, 0xA5, 0x100000);
			}
			Check(ok, "16 MiB of the jump table committed and written");
			ps5::bootlog::Line("selftest: jump table blocks: 16 MiB in %.2f ms", Ms(t0));
			MemMapper::FreeReservation(table, tableSize);
		}

		// MEM1 and MEM2, as memory_mapForCurrentTitle and memory_unmapForCurrentTitle do.
		for (MMURange* range : {&mmuRange_MEM1, &mmuRange_MEM2})
		{
			const bool wasMapped = range->isMapped();
			if (wasMapped)
				range->unmapMem();
			auto t0 = std::chrono::steady_clock::now();
			range->mapMem();
			const double mapMs = Ms(t0);
			uint8* p = range->getPtr();
			const size_t size = range->getSize();
			bool zero = p[0] == 0 && p[size - 1] == 0;
			p[0] = 1;
			p[size - 1] = 2;
			char what[160];
			std::snprintf(what, sizeof(what), "%.*s (%u MiB at guest 0x%08x) committed in %.1f ms, zero, written at both ends",
						  (int)range->getName().size(), range->getName().data(), (unsigned)(size >> 20), range->getBase(), mapMs);
			Check(zero && p[0] == 1 && p[size - 1] == 2, what);
			t0 = std::chrono::steady_clock::now();
			range->unmapMem();
			ps5::bootlog::Line("selftest: %.*s given back in %.1f ms", (int)range->getName().size(), range->getName().data(), Ms(t0));
			if (wasMapped)
				range->mapMem();
		}

		// Executable memory, as BackendX64 asks for it.
		uint8* code = (uint8*)MemMapper::AllocateMemory(nullptr, 0x10000, MemMapper::PAGE_PERMISSION::P_RWX, false);
		int answer = 0;
		if (code)
		{
			const uint8 body[] = {0xB8, 42, 0, 0, 0, 0xC3}; // mov eax, 42; ret
			std::memcpy(code, body, sizeof(body));
			answer = reinterpret_cast<int (*)()>(code)();
			MemMapper::FreeMemory(code, 0x10000, false);
		}
		Check(answer == 42, "executable memory (ps5_exec_allocate) ran a function");
		ps5::memory::LogMap();
	}

	// ---- fibers ---------------------------------------------------------------------------------
	constexpr uint32_t kFiberMxcsr = 0x9f80 | 0x6000; // FTZ, round toward zero, no DAZ
	constexpr uint16_t kFiberCw = 0x0f7f;
	struct PingPong
	{
		Fiber* thread;
		long switches;
		long bad;
	};

	void PingPongEntry(void* param)
	{
		auto* pp = static_cast<PingPong*>(param);
		SetMxcsr(kFiberMxcsr);
		SetFpuCw(kFiberCw);
		for (;;)
		{
			Fiber::Switch(*pp->thread);
			if (GetMxcsr() != kFiberMxcsr || GetFpuCw() != kFiberCw)
				pp->bad++;
			pp->switches++;
		}
	}

	void Fibers()
	{
		// On a thread of its own, as a guest core's thread (PrepareCurrentThread once a thread).
		std::thread([] {
			const uint32_t threadMxcsr = GetMxcsr();
			const uint16_t threadCw = GetFpuCw();
			PingPong pp{};
			pp.thread = Fiber::PrepareCurrentThread(nullptr);
			Fiber* fiber = new Fiber(PingPongEntry, &pp, nullptr);
			long bad = 0;
			constexpr long kRounds = 500000; // a million switches
			const auto t0 = std::chrono::steady_clock::now();
			for (long i = 0; i < kRounds; i++)
			{
				Fiber::Switch(*fiber);
				if (GetMxcsr() != threadMxcsr || GetFpuCw() != threadCw)
					bad++;
			}
			const double ms = Ms(t0);
			delete fiber;
			ps5::bootlog::Line("selftest: fibers: %ld switches in %.1f ms (%.1f ns a switch); thread MXCSR 0x%04x, fiber 0x%04x",
							   2 * kRounds, ms, ms * 1e6 / (2 * kRounds), threadMxcsr, kFiberMxcsr);
			Check(pp.switches == kRounds - 1, "a million fiber switches");
			Check(bad == 0 && pp.bad == 0, "MXCSR and the x87 control word kept on both sides of every switch");
		}).join();
	}

	// ---- clocks ---------------------------------------------------------------------------------
	void Clocks()
	{
		const uint64_t reported = cemu_ps5_tsc_frequency();
		ps5::bootlog::Line("selftest: counter: %llu Hz reported (sceKernelGetTscFrequency), %llu Hz measured, PPCTimer %llu Hz",
						   (unsigned long long)reported, (unsigned long long)cemu_ps5_tsc_measured_frequency(),
						   (unsigned long long)_rdtscFrequency);
		Check(reported != 0, "the counter's rate is believable (100 MHz to 10 GHz)");
		Check(_rdtscFrequency == reported, "PPCTimer uses the reported rate");
		Check(HighResolutionTimer::getFrequency() == 1000000000ull, "HighResolutionTimer counts nanoseconds");

		// One second, three ways: the counter at its rate, HighResolutionTimer, the kernel's clock.
		struct timespec k0, k1;
		const uint64_t tsc0 = sceKernelReadTsc();
		const HRTick h0 = HighResolutionTimer::now().getTick();
		__real_clock_gettime(CLOCK_MONOTONIC, &k0);
		std::this_thread::sleep_for(std::chrono::seconds(1));
		const uint64_t tsc1 = sceKernelReadTsc();
		const HRTick h1 = HighResolutionTimer::now().getTick();
		__real_clock_gettime(CLOCK_MONOTONIC, &k1);
		const double kernelNs = (k1.tv_sec - k0.tv_sec) * 1e9 + (k1.tv_nsec - k0.tv_nsec);
		const double tscNs = reported ? (double)(tsc1 - tsc0) * 1e9 / (double)reported : 0;
		const double hrtNs = (double)(h1 - h0);
		const double tscPpm = (tscNs - kernelNs) / kernelNs * 1e6, hrtPpm = (hrtNs - kernelNs) / kernelNs * 1e6;
		ps5::bootlog::Line("selftest: a second: kernel %.0f ns, counter %.0f ns (%+.0f ppm), HighResolutionTimer %.0f ns (%+.0f ppm)",
						   kernelNs, tscNs, tscPpm, hrtNs, hrtPpm);
		Check(tscPpm > -2000 && tscPpm < 2000, "the counter at its reported rate keeps the kernel's time within 2000 ppm");
		Check(hrtPpm > -2000 && hrtPpm < 2000, "HighResolutionTimer keeps the kernel's time within 2000 ppm");
		char line[256];
		cemu_ps5_clock_line(line, sizeof(line));
		ps5::bootlog::Line("selftest: %s", line);
		uint64_t threadCpuNs = 0;
		cemu_ps5_clock_probe_line(line, sizeof(line), 10000, &threadCpuNs);
		ps5::bootlog::Line("selftest: %s", line);
	}

	// ---- storage --------------------------------------------------------------------------------
	void SaveCounter(CafeSaveListCallbackEvent* event, void* ctx)
	{
		if (event->eventType == CafeSaveListCallbackEvent::TYPE::SAVE_DISCOVERED)
			++*static_cast<unsigned*>(ctx);
	}

	void Storage()
	{
		CafeTitleList::WaitForMandatoryScan();
		const auto t0 = std::chrono::steady_clock::now();
		while (CafeTitleList::IsScanning() && Ms(t0) < 60000)
			std::this_thread::sleep_for(std::chrono::milliseconds(20));
		const auto titles = CafeTitleList::GetAllTitleIds();
		ps5::bootlog::Line("selftest: title list: %zu titles (games/ and mlc01 scanned%s)", titles.size(),
						   CafeTitleList::IsScanning() ? ", STILL SCANNING after 60 s" : "");
		Check(!CafeTitleList::IsScanning(), "the title list scan finished");
		unsigned saves = 0;
		const uint64 id = CafeSaveList::RegisterCallback(SaveCounter, &saves);
		CafeSaveList::UnregisterCallback(id);
		ps5::bootlog::Line("selftest: save list: %u saves", saves);
		ps5::storage::LogTotals("so far");
	}
}

namespace ps5::diag
{
	unsigned RunPlatformSelfTest()
	{
		s_checks = s_failed = 0;
		ps5::bootlog::Line("selftest: begin (platform)");
		Memory();
		Fibers();
		Clocks();
		Storage();
		ps5::bootlog::Line("selftest: end (%u checks, %u failed)", s_checks, s_failed);
		return s_failed;
	}
}
