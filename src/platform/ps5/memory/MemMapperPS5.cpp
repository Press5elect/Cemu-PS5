// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Cemu's MemMapper (util/MemMapper/MemMapper.h) on GuestMapper (memory/GuestMapper.h).
//
//   ReserveMemory                   a reservation outside the GPU windows (the 4 GiB of guest memory,
//                                   the recompiler's 512 MiB jump table), logged with its place
//   AllocateMemory from a reservation   committed 16 KiB pages (direct memory in 64 KiB units)
//   AllocateMemory with P_EXECUTE   ps5_exec_allocate near the title's code (BackendX64's code)
//   AllocateMemory otherwise        a reservation of its own, committed
//   FreeMemory from a reservation   decommitted: no access (blocks of 2 MiB stay mapped), zero at the next commit
//   FreeMemory otherwise / FreeReservation   given back
// Decommitted pages come back zero, as Windows' MEM_DECOMMIT gives them; Unix's MemMapper only takes
// their access away. Cemu commits before it reads, on both.

#include "util/MemMapper/MemMapper.h"

#include "diag/bootlog.h"
#include "memory/GuestMapper.h"

#include <cstdarg>
#include <cstdio>

namespace MemMapper
{
	namespace
	{
		void Log(const char* format, ...)
		{
			char text[512];
			va_list args;
			va_start(args, format);
			std::vsnprintf(text, sizeof(text), format, args);
			va_end(args);
			ps5::bootlog::Line("%s", text);
		}

		int Protection(PAGE_PERMISSION permission)
		{
			int p = 0;
			if (HAS_FLAG(permission, PAGE_PERMISSION::P_READ))
				p |= ps5::memory::kRead;
			if (HAS_FLAG(permission, PAGE_PERMISSION::P_WRITE))
				p |= ps5::memory::kWrite;
			if (HAS_FLAG(permission, PAGE_PERMISSION::P_EXECUTE))
				p |= ps5::memory::kExec;
			return p;
		}

		bool s_logSet = [] {
			ps5::memory::SetLog(Log);
			return true;
		}();
	}

	// Kernel pages are 16 KiB (ps5platform/kernel.h PS5_KERNEL_PAGE_SIZE).
	size_t GetPageSize()
	{
		return ps5::memory::kPage;
	}

	void* ReserveMemory(void* baseAddr, size_t size, PAGE_PERMISSION)
	{
		return ps5::memory::Reserve(baseAddr, size);
	}

	void FreeReservation(void* baseAddr, size_t size)
	{
		ps5::memory::Release(baseAddr, size);
	}

	void* AllocateMemory(void* baseAddr, size_t size, PAGE_PERMISSION permissionFlags, bool fromReservation)
	{
		const int protection = Protection(permissionFlags);
		if (!fromReservation)
			return ps5::memory::AllocateStandalone(size, protection);
		return ps5::memory::Commit(baseAddr, size, protection) ? baseAddr : nullptr;
	}

	void FreeMemory(void* baseAddr, size_t size, bool fromReservation)
	{
		if (fromReservation)
			ps5::memory::Decommit(baseAddr, size);
		else
			ps5::memory::FreeStandalone(baseAddr, size);
	}
}
