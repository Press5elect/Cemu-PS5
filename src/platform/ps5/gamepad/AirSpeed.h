// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - how fast the picture goes to the GamePad. The fastest speed needs a strong signal: far away or behind a wall
// its packets are lost while the GamePad's own, which choose their speed themselves, still come: the buttons work and the
// picture is gone. So every loss the GamePad tells of counts here: two close together make the next pictures slower and
// smaller, and a while without any makes them faster again.
#pragma once

#include "gamepad/Radio.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace ps5::gamepad
{
	struct AirStep
	{
		Rate rate;
		int mcs;
		size_t most;	 // a picture's bytes, so that it fits into its time with the repeats a bad signal needs
		uint8_t retries; // of a packet
		bool everySecond; // 30 pictures a second
	};
	inline constexpr std::array<AirStep, 5> kAirSteps = {{
		{Rate::Mcs6, 6, 60000, 7, false},
		{Rate::Mcs4, 4, 34000, 8, false},
		{Rate::Mcs3, 3, 24000, 10, false},
		{Rate::Mcs2, 2, 18000, 12, false},
		{Rate::Mcs1, 1, 14000, 12, true},
	}};

	class AirSpeed
	{
	public:
		int Step() const { return m_step; }
		void Reset() { *this = {}; }

		// A picture did not arrive. True: slower from now on.
		bool Lost(int64_t now)
		{
			if (m_changedAt && now - m_changedAt < kSettle)
				return false; // it went out before the last change
			const bool again = m_lostAt && now - m_lostAt < kClose;
			m_lostAt = m_calmFrom = now;
			if (!again || m_step + 1 >= static_cast<int>(kAirSteps.size()))
				return false;
			if (m_triedAt && now - m_triedAt < kTrial) // the faster one was too fast: not so soon again
				m_patience = std::min(m_patience * 2, kPatienceMost);
			m_triedAt = 0;
			m_step++;
			m_changedAt = now;
			return true;
		}
		// From time to time. True: faster from now on.
		bool Calm(int64_t now)
		{
			if (m_step == 0 || now - m_calmFrom < m_patience)
				return false;
			if (m_triedAt && now - m_triedAt >= kTrial)
				m_patience = kPatience; // the last try went well
			m_step--;
			m_changedAt = m_calmFrom = m_triedAt = now;
			m_lostAt = 0;
			return true;
		}

	private:
		static constexpr int64_t kSettle = 150000, kClose = 3000000, kTrial = 6000000, kPatience = 8000000, kPatienceMost = 64000000;
		int m_step = 0;
		int64_t m_lostAt = 0, m_calmFrom = 0, m_changedAt = 0, m_triedAt = 0, m_patience = kPatience;
	};
}
