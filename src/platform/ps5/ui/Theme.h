// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher's theme: every colour, size, radius and timing in one place.
//
// The layout is designed at 1920x1080 ("logical" pixels) and scaled to the output (1080p: 1, 1440p:
// 1.333, 2160p: 2). Every number below is logical; Theme::S() turns it into output pixels.
//
// There is one look, the Wii U Menu's, in several colours: Interface > Theme picks the palette (Theme.cpp).
#pragma once

#include "imgui.h"

#include <cstdint>

namespace ps5::ui
{
	constexpr ImU32 Rgb(uint32_t rgb, uint8_t alpha = 255)
	{
		return IM_COL32((rgb >> 16) & 0xff, (rgb >> 8) & 0xff, rgb & 0xff, alpha);
	}

	// The colour with its alpha multiplied by `a` (fades; above 1 strengthens, up to opaque).
	ImU32 Fade(ImU32 colour, float a);
	// Linear mix of two colours, alpha included (t = 0: a, 1: b).
	ImU32 Mix(ImU32 a, ImU32 b, float t);

	enum class ThemeId : uint8_t; // Settings.h

	// The members' defaults are the white theme: near-white with a hint of green, grey ink, a turquoise accent.
	struct Palette
	{
		ImU32 background = Rgb(0xD2DBD4);
		ImU32 secondary = Rgb(0xF6FCF9);
		ImU32 panel = Rgb(0xFFFFFF);
		ImU32 accent = Rgb(0x00A9C6);
		ImU32 accentDeep = Rgb(0x0097B5);  // the darker end of the accent gradient (progress bars)
		ImU32 accentLight = Rgb(0x35CBE2); // the lighter end
		ImU32 accentText = Rgb(0x00849F);  // text and small marks in the accent, on a panel
		ImU32 selection = Rgb(0x1FC4E0);
		ImU32 text = Rgb(0x4A4F52);
		ImU32 textSecondary = Rgb(0x6E777B);
		ImU32 textOnAccent = Rgb(0xFFFFFF);
		ImU32 hairline = Rgb(0xD0D9D8);
		ImU32 chip = Rgb(0xE4EAE9);
		ImU32 shadow = Rgb(0x3C5058, 50);
		ImU32 disabled = Rgb(0xB8C4CF);
		ImU32 good = Rgb(0x1F8F47); // a game that runs
		ImU32 bad = Rgb(0xE5484D);	// a controller missing, an error
		ImU32 placeholderTop = Rgb(0xDDF3FB);
		ImU32 placeholderBottom = Rgb(0xB9E3F3);
		ImU32 placeholderText = Rgb(0x23566E);
		ImU32 placeholderLight = Rgb(0xFFFFFF, 120); // the soft disc
		ImU32 row = Rgb(0xF2F6F9, 160);	   // a list row at rest
		ImU32 dim = Rgb(0xD9E1DF, 180);	   // over the launcher, behind a dialog

		ImU32 glassTop = Rgb(0xFFFFFF, 235); // a panel's and a tile's face, lighter at the top
		ImU32 glassBottom = Rgb(0xD3DDDD, 225);
		ImU32 glassRim = Rgb(0xA9B8BA, 150);
		ImU32 glassLine = Rgb(0xFFFFFF, 230); // the bright line inside the rim
		ImU32 glassShadow = Rgb(0x3C5058, 70);
		ImU32 bubble = Rgb(0xFFFFFF, 246); // the chosen one's name, the page arrows, the corner
		ImU32 drift = Rgb(0xFFFFFF, 95);   // the shapes behind
		ImU32 driftHole = Rgb(0xDCE4E3, 110);
		ImU32 frameTop = Rgb(0x27B4CC); // the frame of what is chosen
		ImU32 frameBottom = Rgb(0x3FC6DB);
		ImU32 frameDeep = Rgb(0x1A93AC);
		ImU32 focusFace = Rgb(0xDDF5FA); // a chosen row's face
		ImU32 tileTop = Rgb(0xE2E6E6), tileBottom = Rgb(0xFFFFFF); // Settings' large tile
		ImU32 mark = Rgb(0xA8B0B2);		 // a page's mark at rest
	};

	const Palette& PaletteOf(ThemeId id);
	// The palette of the interface, the In-Game Menu and the software keyboard. The launcher sets it from
	// the setting each frame; a game, whose renderer draws on its own thread, keeps the last one.
	void SetActiveTheme(ThemeId id);
	const Palette& ActivePalette();

	// Logical sizes (1920x1080 layout).
	struct Metrics
	{
		float logoSide = 138.f; // Home's logo
		// the size a game's icon is loaded at, for every screen: one picture
		float tileW = 262.f;
		float tileH = 274.f;
		float tileInset = 6.f;
		float tileFocusScale = 1.045f;

		// hint bar
		float hintY = 1034.f;
		float glyph = 34.f;

		// type sizes (logical px)
		float fontTitle = 38.f;
		float fontLarge = 30.f;
		float fontBody = 26.f;
		float fontSmall = 22.f;
		float fontTiny = 18.f;
		float fontChip = 28.f;
		float fontHint = 27.f;
	};

	// Timings (seconds).
	struct Timing
	{
		float focus = 0.14f;      // focus scale / glow ease
		float page = 0.28f;       // grid page slide
		float repeatDelay = 0.38f;
		float repeatRate = 0.075f;
		float splash = 1.1f;
		float toast = 3.5f;
	};

	class Theme
	{
	public:
		Palette colours;
		Metrics m;
		Timing t;
		// Everything placed with P stands this much lower (logical px): the pages' numbers leave room
		// for a header there is none of (Launcher.cpp, PageShift).
		float shiftY = 0.f;

		// Output size → scale (the layout is 1920x1080; other aspects are letterboxed horizontally).
		void SetOutput(float width, float height);
		float S(float logical) const { return logical * m_scale; }
		ImVec2 P(float x, float y) const { return ImVec2(m_originX + x * m_scale, m_originY + (y + shiftY) * m_scale); }
		float Scale() const { return m_scale; }
		float OutputW() const { return m_outW; }
		float OutputH() const { return m_outH; }

	private:
		float m_scale = 1.f;
		float m_originX = 0.f;
		float m_originY = 0.f;
		float m_outW = 1920.f;
		float m_outH = 1080.f;
	};

	// Easing for the animations (t in 0..1).
	float EaseOutCubic(float t);
	float EaseInOutCubic(float t);
	// Frame-rate independent approach of `current` to `target` (time constant `tau` seconds).
	float Approach(float current, float target, float dt, float tau);
}
