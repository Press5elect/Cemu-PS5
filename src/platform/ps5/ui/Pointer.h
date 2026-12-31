// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the Wii Remote's cursor on the frontend's pages. What can be chosen says where it is while it is drawn
// (Target); before the next input the cursor brings the focus to what it is on, and A presses that: a tile, a row, a
// key, and the hints, the arrows and the Back corner too, each with the button it stands for. So a page's own input
// stays as it is. One more thing is drawn over another: Layer, and what is under it is not reached.
//
// A finger does the same without a cursor: a tap is A on what it touches; a slide gives its steps (NavFrame::slideX and
// slideY: the page decides what they are, SlideToButtons for most); one that rests is told of, and what the page picks up
// then follows it until it is lifted. On the DualSense's touch pad a slide is all of it, and pressing the pad is Cross.
//
// The In-Game Menu is drawn on the GPU's thread and has its input on the main one: Begin and End are the drawing's, and
// Apply sees only what was finished.
#pragma once

#include "ui/DrawKit.h"
#include "ui/Input.h"

#include <functional>
#include <mutex>
#include <vector>

namespace ps5::ui
{
	class Pointer
	{
	public:
		struct Target
		{
			Rect r;
			uint32_t button = kCross;
			int* focus = nullptr; // set to `value`
			int value = 0;
			int kind = 0; // the In-Game Menu's: which focus `value` is
			bool scroll = false;		// the button again and again while the cursor is on it: a list goes on
			std::function<void()> aim; // with `button` 0 it is what A does, not what pointing does
		};

		// ---- while drawing
		void Begin(float width, float height, float middleX0, float middleX1);
		void Add(Target target);
		void Layer() { m_making.clear(); }
		void End();
		// The hand, over everything.
		void Draw(ImDrawList* dl, float scale) const;

		// ---- the input
		// `aim` gets the target the cursor came to when that has neither `focus` nor `aim` of its own.
		NavFrame Apply(NavFrame in, const std::function<void(const Target&)>& aim = {});
		// The page keeps A held to carry something: the cursor goes on to what it passes.
		void Carry(bool on) { m_carry = on; }
		// What a finger on the DualSense's touch pad carries is there now, and goes the finger's way.
		void CarryFrom(ImVec2 at);
		// Nothing here is touched now; a finger that is down does nothing until it is lifted.
		void ForgetTouch(bool down);
		ImVec2 At() const; // in pixels
		// The button of what the cursor is on: 0 for nothing.
		uint32_t Over() const;
		// True once each time the cursor came to something else (a short rumble).
		bool TakeTick();

	private:
		struct Finger
		{
			bool on = false, turned = false, held = false;
			int way = 0; // 0: not moved yet, 1: to the side, 2: up or down
			TouchState began, now, step; // step: where the last step was given
			float time = 0.f, lifted = 0.f;
		};
		const Target* Find(ImVec2 at) const;
		bool Touch(NavFrame& in, const std::function<void(const Target&)>& aim);
		void Focus(const Target& target, const std::function<void(const Target&)>& aim) const;
		ImVec2 On(const TouchState& touch) const;
		Finger m_finger;
		bool m_touchBlocked = false;
		ImVec2 m_carryFrom{};
		mutable std::mutex m_mutex;
		std::vector<Target> m_making, m_targets;
		float m_width = 0.f, m_height = 0.f, m_x0 = 0.f, m_x1 = 0.f; // the 16:9 picture's sides
		float m_nextWidth = 0.f, m_nextHeight = 0.f, m_nextX0 = 0.f, m_nextX1 = 0.f;
		PointerState m_state;
		ImVec2 m_at{}, m_aimed{-1e6f, -1e6f};
		Rect m_last, m_pressed;
		float m_scrollWait = kScrollFirst;
		float m_turning = 0.f; // seconds left of a page turned by a button
		static constexpr float kScrollFirst = 0.2f, kScrollNext = 0.12f; // seconds
		bool m_carry = false, m_tick = false, m_swallow = false, m_byButtons = false, m_wasShown = false, m_down = false;
	};

	// A slide as buttons: up and down through a list, which follows the finger on the GamePad's screen; on the DualSense's
	// touch pad the focus goes the finger's way, to the sides too.
	void SlideToButtons(NavFrame& in);

	// The In-Game Menu's.
	Pointer& GamePointer();
	enum GameTarget : int
	{
		kTargetTile = 1,
		kTargetMore,
		kTargetRow,
		kTargetState,
		kTargetKey, // row * 100 + column
	};
}
