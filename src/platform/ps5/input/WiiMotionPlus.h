// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a real Wii Remote's MotionPlus: its six bytes, its calibration, and a Nunchuck's bytes as they come through
// it. Cemu detects a MotionPlus and does not read it; WiimoteControllerProvider.cpp uses this for the turning speed.
//
// The layouts and registers are WiiBrew's (Wiimote/Extension Controllers/Wii Motion Plus); which way each number turns,
// in the axes SDL gives a gamepad's gyro, is as SDL reads one (SDL_hidapi_wii.c, HandleMotionPlusData; the fact, no code).
#pragma once

#include <array>
#include <cstdint>

namespace ps5::input::motionplus
{
	enum class Phase : uint8_t
	{
		Off,		 // not turned on: it is not wanted, or not asked for yet
		Asked,		 // whether there is one
		Calibration, // its calibration was asked for
		Starting,	 // turned on, and asked what it is now
		On,
		None,		 // there is none; asked again some seconds later
	};

	// Raw values (16 bits, the 14 reported ones shifted up by two) at rest and at a known speed, for each of yaw, roll, pitch.
	struct Scale
	{
		std::array<uint16_t, 3> zero;
		std::array<uint16_t, 3> scale;
		uint16_t degrees; // a second, at `scale`
	};
	struct Calibration
	{
		// Without a calibration of its own: WiiBrew's typical figures (8063 at rest; 8192 / 595 a degree when slow, 440 / 2000 of
		// that when fast), at 270 and 1080 degrees a second.
		Scale fast{{8063 * 4, 8063 * 4, 8063 * 4}, {8063 * 4 + 13084, 8063 * 4 + 13084, 8063 * 4 + 13084}, 1080};
		Scale slow{{8063 * 4, 8063 * 4, 8063 * 4}, {8063 * 4 + 14870, 8063 * 4 + 14870, 8063 * 4 + 14870}, 270};
	};

	// 16 bytes from register 0xA60020 (fast) or 0xA60030 (slow). False: not a calibration, `out` is as it was.
	inline bool ReadScale(const uint8_t* d, Scale& out)
	{
		const auto word = [&](int at) { return static_cast<uint16_t>(d[at] << 8 | d[at + 1]); };
		Scale s{};
		for (int i = 0; i < 3; ++i)
		{
			s.zero[i] = word(i * 2);
			s.scale[i] = word(6 + i * 2);
			const int span = s.scale[i] - s.zero[i];
			if (s.zero[i] == 0 || s.zero[i] == 0xFFFF || (span > -2000 && span < 2000))
				return false;
		}
		s.degrees = static_cast<uint16_t>(d[12] * 6);
		if (s.degrees == 0)
			return false;
		out = s;
		return true;
	}

	struct Reading
	{
		bool valid = false;
		bool gyro = false;		// these six bytes are the MotionPlus's own; else the Nunchuck's
		bool extension = false; // something is plugged into it
		std::array<float, 3> speed{}; // SDL's axes, degrees a second: up, to the left, rolled to the left
	};

	inline Reading Read(const uint8_t* d, const Calibration& calibration)
	{
		Reading r;
		if (d[5] & 0x01) // always 0 once it runs
			return r;
		r.valid = true;
		r.gyro = (d[5] & 0x02) != 0;
		r.extension = (d[4] & 0x01) != 0;
		if (!r.gyro)
			return r;
		const bool slow[3] = {(d[3] & 0x02) != 0, (d[4] & 0x02) != 0, (d[3] & 0x01) != 0}; // yaw, roll, pitch
		float speed[3];
		for (int i = 0; i < 3; ++i)
		{
			const int raw = (d[i] | (d[3 + i] & 0xFC) << 6) << 2;
			const Scale& s = slow[i] ? calibration.slow : calibration.fast;
			speed[i] = static_cast<float>(raw - s.zero[i]) / static_cast<float>(s.scale[i] - s.zero[i]) * static_cast<float>(s.degrees);
		}
		r.speed = {-speed[2], speed[0], speed[1]};
		return r;
	}

	// A Nunchuck's six bytes that came through the MotionPlus, as the Nunchuck itself sends them. The lowest bit of each
	// acceleration is lost on the way.
	inline std::array<uint8_t, 6> Nunchuck(const uint8_t* d)
	{
		const int z = (d[4] >> 1) << 3 | (d[5] >> 6) << 1;
		const int y = (d[5] >> 5 & 1) << 1, x = (d[5] >> 4 & 1) << 1;
		return {d[0], d[1], d[2], d[3], static_cast<uint8_t>(z >> 2),
				static_cast<uint8_t>((z & 3) << 6 | y << 4 | x << 2 | (d[5] >> 3 & 1) << 1 | (d[5] >> 2 & 1))};
	}
}
