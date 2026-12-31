// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a few threads that help one thread with work it would otherwise do alone while a picture waits for it.
// They run where the title's other threads do (ThreadLayout.h), and sleep in between. One caller at a time.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <mutex>
#include <thread>

#include "util/helpers/helpers.h" // SetThreadName

namespace ps5::cpu
{
	class Helpers
	{
	public:
		// The threads are never ended: they hold nothing, and the title closes with them asleep.
		static Helpers& Get()
		{
			static Helpers* helpers = new Helpers;
			return *helpers;
		}

		// work(0) to work(count - 1), each once, in any order and at the same time. The helpers begin; the caller
		// may do something else first, and must call Finish. `work` is kept until then.
		void Begin(size_t count, std::function<void(size_t)> work)
		{
			{
				std::lock_guard lock(m_mutex);
				m_work = std::move(work);
				m_count = count;
				m_next.store(0, std::memory_order_relaxed);
				m_open = true;
				++m_turn;
			}
			m_begin.notify_all();
		}

		// The caller takes part; everything is done when this returns.
		void Finish()
		{
			Run();
			std::unique_lock lock(m_mutex);
			m_open = false; // a helper that wakes up only now finds nothing
			m_end.wait(lock, [&] { return m_busy == 0; });
			m_work = nullptr;
		}

	private:
		static constexpr int kThreads = 3;

		Helpers()
		{
			for (int i = 0; i < kThreads; ++i)
				std::thread([this] { Help(); }).detach();
		}

		void Run()
		{
			for (size_t i; (i = m_next.fetch_add(1, std::memory_order_relaxed)) < m_count;)
				m_work(i);
		}

		void Help()
		{
			SetThreadName("Helper"); // which also places it
			std::unique_lock lock(m_mutex);
			for (uint64_t seen = 0;;)
			{
				m_begin.wait(lock, [&] { return m_open && m_turn != seen; });
				seen = m_turn;
				++m_busy;
				lock.unlock();
				Run();
				lock.lock();
				if (--m_busy == 0)
					m_end.notify_one();
			}
		}

		std::mutex m_mutex;
		std::condition_variable m_begin, m_end;
		std::function<void(size_t)> m_work;
		size_t m_count = 0;
		uint64_t m_turn = 0;
		int m_busy = 0;
		bool m_open = false;
		alignas(128) std::atomic<size_t> m_next{0};
	};
}
