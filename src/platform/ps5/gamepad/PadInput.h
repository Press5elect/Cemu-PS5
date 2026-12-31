// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - what a Wii U GamePad says of itself 180 times a second, and its own calibration for it. The packet's and the
// calibration's layouts are libdrc's documentation's (Mema Hacking).
#pragma once

#include "gamepad/Session.h"

namespace ps5::gamepad
{
	// Input::buttons
	namespace button
	{
		constexpr uint32_t Sync = 0x1, Home = 0x2, Minus = 0x4, Plus = 0x8, R = 0x10, L = 0x20, ZR = 0x40, ZL = 0x80;
		constexpr uint32_t Down = 0x100, Up = 0x200, Right = 0x400, Left = 0x800, Y = 0x1000, X = 0x2000, B = 0x4000, A = 0x8000;
		constexpr uint32_t Tv = 0x200000, StickR = 0x400000, StickL = 0x800000;
	}

	constexpr size_t kInputSize = 128, kCalibrationSize = 0x300;

	// In the packet's order of axes, which is z, x, y of Input's. The numbers at the start are a usual GamePad's.
	struct Calibration
	{
		std::array<float, 3> countsForG{7845.32f, 7845.32f, 7845.32f}; // 800 for each m/s²
		std::array<float, 3> turnOffset{};
		std::array<float, 3> degreesForCount{1200.0f / 154000, 1200.0f / 154000, 1200.0f / 154000};
		std::array<uint16_t, 4> touchShown{20, 20, 834, 460}; // two places on the screen, x y x y
		std::array<uint16_t, 4> touchRead{195, 3818, 3877, 373};
		int found = 0; // bit 0 acceleration, 1 rotation, 2 touch: from the GamePad itself
	};
	// The GamePad's own memory of 0x300 bytes. A record whose checksum is wrong or that makes no sense is passed over.
	Calibration ReadCalibration(std::span<const uint8_t> memory);

	// False when it is not such a packet.
	bool ReadInput(std::span<const uint8_t> packet, const Calibration& calibration, Input& input);
}
