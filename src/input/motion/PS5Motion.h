// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - two parts of the motion Cemu does not have: how far a controller is tilted up or down, as the
// Wii U's controller libraries tell a game, and the gyro's drift learnt only while the controller lies still.
#pragma once

#include <algorithm>
#include <cmath>

namespace ps5::motion
{
	// VPADStatus's accXY and KPADStatus's accVertical: a unit vector from gravity, in Nintendo's axes (lying flat
	// the acceleration is 0, -1, 0). (1, 0) is level, y goes to +1 with the front edge up and to -1 with it down;
	// a roll to the side changes nothing. A knock counts for little and 2 G or more for nothing, so it is a tilt
	// and not a shake. The library follows a new tilt by a twentieth a sample, at 200 samples a second.
	class Tilt
	{
	public:
		void Feed(float dt, float x, float y, float z)
		{
			const float g = std::sqrt(x * x + y * y + z * z);
			if (!(g > 0.001f && g < 2.f))
				return;
			const float trust = g > 1.f ? 2.f - g : g;
			const float follow = 1.f - std::pow(1.f - 0.05f * trust * trust, std::max(dt, 0.f) * 200.f);
			const float across = m_across + (std::hypot(x, y) / g - m_across) * follow;
			const float up = m_up + (-z / g - m_up) * follow;
			const float length = std::hypot(across, up);
			if (length <= 0.001f)
				return;
			m_across = across / length;
			m_up = up / length;
		}

		float Across() const { return m_across; }
		float Up() const { return m_up; }

	private:
		float m_across = 1.f, m_up = 0.f;
	};

	// The turning speed a gyro shows while nothing turns it. Cemu takes everything below 20 degrees a second for it,
	// so a slow aim is taken away from itself. Here it is learnt from a second in which the controller lies still: each
	// axis stays within a degree a second or so, closer than a hand holds it, and gravity does not move.
	class StillBias
	{
	public:
		void Feed(float dt, const float gyro[3], const float acc[3])
		{
			const float now[6] = {gyro[0], gyro[1], gyro[2], acc[0], acc[1], acc[2]};
			if (m_count == 0)
				Begin(now);
			for (int i = 0; i < 6; ++i)
			{
				m_low[i] = std::min(m_low[i], now[i]);
				m_high[i] = std::max(m_high[i], now[i]);
				if (m_high[i] - m_low[i] > (i < 3 ? kGyroRange : kAccRange) || (i < 3 && std::fabs(now[i]) > kMost))
				{
					m_count = 0;
					return;
				}
			}
			for (int i = 0; i < 3; ++i)
				m_sum[i] += now[i];
			++m_count;
			m_time += dt;
			if (m_time < 1.f)
				return;
			for (int i = 0; i < 3; ++i)
				m_bias[i] = static_cast<float>(m_sum[i] / m_count);
			m_count = 0;
		}

		const float* Bias() const { return m_bias; }

	private:
		static constexpr float kGyroRange = 0.02f; // rad/s
		static constexpr float kAccRange = 0.03f;  // G
		static constexpr float kMost = 0.1f;	   // rad/s: more than that is a turn

		void Begin(const float now[6])
		{
			std::copy_n(now, 6, m_low);
			std::copy_n(now, 6, m_high);
			std::fill_n(m_sum, 3, 0.0);
			m_time = 0.f;
		}

		float m_low[6]{}, m_high[6]{}, m_bias[3]{};
		double m_sum[3]{};
		int m_count = 0;
		float m_time = 0.f;
	};
}
