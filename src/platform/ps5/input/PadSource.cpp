// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the pad source Cemu's PS5 pad controller reads. See PadSource.h.

#include "PadSource.h"

#include <atomic>

namespace ps5::input
{
	namespace
	{
		std::atomic<IPadSource*> s_source{nullptr};
	}

	IPadSource* PadSource()
	{
		return s_source.load(std::memory_order::acquire);
	}

	void SetPadSource(IPadSource* source)
	{
		s_source.store(source, std::memory_order::release);
	}
}
