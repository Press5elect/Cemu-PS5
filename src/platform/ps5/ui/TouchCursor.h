#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the touch cursor: the DualSense's touch pad is the whole of the GamePad's touch screen, so a
// finger at (u, v) of the pad is at (u, v) of the GamePad's picture, wherever that is on the TV.

#include "imgui.h"

#include <algorithm>
#include <cstdint>

namespace ps5::ui
{
	// rect: the picture's place, x, y, width and height, 16 bits each from the top (g_ps5PadPictureRect)
	inline ImVec2 TouchPoint(uint64_t rect, float u, float v)
	{
		return {static_cast<float>(rect >> 48 & 0xFFFF) + std::clamp(u, 0.f, 1.f) * static_cast<float>(rect >> 16 & 0xFFFF),
				static_cast<float>(rect >> 32 & 0xFFFF) + std::clamp(v, 0.f, 1.f) * static_cast<float>(rect & 0xFFFF)};
	}

	inline void DrawTouchCursor(ImDrawList* list, uint64_t rect, float u, float v, float screenHeight)
	{
		const ImVec2 at = TouchPoint(rect, u, v);
		const float s = screenHeight / 1080.f;
		// a light ring with a dark edge, seen on any picture, and the point itself
		list->AddCircle(at, 17.f * s, IM_COL32(0, 0, 0, 150), 40, 8.f * s);
		list->AddCircle(at, 17.f * s, IM_COL32(255, 255, 255, 235), 40, 4.f * s);
		list->AddCircleFilled(at, 4.f * s, IM_COL32(255, 255, 255, 235), 16);
	}
}
