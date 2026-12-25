// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher's icons and button glyphs (Icons.h).

#include "ui/Icons.h"
#include "ui/ControllerArt.h"
#include "ui/DrawKit.h"
#include "ui/Theme.h"

#include <algorithm>
#include <cmath>

namespace ps5::ui
{
	namespace
	{
		constexpr float kPi = 3.14159265358979f;

		ImVec2 At(ImVec2 c, float h, float x, float y)
		{
			return ImVec2(c.x + x * h, c.y + y * h);
		}

		void Ellipse(ImDrawList* dl, ImVec2 c, float rx, float ry, ImU32 colour, float thickness)
		{
			constexpr int kSegments = 28;
			for (int i = 0; i < kSegments; ++i)
			{
				const float a = 2.f * kPi * static_cast<float>(i) / kSegments;
				dl->PathLineTo(ImVec2(c.x + std::cos(a) * rx, c.y + std::sin(a) * ry));
			}
			dl->PathStroke(colour, ImDrawFlags_Closed, thickness);
		}

		void Quad(ImDrawList* dl, ImVec2 c, float angle, float halfW, float r0, float r1, ImU32 colour)
		{
			const float ca = std::cos(angle), sa = std::sin(angle);
			const ImVec2 n(-sa, ca);
			const ImVec2 a(c.x + ca * r0 + n.x * halfW, c.y + sa * r0 + n.y * halfW);
			const ImVec2 b(c.x + ca * r1 + n.x * halfW * 0.8f, c.y + sa * r1 + n.y * halfW * 0.8f);
			const ImVec2 d(c.x + ca * r0 - n.x * halfW, c.y + sa * r0 - n.y * halfW);
			const ImVec2 e(c.x + ca * r1 - n.x * halfW * 0.8f, c.y + sa * r1 - n.y * halfW * 0.8f);
			dl->AddQuadFilled(a, b, e, d, colour);
		}
	}

	void DrawIcon(ImDrawList* dl, Icon icon, ImVec2 c, float size, ImU32 colour, ImU32 cutout)
	{
		const float h = size * 0.5f;
		const float w = std::max(1.f, size * 0.1f);
		switch (icon)
		{
		case Icon::Home:
		{
			dl->AddTriangleFilled(At(c, h, -0.98f, -0.02f), At(c, h, 0.f, -0.92f), At(c, h, 0.98f, -0.02f), colour);
			dl->AddRectFilled(At(c, h, -0.66f, -0.12f), At(c, h, -0.16f, 0.86f), colour, h * 0.08f, ImDrawFlags_RoundCornersBottomLeft);
			dl->AddRectFilled(At(c, h, 0.16f, -0.12f), At(c, h, 0.66f, 0.86f), colour, h * 0.08f, ImDrawFlags_RoundCornersBottomRight);
			dl->AddRectFilled(At(c, h, -0.66f, -0.12f), At(c, h, 0.66f, 0.3f), colour);
			break;
		}
		case Icon::Grid:
		{
			const float g = 0.14f;
			for (int i = 0; i < 4; ++i)
			{
				const float x0 = (i % 2 == 0) ? -0.86f : g * 0.5f;
				const float y0 = (i / 2 == 0) ? -0.86f : g * 0.5f;
				dl->AddRectFilled(At(c, h, x0, y0), At(c, h, x0 + 0.86f - g * 0.5f, y0 + 0.86f - g * 0.5f), colour, h * 0.16f);
			}
			break;
		}
		case Icon::Gear:
		{
			for (int i = 0; i < 8; ++i)
				Quad(dl, c, kPi * 2.f * i / 8.f, h * 0.17f, h * 0.5f, h * 0.92f, colour);
			dl->AddCircle(c, h * 0.52f, colour, 24, h * 0.3f);
			break;
		}
		case Icon::Display:
		{
			// a screen on a stand
			dl->AddRectFilled(At(c, h, -0.9f, -0.66f), At(c, h, 0.9f, 0.42f), colour, h * 0.12f);
			dl->AddRectFilled(At(c, h, -0.74f, -0.5f), At(c, h, 0.74f, 0.26f), cutout, h * 0.04f);
			dl->AddRectFilled(At(c, h, -0.1f, 0.42f), At(c, h, 0.1f, 0.66f), colour);
			dl->AddRectFilled(At(c, h, -0.46f, 0.62f), At(c, h, 0.46f, 0.76f), colour, h * 0.06f);
			break;
		}
		case Icon::Speaker:
		{
			// a loudspeaker and two sound waves
			dl->AddRectFilled(At(c, h, -0.86f, -0.26f), At(c, h, -0.5f, 0.26f), colour, h * 0.04f);
			dl->AddQuadFilled(At(c, h, -0.52f, -0.26f), At(c, h, -0.08f, -0.7f), At(c, h, -0.08f, 0.7f), At(c, h, -0.52f, 0.26f), colour);
			const float t = std::max(1.f, h * 0.12f);
			dl->PathArcTo(At(c, h, -0.08f, 0.f), h * 0.42f, -0.9f, 0.9f, 12);
			dl->PathStroke(colour, 0, t);
			dl->PathArcTo(At(c, h, -0.08f, 0.f), h * 0.74f, -0.9f, 0.9f, 16);
			dl->PathStroke(colour, 0, t);
			break;
		}
		case Icon::Camera:
		{
			// a camera: its body, the hump over the lens, the lens cut out with a disc in it
			dl->AddRectFilled(At(c, h, -0.34f, -0.68f), At(c, h, 0.34f, -0.3f), colour, h * 0.12f);
			dl->AddRectFilled(At(c, h, -0.9f, -0.44f), At(c, h, 0.9f, 0.66f), colour, h * 0.2f);
			dl->AddCircleFilled(At(c, h, 0.f, 0.1f), h * 0.4f, cutout, 32);
			dl->AddCircleFilled(At(c, h, 0.f, 0.1f), h * 0.24f, colour, 24);
			break;
		}
		case Icon::Person:
		{
			// an account: a head over rounded shoulders
			dl->AddCircleFilled(At(c, h, 0.f, -0.42f), h * 0.36f, colour, 24);
			dl->AddRectFilled(At(c, h, -0.72f, 0.12f), At(c, h, 0.72f, 0.86f), colour, h * 0.4f);
			break;
		}
		case Icon::Chip:
		{
			// a processor: a square with three pins on each side
			dl->AddRectFilled(At(c, h, -0.58f, -0.58f), At(c, h, 0.58f, 0.58f), colour, h * 0.1f);
			dl->AddRectFilled(At(c, h, -0.3f, -0.3f), At(c, h, 0.3f, 0.3f), cutout, h * 0.05f);
			for (int i = -1; i <= 1; ++i)
			{
				const float o = i * 0.32f;
				dl->AddRectFilled(At(c, h, o - 0.08f, -0.86f), At(c, h, o + 0.08f, -0.56f), colour);
				dl->AddRectFilled(At(c, h, o - 0.08f, 0.56f), At(c, h, o + 0.08f, 0.86f), colour);
				dl->AddRectFilled(At(c, h, -0.86f, o - 0.08f), At(c, h, -0.56f, o + 0.08f), colour);
				dl->AddRectFilled(At(c, h, 0.56f, o - 0.08f), At(c, h, 0.86f, o + 0.08f), colour);
			}
			break;
		}
		case Icon::Info:
		{
			dl->AddCircleFilled(c, h * 0.9f, colour, 28);
			const ImU32 inner = cutout;
			dl->AddCircleFilled(At(c, h, 0.f, -0.42f), h * 0.12f, inner, 12);
			dl->AddRectFilled(At(c, h, -0.1f, -0.18f), At(c, h, 0.1f, 0.5f), inner, h * 0.05f);
			break;
		}
		case Icon::Gamepad:
			DrawControllerIcon(dl, c, size * 1.06f, colour, cutout);
			break;
		case Icon::Play:
			dl->AddTriangleFilled(At(c, h, -0.6f, -0.82f), At(c, h, 0.86f, 0.f), At(c, h, -0.6f, 0.82f), colour);
			break;
		case Icon::Download:
		{
			dl->AddLine(At(c, h, 0.f, -0.86f), At(c, h, 0.f, 0.3f), colour, w * 1.3f);
			dl->AddTriangleFilled(At(c, h, -0.46f, 0.02f), At(c, h, 0.46f, 0.02f), At(c, h, 0.f, 0.5f), colour);
			dl->AddRectFilled(At(c, h, -0.86f, 0.68f), At(c, h, 0.86f, 0.86f), colour, h * 0.06f);
			break;
		}
		case Icon::Globe:
		{
			dl->AddCircle(c, h * 0.84f, colour, 28, w);
			Ellipse(dl, c, h * 0.38f, h * 0.84f, colour, w * 0.9f);
			dl->AddLine(At(c, h, -0.84f, 0.f), At(c, h, 0.84f, 0.f), colour, w * 0.9f);
			dl->AddLine(At(c, h, -0.7f, -0.44f), At(c, h, 0.7f, -0.44f), colour, w * 0.8f);
			dl->AddLine(At(c, h, -0.7f, 0.44f), At(c, h, 0.7f, 0.44f), colour, w * 0.8f);
			break;
		}
		case Icon::Clock:
		{
			dl->AddCircle(c, h * 0.84f, colour, 28, w * 1.2f);
			dl->AddLine(c, At(c, h, 0.f, -0.52f), colour, w * 1.2f);
			dl->AddLine(c, At(c, h, 0.38f, 0.2f), colour, w * 1.2f);
			break;
		}
		case Icon::ChevronLeft:
		case Icon::ChevronRight:
		{
			const float s = icon == Icon::ChevronLeft ? 1.f : -1.f;
			dl->AddTriangleFilled(At(c, h, -0.5f * s, 0.f), At(c, h, 0.42f * s, -0.8f), At(c, h, 0.42f * s, 0.8f), colour);
			break;
		}
		case Icon::Calendar:
		{
			kit::RoundedRectOutline(dl, Rect(c.x - h * 0.84f, c.y - h * 0.7f, c.x + h * 0.84f, c.y + h * 0.84f), h * 0.18f, colour, w * 1.1f);
			dl->AddRectFilled(At(c, h, -0.84f, -0.7f), At(c, h, 0.84f, -0.3f), colour, h * 0.18f, ImDrawFlags_RoundCornersTop);
			dl->AddLine(At(c, h, -0.42f, -0.96f), At(c, h, -0.42f, -0.62f), colour, w * 1.2f);
			dl->AddLine(At(c, h, 0.42f, -0.96f), At(c, h, 0.42f, -0.62f), colour, w * 1.2f);
			break;
		}
		case Icon::Tag:
		{
			dl->PathLineTo(At(c, h, -0.86f, -0.86f));
			dl->PathLineTo(At(c, h, 0.06f, -0.86f));
			dl->PathLineTo(At(c, h, 0.86f, -0.06f));
			dl->PathLineTo(At(c, h, -0.06f, 0.86f));
			dl->PathLineTo(At(c, h, -0.86f, 0.06f));
			dl->PathStroke(colour, ImDrawFlags_Closed, w * 1.1f);
			dl->AddCircleFilled(At(c, h, -0.42f, -0.42f), h * 0.13f, colour, 10);
			break;
		}
		case Icon::Folder:
		{
			dl->AddRectFilled(At(c, h, -0.9f, -0.66f), At(c, h, -0.1f, -0.3f), colour, h * 0.1f);
			dl->AddRectFilled(At(c, h, -0.9f, -0.44f), At(c, h, 0.9f, 0.76f), colour, h * 0.12f);
			break;
		}
		case Icon::Refresh:
		{
			dl->PathArcTo(c, h * 0.7f, -kPi * 0.35f, kPi * 1.45f, 24);
			dl->PathStroke(colour, 0, w * 1.3f);
			const ImVec2 tip = At(c, h, std::cos(-kPi * 0.35f) * 0.7f, std::sin(-kPi * 0.35f) * 0.7f);
			dl->AddTriangleFilled(ImVec2(tip.x - h * 0.34f, tip.y - h * 0.16f), ImVec2(tip.x + h * 0.3f, tip.y - h * 0.36f),
								  ImVec2(tip.x + h * 0.14f, tip.y + h * 0.3f), colour);
			break;
		}
		case Icon::Power:
		{
			dl->PathArcTo(c, h * 0.72f, -kPi * 0.3f, kPi * 1.3f, 24);
			dl->PathStroke(colour, 0, w * 1.3f);
			dl->AddLine(At(c, h, 0.f, -0.92f), At(c, h, 0.f, -0.1f), colour, w * 1.3f);
			break;
		}
		case Icon::Star:
		{
			ImVec2 points[10];
			for (int i = 0; i < 10; ++i)
			{
				const float r = (i % 2 == 0) ? 0.92f : 0.4f;
				const float a = -kPi * 0.5f + kPi * i / 5.f;
				points[i] = At(c, h, std::cos(a) * r, std::sin(a) * r);
			}
			for (int i = 0; i < 10; i += 2)
				dl->AddTriangleFilled(c, points[i], points[(i + 1) % 10], colour);
			for (int i = 0; i < 10; i += 2)
				dl->AddTriangleFilled(c, points[(i + 9) % 10], points[i], colour);
			break;
		}
		case Icon::Sliders:
		{
			const float ys[3] = {-0.56f, 0.f, 0.56f};
			const float knobs[3] = {0.32f, -0.36f, 0.12f};
			for (int i = 0; i < 3; ++i)
			{
				dl->AddLine(At(c, h, -0.86f, ys[i]), At(c, h, 0.86f, ys[i]), colour, w);
				dl->AddCircleFilled(At(c, h, knobs[i], ys[i]), h * 0.17f, colour, 12);
			}
			break;
		}
		}
	}

	float GlyphWidth(Glyph glyph, float size)
	{
		switch (glyph)
		{
		case Glyph::L1:
		case Glyph::R1:
		case Glyph::L2:
		case Glyph::R2:
			return size * 1.45f;
		case Glyph::Options:
			return size * 0.8f;
		case Glyph::TouchPad:
		case Glyph::TouchPadLeft:
		case Glyph::TouchPadRight:
			return size * 1.55f;
		default:
			return size;
		}
	}

	void DrawGlyph(ImDrawList* dl, Glyph glyph, ImVec2 c, float size, ImU32 colour, ImFont* font)
	{
		const float h = size * 0.5f;
		const float w = std::max(1.f, size * 0.075f);
		switch (glyph)
		{
		case Glyph::Cross:
		case Glyph::Circle:
		case Glyph::Square:
		case Glyph::Triangle:
		{
			dl->AddCircle(c, h * 0.9f, colour, 32, w);
			const float s = h * 0.38f;
			if (glyph == Glyph::Cross)
			{
				dl->AddLine(ImVec2(c.x - s, c.y - s), ImVec2(c.x + s, c.y + s), colour, w * 1.25f);
				dl->AddLine(ImVec2(c.x - s, c.y + s), ImVec2(c.x + s, c.y - s), colour, w * 1.25f);
			}
			else if (glyph == Glyph::Circle)
			{
				dl->AddCircle(c, s * 1.05f, colour, 24, w * 1.25f);
			}
			else if (glyph == Glyph::Square)
			{
				dl->AddRect(ImVec2(c.x - s, c.y - s), ImVec2(c.x + s, c.y + s), colour, 0.f, 0, w * 1.25f);
			}
			else
			{
				const float t = s * 1.15f;
				dl->AddTriangle(ImVec2(c.x, c.y - t), ImVec2(c.x + t * 0.95f, c.y + t * 0.62f), ImVec2(c.x - t * 0.95f, c.y + t * 0.62f), colour,
								w * 1.25f);
			}
			break;
		}
		case Glyph::DPad:
		{
			const float a = h * 0.92f, b = h * 0.32f;
			dl->AddRectFilled(ImVec2(c.x - b, c.y - a), ImVec2(c.x + b, c.y + a), colour, h * 0.12f);
			dl->AddRectFilled(ImVec2(c.x - a, c.y - b), ImVec2(c.x + a, c.y + b), colour, h * 0.12f);
			break;
		}
		case Glyph::Options:
		{
			const float x = h * 0.55f;
			for (int i = -1; i <= 1; ++i)
				dl->AddLine(ImVec2(c.x - x, c.y + i * h * 0.36f), ImVec2(c.x + x, c.y + i * h * 0.36f), colour, w * 1.2f);
			break;
		}
		case Glyph::TouchPad:
		case Glyph::TouchPadLeft:
		case Glyph::TouchPadRight:
		{
			const float hw = GlyphWidth(glyph, size) * 0.5f;
			const Rect r(c.x - hw, c.y - h * 0.62f, c.x + hw, c.y + h * 0.62f);
			if (glyph == Glyph::TouchPadLeft)
				dl->AddRectFilled(r.Min(), ImVec2(c.x, r.y1), colour, h * 0.22f, ImDrawFlags_RoundCornersLeft);
			if (glyph == Glyph::TouchPadRight)
				dl->AddRectFilled(ImVec2(c.x, r.y0), r.Max(), colour, h * 0.22f, ImDrawFlags_RoundCornersRight);
			kit::RoundedRectOutline(dl, r, h * 0.22f, colour, w);
			break;
		}
		case Glyph::L1:
		case Glyph::R1:
		case Glyph::L2:
		case Glyph::R2:
		{
			const float hw = GlyphWidth(glyph, size) * 0.5f;
			const Rect r(c.x - hw, c.y - h * 0.72f, c.x + hw, c.y + h * 0.72f);
			kit::RoundedRectOutline(dl, r, h * 0.5f, colour, w);
			const char* label = glyph == Glyph::L1 ? "L1" : glyph == Glyph::R1 ? "R1" : glyph == Glyph::L2 ? "L2" : "R2";
			if (font)
				kit::TextCentred(dl, font, size * 0.62f, ImVec2(c.x, c.y + size * 0.02f), colour, label);
			break;
		}
		case Glyph::LeftStick:
		{
			dl->AddCircle(c, h * 0.9f, colour, 32, w);
			dl->AddCircleFilled(c, h * 0.5f, colour, 24);
			break;
		}
		}
	}
}
