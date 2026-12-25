// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the floating-point state a guest core runs with. See fp_env.h.

#include "cpu/fp_env.h"

#include "diag/bootlog.h"

#include <atomic>

namespace
{
	constexpr uint32_t kFlushToZero = 0x8000;
	constexpr uint32_t kDenormalsAreZero = 0x0040;
	std::atomic<bool> s_daz{false};
	std::atomic<unsigned> s_logged{0};
}

namespace ps5::cpu
{
	void SetDenormalsAreZero(bool enabled)
	{
		s_daz.store(enabled);
	}

	bool DenormalsAreZero()
	{
		return s_daz.load();
	}

	uint32_t GuestMxcsr(uint32_t mxcsr)
	{
		return s_daz.load() ? (mxcsr | kFlushToZero | kDenormalsAreZero) : ((mxcsr | kFlushToZero) & ~kDenormalsAreZero);
	}

	uint32_t GuestCoreMxcsr(uint32_t mxcsr)
	{
		const uint32_t result = GuestMxcsr(mxcsr);
		// The first few guest core threads say what they run with.
		if (s_logged.fetch_add(1) < 4)
			ps5::bootlog::Line("cpu: a guest core thread starts with MXCSR 0x%04x (was 0x%04x; denormals are zero: %s)",
							   result, mxcsr, s_daz.load() ? "yes, Debug setting" : "no, as on the PC");
		return result;
	}
}

// coreinit_Thread.cpp (PS5: ConfigureHostFloatingPointEnvironment)
uint32_t CemuPS5_GuestCoreMxcsr(uint32_t mxcsr)
{
	return ps5::cpu::GuestCoreMxcsr(mxcsr);
}
