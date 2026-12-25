// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a DualSense sample as Cemu's input system sees it, without the console: the buttons in the
// numbering of Cemu's PS5 pad controller (input/api/PS5Pad), the sticks and triggers as Cemu's SDL
// controller gives them, the touch pad as the GamePad's touch screen, the motion sensors in the
// convention Cemu's SDL controller feeds its motion handler, the light bar's player colours.
// ui/PadHubPS5.cpp makes the frames on the console; the host test (ps5/tests/input_test.cpp) checks
// the maths.
//
// The motion: libScePad gives the acceleration in g and the angular velocity in radians a second, in
// the controller's frame (x right, y up, z towards the player: the frame SDL gives a DualSense's
// sensors in on the PC). SDL gives the acceleration in m/s^2; Cemu's SDL provider divides it by 9.81
// and negates it, and passes (gx, -gy, -gz) and (ax, -ay, -az) to WiiUMotionHandler. Here the
// sample becomes SDL's units, so Cemu's own steps apply unchanged and a pad moves the cursor of a
// game as a PC DualSense over SDL does (TESTING 5.9 checks the axes on the console).
#pragma once

#include <cstdint>

namespace ps5::input
{
	// One libScePad sample (scePadRead, 120 bytes) as the hub reads it.
	struct RawPad
	{
		uint32_t buttons = 0;
		uint8_t lx = 128, ly = 128, rx = 128, ry = 128, l2 = 0, r2 = 0;
		float accel[3]{};  // g
		float gyro[3]{};   // rad/s
		uint8_t touchCount = 0;
		struct
		{
			uint16_t x = 0, y = 0;
			uint8_t id = 0;
		} touch[2];
		bool connected = false;
		uint64_t timestampUs = 0;
	};

	// libScePad's button bits (Crux2's ps5_input_source.cpp).
	enum : uint32_t
	{
		kPadL3 = 0x000002,
		kPadR3 = 0x000004,
		kPadOptions = 0x000008,
		kPadUp = 0x000010,
		kPadRight = 0x000020,
		kPadDown = 0x000040,
		kPadLeft = 0x000080,
		kPadL1 = 0x000400,
		kPadR1 = 0x000800,
		kPadTriangle = 0x001000,
		kPadCircle = 0x002000,
		kPadCross = 0x004000,
		kPadSquare = 0x008000,
		kPadTouchPad = 0x100000,
		kPadIntercepted = 0x80000000u,
	};

	// The buttons of Cemu's PS5 pad controller (ControllerState::buttons, kButton0 + n). The PS button and
	// Create never reach a title; Options opens the in-game menu (a short press is the touch pad's right
	// half when the menu needs a hold, GameSession.cpp).
	enum PadButton : uint32_t
	{
		kCross = 0,
		kCircle,
		kSquare,
		kTriangle,
		kL1,
		kR1,
		kL2, // the trigger half-way down, as a button
		kR2,
		kL3,
		kR3,
		kUp,
		kDown,
		kLeft,
		kRight,
		kTouchPadClick,		 // the touch pad pressed, anywhere
		kTouchPadLeftClick,	 // pressed with the finger on its left half
		kTouchPadRightClick, // pressed with the finger on its right half
		kPadButtonCount,
	};
	const char* PadButtonName(uint32_t button); // "Cross", ...; nullptr past the last

	struct PadFrame
	{
		uint32_t buttons = 0; // bit n: PadButton n
		float lx = 0, ly = 0, rx = 0, ry = 0; // -1..1, down and right positive (SDL's)
		float lt = 0, rt = 0;				  // 0..1
		bool touching = false;				  // the GamePad's touch screen
		float touchX = 0, touchY = 0;		  // 0..1 across the touch screen, from the top left
		bool connected = false;
		bool menuHold = false;				  // the In-Game Menu holds the pad from the game (MenuGate): all of it at rest
	};

	float StickAxis(uint8_t v); // 0..255, 128 centred, to -1..1 as SDL's axis / 32767
	float Trigger(uint8_t v);	// 0..255 to 0..1

	// The touch pad as the GamePad's touch screen: the finger's place on the pad is the place on the
	// screen (the pad's width and height from scePadGetControllerInformation, 1920x1080 on a DualSense).
	// A press of the pad is a button, not a touch: a finger's touch is held back for `holdoffUs`; a
	// click within it, or while the finger is down, takes the touch away until the finger lifts. A tap
	// shorter than the hold-back is still a touch: it is given for `tapUs` once the finger has lifted.
	struct TouchConfig
	{
		uint16_t width = 1920, height = 1080;
		uint64_t holdoffUs = 100000;
		uint64_t tapUs = 50000;
	};

	class TouchFilter
	{
	public:
		void Configure(const TouchConfig& config) { m_config = config; }
		// fingerDown: the first touch's; click: the touch pad's button
		void Update(uint64_t nowUs, bool fingerDown, uint16_t x, uint16_t y, bool click, bool& touching, float& tx, float& ty);
		void Reset() { m_state = State::Idle; }

	private:
		enum class State
		{
			Idle,
			Pending,  // down, held back
			Active,	  // given to the game
			Clicked,  // a click took it: nothing until the finger lifts
			Tap,	  // lifted inside the hold-back: given for tapUs
		};
		TouchConfig m_config;
		State m_state = State::Idle;
		uint64_t m_since = 0;
		float m_x = 0, m_y = 0;
	};

	// Which half of the pad a finger is on (false: left).
	bool OnRightHalf(uint16_t x, uint16_t width);

	// The frame of a sample: buttons, sticks, triggers, the clicks by half (the touch itself comes from
	// TouchFilter). Options is never the game's here (GameSession.cpp gives a short press to the touch
	// pad's right half when the menu needs a hold).
	PadFrame MakeFrame(const RawPad& raw, uint16_t touchWidth);

	// The motion of a sample in SDL's units and frame (see the header's note).
	struct SdlMotion
	{
		float accel[3]; // m/s^2, as SDL_EVENT_GAMEPAD_SENSOR_UPDATE (SDL_SENSOR_ACCEL)
		float gyro[3];	// rad/s, as SDL_SENSOR_GYRO
	};
	SdlMotion ToSdlMotion(const RawPad& raw);
	constexpr float kSdlGravity = 9.81f; // Cemu's SDL provider divides by 9.81

	// The GamePad's touch point (VPADController: tp.x = x * 3883 + 92, tp.y = 4095 - y * 3694 - 254).
	void VpadTouchPoint(float x, float y, int& tpX, int& tpY);

	// The In-Game Menu's hold on one pad's game input (after OGBox's ReleaseGate and Crux2's quick menu):
	// while the menu is open the game sees nothing of the pad (no button, sticks and triggers at rest, no
	// touch, no motion); once it closes, still nothing until every button on the pad has been let go, so
	// the press that closed the menu (Circle, Options, Cross on Resume) never reaches the game.
	class MenuGate
	{
	public:
		void MenuOpened() { m_state = State::Menu; }
		// connected: the pad is there; a pad that is not has nothing held and is free at once
		void MenuClosed(bool connected)
		{
			if (m_state == State::Menu)
				m_state = connected ? State::UntilReleased : State::Free;
		}
		// One sample of the pad: anyDown, a button (or a trigger half-way) is down. True once per close:
		// the sample that let the last button go, from which the game has the pad again.
		bool Sample(bool anyDown)
		{
			if (m_state != State::UntilReleased || anyDown)
				return false;
			m_state = State::Free;
			return true;
		}
		bool GameSees() const { return m_state == State::Free; }
		bool WaitingForRelease() const { return m_state == State::UntilReleased; }

	private:
		enum class State
		{
			Free,
			Menu,
			UntilReleased,
		};
		State m_state = State::Free;
	};

	// The light bar's colour of a player (1 to 4): the console's own player colours (blue, red, green, pink).
	void PlayerColour(int player, uint8_t rgb[3]);
}
