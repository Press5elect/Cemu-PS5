// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher's icons, drawn with ImDrawList primitives at any size, and the DualSense's buttons.
//
// The buttons are "PS5 Button Icons and Controls" by Zacksly (CC BY 3.0) as a font (ps5/tools/make-button-font.py),
// which every font of the interface has merged in: DrawGlyph draws one, and a sentence can hold one (UI_CROSS and
// the others below).
#pragma once

#include "imgui.h"
#include "ui/ButtonText.h"

#include <string>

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

	// The order of ps5/tools/make-button-font.py: the character U+E000 + n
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
		RightStick,
		L3,
		R3,
		Up,
		Down,
		Left,
		Right,
		LeftStickUp,
		LeftStickDown,
		LeftStickLeft,
		LeftStickRight,
		RightStickUp,
		RightStickDown,
		RightStickLeft,
		RightStickRight,
		LeftStickUpDown,
		LeftStickLeftRight,
		RightStickUpDown,
		RightStickLeftRight,
		Create,
		kCount,
	};
	// The same in a text, for the ones the interface's sentences name

	// How the buttons' font is merged into one of the interface's: a face button's height and how far under the
	// line it reaches, both in the text's size.
	constexpr float kGlyphInText = 0.86f, kGlyphDrop = 0.07f;
	inline constexpr ImWchar kGlyphRange[] = {0xE000, 0xE03F, 0};	 // PS5Buttons.ttf
	inline constexpr ImWchar kWiiUGlyphRange[] = {0xE040, 0xE07F, 0}; // WiiUButtons.ttf: the same places, 0x40 on

	// `centre` and `size` (the icon's box edge) in output pixels.
	// `cutout`: the colour of the marks inside filled icons (the background they sit on; the filled ones
	// need it, the others ignore it).
	void DrawIcon(ImDrawList* dl, Icon icon, ImVec2 centre, float size, ImU32 colour, ImU32 cutout = IM_COL32(255, 255, 255, 255));
	// A button; `font`: one of the interface's of about size / kGlyphInText (Ctx::F, not much smaller: it would blur).
	// `size`: a face button's height, the others to its scale.
	// `dualSense`: that one's, whatever the pages show.
	void DrawGlyph(ImDrawList* dl, Glyph glyph, ImVec2 centre, float size, ImU32 colour, ImFont* font, bool dualSense = false);
	float GlyphWidth(Glyph glyph, float size, ImFont* font, bool dualSense = false);
	// The button of a mapping's name (PadButtonName, Cemu's names of the axes: "Y-Axis-"); false: another controller's.
	bool GlyphOf(const std::string& buttonName, Glyph& glyph);
}
