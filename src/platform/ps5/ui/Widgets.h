// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher's widgets: panel, tab pill, button, badge, chip, cover tile, hint item.
// Each draws one element in its state; focus and animation amounts come from the caller.
#pragma once

#include "ui/ArtworkLoader.h"
#include "ui/DrawKit.h"
#include "ui/Fonts.h"
#include "ui/Icons.h"
#include "ui/Pointer.h"
#include "ui/Theme.h"

namespace ps5::ui
{
	struct Ctx
	{
		ImDrawList* dl = nullptr;
		const Theme* theme = nullptr;
		const Fonts* fonts = nullptr;
		float time = 0.f; // seconds since start (pulses)
		bool reducedMotion = false;
		// The launcher's pages: what Circle does is in the dark corner, the other hints stand right of it.
		// Hint keeps Circle's label here, and the corner is drawn after them.
		bool cornerHints = false;
		mutable const char* corner = nullptr;
		Pointer* pointer = nullptr; // the Wii Remote's cursor; may be null
		// What can be chosen, while it is drawn (Pointer.h): the focus `value` in `focus`; or `aim`; or only a button.
		void Point(const Rect& r, int* focus, int value, uint32_t button = kCross) const { if (pointer) pointer->Add({r, button, focus, value, 0, false, {}}); }
		void Point(const Rect& r, std::function<void()> aim, uint32_t button = kCross) const { if (pointer) pointer->Add({r, button, nullptr, 0, 0, false, std::move(aim)}); }
		void PointButton(const Rect& r, uint32_t button) const { if (pointer) pointer->Add({r, button, nullptr, 0, 0, false, {}}); }
		// A list with more above or below what is shown: the cursor just past its edge moves it on.
		void PointMore(const Rect& list, bool above, bool below) const
		{
			if (pointer && above)
				pointer->Add({Rect(list.x0, list.y0 - S(46.f), list.x1, list.y0), kUp, nullptr, 0, 0, true, {}});
			if (pointer && below)
				pointer->Add({Rect(list.x0, list.y1, list.x1, list.y1 + S(46.f)), kDown, nullptr, 0, 0, true, {}});
		}
		void PointGame(const Rect& r, int kind, int value) const { if (pointer) pointer->Add({r, kCross, nullptr, value, kind, false, {}}); }

		const Palette& C() const { return theme->colours; }
		const Metrics& M() const { return theme->m; }
		float S(float v) const { return theme->S(v); }
		ImVec2 P(float x, float y) const { return theme->P(x, y); }
		Rect R(float x0, float y0, float x1, float y1) const
		{
			const ImVec2 a = P(x0, y0), b = P(x1, y1);
			return Rect(a.x, a.y, b.x, b.y);
		}
		ImFont* F(Weight w, float logical) const { return fonts->Get(w, logical); }
	};

	// The surfaces every screen is made of, the In-Game Menu and the keyboards too: the Wii U Menu's glass and
	// coloured frames. `s`: output pixels per logical one; `a`: alpha.
	namespace look
	{
		// The most a corner is rounded: the Wii U Menu has rounded squares, not pills.
		float Round(float radius, float s);
		// A panel, a tile, a key.
		void Raised(ImDrawList* dl, const Palette& p, const Rect& r, float radius, float s, float a = 1.f, float shadow = 1.f);
		// The row, tile or key in focus, before its text.
		void Focus(ImDrawList* dl, const Palette& p, const Rect& r, float radius, float s, float a = 1.f);
		// What is on or can be pressed: the accent, with a bright line inside.
		void Filled(ImDrawList* dl, const Palette& p, const Rect& r, float radius, float s, float a = 1.f);
	}

	namespace widget
	{
		// The whole screen behind a page.
		void PageBackground(const Ctx& c);
		// The Wii U Menu's: its light and the faint shapes that drift (WiiUHome.cpp).
		void WiiUBackground(const Ctx& c);
		// A floating panel: soft shadow, translucent or opaque white, hairline.
		void Panel(const Ctx& c, const Rect& r, float radius, bool translucent = true, float shadowStrength = 1.f);
		// Selection outline and glow around `r` (amount 0..1).
		void Selection(const Ctx& c, const Rect& r, float radius, float amount);
		// A list's row, in focus or at rest.
		void Row(const Ctx& c, const Rect& r, bool focus);
		void Row(const Ctx& c, const Rect& r, int index, int* focus); // the same, and the cursor can choose it
		// A keyboard's key; one of a few choices side by side.
		void Key(const Ctx& c, const Rect& r, bool on);
		void Choice(const Ctx& c, const Rect& r, bool on);
		// A sentence's shape for a few seconds.
		void Message(const Ctx& c, const Rect& r, float alpha);
		// The Wii U Menu's button, a shape in the colour of what it opens (WiiUIcons.cpp): the dock, the header, a page's title.
		// `flash`: how white it is (0..1).
		void ColourButton(const Ctx& c, const Rect& r, Icon icon, float focus, float flash = 0.f);
		// A page's title, with its button to the left.
		void PageTitle(const Ctx& c, Icon icon, const char* text);
		// A dialog's panel with its title centred over a line.
		void Dialog(const Ctx& c, float x0, float y0, float x1, float y1, const char* title);
		// The Wii U Menu's page arrow (its middle at `x`, `y`, logical; `scale` 1: Home's), and the dark corner at the
		// lower left with what Circle does (WiiUHome.cpp).
		void PageArrow(const Ctx& c, bool right, float x, float y, float scale, bool shown);
		void BackCorner(const Ctx& c, const char* label);
		// The Wii U Menu's dark bar at a dialog's foot: the button that closes it. `x`, `y`: its centre, logical.
		void CloseBar(const Ctx& c, float x, float y, Glyph glyph, const char* label);
		// A grey chip with an optional icon; returns its width.
		float Chip(const Ctx& c, ImVec2 pos, float height, const char* text, bool withIcon, Icon icon, bool filled);
		// A list action (icon + label), with a focus pill.
		void ActionRow(const Ctx& c, const Rect& r, Icon icon, const char* label, bool enabled, float focus);
		// The placeholder for a title without art (or while it loads).
		void Placeholder(const Ctx& c, const Rect& r, float radius, const char* name, bool loading, float logicalFont);
		// A hint: glyph + label at `x` (left) or ending at `x` (right); returns the width used.
		float Hint(const Ctx& c, float x, float y, Glyph glyph, const char* label, bool alignRight);
	}
}
