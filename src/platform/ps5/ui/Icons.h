// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher's icons and the DualSense button glyphs, drawn as vectors.
//
// Drawn with ImDrawList primitives at any size, so there is no icon font to bake per size, no texture,
// and nothing taken from anyone's artwork. The button glyphs follow the DualSense's shapes (cross,
// circle, square, triangle; the D-pad; the Options and touch pad buttons; L1/R1/L2/R2 as labelled
// pills), in the interface's own colours.
#pragma once

#include "imgui.h"

namespace ps5::ui
{
	enum class Icon
	{
		Home,
		Grid,
		Gear,
		Info,
		Gamepad,
		Play,
		Download,
		Globe,
		Clock,
		ChevronLeft,
		ChevronRight,
		Calendar,
		Tag,
		Folder,
		Refresh,
		Power,
		Star,
		Sliders,
		Display,
		Chip,
		Person,
		Speaker,
		Camera,
	};

	enum class Glyph
	{
		Cross,
		Circle,
		Square,
		Triangle,
		DPad,
		Options,
		TouchPad,
		TouchPadLeft,
		TouchPadRight,
		L1,
		R1,
		L2,
		R2,
		LeftStick,
	};

	// `centre` and `size` (the icon's box edge) in output pixels.
	// `cutout`: the colour of the marks inside filled icons (the background they sit on; the filled ones
	// need it, the others ignore it).
	void DrawIcon(ImDrawList* dl, Icon icon, ImVec2 centre, float size, ImU32 colour, ImU32 cutout = IM_COL32(255, 255, 255, 255));
	// A button glyph; `font` labels the shoulder buttons.
	void DrawGlyph(ImDrawList* dl, Glyph glyph, ImVec2 centre, float size, ImU32 colour, ImFont* font);
	// The width a glyph takes at `size` (the shoulder pills are wider than tall).
	float GlyphWidth(Glyph glyph, float size);
}
