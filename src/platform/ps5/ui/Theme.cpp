// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher's theme (Theme.h).

#include "ui/Theme.h"
#include "ui/Settings.h"

#include <algorithm>
#include <atomic>
#include <cmath>

namespace ps5::ui
{
	namespace
	{
		// The same look at night: charcoal with a hint of green, the same turquoise.
		Palette MakeDark()
		{
			Palette p;
			p.background = Rgb(0x14191B);
			p.secondary = Rgb(0x262D30);
			p.panel = Rgb(0x2D3538);
			p.accentText = Rgb(0x55D3EA);
			p.text = Rgb(0xEDF2F2);
			p.textSecondary = Rgb(0xA6B2B5);
			p.hairline = Rgb(0x475156);
			p.chip = Rgb(0x414B4F);
			p.shadow = Rgb(0x000000, 110);
			p.disabled = Rgb(0x68747A);
			p.good = Rgb(0x3FD673);
			p.bad = Rgb(0xFF6B70);
			p.placeholderTop = Rgb(0x3E4A4F);
			p.placeholderBottom = Rgb(0x2B3437);
			p.placeholderText = Rgb(0xE4ECEC);
			p.placeholderLight = Rgb(0x55D3EA, 34);
			p.row = Rgb(0x3A4448, 130);
			p.dim = Rgb(0x090C0D, 170);
			p.glassTop = Rgb(0x465157, 240);
			p.glassBottom = Rgb(0x2B3336, 235);
			p.glassRim = Rgb(0x0A0D0E, 190);
			p.glassLine = Rgb(0xFFFFFF, 44);
			p.glassShadow = Rgb(0x000000, 120);
			p.bubble = Rgb(0x3B464A, 248);
			p.drift = Rgb(0xFFFFFF, 13);
			p.driftHole = Rgb(0x1E2527, 110);
			p.focusFace = Rgb(0x1F4F5B);
			p.tileTop = Rgb(0x353F43);
			p.tileBottom = Rgb(0x4A565B);
			p.mark = Rgb(0x5C686D);
			return p;
		}

		// One colour's accents: on white ink, darker to lighter as named.
		struct Accents
		{
			uint32_t accent, deep, light, text, selection, frameTop, frameBottom, frameDeep;
		};

		// The white theme in one colour: its accents, and all that is grey or near-white there with some of it.
		Palette MakeColoured(const Accents& a)
		{
			Palette p;
			p.accent = Rgb(a.accent);
			p.accentDeep = Rgb(a.deep);
			p.accentLight = Rgb(a.light);
			p.accentText = Rgb(a.text);
			p.selection = Rgb(a.selection);
			p.frameTop = Rgb(a.frameTop);
			p.frameBottom = Rgb(a.frameBottom);
			p.frameDeep = Rgb(a.frameDeep);
			// `amount` of the colour in white, or in the theme's own shade; its alpha stays
			const auto tint = [&](ImU32 colour, float amount) {
				return (Mix(colour, p.accent, amount) & ~IM_COL32_A_MASK) | (colour & IM_COL32_A_MASK);
			};
			const ImU32 white = Rgb(0xFFFFFF), black = Rgb(0x000000);
			p.background = tint(white, 0.42f);
			p.secondary = tint(white, 0.13f);
			p.text = tint(Rgb(0x3E4245), 0.12f);
			p.textSecondary = tint(Rgb(0x4C5357), 0.14f);
			p.hairline = tint(white, 0.22f);
			p.chip = tint(white, 0.15f);
			p.good = Rgb(0x146632);
			p.shadow = tint(p.shadow, 0.25f);
			p.disabled = tint(Rgb(0xB9BFC3), 0.16f);
			p.placeholderTop = tint(white, 0.18f);
			p.placeholderBottom = tint(white, 0.36f);
			p.placeholderText = Mix(Rgb(a.text), black, 0.25f);
			p.row = tint(p.row, 0.08f);
			p.dim = tint(Rgb(0xE4E8E9, 180), 0.22f);
			p.glassBottom = tint(Rgb(0xF2F4F5, 225), 0.2f);
			p.glassRim = tint(p.glassRim, 0.35f);
			p.glassShadow = tint(p.glassShadow, 0.25f);
			p.driftHole = tint(Rgb(0xFFFFFF, 110), 0.3f);
			p.focusFace = tint(white, 0.17f);
			p.tileTop = tint(Rgb(0xF2F4F5), 0.14f);
			p.mark = tint(Rgb(0xB4BABC), 0.35f);
			return p;
		}

		const Palette s_white;
		const Palette s_dark = MakeDark();
		const Palette s_blue = MakeColoured({0x1E7BE0, 0x1666C4, 0x5AA6F5, 0x1560B8, 0x3D97F5, 0x2F86E6, 0x55A3F2, 0x1A62B8});
		const Palette s_green = MakeColoured({0x3DA53A, 0x2E8F2C, 0x6CC763, 0x2A7A28, 0x57C44E, 0x3FA53C, 0x62BE58, 0x2C7E2A});
		const Palette s_orange = MakeColoured({0xE8770A, 0xCC6400, 0xF9A03F, 0xA64F00, 0xFF9A2E, 0xE07A16, 0xF29A3C, 0xB65C06});
		const Palette s_red = MakeColoured({0xD9303C, 0xBC2230, 0xEE6068, 0xB31E2B, 0xF05560, 0xD43A45, 0xE8626B, 0xA81D2A});
		const Palette s_pink = MakeColoured({0xE0418E, 0xC92F7A, 0xF277B0, 0xB82568, 0xFA6FB0, 0xDD4A92, 0xEE78B0, 0xB42B70});
		const Palette s_purple = MakeColoured({0x7E57D6, 0x6A43C2, 0xA383EA, 0x5F3BB5, 0x9B78F0, 0x7F5AD4, 0xA182E6, 0x5C3AAD});
		std::atomic<const Palette*> s_active{&s_white}; // the default (Settings.h)
	}

	const Palette& PaletteOf(ThemeId id)
	{
		switch (id)
		{
		case ThemeId::White: break;
		case ThemeId::Dark: return s_dark;
		case ThemeId::Blue: return s_blue;
		case ThemeId::Green: return s_green;
		case ThemeId::Orange: return s_orange;
		case ThemeId::Red: return s_red;
		case ThemeId::Pink: return s_pink;
		case ThemeId::Purple: return s_purple;
		}
		return s_white;
	}

	void SetActiveTheme(ThemeId id)
	{
		s_active.store(&PaletteOf(id), std::memory_order_release);
	}

	const Palette& ActivePalette()
	{
		return *s_active.load(std::memory_order_acquire);
	}

	ImU32 Fade(ImU32 colour, float a)
	{
		// a > 1 strengthens (up to opaque): shadows of focused tiles.
		const float alpha = std::min(255.f, static_cast<float>((colour >> IM_COL32_A_SHIFT) & 0xff) * std::max(a, 0.f));
		return (colour & ~IM_COL32_A_MASK) | (static_cast<ImU32>(alpha + 0.5f) << IM_COL32_A_SHIFT);
	}

	ImU32 Mix(ImU32 a, ImU32 b, float t)
	{
		t = std::clamp(t, 0.f, 1.f);
		ImU32 out = 0;
		for (int shift = 0; shift < 32; shift += 8)
		{
			const float ca = static_cast<float>((a >> shift) & 0xff);
			const float cb = static_cast<float>((b >> shift) & 0xff);
			out |= static_cast<ImU32>(ca + (cb - ca) * t + 0.5f) << shift;
		}
		return out;
	}

	void Theme::SetOutput(float width, float height)
	{
		m_outW = width;
		m_outH = height;
		m_scale = std::min(width / 1920.f, height / 1080.f);
		m_originX = std::floor((width - 1920.f * m_scale) * 0.5f);
		m_originY = std::floor((height - 1080.f * m_scale) * 0.5f);
	}

	float EaseOutCubic(float t)
	{
		t = std::clamp(t, 0.f, 1.f);
		const float u = 1.f - t;
		return 1.f - u * u * u;
	}

	float EaseInOutCubic(float t)
	{
		t = std::clamp(t, 0.f, 1.f);
		return t < 0.5f ? 4.f * t * t * t : 1.f - std::pow(-2.f * t + 2.f, 3.f) * 0.5f;
	}

	float Approach(float current, float target, float dt, float tau)
	{
		if (tau <= 0.f)
			return target;
		const float k = 1.f - std::exp(-dt / tau);
		const float next = current + (target - current) * k;
		return std::fabs(next - target) < 0.0005f ? target : next;
	}
}
