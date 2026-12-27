// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the Wii U Menu's buttons: what each opens as a thick coloured shape of its own, white
// inside, standing on a darker edge. All drawn here, this port's own shapes.
//
// A shape is a core of convex polygons and discs. The coloured rim is the core grown by `outer`, the white
// inside the core grown by `inner`; units are half the button's height, y down.

#include "ui/Widgets.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>

namespace ps5::ui
{
	namespace
	{
		struct Colours
		{
			ImU32 top, bottom, edge;
		};

		Colours ColoursOf(Icon icon)
		{
			switch (icon)
			{
			case Icon::Home: return {Rgb(0xB18CFF), Rgb(0x7A4FE6), Rgb(0x5836B2)};
			case Icon::Grid: return {Rgb(0xFF9A2E), Rgb(0xFA7B05), Rgb(0xC95A00)};
			case Icon::Play: return {Rgb(0x3FCB1C), Rgb(0x1FA80A), Rgb(0x127A02)};
			case Icon::Display: return {Rgb(0x2F7DFF), Rgb(0x0B4FE0), Rgb(0x0836A0)};
			case Icon::Camera: return {Rgb(0xFF5FA2), Rgb(0xEC2B7C), Rgb(0xB01458)};
			case Icon::Person: return {Rgb(0x3FCB1C), Rgb(0x1FA80A), Rgb(0x127A02)};
			case Icon::Download: return {Rgb(0xFFC21C), Rgb(0xF5A300), Rgb(0xC57C00)};
			case Icon::Gamepad: return {Rgb(0x2F7DFF), Rgb(0x0B4FE0), Rgb(0x0836A0)};
			case Icon::Folder: return {Rgb(0xFF4A5C), Rgb(0xF01B33), Rgb(0xB40D22)};
			case Icon::Info: return {Rgb(0x39B8FF), Rgb(0x0A8EF0), Rgb(0x0765B4)};
			case Icon::Star: return {Rgb(0xFF5FA2), Rgb(0xEC2B7C), Rgb(0xB01458)};
			case Icon::Refresh: return {Rgb(0x3FCB1C), Rgb(0x1FA80A), Rgb(0x127A02)};
			case Icon::Power: return {Rgb(0x8E989D), Rgb(0x636D73), Rgb(0x434B51)};
			case Icon::Chip: return {Rgb(0xB18CFF), Rgb(0x7A4FE6), Rgb(0x5836B2)};
			default: return {Rgb(0x27CDD0), Rgb(0x08A9B2), Rgb(0x067C86)};
			}
		}

		class Shape
		{
		public:
			Shape(ImDrawList* dl, ImVec2 centre, float half) : m_dl(dl), m_o(centre), m_h(half) {}

			void Down(float units) { m_o.y += units * m_h; }

			// A convex polygon, clockwise on the screen, grown by `grow` with round corners.
			void Poly(std::initializer_list<ImVec2> points, float grow, ImU32 colour)
			{
				const ImVec2* p = points.begin();
				const int n = static_cast<int>(points.size());
				for (int i = 0; i < n; ++i)
				{
					const ImVec2 a = p[(i + n - 1) % n], b = p[i], c = p[(i + 1) % n];
					float from = std::atan2(-(b.x - a.x), b.y - a.y), to = std::atan2(-(c.x - b.x), c.y - b.y);
					if (to < from)
						to += 6.2831853f;
					const int steps = std::max(1, static_cast<int>((to - from) * 5.f));
					for (int k = 0; k <= steps; ++k)
					{
						const float t = from + (to - from) * static_cast<float>(k) / static_cast<float>(steps);
						m_dl->PathLineTo(At(b.x + std::cos(t) * grow, b.y + std::sin(t) * grow));
					}
				}
				m_dl->PathFillConvex(colour);
			}
			void Box(float x0, float y0, float x1, float y1, float grow, ImU32 colour)
			{
				Poly({{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}, grow, colour);
			}
			void Disc(float x, float y, float r, ImU32 colour) { m_dl->AddCircleFilled(At(x, y), r * m_h, colour, 48); }
			// A bar from (x, y) at `angle`, from `r0` to `r1` out from there.
			void Bar(float x, float y, float angle, float r0, float r1, float width, float grow, ImU32 colour)
			{
				const float c = std::cos(angle), s = std::sin(angle), w = width * 0.5f;
				Poly({{x + c * r0 + s * w, y + s * r0 - c * w}, {x + c * r1 + s * w, y + s * r1 - c * w},
					  {x + c * r1 - s * w, y + s * r1 + c * w}, {x + c * r0 - s * w, y + s * r0 + c * w}},
					 grow, colour);
			}

		private:
			ImVec2 At(float x, float y) const { return ImVec2(m_o.x + x * m_h, m_o.y + y * m_h); }
			ImDrawList* m_dl;
			ImVec2 m_o;
			float m_h;
		};

		// The shape itself, grown: its rim (`inside` false) or its white face.
		void Body(Shape& s, Icon icon, bool inside, ImU32 colour)
		{
			const float g = inside ? 0.1f : 0.3f;
			switch (icon)
			{
			case Icon::Home:
				s.Poly({{0.f, -0.6f}, {0.62f, -0.06f}, {0.f, 0.f}, {-0.62f, -0.06f}}, g, colour);
				s.Box(-0.44f, -0.1f, 0.44f, 0.58f, g, colour);
				break;
			case Icon::Person:
				s.Disc(0.f, -0.36f, 0.24f + g, colour);
				s.Poly({{-0.16f, 0.14f}, {0.16f, 0.14f}, {0.4f, 0.58f}, {-0.4f, 0.58f}}, g, colour);
				break;
			case Icon::Download:
				if (!inside)
					s.Box(-0.56f, 0.12f, 0.56f, 0.62f, 0.26f, colour);
				s.Box(-0.09f, -0.66f, 0.09f, -0.2f, inside ? 0.07f : 0.26f, colour);
				s.Poly({{-0.32f, -0.2f}, {0.32f, -0.2f}, {0.f, 0.16f}}, inside ? 0.07f : 0.26f, colour);
				break;
			case Icon::Gamepad:
				s.Box(-0.6f, -0.3f, 0.6f, 0.12f, g, colour);
				s.Poly({{-0.6f, -0.1f}, {-0.3f, 0.1f}, {-0.66f, 0.46f}, {-0.74f, 0.42f}}, g, colour);
				s.Poly({{0.6f, -0.1f}, {0.74f, 0.42f}, {0.66f, 0.46f}, {0.3f, 0.1f}}, g, colour);
				break;
			case Icon::Folder:
				s.Box(-0.62f, -0.5f, -0.12f, -0.1f, g, colour);
				s.Box(-0.62f, -0.28f, 0.62f, 0.5f, g, colour);
				break;
			case Icon::Gear:
				for (int i = 0; i < 8; ++i)
					s.Bar(0.f, 0.f, 0.7853982f * static_cast<float>(i), 0.4f, 0.8f, 0.2f, inside ? 0.f : 0.1f, inside ? Fade(colour, 0.f) : colour);
				s.Disc(0.f, 0.f, inside ? 0.5f : 0.7f, colour);
				break;
			case Icon::Info: // a speech bubble
				s.Box(-0.6f, -0.54f, 0.6f, 0.24f, g, colour);
				s.Poly({{-0.14f, 0.24f}, {0.14f, 0.24f}, {0.f, 0.56f}}, g, colour);
				break;
			default:
				s.Box(-0.6f, -0.6f, 0.6f, 0.58f, g, colour);
				break;
			}
		}

		void Details(ImDrawList* dl, Shape& s, Icon icon, const Rect& r, const Colours& k)
		{
			const ImU32 ink = Mix(k.top, k.bottom, 0.6f);
			switch (icon)
			{
			case Icon::Home:
				s.Box(-0.1f, 0.26f, 0.1f, 0.58f, 0.06f, ink);
				break;
			case Icon::Grid:
				for (int i = 0; i < 4; ++i)
				{
					const float x = i % 2 ? 0.3f : -0.3f, y = i < 2 ? -0.31f : 0.29f;
					s.Box(x - 0.14f, y - 0.14f, x + 0.14f, y + 0.14f, 0.07f, ink);
				}
				break;
			case Icon::Download:
				s.Box(-0.5f, 0.5f, 0.5f, 0.6f, 0.06f, Rgb(0xF6F8F8));
				break;
			case Icon::Gamepad:
				s.Box(-0.44f, -0.14f, -0.44f + 0.001f, 0.1f, 0.055f, ink);
				s.Box(-0.56f, -0.02f, -0.32f, -0.02f + 0.001f, 0.055f, ink);
				s.Disc(0.44f, -0.13f, 0.075f, ink);
				s.Disc(0.44f, 0.09f, 0.075f, ink);
				s.Disc(0.33f, -0.02f, 0.075f, ink);
				s.Disc(0.55f, -0.02f, 0.075f, ink);
				break;
			case Icon::Folder:
				s.Box(-0.58f, -0.14f, 0.58f, -0.13f, 0.04f, ink);
				break;
			case Icon::Gear:
				s.Disc(0.f, 0.f, 0.22f, ink);
				break;
			case Icon::Info:
				s.Disc(0.f, -0.42f, 0.1f, ink);
				s.Box(-0.02f, -0.16f, 0.02f, 0.16f, 0.07f, ink);
				break;
			case Icon::Person:
				break;
			default:
				DrawIcon(dl, icon, r.Centre(), r.H() * 0.46f, ink, ColoursOf(icon).bottom);
				break;
			}
		}

		// The colours of what was drawn since `start`, from `top` at y0 to `bottom` at y1; alpha is kept.
		void Shade(ImDrawList* dl, int start, float y0, float y1, ImU32 top, ImU32 bottom)
		{
			for (int i = start; i < dl->VtxBuffer.Size; ++i)
			{
				ImDrawVert& v = dl->VtxBuffer[i];
				const ImU32 c = Mix(top, bottom, std::clamp((v.pos.y - y0) / (y1 - y0), 0.f, 1.f));
				v.col = (v.col & IM_COL32_A_MASK) | (c & ~IM_COL32_A_MASK);
			}
		}
	}

	void widget::ColourButton(const Ctx& c, const Rect& r, Icon icon, float focus, float flash)
	{
		Colours k = ColoursOf(icon);
		if (flash > 0.f)
			k = {Mix(k.top, Rgb(0xFFFFFF), flash), Mix(k.bottom, Rgb(0xFFFFFF), flash), Mix(k.edge, Rgb(0xFFFFFF), flash * 0.6f)};
		ImDrawList* dl = c.dl;
		const ImVec2 o = r.Centre();
		const float half = r.H() * 0.5f, deep = 0.13f;
		if (focus > 0.f)
			kit::SoftShadow(dl, r.Expand(-half * 0.3f), half * 0.5f, half * 0.8f, Fade(c.C().selection, 0.8f * focus), true);
		// its shadow, soft: the shape a few times over
		for (int i = 0; i < 3; ++i)
		{
			Shape s(dl, ImVec2(o.x, o.y + half * (deep + 0.03f * static_cast<float>(i + 1))), half * (1.f + 0.025f * static_cast<float>(i)));
			Body(s, icon, false, Fade(c.C().glassShadow, 0.35f));
		}
		for (int i = 4; i > 0; --i)
		{
			Shape s(dl, ImVec2(o.x, o.y + half * deep * static_cast<float>(i) * 0.25f), half);
			Body(s, icon, false, k.edge);
		}
		Shape s(dl, o, half);
		int start = dl->VtxBuffer.Size;
		Body(s, icon, false, IM_COL32_WHITE);
		Shade(dl, start, r.y0, r.y1, k.top, k.bottom);
		start = dl->VtxBuffer.Size;
		Body(s, icon, true, IM_COL32_WHITE);
		Shade(dl, start, r.y0, r.y1, Rgb(0xFFFFFF), Rgb(0xE6EAEB));
		Details(dl, s, icon, r, k);
	}
}
