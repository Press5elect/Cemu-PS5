// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher's input: the pad hub interface and the navigation it feeds.
//
// research/07 6.2: one pad hub owns the console's pads (scePad*), polled once a frame on the main thread;
// the launcher reads edges and repeats from it, and Cemu's own PS5 pad controller (M7) will read the raw
// state from the same hub (a second scePadOpen for the same user fails). The launcher keeps its own focus
// model (Crux2's pattern), not ImGui's navigation.
#pragma once

#include <cstdint>

namespace ps5::ui
{
	// The buttons the launcher reads (a hub's own bit layout is its business).
	enum Button : uint32_t
	{
		kUp = 1u << 0,
		kDown = 1u << 1,
		kLeft = 1u << 2,
		kRight = 1u << 3,
		kCross = 1u << 4,
		kCircle = 1u << 5,
		kSquare = 1u << 6,
		kTriangle = 1u << 7,
		kL1 = 1u << 8,
		kR1 = 1u << 9,
		kL2 = 1u << 10,
		kR2 = 1u << 11,
		kOptions = 1u << 12,
		kTouchPad = 1u << 13,
		kL3 = 1u << 14,
		kR3 = 1u << 15,
		kHome = 1u << 16, // a Wii Remote's: the menu
	};

	// Where a real Wii Remote points (input/RemotePointer.h, ui/Pointer.h).
	struct PointerState
	{
		bool shown = false;
		float x = 0.5f, y = 0.5f; // of the 16:9 picture, 0 to 1
		float roll = 0.f;		  // radians
		bool a = false;			  // the Cross that is held is its A
	};

	// A finger: on the real GamePad's screen, which shows the pages (x and y are places on the picture), or on the
	// DualSense's touch pad, which shows nothing (only its way counts).
	struct TouchState
	{
		bool down = false;
		bool pad = false;		// the DualSense's
		float x = 0.f, y = 0.f; // 0 to 1
	};

	// What a hub reports each frame: every connected pad merged (any pad can drive the launcher).
	struct PadState
	{
		uint32_t buttons = 0;
		float leftX = 0.f; // -1..1, right positive
		float leftY = 0.f; // -1..1, down positive
		float rightY = 0.f;
		int connected = 0; // pads connected now
		bool first = false; // the first DualSense is used: a button, a stick, or its touch pad
		PointerState pointer;
		TouchState touch;
	};

	class IInputHub
	{
	public:
		virtual ~IInputHub() = default;
		virtual void Poll(PadState& out) = 0;
		// For the boot log: what the hub did (users, handles, reopen count).
		virtual const char* Describe() const = 0;
	};

	// One frame of navigation: buttons that went down, and directions that went down or repeat.
	struct NavFrame
	{
		uint32_t pressed = 0;  // went down this frame
		uint32_t repeated = 0; // pressed, or auto-repeat of a held direction / shoulder
		uint32_t held = 0;
		int connected = 0;
		bool connectionChanged = false;
		float scroll = 0.f; // right stick, -1..1 (Library list)
		float dt = 0.f;			// seconds since the last one
		PointerState pointer;
		bool pointed = false;	// Cross went down (or is held) on something with the cursor
		bool pointLeft = false; // and the cursor is not on it any more
		TouchState touch;
		int slideX = 0, slideY = 0; // the finger's way: one more step to the right (1) or left (-1), down or up
		bool touchHeld = false;		// it has rested in one place for a while (once)
		bool touchCarries = false;	// something was picked up with it (Pointer::Carry), and it is still down

		bool Pressed(uint32_t b) const { return (pressed & b) != 0; }
		bool Repeat(uint32_t b) const { return (repeated & b) != 0; }
	};

	// Turns a PadState stream into NavFrames: the left stick acts as the D-pad (with hysteresis), held
	// directions and L2/R2 repeat after a delay, and a disconnect clears everything (no stuck buttons).
	class NavInput
	{
	public:
		void Configure(float repeatDelay, float repeatRate)
		{
			m_delay = repeatDelay;
			m_rate = repeatRate;
		}
		// Before a screen's first Update: what is held now belongs to the screen before (the Cross that chose
		// Return to Library), so it is no press here until it is let go and pressed again.
		void Begin(const PadState& held);
		NavFrame Update(const PadState& state, float dt);

	private:
		uint32_t m_previous = 0;
		uint32_t m_stickDirs = 0;
		float m_heldTime = 0.f;
		float m_nextRepeat = 0.f;
		uint32_t m_repeatButton = 0;
		int m_connected = -1;
		float m_delay = 0.38f;
		float m_rate = 0.075f;
	};
}
