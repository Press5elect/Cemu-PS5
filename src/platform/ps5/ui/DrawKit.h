// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher's draw kit: what Dear ImGui's draw list lacks for the mockup's look.
//
// Soft shadows and glows are meshes, not textures: the rounded rectangle's outline offset outwards in
// a few rings whose vertex alpha falls to zero (the same trick as ImGui's own anti-aliased fringe, with
// the font atlas's white pixel as the texture). So the kit needs no asset, no alpha texture (Cemu's
// GenerateTexture is RGB only) and no new pipeline, and every call is renderer-agnostic: it only adds
// to an ImDrawList. Only calls that exist in both ImGui 1.89.5 (Cemu's pin) and 1.92+ are used.
#pragma once

#include "imgui.h"

#include <cstdint>

namespace ps5::ui
{
	struct Texture;

	struct Rect
	{
		float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
		Rect() = default;
		Rect(float ax0, float ay0, float ax1, float ay1) : x0(ax0), y0(ay0), x1(ax1), y1(ay1) {}
		static Rect XYWH(float x, float y, float w, float h) { return Rect(x, y, x + w, y + h); }
		float W() const { return x1 - x0; }
		float H() const { return y1 - y0; }
		ImVec2 Min() const { return ImVec2(x0, y0); }
		ImVec2 Max() const { return ImVec2(x1, y1); }
		ImVec2 Centre() const { return ImVec2((x0 + x1) * 0.5f, (y0 + y1) * 0.5f); }
		Rect Expand(float d) const { return Rect(x0 - d, y0 - d, x1 + d, y1 + d); }
		Rect Offset(float dx, float dy) const { return Rect(x0 + dx, y0 + dy, x1 + dx, y1 + dy); }
		// Scaled about its centre.
		Rect ScaleAbout(float s) const
		{
			const ImVec2 c = Centre();
			const float hw = W() * 0.5f * s, hh = H() * 0.5f * s;
			return Rect(c.x - hw, c.y - hh, c.x + hw, c.y + hh);
		}
	};

	namespace kit
	{
		// Which controller's buttons the texts show (ButtonText.h); the DualSense's at first. Any thread.
		void ShowWiiUButtons(bool on);
		bool WiiUButtons();

		void RoundedRect(ImDrawList* dl, const Rect& r, float radius, ImU32 colour);
		void RoundedRectOutline(ImDrawList* dl, const Rect& r, float radius, ImU32 colour, float thickness);
		// A vertical (or, with horizontal = true, left-to-right) gradient on a rounded rectangle.
		void GradientRect(ImDrawList* dl, const Rect& r, float radius, ImU32 from, ImU32 to, bool horizontal = false);

		// A soft shadow under a rounded rectangle: `blur` wide, falling off smoothly; `fillInside` also
		// fills the shape (for opaque panels; translucent panels leave it out so it does not show through).
		void SoftShadow(ImDrawList* dl, const Rect& r, float radius, float blur, ImU32 colour, bool fillInside = true);
		// A glow ring around a rounded rectangle (the selection's glow): `size` wide, from `colour` at the
		// edge to nothing.
		void Glow(ImDrawList* dl, const Rect& r, float radius, float size, ImU32 colour);

		// A texture drawn into a rounded rectangle. Cover: the picture fills the rectangle, cropped to
		// keep its aspect (tiles); contain: it fits inside, centred (the logo, never cropped).
		void RoundedImage(ImDrawList* dl, const Texture& texture, const Rect& r, float radius, ImU32 tint = IM_COL32_WHITE,
						  bool cover = true);
		// The rectangle a picture of w x h takes inside `r` when fitted (contain).
		Rect FitInside(const Rect& r, float w, float h);

		// Text. `size` is in output pixels. Single line.
		ImVec2 TextSize(ImFont* font, float size, const char* text, const char* end = nullptr);
		void Text(ImDrawList* dl, ImFont* font, float size, ImVec2 pos, ImU32 colour, const char* text, const char* end = nullptr);
		// Text cut with an ellipsis to `maxWidth` (no allocation).
		void TextEllipsis(ImDrawList* dl, ImFont* font, float size, ImVec2 pos, float maxWidth, ImU32 colour, const char* text);
		// Centred on a point / within a rectangle (vertically centred on the line height).
		void TextCentred(ImDrawList* dl, ImFont* font, float size, ImVec2 centre, ImU32 colour, const char* text);
		// Word-wrapped within `width`; returns the height used.
		// How high TextWrapped's is.
		float WrappedHeight(ImFont* font, float size, float width, const char* text);
		float TextWrapped(ImDrawList* dl, ImFont* font, float size, ImVec2 pos, float width, ImU32 colour, const char* text);
	}
}
