// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher's navigation input (Input.h).

#include "ui/Input.h"

#include <cmath>

namespace ps5::ui
{
	namespace
	{
		constexpr uint32_t kDirections = kUp | kDown | kLeft | kRight;
		constexpr uint32_t kRepeating = kDirections | kL2 | kR2;
		constexpr float kStickOn = 0.55f;
		constexpr float kStickOff = 0.35f;
	}

	void NavInput::Begin(const PadState& held)
	{
		(void)Update(held, 0.f);
		m_repeatButton = 0; // nor does it repeat
	}

	NavFrame NavInput::Update(const PadState& state, float dt)
	{
		NavFrame frame;
		frame.connected = state.connected;
		frame.pointer = state.pointer;
		frame.touch = state.touch;
		frame.dt = dt;
		frame.connectionChanged = m_connected >= 0 && m_connected != state.connected;
		m_connected = state.connected;
		if (state.connected <= 0)
		{
			m_previous = 0;
			m_stickDirs = 0;
			m_repeatButton = 0;
			return frame;
		}

		// The stick as a D-pad, one axis at a time (the larger), with hysteresis.
		const float ax = std::fabs(state.leftX), ay = std::fabs(state.leftY);
		uint32_t stick = 0;
		const auto keep = [&](uint32_t dir) { return (m_stickDirs & dir) != 0; };
		if (ax >= ay)
		{
			if (state.leftX > kStickOn || (keep(kRight) && state.leftX > kStickOff))
				stick = kRight;
			else if (state.leftX < -kStickOn || (keep(kLeft) && state.leftX < -kStickOff))
				stick = kLeft;
		}
		else
		{
			if (state.leftY > kStickOn || (keep(kDown) && state.leftY > kStickOff))
				stick = kDown;
			else if (state.leftY < -kStickOn || (keep(kUp) && state.leftY < -kStickOff))
				stick = kUp;
		}
		m_stickDirs = stick;

		const uint32_t now = state.buttons | stick;
		frame.held = now;
		frame.pressed = now & ~m_previous;
		frame.repeated = frame.pressed;
		frame.scroll = std::fabs(state.rightY) > 0.3f ? state.rightY : 0.f;

		// Repeat: the most recently pressed repeating button, while it stays held.
		const uint32_t newRepeating = frame.pressed & kRepeating;
		if (newRepeating)
		{
			m_repeatButton = newRepeating & (~newRepeating + 1); // lowest bit
			m_heldTime = 0.f;
			m_nextRepeat = m_delay;
		}
		else if (m_repeatButton && (now & m_repeatButton))
		{
			m_heldTime += dt;
			if (m_heldTime >= m_nextRepeat)
			{
				frame.repeated |= m_repeatButton;
				m_nextRepeat += m_rate;
				if (m_nextRepeat < m_heldTime) // a long frame: no burst
					m_nextRepeat = m_heldTime + m_rate;
			}
		}
		else
		{
			m_repeatButton = 0;
		}
		m_previous = now;
		return frame;
	}
}
