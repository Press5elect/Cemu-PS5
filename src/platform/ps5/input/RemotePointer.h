// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - where a real Wii Remote points on the TV. While its camera sees the sensor bar, that says it; without one,
// the MotionPlus moves the cursor on from where it was. A Remote with neither is held as it points: raised and lowered for
// up and down, turned in the hand for left and right. Going from one to the other does not make the cursor jump.
#pragma once

#include <algorithm>
#include <cmath>

namespace ps5::input
{
	class RemotePointer
	{
	public:
		struct Sample
		{
			bool seen = false;		// the sensor bar
			float x = 0.5f, y = 0.5f; // where its middle is, 0 to 1, turned upright; to the right and down
			bool gyro = false;		// the MotionPlus runs
			float up = 0.f, left = 0.f; // its speed, degrees a second, in the Remote's own axes
			float roll = 0.f;		// radians, turned to the right
			bool tilt = false;		// the accelerometer is known
			float pitch = 0.f;		// radians, its front raised
		};

		bool Shown() const { return m_shown; }
		enum class By : uint8_t { Nothing, Bar, Gyro, Tilt };
		By MovedBy() const { return m_shown ? m_by : By::Nothing; }
		bool ByGyro() const { return MovedBy() == By::Gyro; }
		float X() const { return m_x; }
		float Y() const { return m_y; }
		float Roll() const { return m_roll; }
		// The sensor bar has not been seen for a while: the MotionPlus would help.
		bool WantsGyro() const { return m_wants; }
		void Centre()
		{
			m_x = m_y = 0.5f;
			m_level = false;
		}

		void Step(const Sample& s, float dt)
		{
			if (dt <= 0.f)
				return;
			float turn = s.roll - m_roll; // the short way round
			turn -= 6.2831853f * std::round(turn / 6.2831853f);
			m_roll += turn * (1.f - std::exp(-dt * 12.f));
			const float speed = std::hypot(s.up - m_restUp, s.left - m_restLeft);
			m_still = s.gyro && speed < 2.f ? m_still + dt : 0.f; // (without the MotionPlus nothing says so)
			if (s.gyro && m_still > 0.6f) // lying still: what it reports now is its rest
			{
				const float part = 1.f - std::exp(-dt * 2.f);
				m_restUp += (s.up - m_restUp) * part;
				m_restLeft += (s.left - m_restLeft) * part;
			}
			m_unseen = s.seen ? 0.f : m_unseen + dt;
			m_inSight = s.seen ? m_inSight + dt : 0.f;
			m_wants = m_unseen > 1.5f || (m_wants && m_inSight < 10.f); // not off and on each time the bar comes into sight
			if (s.seen)
			{
				// The edges are reached while the bar is still well in the camera's sight.
				constexpr float kReach = 1.35f;
				const float x = 0.5f + (s.x - 0.5f) * kReach;
				float y = 0.5f + (s.y - 0.5f) * kReach + m_height;
				// A bar over or under the TV puts the whole range too low or too high: pointing past an edge moves it back.
				if (y > 1.f)
					m_height = std::max(-0.25f, m_height - (y - 1.f));
				else if (y < 0.f)
					m_height = std::min(0.25f, m_height - y);
				y = std::clamp(y, 0.f, 1.f);
				if (!m_seen)
				{
					m_fromX = m_shown ? m_x - x : 0.f;
					m_fromY = m_shown ? m_y - y : 0.f;
					m_filterX = x;
					m_filterY = y;
				}
				// Steady while the hand is, close behind when it moves (a low-pass whose cutoff grows with the speed).
				const float moved = std::hypot(x - m_filterX, y - m_filterY) / dt;
				const float cutoff = 1.5f + 10.f * std::min(moved, 3.f), part = 1.f - std::exp(-6.2831853f * cutoff * dt);
				m_filterX += (x - m_filterX) * part;
				m_filterY += (y - m_filterY) * part;
				const float rest = std::exp(-dt * 7.f);
				m_fromX *= rest;
				m_fromY *= rest;
				m_x = std::clamp(m_filterX + m_fromX, 0.f, 1.f);
				m_y = std::clamp(m_filterY + m_fromY, 0.f, 1.f);
				m_seen = m_shown = true;
				m_by = By::Bar;
				m_level = false;
				return;
			}
			if (s.gyro)
			{
				if (speed > 0.7f)
				{
					// The screen is 34 degrees wide. Turned in the hand, the Remote's own left is not the screen's.
					constexpr float kWide = 34.f, kHigh = kWide * 9.f / 16.f;
					const float right = -(s.left - m_restLeft) * dt, down = -(s.up - m_restUp) * dt, c = std::cos(m_roll), n = std::sin(m_roll);
					m_x = std::clamp(m_x + (right * c - down * n) / kWide, 0.f, 1.f);
					m_y = std::clamp(m_y + (right * n + down * c) / kHigh, 0.f, 1.f);
				}
				m_seen = false;
				m_shown = m_still < 6.f; // put down: it goes, and is back with the first movement
				m_by = By::Gyro;
				m_level = false;
				return;
			}
			if (m_unseen <= 0.6f)
				return;
			m_seen = false;
			if (!s.tilt)
			{
				m_shown = m_level = false;
				return;
			}
			// 40 degrees up and down are the screen's height, 80 of a turn its width; how it is held now is where the cursor is.
			constexpr float kUp = 0.698f, kTurn = 1.396f;
			if (!m_level)
			{
				m_level = true;
				m_tiltX = m_x - s.roll / kTurn;
				m_tiltY = m_y + s.pitch / kUp;
				m_filterX = m_x;
				m_filterY = m_y;
				m_lain = 0.f;
			}
			float x = m_tiltX + s.roll / kTurn, y = m_tiltY - s.pitch / kUp;
			// past an edge the way of holding it moves along: turning back brings the cursor back at once
			m_tiltX += std::clamp(x, 0.f, 1.f) - x;
			m_tiltY += std::clamp(y, 0.f, 1.f) - y;
			x = std::clamp(x, 0.f, 1.f);
			y = std::clamp(y, 0.f, 1.f);
			const float far = std::hypot(x - m_filterX, y - m_filterY);
			// A hand's shaking is in the accelerometer as well: slow while the change is small.
			const float part = 1.f - std::exp(-dt * (4.f + 80.f * std::min(far, 0.25f)));
			m_filterX += (x - m_filterX) * part;
			m_filterY += (y - m_filterY) * part;
			m_x = m_filterX;
			m_y = m_filterY;
			m_lain = far > 0.03f ? 0.f : m_lain + dt;
			m_shown = m_lain < 8.f;
			m_by = By::Tilt;
		}

	private:
		By m_by = By::Nothing;
		bool m_shown = false, m_seen = false, m_wants = false;
		bool m_level = false; // the tilt's own: m_tiltX and Y are where the cursor is for a Remote that is level
		float m_tiltX = 0.5f, m_tiltY = 0.5f, m_lain = 0.f;
		float m_x = 0.5f, m_y = 0.5f, m_roll = 0.f;
		float m_filterX = 0.5f, m_filterY = 0.5f, m_fromX = 0.f, m_fromY = 0.f, m_height = 0.f;
		float m_restUp = 0.f, m_restLeft = 0.f, m_still = 0.f, m_unseen = 0.f, m_inSight = 0.f;
	};
}
