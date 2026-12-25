#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - where the Wii U's two screens go on the one TV picture (Graphics > GamePad Layout). The
// layouts are those of Cemu's libretro and Switch forks (side by side, one above the other, one in a
// corner of the other); this arithmetic is my own. Plain C++, no Cemu: ps5/tests/screen_layout_test.cpp.
//
// The main screen is the one Cemu's screen toggle picks (the TV's until it is toggled), the second
// screen the other one. The second screen's size is a share of the picture's width (its height in Top
// and Bottom), and its position one of four corners: Side by Side takes the corner's left or right, Top
// and Bottom its top or bottom. Each screen keeps its shape in the space it has.

#include <algorithm>
#include <cstdint>

namespace ps5::screens
{
	enum class Layout : uint8_t
	{
		OneScreen, // Cemu's: the main screen fills the TV
		SideBySide,
		TopAndBottom,
		PictureInPicture,
	};
	enum class Corner : uint8_t
	{
		TopLeft,
		TopRight,
		BottomLeft,
		BottomRight,
	};

	struct Rect
	{
		int x = 0, y = 0, w = 0, h = 0;
		bool Empty() const { return w <= 0 || h <= 0; }
		bool operator==(const Rect&) const = default;
	};
	struct Size
	{
		int w = 0, h = 0;
	};

	struct Settings
	{
		Layout layout = Layout::OneScreen;
		Corner corner = Corner::BottomRight;
		int percent = 33;

		// One word, so that the GPU thread never sees half a change.
		uint32_t Pack() const { return static_cast<uint32_t>(layout) | static_cast<uint32_t>(corner) << 8 | static_cast<uint32_t>(percent) << 16; }
		static Settings Unpack(uint32_t word)
		{
			Settings s;
			s.layout = static_cast<Layout>(std::min<uint32_t>(word & 0xFF, 3));
			s.corner = static_cast<Corner>(std::min<uint32_t>(word >> 8 & 0xFF, 3));
			s.percent = std::clamp<int>(static_cast<int>(word >> 16 & 0xFF), 10, 50);
			return s;
		}
	};

	// The largest picture of the shape of `picture` in the middle of `space`.
	inline Rect Fit(const Rect& space, Size picture)
	{
		const int64_t pw = std::max(picture.w, 1), ph = std::max(picture.h, 1);
		Rect r = space;
		if (space.w * ph > space.h * pw)
			r.w = static_cast<int>((space.h * pw + ph / 2) / ph);
		else
			r.h = static_cast<int>((space.w * ph + pw / 2) / pw);
		r.x += (space.w - r.w) / 2;
		r.y += (space.h - r.h) / 2;
		return r;
	}

	struct Places
	{
		Rect main, second;
		// The parts of the TV picture the main screen may draw on: all of it but the second screen's place,
		// so it does not matter which of the two a game sends first (empty ones left out).
		Rect clip[4];
		int clips = 0;
	};

	// What the renderer is told of one screen's quad (LatteRenderTarget.cpp, VulkanRenderer::DrawBackbufferQuad)
	struct Part
	{
		Rect rect;
		Rect clip[4]; // drawn once in each
		int clips = 0;
		bool main = false;
		bool gamePad = false; // the GamePad's picture: its own sRGB and gamma
		bool clear = false;	  // the first of the image: the rest of it is black
	};

	inline Places Place(const Settings& s, Size output, Size main, Size second)
	{
		Places p;
		const Rect all{0, 0, output.w, output.h};
		const bool right = s.corner == Corner::TopRight || s.corner == Corner::BottomRight;
		const bool bottom = s.corner == Corner::BottomLeft || s.corner == Corner::BottomRight;
		switch (s.layout)
		{
		case Layout::SideBySide:
		{
			const int w = output.w * s.percent / 100;
			p.second = Fit({right ? output.w - w : 0, 0, w, output.h}, second);
			p.main = Fit({right ? 0 : w, 0, output.w - w, output.h}, main);
			break;
		}
		case Layout::TopAndBottom:
		{
			const int h = output.h * s.percent / 100;
			p.second = Fit({0, bottom ? output.h - h : 0, output.w, h}, second);
			p.main = Fit({0, bottom ? 0 : h, output.w, output.h - h}, main);
			break;
		}
		case Layout::PictureInPicture:
		{
			const int gap = output.h / 36; // 30 lines of 1080, clear of a TV's cut-off edge
			const int w = output.w * s.percent / 100;
			p.second = Fit({0, 0, w, output.h / 2}, second);
			p.second.x = right ? output.w - gap - p.second.w : gap;
			p.second.y = bottom ? output.h - gap - p.second.h : gap;
			p.main = Fit(all, main);
			break;
		}
		case Layout::OneScreen: p.main = Fit(all, main); break;
		}
		const auto add = [&p](const Rect& r) {
			if (!r.Empty())
				p.clip[p.clips++] = r;
		};
		if (p.second.Empty())
			add(all);
		else
		{
			const Rect& q = p.second;
			add({0, 0, output.w, q.y});
			add({0, q.y + q.h, output.w, output.h - q.y - q.h});
			add({0, q.y, q.x, q.h});
			add({q.x + q.w, q.y, output.w - q.x - q.w, q.h});
		}
		return p;
	}
}
