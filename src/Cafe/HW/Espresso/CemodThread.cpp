// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// PS5: which .cemod mod's code a guest thread is in. See CemodThread.h.
#include "Common/precompiled.h"

#include "Cafe/HW/Espresso/CemodThread.h"
#include "Cafe/HW/Espresso/PPCState.h"
#include "Cafe/OS/libs/coreinit/coreinit_Thread.h"

namespace
{
	thread_local CemodThreadState s_state;
}

TLS_WORKAROUND_NOINLINE CemodThreadState& CemodThread_Current()
{
	__asm__ volatile(""); // a guest thread can go on on another host thread: the address is never taken as known
	return s_state;
}

bool CemodThread_Yield()
{
	if (!PPCInterpreter_getCurrentInstance() || !coreinit::OSIsSchedulerActive())
		return false;
	coreinit::OSYieldThread();
	return true;
}
