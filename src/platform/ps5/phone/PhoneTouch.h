// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Phone GamePad: the phone's finger as the GamePad's touch screen.
//
// The phone's events come over the network in bursts and a game looks at the touch screen once a picture,
// so a tap that came and went between two looks would be lost. Each touch and each release is therefore
// held for at least kHoldUs before the next one is given; a movement is given at once.
#pragma once

#include <algorithm>
#include <cstdint>
#include <deque>
#include <mutex>

namespace ps5::phone
{
	struct TouchPoint
	{
		bool down = false;
		float x = 0.f, y = 0.f; // 0..1 across the touch screen, from the top left
	};

	class TouchQueue
	{
	public:
		static constexpr uint64_t kHoldUs = 50000; // three pictures at 60 a second
		static constexpr size_t kMost = 16;

		void Down(float x, float y)
		{
			std::lock_guard lock(m_mutex);
			Push({true, std::clamp(x, 0.f, 1.f), std::clamp(y, 0.f, 1.f)});
		}
		void Up()
		{
			std::lock_guard lock(m_mutex);
			const TouchPoint last = Last();
			if (last.down)
				Push({false, last.x, last.y});
		}
		// The phone is gone, or the game must not see it: nothing touched, nothing waiting.
		void Clear()
		{
			std::lock_guard lock(m_mutex);
			m_waiting.clear();
			m_now.down = false;
		}
		// What the touch screen has at this moment.
		TouchPoint Get(uint64_t nowUs)
		{
			std::lock_guard lock(m_mutex);
			while (!m_waiting.empty())
			{
				const TouchPoint& next = m_waiting.front();
				if (next.down != m_now.down)
				{
					if (m_since != 0 && nowUs - m_since < kHoldUs)
						break;
					m_since = nowUs;
				}
				m_now = next;
				m_waiting.pop_front();
			}
			return m_now;
		}

	private:
		TouchPoint Last() const { return m_waiting.empty() ? m_now : m_waiting.back(); }
		void Push(const TouchPoint& p)
		{
			// a movement replaces the one before it that no one has seen; the first point of a touch stays
			if (p.down && m_waiting.size() >= 2 && m_waiting.back().down && m_waiting[m_waiting.size() - 2].down)
				m_waiting.back() = p;
			else if (m_waiting.size() < kMost)
				m_waiting.push_back(p);
			else if (!p.down)
				m_waiting.back() = p; // full: the release is never the one lost
		}

		std::mutex m_mutex;
		std::deque<TouchPoint> m_waiting;
		TouchPoint m_now;
		uint64_t m_since = 0;
	};

	// Two touch screens for one GamePad, the DualSense's touch pad and the phone: the one touched first has
	// it until it is let go.
	class TouchOwner
	{
	public:
		enum class Who : uint8_t
		{
			None,
			Pad,
			Phone,
		};
		Who Update(bool pad, bool phone)
		{
			if ((m_who == Who::Pad && !pad) || (m_who == Who::Phone && !phone))
				m_who = Who::None;
			if (m_who == Who::None)
				m_who = pad ? Who::Pad : phone ? Who::Phone : Who::None;
			return m_who;
		}

	private:
		Who m_who = Who::None;
	};
}
