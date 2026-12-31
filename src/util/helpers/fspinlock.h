#pragma once

// minimal but efficient non-recursive spinlock implementation

#include <atomic>
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
#include <ctime>
#endif

class FSpinlock
{
public:
	bool is_locked() const
	{
		return m_lockBool.load(std::memory_order_relaxed);
	}

	// implement BasicLockable and Lockable
	void lock() const
	{
		while (true)
		{
			if (!m_lockBool.exchange(true, std::memory_order_acquire))
				break;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			// PS5: the console gives a processor to the better priority strictly. Whoever holds this lock may wait for a thread of
			// a lower one (the heap's locks), which never gets a processor while others wait here without ever sleeping.
			for (int spins = 0; m_lockBool.load(std::memory_order_relaxed);)
			{
				_mm_pause();
				if (++spins < 1000)
					continue;
				const timespec pause{0, 50'000};
				nanosleep(&pause, nullptr);
			}
#else
			while (m_lockBool.load(std::memory_order_relaxed)) 
                _mm_pause();
#endif
		}
	}

	bool try_lock() const
	{
		return !m_lockBool.exchange(true, std::memory_order_acquire);
	}

	void unlock() const
	{
		m_lockBool.store(false, std::memory_order_release);
	}

private:
	
	mutable std::atomic<bool> m_lockBool = false;
};
