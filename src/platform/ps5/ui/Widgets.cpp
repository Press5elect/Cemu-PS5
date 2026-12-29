// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher's widgets (Widgets.h).

#include "ui/Widgets.h"

#include <algorithm>
#include <cmath>

namespace ps5::ui::look
{
	float Round(float radius, float s)
	{
		return std::min(radius, 20.f * s);
	}

	void Raised(ImDrawList* dl, const Palette& p, const Rect& r, float radius, float s, float a, float shadow)
	{
		radius = Round(radius, s);
		kit::SoftShadow(dl, r.Offset(0, 4.f * s), radius, 16.f * s, Fade(p.glassShadow, a * shadow), false);
		kit::GradientRect(dl, r, radius, Fade(p.glassTop, a), Fade(p.glassBottom, a));
		kit::RoundedRectOutline(dl, r, radius, Fade(p.glassRim, a), std::max(1.f, 1.5f * s));
		kit::RoundedRectOutline(dl, r.Expand(-3.f * s), radius - 3.f * s, Fade(p.glassLine, a), std::max(1.f, 2.f * s));
	}

	void Focus(ImDrawList* dl, const Palette& p, const Rect& r, float radius, float s, float a)
	{
		radius = Round(radius, s);
		kit::Glow(dl, r.Expand(3.f * s), radius + 3.f * s, 14.f * s, Fade(p.selection, 0.6f * a));
		kit::GradientRect(dl, r.Expand(3.f * s), radius + 3.f * s, Fade(p.frameTop, a), Fade(p.frameBottom, a));
		kit::RoundedRect(dl, r.Expand(-2.f * s), radius - 2.f * s, Fade(p.focusFace, a));
	}

	void Filled(ImDrawList* dl, const Palette& p, const Rect& r, float radius, float s, float a)
	{
		radius = Round(radius, s);
		kit::RoundedRect(dl, r.Offset(0, 3.f * s), radius, Fade(p.frameDeep, a));
		kit::GradientRect(dl, r, radius, Fade(p.frameTop, a), Fade(p.frameBottom, a));
		kit::RoundedRectOutline(dl, r.Expand(-2.f * s), radius - 2.f * s, Fade(Rgb(0xFFFFFF, 120), a), std::max(1.f, 2.f * s));
	}
}

namespace ps5::ui::widget
{
	void PageBackground(const Ctx& c)
	{
		if (c.pointer)
			c.pointer->Layer();
		WiiUBackground(c);
		const float up = -c.theme->shiftY; // the panel stands where it does on every page
		Panel(c, c.R(230.f, 30.f + up, 1690.f, 950.f + up), c.S(24.f));
		kit::RoundedRect(c.dl, c.R(238.f, 117.f + up, 1682.f, 119.f + up), 0.f, c.C().hairline);
	}

	void Panel(const Ctx& c, const Rect& r, float radius, bool translucent, float shadowStrength)
	{
		// large panels keep their own corners; an opaque one stands on its colour
		const Palette& p = c.C();
		const float s = c.theme->Scale();
		kit::SoftShadow(c.dl, r.Offset(0, c.S(6.f)), radius, c.S(22.f), Fade(p.glassShadow, shadowStrength), false);
		kit::RoundedRect(c.dl, r, radius, translucent ? Fade(p.panel, 0.55f) : p.panel);
		kit::GradientRect(c.dl, r, radius, Fade(p.glassTop, 0.6f), Fade(p.glassBottom, translucent ? 0.35f : 0.25f));
		kit::RoundedRectOutline(c.dl, r, radius, p.glassRim, std::max(1.f, 1.5f * s));
		kit::RoundedRectOutline(c.dl, r.Expand(-3.f * s), radius - 3.f * s, p.glassLine, std::max(1.f, 2.f * s));
	}

	void Selection(const Ctx& c, const Rect& r, float radius, float amount)
	{
		if (amount > 0.001f)
			look::Focus(c.dl, c.C(), r, radius, c.theme->Scale(), amount);
	}

	// The button a glyph stands for; 0 for the directions and the sticks.
	static uint32_t ButtonOf(Glyph glyph)
	{
		switch (glyph)
		{
		case Glyph::Cross: return kCross;
		case Glyph::Circle: return kCircle;
		case Glyph::Square: return kSquare;
		case Glyph::Triangle: return kTriangle;
		case Glyph::Options: return kOptions;
		case Glyph::L1: return kL1;
		case Glyph::R1: return kR1;
		case Glyph::L2: return kL2;
		case Glyph::R2: return kR2;
		case Glyph::L3: return kL3;
		case Glyph::R3: return kR3;
		case Glyph::TouchPad: return kTouchPad;
		default: return 0;
		}
	}

	void Row(const Ctx& c, const Rect& r, bool focus)
	{
		if (focus)
			Selection(c, r, c.S(14.f), 1.f);
		else
			kit::RoundedRect(c.dl, Rect(r.x0 + c.S(12.f), r.y1 + c.S(3.f), r.x1 - c.S(12.f), r.y1 + c.S(5.f)), 0.f, c.C().hairline); // as in Settings
	}

	void Row(const Ctx& c, const Rect& r, int index, int* focus)
	{
		Row(c, r, index == *focus);
		c.Point(r, focus, index);
	}

	void Key(const Ctx& c, const Rect& r, bool on)
	{
		if (on)
			look::Filled(c.dl, c.C(), r, c.S(14.f), c.theme->Scale());
		else
			look::Raised(c.dl, c.C(), r, c.S(14.f), c.theme->Scale());
	}

	void Choice(const Ctx& c, const Rect& r, bool on)
	{
		if (on)
			look::Filled(c.dl, c.C(), r, c.S(14.f), c.theme->Scale());
		else
			kit::RoundedRect(c.dl, r, c.S(14.f), c.C().chip);
	}

	void Message(const Ctx& c, const Rect& r, float alpha)
	{
		look::Raised(c.dl, c.C(), r, r.H() * 0.5f, c.theme->Scale(), alpha);
		kit::RoundedRect(c.dl, r.Expand(-c.S(4.f)), look::Round(r.H() * 0.5f, c.theme->Scale()) - c.S(4.f), Fade(c.C().panel, 0.8f * alpha));
	}

	void PageTitle(const Ctx& c, Icon icon, const char* text)
	{
		// in the strip over the page
		const float middle = 75.f - c.theme->shiftY;
		ColourButton(c, c.R(262.f, middle - 31.f, 324.f, middle + 31.f), icon, 0.f);
		ImFont* font = c.F(Weight::SemiBold, 38.f);
		const float h = kit::TextSize(font, c.S(38.f), "Ag").y;
		kit::TextEllipsis(c.dl, font, c.S(38.f), ImVec2(c.P(350.f, 0).x, c.P(0, middle).y - h * 0.5f), c.S(1250.f), c.C().text, text);
	}

	void Dialog(const Ctx& c, float x0, float y0, float x1, float y1, const char* title)
	{
		if (c.pointer)
			c.pointer->Layer();
		Panel(c, c.R(x0, y0, x1, y1), c.S(28.f), false, 1.4f);
		ImFont* font = c.F(Weight::SemiBold, 30.f);
		const float room = c.S(x1 - x0 - 80.f), w = std::min(kit::TextSize(font, c.S(30.f), title).x, room);
		kit::TextEllipsis(c.dl, font, c.S(30.f), ImVec2(c.P((x0 + x1) * 0.5f, 0).x - w * 0.5f, c.P(0, y0 + 26.f).y), room + 1.f, c.C().text, title);
		kit::RoundedRect(c.dl, c.R(x0 + 4.f, y0 + 88.f, x1 - 4.f, y0 + 90.f), 0.f, c.C().hairline);
	}

	void CloseBar(const Ctx& c, float x, float y, Glyph glyph, const char* label)
	{
		const Rect r = c.R(x - 190.f, y - 36.f, x + 190.f, y + 36.f);
		c.PointButton(r, ButtonOf(glyph));
		const float radius = c.S(20.f);
		kit::SoftShadow(c.dl, r.Offset(0, c.S(4.f)), radius, c.S(16.f), Fade(c.C().glassShadow, 1.4f), true);
		kit::GradientRect(c.dl, r, radius, Rgb(0x6C6E70), Rgb(0x47494B));
		kit::RoundedRectOutline(c.dl, r.Expand(-c.S(2.f)), radius - c.S(2.f), Rgb(0xFFFFFF, 60), std::max(1.f, c.S(1.5f)));
		ImFont* font = c.F(Weight::SemiBold, 30.f);
		const float size = c.S(30.f), mark = c.S(32.f), gap = c.S(12.f);
		const ImVec2 ts = kit::TextSize(font, size, label);
		const float x0 = r.Centre().x - (ts.x + mark + gap) * 0.5f;
		DrawGlyph(c.dl, glyph, ImVec2(x0 + mark * 0.5f, r.Centre().y), mark, Rgb(0xFFFFFF), c.F(Weight::SemiBold, 32.f / kGlyphInText));
		kit::Text(c.dl, font, size, ImVec2(x0 + mark + gap, r.Centre().y - ts.y * 0.5f), Rgb(0xFFFFFF), label);
	}

	float Chip(const Ctx& c, ImVec2 pos, float height, const char* text, bool withIcon, Icon icon, bool filled)
	{
		const float size = c.S(c.M().fontChip);
		ImFont* font = c.F(Weight::SemiBold, c.M().fontChip);
		const ImVec2 ts = kit::TextSize(font, size, text);
		const float iconSize = height * 0.66f;
		const float pad = filled ? height * 0.42f : 0.f;
		const float w = pad * 2 + ts.x + (withIcon ? iconSize + height * 0.22f : 0.f);
		const Rect r(pos.x, pos.y, pos.x + w, pos.y + height);
		if (filled)
			kit::RoundedRect(c.dl, r, height * 0.5f, c.C().chip);
		float x = r.x0 + pad;
		if (withIcon)
		{
			DrawIcon(c.dl, icon, ImVec2(x + iconSize * 0.5f, r.Centre().y), iconSize, c.C().text, filled ? c.C().chip : c.C().panel);
			x += iconSize + height * 0.22f;
		}
		kit::Text(c.dl, font, size, ImVec2(x, r.y0 + (height - ts.y) * 0.5f), c.C().text, text);
		return w;
	}

	void ActionRow(const Ctx& c, const Rect& r, Icon icon, const char* label, bool enabled, float focus)
	{
		const Palette& p = c.C();
		const float radius = r.H() * 0.5f;
		look::Raised(c.dl, p, r, radius, c.theme->Scale(), 1.f, 0.8f);
		Selection(c, r, radius, focus);
		const ImU32 ink = enabled ? p.text : p.disabled;
		const float iconSize = r.H() * 0.5f;
		DrawIcon(c.dl, icon, ImVec2(r.x0 + r.H() * 0.95f, r.Centre().y), iconSize, ink, p.panel);
		ImFont* font = c.F(Weight::SemiBold, c.M().fontBody);
		const float size = c.S(c.M().fontBody);
		const ImVec2 ts = kit::TextSize(font, size, label);
		kit::Text(c.dl, font, size, ImVec2(r.x0 + r.H() * 1.75f, r.Centre().y - ts.y * 0.5f), ink, label);
	}

	void Placeholder(const Ctx& c, const Rect& r, float radius, const char* name, bool loading, float logicalFont)
	{
		const Palette& p = c.C();
		kit::GradientRect(c.dl, r, radius, p.placeholderTop, p.placeholderBottom);
		// A soft disc of light, like the mockup's art, so a missing cover still looks like a cover.
		kit::SoftShadow(c.dl, Rect::XYWH(r.x0 + r.W() * 0.18f, r.y0 + r.H() * 0.12f, r.W() * 0.5f, r.H() * 0.42f), r.W() * 0.25f,
						r.W() * 0.18f, p.placeholderLight, true);
		if (loading)
		{
			// Three dots, breathing.
			for (int i = 0; i < 3; ++i)
			{
				const float phase = c.reducedMotion ? 0.6f : 0.5f + 0.5f * std::sin(c.time * 5.f - i * 0.8f);
				const ImVec2 centre(r.Centre().x + (i - 1) * r.W() * 0.1f, r.Centre().y);
				c.dl->AddCircleFilled(centre, r.W() * 0.028f, Fade(p.accentText, 0.35f + 0.5f * phase), 16);
			}
			return;
		}
		ImFont* font = c.F(Weight::Bold, logicalFont);
		const float size = c.S(logicalFont);
		const float wrap = r.W() * 0.8f;
		const ImVec2 ts = font->CalcTextSizeA(size, 1e9f, wrap, name);
		const float maxH = r.H() * 0.62f;
		const float h = std::min(ts.y, maxH);
		const ImVec2 pos(r.x0 + (r.W() - std::min(ts.x, wrap)) * 0.5f, r.y0 + (r.H() - h) * 0.46f);
		const ImVec4 clip(r.x0, r.y0, r.x1, pos.y + maxH);
		c.dl->AddText(font, size, ImVec2(std::floor(pos.x), std::floor(pos.y)), p.placeholderText, name, nullptr, wrap, &clip);
	}

	float Hint(const Ctx& c, float x, float y, Glyph glyph, const char* label, bool alignRight)
	{
		const Metrics& m = c.M();
		if (c.cornerHints && !alignRight)
		{
			if (glyph == Glyph::Circle)
			{
				c.corner = label;
				return -c.S(40.f); // the gap the caller adds
			}
			x += c.S(286.f);
		}
		const float gs = c.S(m.glyph);
		ImFont* font = c.F(Weight::Regular, m.fontHint);
		ImFont* marks = c.F(Weight::SemiBold, m.glyph / kGlyphInText);
		const float gw = GlyphWidth(glyph, gs, marks);
		const float size = c.S(m.fontHint);
		const ImVec2 ts = kit::TextSize(font, size, label);
		const float gap = c.S(11.f);
		const float w = gw + gap + ts.x;
		const float x0 = alignRight ? x - w : x;
		if (const uint32_t button = ButtonOf(glyph))
			c.PointButton(Rect(x0 - c.S(10.f), y - c.S(22.f), x0 + w + c.S(14.f), y + c.S(22.f)), button);
		DrawGlyph(c.dl, glyph, ImVec2(x0 + gw * 0.5f, y), gs, c.C().text, marks);
		kit::Text(c.dl, font, size, ImVec2(x0 + gw + gap, y - ts.y * 0.5f), c.C().text, label);
		return w;
	}
}
