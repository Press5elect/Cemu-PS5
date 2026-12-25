// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a DualSense sample as Cemu's input system sees it. See PadMath.h.

#include "PadMath.h"

#include <algorithm>
#include <cmath>

namespace ps5::input
{
	const char* PadButtonName(uint32_t button)
	{
		static const char* const kNames[kPadButtonCount] = {"Cross", "Circle", "Square",  "Triangle", "L1",	   "R1",
															  "L2",	   "R2",	 "L3",		"R3",		"Up",	   "Down",
															  "Left",  "Right",	 "Touch Pad", "Touch Pad Left", "Touch Pad Right"};
		return button < kPadButtonCount ? kNames[button] : nullptr;
	}

	float StickAxis(uint8_t v)
	{
		// SDL's DualSense axis (SDL_hidapi_ps5.c): v * 257 - 32768; Cemu's SDL controller divides by 32767
		const int sdl = static_cast<int>(v) * 257 - 32768;
		return std::clamp(static_cast<float>(sdl) / 32767.f, -1.f, 1.f);
	}

	float Trigger(uint8_t v)
	{
		// SDL: v * 257 - 32768 on the joystick, 0..32767 on the gamepad (half of it plus 16384); Cemu / 32767
		const int sdl = (static_cast<int>(v) * 257 - 32768) / 2 + 16384;
		return std::clamp(static_cast<float>(sdl) / 32767.f, 0.f, 1.f);
	}

	bool OnRightHalf(uint16_t x, uint16_t width)
	{
		return width > 0 && x >= width / 2;
	}

	PadFrame MakeFrame(const RawPad& raw, uint16_t touchWidth)
	{
		PadFrame f;
		f.connected = raw.connected;
		if (!raw.connected || (raw.buttons & kPadIntercepted))
			return f;
		const struct
		{
			uint32_t from;
			PadButton to;
		} map[] = {{kPadCross, kCross}, {kPadCircle, kCircle}, {kPadSquare, kSquare}, {kPadTriangle, kTriangle},
				   {kPadL1, kL1},		{kPadR1, kR1},		   {kPadL3, kL3},		  {kPadR3, kR3},
				   {kPadUp, kUp},		{kPadDown, kDown},	   {kPadLeft, kLeft},	  {kPadRight, kRight},
				   {kPadTouchPad, kTouchPadClick}};
		for (const auto& m : map)
			if (raw.buttons & m.from)
				f.buttons |= 1u << m.to;
		if (raw.l2 > 128)
			f.buttons |= 1u << kL2;
		if (raw.r2 > 128)
			f.buttons |= 1u << kR2;
		if (raw.buttons & kPadTouchPad)
		{
			// the half the finger is on; with no finger on record (a press at the very edge), the right half
			const bool right = raw.touchCount == 0 || OnRightHalf(raw.touch[0].x, touchWidth);
			f.buttons |= 1u << (right ? kTouchPadRightClick : kTouchPadLeftClick);
		}
		f.lx = StickAxis(raw.lx);
		f.ly = StickAxis(raw.ly);
		f.rx = StickAxis(raw.rx);
		f.ry = StickAxis(raw.ry);
		f.lt = Trigger(raw.l2);
		f.rt = Trigger(raw.r2);
		return f;
	}

	void TouchFilter::Update(uint64_t nowUs, bool fingerDown, uint16_t x, uint16_t y, bool click, bool& touching, float& tx, float& ty)
	{
		const float w = std::max<float>(1.f, m_config.width - 1), h = std::max<float>(1.f, m_config.height - 1);
		if (fingerDown)
		{
			m_x = std::clamp(x / w, 0.f, 1.f);
			m_y = std::clamp(y / h, 0.f, 1.f);
		}
		switch (m_state)
		{
		case State::Idle:
			if (fingerDown)
			{
				m_state = click ? State::Clicked : State::Pending;
				m_since = nowUs;
			}
			break;
		case State::Pending:
			if (click)
				m_state = State::Clicked;
			else if (!fingerDown)
			{
				m_state = State::Tap;
				m_since = nowUs;
			}
			else if (nowUs - m_since >= m_config.holdoffUs)
				m_state = State::Active;
			break;
		case State::Active:
			if (click)
				m_state = State::Clicked;
			else if (!fingerDown)
				m_state = State::Idle;
			break;
		case State::Clicked:
			if (!fingerDown && !click)
				m_state = State::Idle;
			break;
		case State::Tap:
			if (fingerDown)
			{
				m_state = click ? State::Clicked : State::Pending;
				m_since = nowUs;
			}
			else if (nowUs - m_since >= m_config.tapUs)
				m_state = State::Idle;
			break;
		}
		touching = m_state == State::Active || m_state == State::Tap;
		tx = m_x;
		ty = m_y;
	}

	SdlMotion ToSdlMotion(const RawPad& raw)
	{
		SdlMotion m;
		for (int i = 0; i < 3; ++i)
		{
			m.accel[i] = raw.accel[i] * kSdlGravity;
			m.gyro[i] = raw.gyro[i];
		}
		return m;
	}

	void VpadTouchPoint(float x, float y, int& tpX, int& tpY)
	{
		tpX = static_cast<int>(x * 3883.f + 92.f);
		tpY = static_cast<int>(4095.f - y * 3694.f - 254.f);
	}

	void PlayerColour(int player, uint8_t rgb[3])
	{
		static const uint8_t kColours[4][3] = {{0, 0, 255}, {255, 0, 0}, {0, 255, 0}, {255, 0, 255}};
		const int i = std::clamp(player, 1, 4) - 1;
		rgb[0] = kColours[i][0];
		rgb[1] = kColours[i][1];
		rgb[2] = kColours[i][2];
	}
}
