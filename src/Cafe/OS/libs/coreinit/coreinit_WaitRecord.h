// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - what a guest thread that waits inside a library call still has to do, for save states
// (ps5/docs/research/08-save-states.md).
//
// A guest thread that gives up its core inside a library call leaves the rest of that call on its fiber's
// stack, which no state can hold. The call's arguments are still in the thread's registers, and its
// instruction pointer still stands at the call. So the call says here, for as long as it waits, how it is
// finished without that stack. A thread that waits with no record is inside native code nobody described:
// no state is made until it has left it.
#pragma once

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)

#include "Cafe/HW/Espresso/PPCState.h"

namespace coreinit
{
	class OSHostAlarm;
}

struct PS5WaitRecord
{
	enum class Kind : uint8
	{
		Guest,		   // between two instructions of the guest: the registers are everything
		Again,		   // woken up, the call is made again from its start
		AgainSignaled, // the same, but the event (sync) it was woken for must be seen again
		Done,		   // woken up, the call returns: result, if it has one
		Sleep,		   // as Done, and a host alarm wakes it (sync: its thread queue)
		EventTimeout,  // OSWaitEventWithTimeout: a host alarm ends the wait, and the result says whether it did (sync: the event's queue)
		RelockMutex,   // woken up, the mutex (sync) is taken again with its old lock count, then the call returns
		RelockFastMutex,
	};

	Kind kind = Kind::Guest;
	bool hasResult = false;
	uint32 result = 0;
	const char* functions = nullptr; // the exports this is right for ("OSWakeupThread|OSSignalCond"); called from inside another one it is not
	void (*callable)(PPCInterpreter_t*) = nullptr; // or the thread's own native function
	uint32 r1 = 0;					 // the caller's stack pointer, when the call took stack for itself; 0: unchanged
	sint32 lockCount = 0;
	void* sync = nullptr;			 // guest memory
	coreinit::OSHostAlarm* alarm = nullptr;
	const std::atomic_bool* timedOut = nullptr;
};

// Sets the record while in scope. An outer call's record stays: it speaks for the whole call.
class PS5WaitScope
{
  public:
	explicit PS5WaitScope(const PS5WaitRecord& record) : m_hCPU(PPCInterpreter_getCurrentInstance())
	{
		if (m_hCPU && !m_hCPU->ps5Wait)
			m_hCPU->ps5Wait = &record;
		else
			m_hCPU = nullptr;
	}
	~PS5WaitScope()
	{
		if (m_hCPU)
			m_hCPU->ps5Wait = nullptr;
	}
	PS5WaitScope(const PS5WaitScope&) = delete;
	PS5WaitScope& operator=(const PS5WaitScope&) = delete;

  private:
	PPCInterpreter_t* m_hCPU;
};

#define PS5_WAIT(...)                            \
	const PS5WaitRecord ps5WaitRecord{__VA_ARGS__}; \
	const PS5WaitScope ps5WaitScope(ps5WaitRecord)

#else
#define PS5_WAIT(...)
#endif
