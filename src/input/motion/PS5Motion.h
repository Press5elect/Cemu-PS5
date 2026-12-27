// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - two parts of the motion Cemu does not have: how far a Wii Remote is tilted up or down, as
// the Wii U's library for it tells a game, and the gyro's drift learnt only while the controller is at rest.
#pragma once

#include <algorithm>
#include <cmath>

namespace ps5::motion
{
	// KPADStatus's accVertical: a unit vector from gravity, in Nintendo's axes (lying flat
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

	// The turning speed a gyro shows while nothing turns it. Cemu takes the average of everything below 20 degrees a
	// second for it, so a slow aim is taken away from itself. Here it is learnt from two kinds of rest:
	//   in a hand   what is left of the turning, smoothed over a quarter of a second because a hand trembles by about
	//               0.02 rad/s, stays below 0.04 on every axis for 0.4 s while gravity is steady: the drift follows
	//               the gyro, slowly
	//   put down    a second in which nothing trembles at all: the drift is that second's average, however large
	// Until the first rest Cemu's own average holds.
	class RestBias
	{
	public:
		void Feed(float dt, const float gyro[3], const float acc[3])
		{
			dt = std::clamp(dt, 0.f, 0.05f);
			const float g = std::sqrt(acc[0] * acc[0] + acc[1] * acc[1] + acc[2] * acc[2]);
			m_gravity = m_gravity == 0.f ? g : m_gravity + (g - m_gravity) * dt;
			if (!m_learnt)
				Average(gyro);

			bool calm = std::fabs(g - m_gravity) < 0.06f;
			for (int i = 0; i < 3; ++i)
			{
				const float left = gyro[i] - m_bias[i];
				m_left[i] += (left - m_left[i]) * std::min(1.f, dt / 0.25f);
				calm = calm && std::fabs(m_left[i]) < kHand && std::fabs(left) < 2.f * kHand;
			}
			m_calm = calm ? m_calm + dt : 0.f;
			if (m_calm > 0.4f)
			{
				m_learnt = true;
				for (int i = 0; i < 3; ++i)
					m_bias[i] += (gyro[i] - m_bias[i]) * (dt / 1.5f);
			}
			PutDown(dt, gyro, acc);
		}

		const float* Bias() const { return m_bias; }
		bool Learnt() const { return m_learnt; }

	private:
		static constexpr float kHand = 0.04f;		 // rad/s
		static constexpr float kGyroSpread = 0.006f; // rad/s, a sensor's own noise: a hand has more
		static constexpr float kAccSpread = 0.01f;	 // G
		static constexpr float kMost = 0.1f;		 // rad/s: more than that is a turn

		// As MahonySensorFusion::updateGyroBias.
		void Average(const float gyro[3])
		{
			for (int i = 0; i < 3; ++i)
				if (std::fabs(gyro[i]) >= 0.35f)
					return;
			++m_averaged;
			for (int i = 0; i < 3; ++i)
			{
				m_total[i] += gyro[i];
				if (m_averaged >= 200)
					m_bias[i] = static_cast<float>(m_total[i] / m_averaged);
			}
		}

		void PutDown(float dt, const float gyro[3], const float acc[3])
		{
			const float now[6] = {gyro[0], gyro[1], gyro[2], acc[0], acc[1], acc[2]};
			for (int i = 0; i < 6; ++i)
			{
				m_sum[i] += now[i];
				m_squares[i] += static_cast<double>(now[i]) * now[i];
			}
			++m_count;
			m_time += dt;
			if (m_time < 1.f)
				return;
			bool still = m_count >= 20;
			for (int i = 0; i < 6; ++i)
			{
				const double mean = m_sum[i] / m_count, spread = i < 3 ? kGyroSpread : kAccSpread;
				still = still && m_squares[i] / m_count - mean * mean < spread * spread && (i >= 3 || std::fabs(mean) < kMost);
			}
			if (still)
			{
				m_learnt = true;
				for (int i = 0; i < 3; ++i)
					m_bias[i] = static_cast<float>(m_sum[i] / m_count);
			}
			std::fill_n(m_sum, 6, 0.0);
			std::fill_n(m_squares, 6, 0.0);
			m_count = 0;
			m_time = 0.f;
		}

		float m_bias[3]{}, m_left[3]{}, m_gravity = 0.f, m_calm = 0.f, m_time = 0.f;
		double m_total[3]{}, m_sum[6]{}, m_squares[6]{};
		int m_averaged = 0, m_count = 0;
		bool m_learnt = false;
	};
}
