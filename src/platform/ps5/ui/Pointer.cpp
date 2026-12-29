// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the Wii Remote's cursor (Pointer.h). The hand is my own drawing.

#include "ui/Pointer.h"

#include "ui/Theme.h"

#include <cmath>
#include <utility>

namespace ps5::ui
{
	Pointer& GamePointer()
	{
		static Pointer pointer;
		return pointer;
	}

	void Pointer::Begin(float width, float height, float x0, float x1)
	{
		m_nextWidth = width;
		m_nextHeight = height;
		m_nextX0 = x0;
		m_nextX1 = x1;
		m_making.clear();
	}

	void Pointer::Add(Target target)
	{
		m_making.push_back(std::move(target));
	}

	void Pointer::End()
	{
		std::lock_guard lock(m_mutex);
		m_width = m_nextWidth;
		m_height = m_nextHeight;
		m_x0 = m_nextX0;
		m_x1 = m_nextX1;
		m_targets.swap(m_making);
	}

	const Pointer::Target* Pointer::Find(ImVec2 at) const
	{
		for (auto t = m_targets.rbegin(); t != m_targets.rend(); ++t) // the last drawn is on top
			if (at.x >= t->r.x0 && at.x < t->r.x1 && at.y >= t->r.y0 && at.y < t->r.y1)
				return &*t;
		return nullptr;
	}

	NavFrame Pointer::Apply(NavFrame in, const std::function<void(const Target&)>& aim)
	{
		std::lock_guard lock(m_mutex);
		m_state = in.pointer;
		in.pointed = in.pointLeft = false;
		const auto same = [](const Rect& a, const Rect& b) { return std::abs(a.x0 - b.x0) < 2.f && std::abs(a.y0 - b.y0) < 2.f && std::abs(a.x1 - b.x1) < 2.f && std::abs(a.y1 - b.y1) < 2.f; };
		if (m_swallow)
		{
			if (in.held & kCross)
				in.held &= ~kCross;
			else
				m_swallow = false;
		}
		if (!in.pointer.shown || m_width <= 0.f)
		{
			m_wasShown = m_down = false;
			m_last = Rect();
			return in;
		}
		m_at = ImVec2(m_x0 + (m_x1 - m_x0) * in.pointer.x, m_height * in.pointer.y);
		if (!m_wasShown)
			m_aimed = ImVec2(-1e6f, -1e6f);
		m_wasShown = true;
		const float moved = std::hypot(m_at.x - m_aimed.x, m_at.y - m_aimed.y);
		m_turning = in.repeated & (kL2 | kR2) ? 0.4f : std::max(0.f, m_turning - in.dt);
		if (in.repeated & (kUp | kDown | kLeft | kRight | kL2 | kR2)) // buttons move the focus: the cursor waits until it is moved
		{
			m_byButtons = true;
			m_aimed = m_at;
			return in;
		}
		if (m_turning > 0.f && !in.Pressed(kCross)) // a list still slides to its next page: what passes under the cursor is not meant
		{
			m_aimed = m_at;
			return in;
		}
		if (moved > m_height * (m_byButtons ? 0.03f : 0.006f))
			m_byButtons = false;
		if (m_byButtons)
			return in;
		const bool press = in.Pressed(kCross) && in.pointer.a;
		const Target* hit = Find(m_at);
		if (hit && hit->scroll)
		{
			m_scrollWait -= in.dt;
			in.pressed &= ~kCross;
			in.repeated &= ~kCross;
			if (m_scrollWait <= 0.f)
			{
				m_scrollWait = kScrollNext;
				in.pressed |= hit->button;
				in.repeated |= hit->button;
			}
			m_aimed = m_at;
			m_last = Rect();
			return in;
		}
		m_scrollWait = kScrollFirst;
		const auto go = [&] {
			m_aimed = m_at;
			if (hit && !same(hit->r, m_last))
				m_tick = true;
			m_last = hit ? hit->r : Rect();
			if (!hit || (!hit->button && !press))
				return;
			if (hit->focus)
				*hit->focus = hit->value;
			if (hit->aim)
				hit->aim();
			else if (!hit->focus && aim)
				aim(*hit);
		};
		if (press)
		{
			go();
			if (!hit || hit->button != kCross)
			{
				in.pressed &= ~kCross;
				in.repeated &= ~kCross;
				in.held &= ~kCross;
				m_swallow = true;
				if (hit)
				{
					in.pressed |= hit->button;
					in.repeated |= hit->button;
					in.held |= hit->button;
				}
				return in;
			}
			m_pressed = hit->r;
			m_down = true;
		}
		else if ((!(in.held & kCross) || !in.pointer.a || m_carry) && moved > m_height * 0.006f)
			go();
		in.pointed = m_down;
		in.pointLeft = m_down && !m_carry && (!hit || !same(hit->r, m_pressed));
		if (!(in.held & kCross))
			m_down = false;
		return in;
	}

	bool Pointer::Shown() const
	{
		std::lock_guard lock(m_mutex);
		return m_state.shown;
	}

	ImVec2 Pointer::At() const
	{
		std::lock_guard lock(m_mutex);
		return m_at;
	}

	uint32_t Pointer::Over() const
	{
		std::lock_guard lock(m_mutex);
		const Target* hit = m_state.shown ? Find(m_at) : nullptr;
		return hit ? hit->button : 0;
	}

	bool Pointer::TakeTick()
	{
		std::lock_guard lock(m_mutex);
		return std::exchange(m_tick, false);
	}

	void Pointer::Draw(ImDrawList* dl, float scale) const
	{
		PointerState state;
		ImVec2 at;
		{
			std::lock_guard lock(m_mutex);
			state = m_state;
			at = m_at;
		}
		if (!state.shown)
			return;
		// A glove, its forefinger's tip on the point; the units are 1080p pixels, up is negative.
		const float s = scale * (state.a ? 0.92f : 1.f), c = std::cos(state.roll) * s, n = std::sin(state.roll) * s;
		const auto p = [&](float x, float y) { return ImVec2(at.x + x * c - y * n, at.y + x * n + y * c); };
		const auto bone = [&](float x0, float y0, float x1, float y1, float r, ImU32 colour) {
			const ImVec2 a = p(x0, y0), b = p(x1, y1);
			dl->AddCircleFilled(a, r * s, colour, 32);
			dl->AddCircleFilled(b, r * s, colour, 32);
			const float length = std::max(0.001f, std::hypot(b.x - a.x, b.y - a.y));
			const ImVec2 side(-(b.y - a.y) / length * r * s, (b.x - a.x) / length * r * s);
			dl->AddQuadFilled(ImVec2(a.x + side.x, a.y + side.y), ImVec2(b.x + side.x, b.y + side.y), ImVec2(b.x - side.x, b.y - side.y), ImVec2(a.x - side.x, a.y - side.y), colour);
		};
		const bool closed = state.a && m_carry;
		struct Bone
		{
			float x0, y0, x1, y1, r;
		};
		const Bone hand[] = {
			{2.f, closed ? 44.f : 12.f, 4.f, 78.f, 12.f}, // the forefinger
			{27.f, 54.f, 27.f, 80.f, 12.f},
			{49.f, 59.f, 48.f, 84.f, 11.5f},
			{69.f, 67.f, 66.f, 88.f, 10.5f},
			{-22.f, closed ? 78.f : 70.f, -4.f, 98.f, 11.f}, // the thumb
			{12.f, 90.f, 56.f, 92.f, 20.f},	// the palm
			{16.f, 104.f, 50.f, 106.f, 22.f},
		};
		const ImU32 dark = Rgb(0x1E4E66), white = Rgb(0xFFFFFF), shade = Rgb(0xBFD6E0), cuff = ActivePalette().accent;
		// a soft shadow under it, the outline, then the glove
		kit::SoftShadow(dl, Rect(p(32.f, 0).x - 44.f * s, p(0, 78.f).y - 40.f * s, p(32.f, 0).x + 44.f * s, p(0, 78.f).y + 48.f * s), 30.f * s, 22.f * s, IM_COL32(0, 0, 0, 70), true);
		bone(14.f, 134.f, 52.f, 135.f, 15.5f, dark);
		for (const Bone& b : hand)
			bone(b.x0, b.y0, b.x1, b.y1, b.r + 4.5f, dark);
		bone(14.f, 134.f, 52.f, 135.f, 11.f, cuff);
		for (const Bone& b : hand)
			bone(b.x0, b.y0, b.x1, b.y1, b.r, white);
		// between the fingers
		bone(15.5f, 58.f, 16.f, 80.f, 1.6f, shade);
		bone(38.5f, 62.f, 38.f, 84.f, 1.6f, shade);
		bone(59.5f, 69.f, 57.5f, 88.f, 1.6f, shade);
	}
}
