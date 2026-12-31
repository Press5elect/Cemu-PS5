// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - how fast the picture goes to the GamePad, and how big it may be. A Wii U's pictures are 20 KB at most but for
// a few, its IDRs 27 to 44 KB (Cemu-GP's measurements); a GamePad loses the picture after one of 47 KB. The fastest speed
// needs a good signal: far away its packets are lost while the GamePad's own, which choose their speed themselves, still
// come. So with a weak signal every loss the GamePad tells of counts here: two close together make the next pictures slower
// and smaller, and a while without any makes them faster again. With a good signal a slower speed only keeps the air busy
// for longer: one step is all there is. When a weak signal is a good one again (the GamePad came back) that holds at once,
// not a step at a time.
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
		size_t most;	 // a predicted picture's bytes, so that it fits into its time with the repeats a bad signal needs
		size_t mostIdr;	 // an IDR's, which has two pictures' time
		uint8_t retries; // of a packet
		bool everySecond; // 30 pictures a second
	};
	inline constexpr std::array<AirStep, 5> kAirSteps = {{
		{Rate::Mcs6, 6, 20000, 40000, 7, false},
		{Rate::Mcs4, 4, 16000, 32000, 8, false},
		{Rate::Mcs3, 3, 13000, 26000, 10, false},
		{Rate::Mcs2, 2, 10000, 20000, 12, false},
		{Rate::Mcs1, 1, 9000, 14000, 12, true},
	}};

	class AirSpeed
	{
	public:
		int Step() const { return m_step; }
		void Reset() { *this = {}; }

		// The slowest step there is a reason for; 0 dBm: not known.
		static int Slowest(int signal)
		{
			return signal == 0 || signal <= -75 ? static_cast<int>(kAirSteps.size()) - 1 : signal <= -70 ? 3 : signal <= -65 ? 2 : 1;
		}
		// A picture did not arrive. True: slower from now on.
		bool Lost(int64_t now, int signal)
		{
			if (m_changedAt && now - m_changedAt < kSettle)
				return false; // it went out before the last change
			const bool again = m_lostAt && now - m_lostAt < kClose;
			m_lostAt = m_calmFrom = now;
			if (!again || m_step >= Slowest(signal))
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
		// From time to time. True: the signal has been too good for this step for a second, and it is left.
		bool Near(int64_t now, int signal)
		{
			const int slowest = Slowest(signal ? signal - kMargin : 0);
			if (m_step <= slowest)
			{
				m_nearFrom = 0;
				return false;
			}
			if (!m_nearFrom)
				m_nearFrom = now;
			if (now - m_nearFrom < kNear)
				return false;
			m_step = slowest;
			m_patience = kPatience; // what was tried far away says nothing here
			m_changedAt = m_calmFrom = now;
			m_lostAt = m_triedAt = m_nearFrom = 0;
			return true;
		}

	private:
		static constexpr int kMargin = 2; // dB
		static constexpr int64_t kSettle = 150000, kClose = 3000000, kTrial = 6000000, kPatience = 8000000, kPatienceMost = 64000000, kNear = 1000000;
		int m_step = 0;
		int64_t m_lostAt = 0, m_calmFrom = 0, m_changedAt = 0, m_triedAt = 0, m_nearFrom = 0, m_patience = kPatience;
	};
}
