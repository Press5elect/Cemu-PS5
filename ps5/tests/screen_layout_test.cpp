// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - vulkan/ScreenLayout.h: the two screens on the TV picture. For every layout, corner and size,
// at 1080, 1440 and 2160 lines, with either screen as the main one: both inside the picture, each in its
// own shape, neither over the other, and every pixel of the picture either the second screen's or open to
// the main one, never both.

#include "vulkan/ScreenLayout.h"

#include <cmath>
#include <cstdio>
#include <vector>

using namespace ps5::screens;

static int s_checks = 0, s_failed = 0;
static void Check(bool ok, const char* what)
{
	++s_checks;
	if (ok)
		return;
	if (++s_failed <= 20)
		std::printf("screen layout: FAILED: %s\n", what);
}

static bool Inside(const Rect& r, Size out) { return r.x >= 0 && r.y >= 0 && r.x + r.w <= out.w && r.y + r.h <= out.h && !r.Empty(); }
static bool Shape(const Rect& r, Size s) { return std::abs(static_cast<double>(r.w) * s.h / s.w - r.h) <= 1.0; }
static bool Apart(const Rect& a, const Rect& b) { return a.x + a.w <= b.x || b.x + b.w <= a.x || a.y + a.h <= b.y || b.y + b.h <= a.y; }

int main()
{
	const Size tv{1280, 720}, pad{854, 480};
	for (const Size out : {Size{1920, 1080}, Size{2560, 1440}, Size{3840, 2160}})
		for (int swapped = 0; swapped < 2; ++swapped)
			for (int layout = 1; layout < 4; ++layout)
				for (int corner = 0; corner < 4; ++corner)
					for (const int percent : {20, 25, 33, 40, 50})
					{
						Settings s{static_cast<Layout>(layout), static_cast<Corner>(corner), percent};
						const Settings back = Settings::Unpack(s.Pack());
						Check(back.layout == s.layout && back.corner == s.corner && back.percent == s.percent, "kept in one word");
						const Size main = swapped ? pad : tv, second = swapped ? tv : pad;
						const Places p = Place(s, out, main, second);
						Check(Inside(p.main, out) && Inside(p.second, out), "both screens inside the picture");
						Check(Shape(p.main, main) && Shape(p.second, second), "each screen in its shape");
						if (s.layout != Layout::PictureInPicture)
							Check(Apart(p.main, p.second), "side by side: not one over the other");
						const bool right = corner & 1, bottom = corner & 2;
						if (s.layout == Layout::SideBySide)
							Check(right == (p.second.x > p.main.x), "on the corner's side");
						if (s.layout == Layout::TopAndBottom)
							Check(bottom == (p.second.y > p.main.y), "at the corner's height");
						if (s.layout == Layout::PictureInPicture)
							Check(right == (p.second.x > out.w / 2 - p.second.w / 2) && bottom == (p.second.y > out.h / 2 - p.second.h / 2), "in the corner");
						// the clip rectangles and the second screen together are the whole picture, once
						int64_t area = static_cast<int64_t>(p.second.w) * p.second.h;
						std::vector<Rect> all(p.clip, p.clip + p.clips);
						all.push_back(p.second);
						for (int i = 0; i < p.clips; ++i)
							area += static_cast<int64_t>(p.clip[i].w) * p.clip[i].h;
						bool apart = true;
						for (size_t i = 0; i < all.size(); ++i)
							for (size_t j = i + 1; j < all.size(); ++j)
								apart = apart && Apart(all[i], all[j]);
						Check(apart && area == static_cast<int64_t>(out.w) * out.h, "every pixel belongs to one of them");
					}
	const Places one = Place({}, {3840, 2160}, tv, pad);
	Check(one.main == Rect{0, 0, 3840, 2160} && one.second.Empty() && one.clips == 1, "One Screen: the main screen fills the picture");
	const Places old = Place({}, {3840, 2160}, {640, 480}, pad);
	Check(old.main == Rect{480, 0, 2880, 2160}, "a 4:3 picture keeps its shape");
	Check(Settings::Unpack(0xFFFFFFFF).percent == 50 && Settings::Unpack(0).percent == 10, "a damaged word gives a size that can be drawn");
	std::printf("screen layout: %d checks, %d failed\n", s_checks, s_failed);
	return s_failed ? 1 : 0;
}
