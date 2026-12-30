// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the controllers' drawings (ControllerArt.h).

#include "ui/ControllerArt.h"
#include "ui/DrawKit.h"
#include "ui/Theme.h"

#include "imgui_internal.h"

#include <algorithm>
#include <cmath>

namespace ps5::ui
{
	namespace
	{
		// A drawing's own units (its first half is measured from the middle) to output pixels.
		struct Sheet
		{
			ImDrawList* dl;
			ImVec2 centre;
			float k;	  // output pixels a unit
			float alpha;

			ImVec2 At(float x, float y) const { return ImVec2(centre.x + x * k, centre.y + y * k); }
			Rect Box(float x0, float y0, float x1, float y1) const { return Rect(At(x0, y0).x, At(x0, y0).y, At(x1, y1).x, At(x1, y1).y); }
			ImU32 C(uint32_t rgb, float a = 1.f) const { return Rgb(rgb, static_cast<uint8_t>(255.f * std::clamp(a * alpha, 0.f, 1.f))); }
			void Disc(float x, float y, float r, ImU32 colour) const { dl->AddCircleFilled(At(x, y), r * k, colour, 0); }
			void Ring(float x, float y, float r, float w, ImU32 colour) const { dl->AddCircle(At(x, y), r * k, colour, 0, std::max(1.f, w * k)); }
			void Round(float x0, float y0, float x1, float y1, float r, ImU32 colour) const { kit::RoundedRect(dl, Box(x0, y0, x1, y1), r * k, colour); }
			void Gradient(float x0, float y0, float x1, float y1, float r, ImU32 top, ImU32 bottom) const
			{
				kit::GradientRect(dl, Box(x0, y0, x1, y1), r * k, top, bottom);
			}
			// A plus sign in one piece (no seam where its arms cross).
			void Cross(float x, float y, float reach, float half, ImU32 colour) const
			{
				const ImVec2 p[12] = {At(x - half, y - reach), At(x + half, y - reach), At(x + half, y - half), At(x + reach, y - half),
									  At(x + reach, y + half), At(x + half, y + half), At(x + half, y + reach), At(x - half, y + reach),
									  At(x - half, y + half), At(x - reach, y + half), At(x - reach, y - half), At(x - half, y - half)};
				dl->AddConcavePolyFilled(p, 12, colour);
			}
			// A button standing on the shell: its shadow, its face, its edge.
			void Button(float x, float y, float r, ImU32 shadow) const
			{
				Disc(x, y + r * 0.16f, r * 1.16f, shadow);
				Gradient(x - r, y - r, x + r, y + r, r, C(0xFFFFFF), C(0xD9DDDF));
			}
		};

		// The Pro Controller's shell, clockwise from the top's middle: one half as curves, the other its mirror.
		struct Curve
		{
			ImVec2 a, b, end; // control points and end; it starts at the one before's end
		};
		constexpr ImVec2 kShellStart(0.f, -218.f);
		constexpr Curve kShell[] = {
			{ImVec2(60.f, -218.f), ImVec2(110.f, -222.f), ImVec2(160.f, -232.f)},	  // the dip between the shoulders
			{ImVec2(225.f, -246.f), ImVec2(285.f, -240.f), ImVec2(315.f, -198.f)}, // the shoulder
			{ImVec2(362.f, -130.f), ImVec2(396.f, 70.f), ImVec2(399.f, 225.f)},	  // the outer side
			{ImVec2(400.f, 272.f), ImVec2(376.f, 295.f), ImVec2(340.f, 295.f)},	  // the grip's end
			{ImVec2(286.f, 295.f), ImVec2(250.f, 206.f), ImVec2(180.f, 168.f)},	  // its inner side
			{ImVec2(130.f, 142.f), ImVec2(70.f, 140.f), ImVec2(0.f, 140.f)},	  // the lower edge
		};

		void ShellPath(const Sheet& s, float grow, float down)
		{
			constexpr int kSteps = 10;
			ImVec2 half[IM_ARRAYSIZE(kShell) * kSteps + 1];
			int n = 0;
			half[n++] = kShellStart;
			ImVec2 from = kShellStart;
			for (const Curve& c : kShell)
			{
				for (int i = 1; i <= kSteps; ++i)
					half[n++] = ImBezierCubicCalc(from, c.a, c.b, c.end, static_cast<float>(i) / kSteps);
				from = c.end;
			}
			for (int i = 0; i < n; ++i)
				s.dl->PathLineTo(s.At(half[i].x * grow, half[i].y * grow + down));
			for (int i = n - 2; i > 0; --i)
				s.dl->PathLineTo(s.At(-half[i].x * grow, half[i].y * grow + down));
		}
	}

	void DrawProController(ImDrawList* dl, ImVec2 centre, float width, bool lit)
	{
		const Sheet s{dl, centre, width / 800.f, lit ? 1.f : 0.45f};
		ShellPath(s, 1.02f, 14.f);
		dl->PathFillConcave(Rgb(0x3C5058, lit ? 70 : 30));
		for (const float side : {-1.f, 1.f})
		{
			// ZL and ZR behind, L and R before them, both half under the shell
			const float in = 191.f * side, out = 247.f * side;
			s.Gradient(std::min(in, out), -290.f, std::max(in, out), -220.f, 18.f, s.C(0xD5DADC), s.C(0x9FA8AC));
			const ImVec2 bar[4] = {s.At(158.f * side, -250.f), s.At(236.f * side, -262.f), s.At(292.f * side, -238.f), s.At(312.f * side, -206.f)};
			for (int pass = 0; pass < 2; ++pass) // its edge, then its face
			{
				dl->PathLineTo(bar[0]);
				dl->PathBezierCubicCurveTo(s.At(190.f * side, -262.f), s.At(214.f * side, -264.f), bar[1], 8);
				dl->PathBezierCubicCurveTo(s.At(262.f * side, -258.f), s.At(280.f * side, -250.f), bar[2], 8);
				dl->PathLineTo(bar[3]);
				dl->PathStroke(pass == 0 ? s.C(0x8E989D) : s.C(0xE3E7E9), 0, std::max(1.f, (pass == 0 ? 34.f : 24.f) * s.k));
			}
		}
		const int first = dl->VtxBuffer.Size;
		ShellPath(s, 1.f, 0.f);
		dl->PathFillConcave(s.C(0xFFFFFF));
		ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, first, dl->VtxBuffer.Size, s.At(0.f, -240.f), s.At(0.f, 200.f), Rgb(0x4A5057), Rgb(0x0C0E10));
		// the light along its upper edge
		dl->PathLineTo(s.At(-300.f, -196.f));
		dl->PathBezierCubicCurveTo(s.At(-240.f, -246.f), s.At(-120.f, -204.f), s.At(0.f, -204.f), 12);
		dl->PathBezierCubicCurveTo(s.At(120.f, -204.f), s.At(240.f, -246.f), s.At(300.f, -196.f), 12);
		dl->PathStroke(s.C(0xFFFFFF, 0.35f), 0, std::max(1.f, 6.f * s.k));

		const ImU32 well = s.C(0x000000, 0.75f);
		for (const float x : {-238.f, 238.f})
		{
			s.Disc(x, -104.f, 60.f, well);
			s.Gradient(x - 47.f, -151.f, x + 47.f, -57.f, 47.f, s.C(0xFFFFFF), s.C(0xC4C9CC));
			s.Ring(x, -104.f, 33.f, 3.f, s.C(0x9BA2A6));
		}
		s.Cross(-149.f, 28.f, 64.f, 25.f, well);
		s.Cross(-149.f, 25.f, 58.f, 19.f, s.C(0xEEF0F1));
		s.Button(148.f, -26.f, 27.f, well);
		s.Button(92.f, 27.f, 27.f, well);
		s.Button(205.f, 27.f, 27.f, well);
		s.Button(148.f, 79.f, 27.f, well);
		for (const float x : {-67.f, 0.f, 66.f})
			s.Button(x, -70.f, 17.f, well);
		s.Button(0.f, 26.f, 18.f, well);
		s.Ring(0.f, 26.f, 8.f, 4.f, s.C(0xE4405A));
		s.Disc(-50.f, 112.f, 9.f, lit ? Rgb(0x2E8BFF) : s.C(0x3A4046));
		for (const float x : {-17.f, 17.f, 50.f})
			s.Disc(x, 112.f, 6.f, s.C(0x4B5259));
	}

	void DrawGamePad(ImDrawList* dl, ImVec2 centre, float width, bool lit)
	{
		const Sheet s{dl, centre, width / 950.f, lit ? 1.f : 0.5f};
		kit::SoftShadow(dl, s.Box(-475.f, -238.f, 475.f, 262.f), 130.f * s.k, 60.f * s.k, Rgb(0x3C5058, lit ? 110 : 50), true);
		for (const float side : {-1.f, 1.f}) // L and R, seen at the corners
		{
			dl->PathArcTo(s.At(345.f * side, -120.f), 134.f * s.k, side < 0.f ? 3.45f : -1.45f, side < 0.f ? 4.59f : -0.31f, 14);
			dl->PathStroke(s.C(0xAEB6BA), 0, std::max(1.f, 12.f * s.k));
		}
		s.Round(-475.f, -250.f, 475.f, 250.f, 130.f, s.C(0xB4BCC0));
		s.Gradient(-470.f, -246.f, 470.f, 244.f, 126.f, s.C(0xFFFFFF), s.C(0xDADFE2));
		// the camera's bar
		s.Gradient(-134.f, -224.f, 134.f, -192.f, 16.f, s.C(0x7C858B), s.C(0x434B51));
		s.Disc(0.f, -208.f, 12.f, s.C(0x15191C));
		s.Disc(0.f, -208.f, 5.f, s.C(0x5E86A8));
		// the screen: on, in the theme's turquoise
		s.Round(-270.f, -156.f, 270.f, 160.f, 10.f, s.C(0xB9C1C5));
		s.Round(-262.f, -148.f, 262.f, 152.f, 6.f, s.C(0x2E363B));
		const Rect screen = s.Box(-253.f, -140.f, 253.f, 144.f);
		kit::GradientRect(dl, screen, 0.f, lit ? Rgb(0x49D3E8) : s.C(0x59636A), lit ? Rgb(0x0097B8) : s.C(0x3F484E));
		const ImVec2 shine[4] = {s.At(-253.f, -140.f), s.At(60.f, -140.f), s.At(-90.f, 144.f), s.At(-253.f, 144.f)};
		dl->AddConvexPolyFilled(shine, 4, Rgb(0xFFFFFF, lit ? 50 : 20));

		const ImU32 well = s.C(0x8D979C);
		for (const float x : {-390.f, 392.f})
		{
			s.Disc(x, -130.f, 43.f, s.C(0xBAC2C6));
			s.Gradient(x - 34.f, -164.f, x + 34.f, -96.f, 34.f, s.C(0xFFFFFF), s.C(0xDDE1E3));
			s.Ring(x, -130.f, 23.f, 4.f, s.C(0xA5AEB2));
		}
		s.Cross(-351.f, -23.f, 50.f, 20.f, well);
		s.Cross(-351.f, -25.f, 44.f, 14.f, s.C(0xF6F8F8));
		s.Button(356.f, -58.f, 19.f, well);
		s.Button(315.f, -22.f, 19.f, well);
		s.Button(397.f, -22.f, 19.f, well);
		s.Button(356.f, 15.f, 19.f, well);
		s.Button(314.f, 76.f, 13.f, well);
		s.Button(314.f, 124.f, 13.f, well);
		s.Button(0.f, 202.f, 17.f, well);
		s.Ring(0.f, 202.f, 20.f, 6.f, lit ? Rgb(0x3D86FF) : s.C(0x9AA3A8));
		s.Button(248.f, 202.f, 12.f, s.C(0xE4405A));
		s.Round(-322.f, 197.f, -300.f, 205.f, 4.f, s.C(0x3A4247));
		s.Round(300.f, 197.f, 322.f, 205.f, 4.f, s.C(0x3A4247));
	}

	namespace
	{
		// The Wii Remote, 104 by 420, its front end up.
		void WiiRemote(const Sheet& s)
		{
			kit::SoftShadow(s.dl, s.Box(-52.f, -202.f, 52.f, 218.f), 22.f * s.k, 26.f * s.k, s.C(0x3C5058, 0.4f), true);
			s.Round(-52.f, -210.f, 52.f, 210.f, 20.f, s.C(0xB4BCC0));
			s.Gradient(-49.f, -207.f, 49.f, 207.f, 17.f, s.C(0xFFFFFF), s.C(0xE1E5E7));
			s.Round(-30.f, -210.f, 30.f, -203.f, 3.f, s.C(0x1B2024)); // the window its pointer looks through
			const ImU32 well = s.C(0x8D979C);
			s.Disc(-31.f, -182.f, 7.f, s.C(0xE4405A)); // power
			s.Cross(0.f, -133.f, 32.f, 12.f, well);
			s.Cross(0.f, -135.f, 28.f, 9.f, s.C(0xF6F8F8));
			s.Button(0.f, -66.f, 20.f, well);
			for (const float x : {-31.f, 0.f, 31.f})
				s.Button(x, -14.f, 9.f, well);
			s.Ring(0.f, -14.f, 12.f, 3.f, s.C(0x5FB9E8));
			for (const float y : {24.f, 38.f, 52.f}) // the speaker
				for (const float x : {-14.f, 0.f, 14.f})
					s.Disc(x, y, 3.f, s.C(0x9AA3A8));
			s.Button(0.f, 98.f, 15.f, well);
			s.Button(0.f, 140.f, 15.f, well);
			for (int i = 0; i < 4; ++i)
				s.Round(-31.f + 17.f * static_cast<float>(i), 180.f, -20.f + 17.f * static_cast<float>(i), 188.f, 2.f, i == 0 ? s.C(0x2E8BFF) : s.C(0xB4BCC0));
		}

		// The Nunchuck, 130 by 260: an egg with its stick.
		void Nunchuck(const Sheet& s)
		{
			const auto egg = [&](float grow, float down, ImU32 colour) {
				const ImVec2 p[] = {ImVec2(0.f, -118.f), ImVec2(46.f, -118.f), ImVec2(66.f, -84.f), ImVec2(66.f, -40.f), ImVec2(66.f, 22.f), ImVec2(44.f, 128.f),
									ImVec2(0.f, 128.f), ImVec2(-44.f, 128.f), ImVec2(-66.f, 22.f), ImVec2(-66.f, -40.f), ImVec2(-66.f, -84.f), ImVec2(-46.f, -118.f), ImVec2(0.f, -118.f)};
				const auto at = [&](int i) { return s.At(p[i].x * grow, p[i].y * grow + down); };
				s.dl->PathLineTo(at(0));
				for (int i = 1; i < 13; i += 3)
					s.dl->PathBezierCubicCurveTo(at(i), at(i + 1), at(i + 2), 14);
				s.dl->PathFillConvex(colour);
			};
			egg(1.06f, 8.f, s.C(0x3C5058, 0.18f));
			egg(1.03f, 0.f, s.C(0xB4BCC0));
			const int first = s.dl->VtxBuffer.Size;
			egg(0.99f, 0.f, s.C(0xFFFFFF));
			ImGui::ShadeVertsLinearColorGradientKeepAlpha(s.dl, first, s.dl->VtxBuffer.Size, s.At(0.f, -110.f), s.At(0.f, 130.f), Rgb(0xFFFFFF), Rgb(0xDADFE2));
			s.Disc(0.f, -56.f, 43.f, s.C(0xBAC2C6));
			s.Gradient(-33.f, -89.f, 33.f, -23.f, 33.f, s.C(0xFFFFFF), s.C(0xD5DADC));
			s.Ring(0.f, -56.f, 22.f, 4.f, s.C(0xA5AEB2));
		}

		// The Classic Controller, 760 by 360.
		void Classic(const Sheet& s)
		{
			kit::SoftShadow(s.dl, s.Box(-380.f, -168.f, 380.f, 192.f), 150.f * s.k, 40.f * s.k, s.C(0x3C5058, 0.4f), true);
			for (const float side : {-1.f, 1.f}) // L and R
				s.Round(std::min(150.f * side, 330.f * side), -196.f, std::max(150.f * side, 330.f * side), -120.f, 30.f, s.C(0xAEB6BA));
			s.Round(-380.f, -180.f, 380.f, 180.f, 150.f, s.C(0xB4BCC0));
			s.Gradient(-374.f, -175.f, 374.f, 174.f, 145.f, s.C(0xFFFFFF), s.C(0xDADFE2));
			const ImU32 well = s.C(0x8D979C);
			s.Cross(-252.f, -34.f, 78.f, 27.f, well);
			s.Cross(-252.f, -38.f, 70.f, 20.f, s.C(0xF6F8F8));
			for (const ImVec2 p : {ImVec2(252.f, -98.f), ImVec2(190.f, -38.f), ImVec2(314.f, -38.f), ImVec2(252.f, 22.f)})
				s.Button(p.x, p.y, 30.f, well);
			for (const float x : {-104.f, 104.f})
			{
				s.Disc(x, 84.f, 66.f, s.C(0xBAC2C6));
				s.Gradient(x - 50.f, 34.f, x + 50.f, 134.f, 50.f, s.C(0xFFFFFF), s.C(0xD5DADC));
				s.Ring(x, 84.f, 34.f, 5.f, s.C(0xA5AEB2));
			}
			for (const float x : {-52.f, 0.f, 52.f})
				s.Button(x, -44.f, 15.f, well);
		}
	}

	void DrawHeldController(ImDrawList* dl, HeldArt art, ImVec2 centre, float width, float height, bool lit, ImU32 faint)
	{
		const auto sheet = [&](float w, float h, float dx) {
			const float k = std::min(width / w, height / h);
			return Sheet{dl, ImVec2(centre.x + dx * k, centre.y), k, lit ? 1.f : 0.5f};
		};
		switch (art)
		{
		case HeldArt::GamePad: DrawGamePad(dl, centre, 950.f * std::min(width / 950.f, height / 520.f), lit); break;
		case HeldArt::Pro: DrawProController(dl, centre, 800.f * std::min(width / 800.f, height / 590.f), lit); break;
		case HeldArt::Classic: Classic(sheet(770.f, 390.f, 0.f)); break;
		case HeldArt::WiiRemote: WiiRemote(sheet(104.f, 424.f, 0.f)); break;
		case HeldArt::WiiRemoteSideways:
		{
			// drawn upright, then turned a quarter to the left: its front end to the left
			const int first = dl->VtxBuffer.Size;
			WiiRemote(sheet(424.f, 104.f, 0.f));
			for (int i = first; i < dl->VtxBuffer.Size; ++i)
			{
				ImVec2& p = dl->VtxBuffer[i].pos;
				p = ImVec2(centre.x + (p.y - centre.y), centre.y - (p.x - centre.x));
			}
			break;
		}
		case HeldArt::WiiRemoteNunchuck:
		{
			const Sheet s = sheet(330.f, 424.f, 0.f);
			// the cable, from one's foot to the other's
			dl->PathLineTo(s.At(-92.f, 205.f));
			dl->PathBezierCubicCurveTo(s.At(-92.f, 262.f), s.At(82.f, 262.f), s.At(82.f, 168.f), 20);
			dl->PathStroke(s.C(0x9AA3A8), 0, std::max(1.f, 9.f * s.k));
			WiiRemote(sheet(330.f, 424.f, -92.f));
			Nunchuck(Sheet{dl, s.At(82.f, 40.f), s.k, s.alpha});
			break;
		}
		case HeldArt::None:
		{
			const float h = std::min(height, width * 0.62f), arm = h * 0.17f, w = std::max(2.f, h * 0.035f);
			const Rect r(centre.x - h * 0.8f, centre.y - h * 0.5f, centre.x + h * 0.8f, centre.y + h * 0.5f);
			kit::RoundedRectOutline(dl, r, h * 0.3f, Fade(faint, 0.55f), w);
			dl->AddLine(ImVec2(centre.x - arm, centre.y), ImVec2(centre.x + arm, centre.y), Fade(faint, 0.8f), w * 1.4f);
			dl->AddLine(ImVec2(centre.x, centre.y - arm), ImVec2(centre.x, centre.y + arm), Fade(faint, 0.8f), w * 1.4f);
			break;
		}
		}
	}

	void DrawControllerIcon(ImDrawList* dl, ImVec2 centre, float width, ImU32 colour, ImU32 marks)
	{
		const Sheet s{dl, centre, width / 800.f, 1.f};
		for (const float side : {-1.f, 1.f})
		{
			const float in = 190.f * side, out = 280.f * side;
			s.Round(std::min(in, out), -290.f, std::max(in, out), -200.f, 26.f, colour);
		}
		ShellPath(s, 1.f, 0.f);
		dl->PathFillConcave(colour);
		s.Disc(-238.f, -98.f, 54.f, marks);
		s.Disc(238.f, -98.f, 54.f, marks);
		s.Cross(-140.f, 36.f, 64.f, 22.f, marks);
		for (const ImVec2 p : {ImVec2(145.f, -26.f), ImVec2(87.f, 32.f), ImVec2(203.f, 32.f), ImVec2(145.f, 90.f)})
			s.Disc(p.x, p.y, 29.f, marks);
	}

	void DrawHeldIcon(ImDrawList* dl, HeldArt art, ImVec2 centre, float size, ImU32 colour, ImU32 marks)
	{
		// in a square of 100
		const Sheet s{dl, centre, size / 100.f, 1.f};
		const auto remote = [&](float x) {
			s.Round(x - 17.f, -50.f, x + 17.f, 50.f, 8.f, colour);
			s.Cross(x, -31.f, 10.f, 3.5f, marks);
			s.Disc(x, -8.f, 7.f, marks);
			for (const float dot : {-9.f, 0.f, 9.f})
				s.Disc(x + dot, 8.f, 2.6f, marks);
			s.Disc(x, 24.f, 4.5f, marks);
			s.Disc(x, 37.f, 4.5f, marks);
		};
		switch (art)
		{
		case HeldArt::None: break;
		case HeldArt::GamePad:
			s.Round(-50.f, -28.f, 50.f, 28.f, 17.f, colour);
			s.Round(-26.f, -17.f, 26.f, 17.f, 4.f, marks);
			for (const float x : {-38.f, 38.f})
				s.Disc(x, -9.f, 6.f, marks);
			break;
		case HeldArt::Pro: DrawControllerIcon(dl, centre, size, colour, marks); break;
		case HeldArt::Classic:
			s.Round(-50.f, -24.f, 50.f, 24.f, 20.f, colour);
			s.Cross(-33.f, -5.f, 11.f, 3.8f, marks);
			for (const ImVec2 p : {ImVec2(33.f, -14.f), ImVec2(24.f, -5.f), ImVec2(42.f, -5.f), ImVec2(33.f, 4.f)})
				s.Disc(p.x, p.y, 3.8f, marks);
			for (const float x : {-13.f, 13.f})
				s.Disc(x, 11.f, 7.5f, marks);
			break;
		case HeldArt::WiiRemote: remote(0.f); break;
		case HeldArt::WiiRemoteSideways:
		{
			// drawn upright, then turned a quarter to the left, as DrawHeldController's
			const int first = dl->VtxBuffer.Size;
			remote(0.f);
			for (int i = first; i < dl->VtxBuffer.Size; ++i)
			{
				ImVec2& p = dl->VtxBuffer[i].pos;
				p = ImVec2(centre.x + (p.y - centre.y), centre.y - (p.x - centre.x));
			}
			break;
		}
		case HeldArt::WiiRemoteNunchuck:
			remote(-28.f);
			s.Round(6.f, -26.f, 46.f, 36.f, 20.f, colour);
			s.Disc(26.f, -7.f, 11.f, marks);
			break;
		}
	}
}
