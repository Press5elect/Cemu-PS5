// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Cemu's Fiber (util/Fiber/Fiber.h) on the PS5: the stacks, and which fiber a thread runs. The switch is
// FiberContext's.
//
// A stack is a reservation of its own (memory/GuestMapper.h, outside the GPU's windows): 2 MiB of committed memory above
// 64 KiB without access, so a guest thread that runs off its stack faults right there, and the crash report is written
// from the thread's signal stack (diag/crash). A game makes and ends threads all the time, under the scheduler's lock:
// the last few stacks given back stay committed for the next fibers, which then cost no call to the system and no new
// address space.

#include "util/Fiber/Fiber.h"

#include "diag/bootlog.h"
#include "diag/crash.h"
#include "fiber/FiberContext.h"
#include "memory/GuestMapper.h"

#include <array>
#include <atomic>
#include <cstdlib>
#include <mutex>

namespace
{
	using ps5::fiber::SavedContext;

	class StackStore
	{
	public:
		static constexpr size_t kGuard = ps5::memory::kUnit;
		static constexpr size_t kUsable = size_t{2} << 20;
		static constexpr size_t kWhole = kGuard + kUsable;

		// The reservation's start; the stack is its last kUsable bytes. Null when there is no memory.
		void* Get()
		{
			if (std::lock_guard lock(m_mutex); m_kept != 0)
				return m_stacks[--m_kept];
			auto* const start = static_cast<std::byte*>(ps5::memory::Reserve(nullptr, kWhole, false));
			if (!start)
				return nullptr;
			if (ps5::memory::Commit(start + kGuard, kUsable, ps5::memory::kRead | ps5::memory::kWrite))
				return start;
			ps5::memory::Release(start, kWhole);
			return nullptr;
		}

		void Put(void* start)
		{
			{
				std::lock_guard lock(m_mutex);
				if (m_kept < m_stacks.size())
				{
					m_stacks[m_kept++] = start;
					return;
				}
			}
			ps5::memory::Release(start, kWhole);
		}

		unsigned Kept()
		{
			std::lock_guard lock(m_mutex);
			return static_cast<unsigned>(m_kept);
		}

	private:
		std::mutex m_mutex;
		std::array<void*, 8> m_stacks{};
		size_t m_kept = 0;
	};

	StackStore s_stacks;
	std::atomic<unsigned> s_inUse{0};
	thread_local Fiber* t_running = nullptr;

	SavedContext* ContextOf(void* implData)
	{
		return static_cast<SavedContext*>(implData);
	}
}

unsigned ps5::fiber::PooledStacks()
{
	return s_stacks.Kept();
}

Fiber::Fiber(void (*FiberEntryPoint)(void* userParam), void* userParam, void* privateData)
	: m_privateData(privateData), m_stackPtr(s_stacks.Get())
{
	if (!m_stackPtr)
	{
		ps5::bootlog::Line("FATAL: fiber: no memory for a 2 MiB stack (%u live)", s_inUse.load());
		ps5::bootlog::WriteOut("no memory for a fiber's stack");
		std::abort();
	}
	++s_inUse;
	m_implData = new SavedContext(ps5::fiber::NewContext(static_cast<std::byte*>(m_stackPtr) + StackStore::kWhole, FiberEntryPoint, userParam));
}

// A thread as a fiber: it has its stack, and its context is saved when it first switches away.
Fiber::Fiber(void* privateData) : m_implData(new SavedContext), m_privateData(privateData)
{
}

Fiber::~Fiber()
{
	delete ContextOf(m_implData);
	if (!m_stackPtr)
		return;
	s_stacks.Put(m_stackPtr);
	--s_inUse;
}

Fiber* Fiber::PrepareCurrentThread(void* privateData)
{
	ps5::crash::UseSignalStack();
	return t_running = new Fiber(privateData);
}

// The fences keep the compiler from moving memory accesses over the switch. The processor needs none: a fiber that goes
// on on another core's thread was handed over under the scheduler's lock.
void Fiber::Switch(Fiber& targetFiber)
{
	SavedContext* const leaving = ContextOf(t_running->m_implData);
	t_running = &targetFiber;
	std::atomic_signal_fence(std::memory_order_seq_cst);
	CemuPS5_FiberSwitch(leaving, ContextOf(targetFiber.m_implData));
	std::atomic_signal_fence(std::memory_order_seq_cst);
}

void* Fiber::GetFiberPrivateData()
{
	return t_running->m_privateData;
}
