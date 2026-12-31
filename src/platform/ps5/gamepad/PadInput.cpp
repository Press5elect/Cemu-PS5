// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the GamePad's input packet and calibration. See PadInput.h.
#include "gamepad/PadInput.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace ps5::gamepad
{
	namespace
	{
		int U16(const uint8_t* p) { return p[0] | p[1] << 8; }
		int S16(const uint8_t* p) { return static_cast<int16_t>(U16(p)); }
		int S24(const uint8_t* p) { return ((p[0] | p[1] << 8 | p[2] << 16) ^ 0x800000) - 0x800000; }

		// A record ends in its CRC-16 (CCITT, from the low bit).
		bool Sound(const uint8_t* record, size_t size)
		{
			uint32_t crc = 0xffff;
			for (size_t i = 0; i < size - 2; ++i)
			{
				crc ^= record[i];
				for (int bit = 0; bit < 8; ++bit)
					crc = crc >> 1 ^ (crc & 1 ? 0x8408 : 0);
			}
			return crc == static_cast<uint32_t>(U16(record + size - 2));
		}
		// Within a factor of 4 of what is usual.
		bool Likely(float value, float usual) { return std::isfinite(value) && std::abs(value) > usual / 4 && std::abs(value) < usual * 4; }

		float Stick(const uint8_t* p)
		{
			// 900 to 3200, 2050 in the middle; the first tenth is nothing, and what is left goes up to 1 again
			const float value = (static_cast<float>(U16(p)) - 2050) / 1150;
			const float size = std::min(std::abs(value), 1.0f);
			return size <= 0.1f ? 0 : std::copysign((size - 0.1f) / 0.9f, value);
		}
	}

	Calibration ReadCalibration(std::span<const uint8_t> memory)
	{
		Calibration found;
		if (memory.size() != kCalibrationSize)
			return found;
		const Calibration usual;
		// the first place whose record is sound: the newest, then the factory's
		for (const size_t at : {0x213, 0x11e, 0x19e})
		{
			const uint8_t* record = memory.data() + at;
			if (!Sound(record, 14))
				continue;
			std::array<float, 3> counts;
			for (size_t i = 0; i < 3; ++i)
				counts[i] = static_cast<float>(S16(record + 6 + 2 * i) - S16(record + 2 * i));
			if (!std::all_of(counts.begin(), counts.end(), [&](float c) { return Likely(c, usual.countsForG[0]); }))
				continue;
			found.countsForG = counts;
			found.found |= 1;
			break;
		}
		for (const size_t at : {0x12c, 0x1ac})
		{
			const uint8_t* record = memory.data() + at;
			if (!Sound(record, 21))
				continue;
			std::array<float, 3> offset, degrees;
			for (size_t i = 0; i < 3; ++i)
			{
				offset[i] = static_cast<float>(S24(record + 3 * i));
				degrees[i] = 6.0f * static_cast<float>(record[18]) / static_cast<float>(S24(record + 9 + 3 * i));
			}
			if (!std::all_of(degrees.begin(), degrees.end(), [&](float d) { return Likely(d, usual.degreesForCount[0]); }))
				continue;
			found.turnOffset = offset;
			found.degreesForCount = degrees;
			found.found |= 2;
			break;
		}
		for (const size_t at : {0x244, 0x153, 0x1d3})
		{
			const uint8_t* record = memory.data() + at;
			if (!Sound(record, 18))
				continue;
			std::array<uint16_t, 4> shown, read;
			for (size_t i = 0; i < 4; ++i)
			{
				shown[i] = static_cast<uint16_t>(U16(record + 2 * i));
				read[i] = static_cast<uint16_t>(U16(record + 8 + 2 * i));
			}
			// the two places must be apart, on the screen and in what is read there
			if (shown[2] > 854 || shown[3] > 480 || shown[2] < shown[0] + 200 || shown[3] < shown[1] + 100 || std::abs(read[2] - read[0]) < 500 || std::abs(read[3] - read[1]) < 500)
				continue;
			found.touchShown = shown;
			found.touchRead = read;
			found.found |= 4;
			break;
		}
		return found;
	}

	bool ReadInput(std::span<const uint8_t> packet, const Calibration& calibration, Input& input)
	{
		if (packet.size() != kInputSize)
			return false;
		const uint8_t* p = packet.data();
		input = {};
		input.buttons = static_cast<uint32_t>(p[80] & 0xe0) << 16 | static_cast<uint32_t>(p[2]) << 8 | p[3];
		input.leftX = Stick(p + 6);
		input.leftY = Stick(p + 8);
		input.rightX = Stick(p + 10);
		input.rightY = Stick(p + 12);
		input.battery = p[5];
		input.volume = p[14];

		// ten readings of the same moment, 12 bits each; the bits above the first four values are the pressure
		input.touched = ((p[37] | p[39] | p[41] | p[43]) & 0x70) != 0;
		if (input.touched)
		{
			std::array<float, 2> sum{};
			for (size_t i = 0; i < 20; ++i)
				sum[i & 1] += static_cast<float>(U16(p + 36 + 2 * i) & 0xfff);
			for (size_t i = 0; i < 2; ++i)
			{
				const float r0 = calibration.touchRead[i], r1 = calibration.touchRead[i + 2], s0 = calibration.touchShown[i], s1 = calibration.touchShown[i + 2];
				const float place = (sum[i] / 10 - r0) / (r1 - r0) * (s1 - s0) + s0;
				(i ? input.touchY : input.touchX) = std::clamp(place / (i ? 479.0f : 853.0f), 0.0f, 1.0f);
			}
		}

		// The order z, x, y, and that x and y of the acceleration come with the other sign, are vanilla-wiiu's and Barista's
		// findings on real GamePads; that the rotation keeps its signs too.
		for (size_t axis = 0; axis < 3; ++axis)
		{
			const size_t from = (axis + 1) % 3;
			const float pull = static_cast<float>(S16(p + 15 + 2 * from)) / calibration.countsForG[from];
			input.acceleration[axis] = axis == 2 ? pull : -pull;
			input.rotation[axis] = (static_cast<float>(S24(p + 21 + 3 * from)) + calibration.turnOffset[from]) * calibration.degreesForCount[from];
		}
		return true;
	}
}
