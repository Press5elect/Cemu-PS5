#include "Cafe/OS/common/OSCommon.h"
#include "coreinit_Scheduler.h"

#if defined(__PROSPERO__) && !defined(CEMU_DEBUG_ASSERT)
// PS5: the count is read by debug asserts alone, and a thread_local is a call into the runtime on the console
static struct
{
	void operator++(int) {}
	void operator--(int) {}
	operator sint32() const { return 0; }
} s_schedulerLockCount;
#else
thread_local sint32 s_schedulerLockCount = 0;
#endif

#if BOOST_OS_WINDOWS
#include <synchapi.h>
CRITICAL_SECTION s_csSchedulerLock;
#else
#include <pthread.h>
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
alignas(128) pthread_mutex_t s_ptmSchedulerLock; // PS5: apart from what the cores only read
#else
pthread_mutex_t s_ptmSchedulerLock;
#endif
#endif

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: the console's mutex goes to sleep in the kernel as soon as it is found taken, and its holder then has
// to wake it: two system calls for a lock that is held for well under a microsecond and that all three cores
// take at every thread switch (10% of the busiest core's time in the profile of 2026-12-24). So a thread
// that finds it taken first watches s_ps5SchedulerHeld, which only reads, and takes the lock as it comes free.
alignas(128) static std::atomic<bool> s_ps5SchedulerHeld{false};

static void __OSPS5LockSchedulerSlow()
{
	constexpr uint32 kLooksPerClock = 16;
	const uint64 start = PPCTimer_getRawTsc();
	const uint64 budget = PPCTimer_microsecondsToTsc(10);
	do
	{
		for (uint32 i = 0; i < kLooksPerClock; i++)
		{
			if (!s_ps5SchedulerHeld.load(std::memory_order_relaxed) && pthread_mutex_trylock(&s_ptmSchedulerLock) == 0)
				return;
			_mm_pause();
		}
	}
	while (PPCTimer_getRawTsc() - start < budget);
	pthread_mutex_lock(&s_ptmSchedulerLock); // the holder is not running: asleep until it is done
}
#endif

void __OSLockScheduler(void* obj)
{
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	if (pthread_mutex_trylock(&s_ptmSchedulerLock) != 0)
		__OSPS5LockSchedulerSlow();
	s_ps5SchedulerHeld.store(true, std::memory_order_relaxed);
#elif BOOST_OS_WINDOWS
	EnterCriticalSection(&s_csSchedulerLock);
#else
	pthread_mutex_lock(&s_ptmSchedulerLock);
#endif
	s_schedulerLockCount++;
	cemu_assert_debug(s_schedulerLockCount <= 1); // >= 2 should not happen. Scheduler lock does not allow recursion
}

bool __OSHasSchedulerLock()
{
	return s_schedulerLockCount > 0;
}

bool __OSTryLockScheduler(void* obj)
{
	bool r;
#if BOOST_OS_WINDOWS
	r = TryEnterCriticalSection(&s_csSchedulerLock);
#else
	r = pthread_mutex_trylock(&s_ptmSchedulerLock) == 0;
#endif
	if (r)
	{
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		s_ps5SchedulerHeld.store(true, std::memory_order_relaxed);
#endif
		s_schedulerLockCount++;
		return true;
	}
	return false;
}

void __OSUnlockScheduler(void* obj)
{
	s_schedulerLockCount--;
	cemu_assert_debug(s_schedulerLockCount >= 0);
#if BOOST_OS_WINDOWS
	LeaveCriticalSection(&s_csSchedulerLock);
#else
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	s_ps5SchedulerHeld.store(false, std::memory_order_relaxed);
#endif
	pthread_mutex_unlock(&s_ptmSchedulerLock);
#endif
}

namespace coreinit
{
	uint32 OSIsInterruptEnabled()
	{
		PPCInterpreter_t* hCPU = PPCInterpreter_getCurrentInstance();
		if (hCPU == nullptr)
			return 0;

		return hCPU->coreInterruptMask;
	}

	// disables interrupts and scheduling
	uint32 OSDisableInterrupts()
	{
		PPCInterpreter_t* hCPU = PPCInterpreter_getCurrentInstance();
		if (hCPU == nullptr)
			return 0;
		uint32 prevInterruptMask = hCPU->coreInterruptMask;
		if (hCPU->coreInterruptMask != 0)
		{
			// we have no efficient method to turn off scheduling completely, so instead we just increase the remaining cycles
			if (hCPU->remainingCycles >= 0x40000000)
				cemuLog_log(LogType::Force, "OSDisableInterrupts(): Warning - Interrupts already disabled but the mask was still set? remCycles {:08x} LR {:08x}", hCPU->remainingCycles, hCPU->spr.LR);
			hCPU->remainingCycles += 0x40000000;
		}
		hCPU->coreInterruptMask = 0;
		return prevInterruptMask;
	}

	uint32 OSRestoreInterrupts(uint32 interruptMask)
	{
		PPCInterpreter_t* hCPU = PPCInterpreter_getCurrentInstance();
		if (hCPU == nullptr)
			return 0;
		uint32 prevInterruptMask = hCPU->coreInterruptMask;
		if (hCPU->coreInterruptMask == 0 && interruptMask != 0)
		{
			hCPU->remainingCycles -= 0x40000000;
		}
		hCPU->coreInterruptMask = interruptMask;
		return prevInterruptMask;
	}

	uint32 OSEnableInterrupts()
	{
		PPCInterpreter_t* hCPU = PPCInterpreter_getCurrentInstance();
		uint32 prevInterruptMask = hCPU->coreInterruptMask;
		OSRestoreInterrupts(1);
		return prevInterruptMask;
	}

	void InitializeSchedulerLock()
	{
#if BOOST_OS_WINDOWS
		InitializeCriticalSection(&s_csSchedulerLock);
#else
		pthread_mutexattr_t ma;
		pthread_mutexattr_init(&ma);
		pthread_mutexattr_settype(&ma, PTHREAD_MUTEX_RECURSIVE);
		pthread_mutex_init(&s_ptmSchedulerLock, &ma);
#endif
		cafeExportRegister("coreinit", __OSLockScheduler, LogType::Placeholder);
		cafeExportRegister("coreinit", __OSUnlockScheduler, LogType::Placeholder);

		cafeExportRegister("coreinit", OSDisableInterrupts, LogType::CoreinitThread);
		cafeExportRegister("coreinit", OSEnableInterrupts, LogType::CoreinitThread);
		cafeExportRegister("coreinit", OSRestoreInterrupts, LogType::CoreinitThread);
	}
};
