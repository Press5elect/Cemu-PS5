// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - where Cemu's PS5 pad controller (input/api/PS5Pad) gets its pads from: the console's pad
// hub (ui/PadHubPS5.h) on the console, a stand-in in the host test. Any thread may call it.
#pragma once

#include "PadMath.h"

#include <cstdint>

namespace ps5::input
{
	struct MotionSample
	{
		uint64_t timestampUs = 0;
		SdlMotion motion{};
	};

	class IPadSource
	{
	public:
		virtual ~IPadSource() = default;
		static constexpr int kSlots = 4;
		// The newest frame of a slot (player n is slot n - 1); false when no pad is there.
		virtual bool Frame(int slot, PadFrame& out) = 0;
		// The motion samples since the last call, oldest first; returns how many were written.
		virtual int TakeMotion(int slot, MotionSample* out, int capacity) = 0;
		// The motors, 0..255 each (large, small).
		virtual void SetRumble(int slot, uint8_t large, uint8_t small) = 0;
		// The touch pad's size (scePadGetControllerInformation).
		virtual TouchConfig Touch(int slot) const = 0;
	};

	IPadSource* PadSource();
	void SetPadSource(IPadSource* source);
}
