// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Home in the Wii U Menu theme (Interface > Theme): the games as square glass tiles, five by
// three a page with the next page in sight, the chosen one framed in cyan with its name in a bubble, and a
// dock of coloured shapes in place of the tabs. Places and sizes are those measured on a screenshot of the
// console's menu.
//
// Everything here is drawn: shapes, colours and icons are this port's own (nothing is taken from the
// console's menu), and the pictures are the games' own icons (meta/iconTex.tga, 128x128).

#include "ui/ControllerArt.h"
#include "ui/LauncherImpl.h"

#include <algorithm>
#include <cmath>
#include <utility>
#include <cstdio>

namespace ps5::ui
{
	namespace
	{
		// Logical px (1920x1080).
		constexpr float kFirstX = 396.f, kFirstY = 246.f; // the first tile's centre
		constexpr float kPitchX = 282.f, kPitchY = 264.f;
		constexpr float kTile = 225.f, kArt = 190.f;
		constexpr float kFocusW = 274.f, kFocusH = 276.f, kFocusArtW = 224.f, kFocusArtH = 188.f;
		constexpr float kPageStride = 1464.f; // the next page's first column shows at the edge
		constexpr float kDockY = 990.f, kDockPitch = 207.f, kDockSize = 112.f;

		struct DockItem
		{
			WiiUHome::Dock id;
			const char* label;
			Icon icon; // its colour goes with it (widget::ColourButton)
		};
		constexpr DockItem kDock[WiiUHome::kDockCount] = {
			{WiiUHome::Dock::Library, "Library", Icon::Grid},
			{WiiUHome::Dock::Account, "Account settings", Icon::Person},
			{WiiUHome::Dock::Updates, "System Updates", Icon::Download},
			{WiiUHome::Dock::Controllers, "Controllers", Icon::Gamepad},
			{WiiUHome::Dock::Folders, "Folders", Icon::Folder},
			{WiiUHome::Dock::Settings, "Settings", Icon::Gear},
			{WiiUHome::Dock::About, "About", Icon::Info},
		};

		float Lerp(float a, float b, float t) { return a + (b - a) * t; }

		// A tile of clear glass: what is behind shows through; bright at its edge and in two corners.
		void ClearGlass(const Ctx& c, const Rect& r, float radius, float strength)
		{
			const Palette& p = c.C();
			ImDrawList* dl = c.dl;
			kit::SoftShadow(dl, r.Offset(0, c.S(3.f)), radius, c.S(13.f), Fade(p.glassShadow, 1.3f * strength), false);
			kit::GradientRect(dl, r, radius, Fade(p.glassTop, 0.36f * strength), Fade(p.glassBottom, 0.26f * strength));
			// the thickness of the edge
			kit::RoundedRectOutline(dl, r.Expand(-c.S(7.f)), radius - c.S(7.f), Fade(p.glassLine, 0.3f * strength), c.S(11.f));
			kit::RoundedRectOutline(dl, r.Expand(-c.S(14.f)), radius - c.S(13.f), Fade(p.glassRim, 0.5f * strength), std::max(1.f, c.S(1.f)));
			kit::RoundedRectOutline(dl, r, radius, Fade(p.glassRim, 0.7f * strength), std::max(1.f, c.S(1.f)));
			kit::RoundedRectOutline(dl, r.Expand(-c.S(1.5f)), radius - c.S(1.5f), Fade(p.glassLine, strength), std::max(1.f, c.S(2.5f)));
			// the light in the top left corner, and what is left of it in the bottom right one
			for (int i = 0; i < 2; ++i)
			{
				const float s = i == 0 ? 1.f : -1.f, in = c.S(11.f), far = radius * 1.05f;
				const ImVec2 k = i == 0 ? r.Min() : r.Max();
				const auto at = [&](float x, float y) { return ImVec2(k.x + s * x, k.y + s * y); };
				dl->PathLineTo(at(in, far));
				dl->PathBezierQuadraticCurveTo(at(in, in), at(far, in), 12);
				dl->PathStroke(Fade(p.glassLine, (i == 0 ? 1.1f : 0.7f) * strength), 0, c.S(7.f));
			}
		}

		// White letters with a dark edge.
		void Outlined(const Ctx& c, float logical, ImVec2 centre, const char* text, float a)
		{
			ImFont* font = c.F(Weight::Bold, logical);
			const float size = c.S(logical), edge = c.S(3.5f);
			const ImU32 edgeColour = Mix(c.C().accentText, Rgb(0x26343A), 0.45f);
			for (int i = 0; i < 12; ++i)
			{
				const float t = 6.2831853f * static_cast<float>(i) / 12.f;
				kit::TextCentred(c.dl, font, size, ImVec2(centre.x + std::cos(t) * edge, centre.y + std::sin(t) * edge + c.S(1.f)), Fade(edgeColour, a), text);
			}
			kit::TextCentred(c.dl, font, size, centre, Fade(Rgb(0xFFFFFF), a), text);
		}

		// The four corners around what the buttons are on, breathing.
		void Corners(const Ctx& c, const Rect& box, float a)
		{
			const float breath = c.reducedMotion ? 0.5f : 0.5f + 0.5f * std::sin(c.time * 4.f);
			const Rect r = box.Expand(c.S(5.f + 5.f * breath));
			const float len = c.S(34.f), round = c.S(26.f);
			for (int i = 0; i < 4; ++i)
			{
				const float sx = i % 2 ? -1.f : 1.f, sy = i < 2 ? 1.f : -1.f;
				const ImVec2 k(sx > 0 ? r.x0 : r.x1, sy > 0 ? r.y0 : r.y1);
				for (int pass = 0; pass < 3; ++pass)
				{
					c.dl->PathLineTo(ImVec2(k.x, k.y + sy * len));
					c.dl->PathLineTo(ImVec2(k.x, k.y + sy * round));
					c.dl->PathBezierQuadraticCurveTo(k, ImVec2(k.x + sx * round, k.y), 10);
					c.dl->PathLineTo(ImVec2(k.x + sx * len, k.y));
					const ImU32 colour = pass == 2 ? Fade(Mix(c.C().selection, Rgb(0xFFFFFF), 0.6f), 0.92f) : Fade(c.C().selection, 0.27f);
					c.dl->PathStroke(Fade(colour, a), 0, c.S(pass == 0 ? 20.f : pass == 1 ? 15.f : 9.f));
				}
			}
		}

		// The name of what is chosen, its point on `tip`: over it, or under it where the top row leaves no room.
		void Bubble(const Ctx& c, ImVec2 tip, const char* text, float amount, bool under = false)
		{
			if (amount <= 0.01f)
				return;
			ImDrawList* dl = c.dl;
			const float maxText = c.S(1100.f);
			float logical = 72.f;
			ImFont* font = c.F(Weight::SemiBold, logical);
			float textW = kit::TextSize(font, c.S(logical), text).x;
			if (textW > maxText) // a long name: smaller, then cut
			{
				logical = std::max(46.f, logical * maxText / textW);
				font = c.F(Weight::SemiBold, logical);
				textW = std::min(kit::TextSize(font, c.S(logical), text).x, maxText);
			}
			const float size = c.S(logical);
			const float w = std::max(textW + c.S(76.f), c.S(220.f)), h = c.S(132.f), point = c.S(32.f);
			const float top = under ? tip.y + point : tip.y - point - h;
			const float left = std::clamp(tip.x - w * 0.5f, c.P(24.f, 0).x, c.P(1896.f, 0).x - w);
			const Rect r(left, top, left + w, top + h);
			const float radius = c.S(30.f), root = under ? r.y0 : r.y1;
			const ImU32 face = Fade(c.C().bubble, 0.9f * amount);
			kit::SoftShadow(dl, r.Offset(0, c.S(4.f)), radius, c.S(18.f), Fade(c.C().glassShadow, 1.2f * amount), false);
			kit::RoundedRect(dl, r, radius, face);
			kit::RoundedRectOutline(dl, r.Expand(-c.S(1.5f)), radius - c.S(1.5f), Fade(c.C().glassLine, 0.8f * amount), c.S(3.f));
			if (under)
				dl->AddTriangleFilled(ImVec2(tip.x, tip.y), ImVec2(tip.x + c.S(20.f), root), ImVec2(tip.x - c.S(20.f), root), Fade(c.C().bubble, amount));
			else
				dl->AddTriangleFilled(ImVec2(tip.x - c.S(20.f), root), ImVec2(tip.x + c.S(20.f), root), ImVec2(tip.x, tip.y), Fade(c.C().bubble, amount));
			const float textH = kit::TextSize(font, size, "A").y;
			kit::TextEllipsis(dl, font, size, ImVec2(r.Centre().x - textW * 0.5f, r.Centre().y - textH * 0.5f), maxText + 1.f, Fade(c.C().text, amount), text);
		}

		// A page's arrow at the screen's edge: a wedge, hollow behind.
		void Arrow(const Ctx& c, bool right, float cx, float cy, float z)
		{
			ImDrawList* dl = c.dl;
			const float s = right ? 1.f : -1.f;
			const ImVec2 o = c.P(cx, cy);
			for (int pass = 0; pass < 4; ++pass)
			{
				const bool shadow = pass < 3;
				const float down = shadow ? c.S(4.f) : 0.f, round = c.S((shadow ? 21.f - 3.f * static_cast<float>(pass) : 12.f) * z);
				const auto at = [&](float x, float y) { return ImVec2(o.x + s * c.S(x * z), o.y + c.S(y * z) + down); };
				const int start = dl->VtxBuffer.Size;
				const float slope = std::atan2(134.f, 134.f), kPi = 3.14159265f;
				// round the three corners, then back along the hollow
				ImVec2 points[80];
				int n = 0;
				const auto arc = [&](float x, float y, float a0, float a1) {
					const ImVec2 p = at(x, y);
					for (int i = 0; i <= 8; ++i)
					{
						const float a = a0 + (a1 - a0) * static_cast<float>(i) / 8.f;
						points[n++] = ImVec2(p.x + s * std::cos(a) * round, p.y + std::sin(a) * round);
					}
				};
				arc(-66.f, -134.f, -kPi * 0.95f, slope - kPi * 0.5f);
				arc(66.f, 0.f, slope - kPi * 0.5f, kPi * 0.5f - slope);
				arc(-66.f, 134.f, kPi * 0.5f - slope, kPi * 0.95f);
				const ImVec2 from = points[n - 1], to = points[0], bend = at(-24.f, 0.f);
				for (int i = 1; i < 20; ++i)
				{
					const float t = static_cast<float>(i) / 20.f, u = 1.f - t;
					points[n++] = ImVec2(u * u * from.x + 2.f * u * t * bend.x + t * t * to.x, u * u * from.y + 2.f * u * t * (bend.y - down) + t * t * to.y);
				}
				if (!right) // clockwise on the screen either way: the filled edge's smoothing needs it
					std::reverse(points, points + n);
				dl->AddConcavePolyFilled(points, n, shadow ? Fade(c.C().glassShadow, 0.5f) : Fade(c.C().bubble, 2.f));
				if (!shadow)
				{
					// lit from above
					const ImU32 light = c.C().bubble, dark = Mix(c.C().bubble, c.C().background, 0.55f);
					for (int i = start; i < dl->VtxBuffer.Size; ++i)
					{
						ImDrawVert& v = dl->VtxBuffer[i];
						const float t = std::clamp((v.pos.y - o.y + c.S(146.f * z)) / c.S(292.f * z), 0.f, 1.f);
						v.col = (v.col & IM_COL32_A_MASK) | (Mix(light, dark, t) & ~IM_COL32_A_MASK);
					}
				}
			}
		}

		// The faint shapes that drift behind: a D-pad, a ring, a pad and rounded squares, all white.
		void Drift(const Ctx& c)
		{
			struct Shape
			{
				float x, y, size, angle, speed;
				int kind; // 0 rounded square, 1 cross, 2 ring, 3 controller
				uint8_t alpha;
			};
			static constexpr Shape shapes[] = {
				{1290.f, 150.f, 150.f, -0.35f, 0.11f, 3, 95}, {1700.f, 380.f, 86.f, 0.3f, 0.17f, 0, 90}, {120.f, 520.f, 100.f, 0.5f, 0.13f, 1, 100},
				{250.f, 860.f, 66.f, 0.f, 0.19f, 2, 95},	  {960.f, 640.f, 130.f, 0.2f, 0.09f, 2, 60},  {1620.f, 830.f, 110.f, -0.4f, 0.12f, 1, 95},
				{560.f, 90.f, 60.f, 0.6f, 0.15f, 0, 80},
			};
			const float t = c.reducedMotion ? 0.f : c.time;
			for (const Shape& s : shapes)
			{
				const ImVec2 o = c.P(s.x + 26.f * std::sin(t * s.speed + s.x), s.y + 20.f * std::cos(t * s.speed * 0.8f + s.y));
				const float a = s.angle + 0.12f * std::sin(t * s.speed * 0.7f + s.x);
				const float ca = std::cos(a), sa = std::sin(a), h = c.S(s.size * 0.5f);
				const ImU32 white = Fade(c.C().drift, s.alpha / 95.f);
				const auto block = [&](float cx, float cy, float hw, float hh, float radius, ImU32 colour) {
					// a rounded rectangle, turned
					for (int corner = 0; corner < 4; ++corner)
					{
						const float px = (corner == 0 || corner == 3 ? -1.f : 1.f) * (hw - radius) + cx;
						const float py = (corner < 2 ? -1.f : 1.f) * (hh - radius) + cy;
						for (int i = 0; i <= 5; ++i)
						{
							const float b = (corner + 2.f + i / 5.f) * 1.5707963f;
							const float x = (px + std::cos(b) * radius) * h, y = (py + std::sin(b) * radius) * h;
							c.dl->PathLineTo(ImVec2(o.x + x * ca - y * sa, o.y + x * sa + y * ca));
						}
					}
					c.dl->PathFillConvex(colour);
				};
				if (s.kind == 0)
					block(0, 0, 1.f, 1.f, 0.3f, white);
				else if (s.kind == 1)
				{
					block(0, 0, 1.f, 0.34f, 0.1f, white);
					block(0, -0.67f, 0.34f, 0.33f, 0.1f, white);
					block(0, 0.67f, 0.34f, 0.33f, 0.1f, white);
				}
				else if (s.kind == 2)
					c.dl->AddCircle(o, h * 0.8f, white, 48, h * 0.34f);
				else
				{
					block(0, 0, 1.6f, 0.86f, 0.36f, white);
					block(0, 0, 0.86f, 0.54f, 0.06f, c.C().driftHole);
				}
			}
		}
	}

	const char* WiiUHome::DockLabel(int index)
	{
		return kDock[std::clamp(index, 0, kDockCount - 1)].label;
	}

	void widget::PageArrow(const Ctx& c, bool right, float x, float y, float scale, bool shown)
	{
		if (shown)
			Arrow(c, right, x, y, scale);
	}

	void widget::BackCorner(const Ctx& c, const char* label)
	{
		c.PointButton(c.R(0.f, 870.f, 300.f, 1080.f), kCircle);
		const ImVec2 o = c.P(76.f, 1104.f);
		const float radius = c.S(254.f);
		for (int i = 0; i < 4; ++i)
			c.dl->AddCircleFilled(o, radius + c.S(3.f + 3.f * static_cast<float>(i)), Fade(c.C().glassShadow, 0.35f), 96);
		c.dl->AddCircleFilled(o, radius, Rgb(0x55585A), 96);
		c.dl->AddCircle(o, radius - c.S(8.f), Rgb(0xFFFFFF, 36), 96, c.S(2.f));
		// An arrow to the left, not the console's cross: beside the pad's buttons that reads as the Cross button
		const ImVec2 tip = c.P(68.f, 952.f);
		const float arm = c.S(23.f), thick = c.S(11.f);
		const ImVec2 head[] = {ImVec2(tip.x + arm, tip.y - arm), tip, ImVec2(tip.x + arm, tip.y + arm)};
		c.dl->AddLine(ImVec2(tip.x + c.S(4.f), tip.y), ImVec2(tip.x + c.S(60.f), tip.y), Rgb(0xFFFFFF), thick);
		c.dl->AddPolyline(head, 3, Rgb(0xFFFFFF), ImDrawFlags_None, thick);
		for (const ImVec2& end : {head[0], head[2], ImVec2(tip.x + c.S(60.f), tip.y)})
			c.dl->AddCircleFilled(end, thick * 0.5f, Rgb(0xFFFFFF), 16);
		DrawGlyph(c.dl, Glyph::Circle, c.P(184.f, 952.f), c.S(48.f), Rgb(0xFFFFFF), c.F(Weight::SemiBold, 48.f / kGlyphInText));
		kit::TextCentred(c.dl, c.F(Weight::SemiBold, 38.f), c.S(38.f), c.P(142.f, 1032.f), Rgb(0xFFFFFF), label);
	}

	void widget::WiiUBackground(const Ctx& c)
	{
		const ImU32 dark = c.C().background, light = c.C().secondary;
		c.dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(c.theme->OutputW(), c.theme->OutputH()), dark, Mix(dark, light, 0.62f), light, Mix(dark, light, 0.5f));
		Drift(c);
	}

	void Launcher::Impl::DrawWiiUBackground()
	{
		widget::WiiUBackground(ctx);
	}

	void Launcher::Impl::OpenDock(int index)
	{
		switch (kDock[std::clamp(index, 0, WiiUHome::kDockCount - 1)].id)
		{
		case WiiUHome::Dock::Library:
			SetTab(Tab::Library, true);
			break;
		case WiiUHome::Dock::Account:
			if (env.folders)
				folders.Open(FoldersUI::Page::Account);
			break;
		case WiiUHome::Dock::Updates:
			OpenSystemUpdates();
			break;
		case WiiUHome::Dock::Controllers:
			if (env.controllers)
				controllers.Open();
			break;
		case WiiUHome::Dock::Folders:
			SetTab(Tab::Settings, true);
			settingsScreen.category = SettingsFoldersCategory();
			break;
		case WiiUHome::Dock::Settings:
			SetTab(Tab::Settings, true);
			break;
		case WiiUHome::Dock::About:
			SetTab(Tab::About, true);
			break;
		}
	}

	void Launcher::Impl::OpenSystemUpdates()
	{
		if (env.systemUpdates)
			systemUpdates.Open(std::exchange(newPatches, false));
		else if (env.graphicPacks)
			packs.OpenDownload();
	}

	void Launcher::Impl::DockInput(const NavFrame& in)
	{
		if (in.Repeat(kLeft) && home.dock > 0)
			--home.dock;
		else if (in.Repeat(kRight) && home.dock < WiiUHome::kDockCount - 1)
			++home.dock;
		else if (in.Pressed(kCross))
			OpenDock(home.dock);
		else if (in.Repeat(kUp) || in.Pressed(kCircle))
			zone = Zone::Content;
	}

	// The top: the logo in a tile of its own, where the console shows the user, and the pages' marks. No clock:
	// the console's menu has none here (Library and About have it).
	void Launcher::Impl::DrawWiiUTop()
	{
		ImDrawList* dl = ctx.dl;
		const Rect frame = ctx.R(56.f, 50.f, 224.f, 218.f);
		ClearGlass(ctx, frame, theme.S(24.f), 1.f);
		const Rect inner = frame.Expand(-theme.S(15.f));
		if (settings.animatedLogo)
		{
			// a glow behind the logo that rises and falls
			constexpr float kPeriod = 4.f; // seconds
			logo.time = std::fmod(logo.time + frameDt, kPeriod);
			const float rise = 0.5f - 0.5f * std::cos(logo.time / kPeriod * 6.2831853f);
			kit::Glow(dl, inner, theme.S(14.f), theme.S(10.f + 8.f * rise), Fade(theme.colours.selection, 0.2f + 0.65f * rise));
		}
		if (logo.button.Valid())
			kit::RoundedImage(dl, logo.button, inner, theme.S(14.f), IM_COL32_WHITE, false);
		else
			kit::TextCentred(dl, ctx.F(Weight::Bold, 30.f), theme.S(30.f), frame.Centre(), theme.colours.text, "CEMU");
		kit::TextCentred(dl, ctx.F(Weight::Regular, 18.f), theme.S(18.f), theme.P(140.f, 240.f), theme.colours.textSecondary, "by Press5elect");

		const int pages = HomePageCount(), page = std::max(0, home.selected) / WiiUHome::kPerPage;
		if (pages > 1)
			for (int i = 0; i < pages; ++i)
			{
				const bool on = i == page;
				const float w = on ? 38.f : 20.f, h = on ? 29.f : 15.f;
				const ImVec2 o = theme.P(960.f + (i - (pages - 1) * 0.5f) * 47.f, 61.f);
				const Rect r(o.x - theme.S(w * 0.5f), o.y - theme.S(h * 0.5f), o.x + theme.S(w * 0.5f), o.y + theme.S(h * 0.5f));
				kit::RoundedRect(dl, r, theme.S(on ? 7.f : 4.f), on ? theme.colours.selection : theme.colours.mark);
			}
	}

	ImVec2 WiiUHome::Place(int place)
	{
		const int slot = place % kPerPage;
		return ImVec2(kFirstX + static_cast<float>(place / kPerPage) * kPageStride + static_cast<float>(slot % kColumns) * kPitchX, kFirstY + static_cast<float>(slot / kColumns) * kPitchY);
	}

	void Launcher::Impl::DrawWiiUHome(float dt)
	{
		ImDrawList* dl = ctx.dl;
		const Palette& p = theme.colours;
		const int n = static_cast<int>(entries.size());
		HomeState& h = home;
		h.selected = std::clamp(h.selected, 0, std::max(0, n - 1));
		const int perPage = WiiUHome::kPerPage, pages = HomePageCount(), page = h.selected / perPage;
		h.pageScroll.Step(static_cast<float>(page), dt, ctx.reducedMotion ? 0.f : theme.t.page * 0.35f);
		const float scroll = h.pageScroll.value;
		// The hand chooses on this page only, and not while it slides: a game that passes under it would bring its own page back.
		const bool still = std::abs(scroll - static_cast<float>(page)) < 0.05f;
		DrawWiiUTop();

		h.lift.Step(h.grabbed ? 1.f : 0.f, dt, ctx.reducedMotion ? 0.f : theme.t.focus * 0.45f);
		const float rest = ctx.reducedMotion ? 0.f : std::exp(-dt * 14.f);
		for (ImVec2& s : h.slide)
		{
			s.x = std::abs(s.x) < 0.5f ? 0.f : s.x * rest;
			s.y = std::abs(s.y) < 0.5f ? 0.f : s.y * rest;
		}

		const LibraryEntry* chosen = nullptr;
		ArtView chosenArt;
		ImVec2 chosenAt;
		float chosenFocus = 0.f;
		const int artPx = static_cast<int>(theme.S(kFocusArtW));
		const int first = std::max(0, static_cast<int>(std::floor(scroll)) - 1);
		const int last = std::min(pages - 1, static_cast<int>(std::ceil(scroll)) + 1);
		for (int pg = first; pg <= last; ++pg)
		{
			float offset = (pg - scroll) * kPageStride;
			if (offset < 0.f)
				offset *= 1.25f; // the page before leaves the screen whole: the logo stands there
			for (int slot = 0; slot < perPage; ++slot)
			{
				const int index = pg * perPage + slot, game = HomeGame(index);
				float x = kFirstX + offset + (slot % WiiUHome::kColumns) * kPitchX, y = kFirstY + (slot / WiiUHome::kColumns) * kPitchY;
				if (game >= 0)
				{
					x += h.slide[static_cast<size_t>(game)].x;
					y += h.slide[static_cast<size_t>(game)].y;
				}
				const ImVec2 o = theme.P(x, y);
				if (o.x < -theme.S(kFocusW) || o.x > theme.OutputW() + theme.S(kFocusW))
					continue;
				const Rect r(o.x - theme.S(kTile * 0.5f), o.y - theme.S(kTile * 0.5f), o.x + theme.S(kTile * 0.5f), o.y + theme.S(kTile * 0.5f));
				const ImVec2 place = theme.P(kFirstX + offset + (slot % WiiUHome::kColumns) * kPitchX, y - (game >= 0 ? h.slide[static_cast<size_t>(game)].y : 0.f));
				if (overlay == Overlay::None && still && pg == page && (game >= 0 || h.dragged))
					ctx.Point(Rect(place.x - theme.S(kTile * 0.5f), place.y - theme.S(kTile * 0.5f), place.x + theme.S(kTile * 0.5f), place.y + theme.S(kTile * 0.5f)), [this, index, n] {
						if (home.grabbed)
						{
							if (home.dragged && std::min(index, n - 1) != home.selected)
								HomeMove(std::min(index, n - 1));
							return;
						}
						zone = Zone::Content;
						home.selected = index;
					});
				if (game < 0)
				{
					ClearGlass(ctx, r, theme.S(28.f), 0.6f); // an empty place
					continue;
				}
				const LibraryEntry& e = entries[static_cast<size_t>(game)];
				const bool focused = index == h.selected && zone == Zone::Content;
				Anim& focus = h.tileFocus[game % 64];
				focus.Step(focused ? 1.f : 0.f, dt, ctx.reducedMotion ? 0.f : theme.t.focus * 0.45f);
				const ArtView view = art.Get(e.titleId, ArtKind::Icon, artPx, artPx, frame);
				if (focused)
				{
					chosen = &e; // drawn last: it stands over its neighbours
					chosenArt = view;
					chosenAt = o;
					chosenFocus = focus.value;
					continue;
				}
				const float grow = 1.f + 0.08f * focus.value; // the one just left
				const Rect g = r.ScaleAbout(grow);
				ClearGlass(ctx, g, theme.S(28.f) * grow, 1.f);
				const Rect picture = g.Expand(-theme.S((kTile - kArt) * 0.5f));
				if (view.state == ArtState::Ready)
					kit::RoundedImage(dl, view.texture, picture, theme.S(12.f));
				else
					widget::Placeholder(ctx, picture, theme.S(12.f), e.name.c_str(), view.state == ArtState::Loading, theme.m.fontBody);
			}
		}
		if (page + 1 < pages)
		{
			Arrow(ctx, true, 1806.f, 536.f, 1.f);
			ctx.PointButton(ctx.R(1724.f, 380.f, 1920.f, 692.f), kR2);
		}
		if (page > 0)
		{
			Arrow(ctx, false, 114.f, 536.f, 1.f);
			ctx.PointButton(ctx.R(0.f, 380.f, 196.f, 692.f), kL2);
		}

		if (n == 0)
		{
			const Rect r = ctx.R(560.f, 360.f, 1360.f, 610.f);
			widget::Panel(ctx, r, theme.S(28.f), false, 1.4f);
			kit::TextCentred(dl, ctx.F(Weight::Bold, theme.m.fontTitle), theme.S(theme.m.fontTitle), theme.P(960.f, 420.f), p.text,
							 scanning ? "Looking for games\xE2\x80\xA6" : "No games yet");
			kit::TextWrapped(dl, ctx.F(Weight::Regular, theme.m.fontBody), theme.S(theme.m.fontBody), theme.P(620.f, 470.f), theme.S(680.f), p.textSecondary,
							 scanning ? "Your game folders are being read." : "Add the folder your games are in: Folders, below.");
		}

		DrawDock(dt);

		if (chosen)
		{
			const float f = ctx.reducedMotion ? 1.f : chosenFocus;
			// In the player's hand it stands higher, over a place that waits for it.
			const float lift = h.lift.value;
			if (lift > 0.01f)
			{
				const Rect place(chosenAt.x - theme.S(kTile * 0.5f), chosenAt.y - theme.S(kTile * 0.5f), chosenAt.x + theme.S(kTile * 0.5f), chosenAt.y + theme.S(kTile * 0.5f));
				ClearGlass(ctx, place, theme.S(28.f), 0.6f);
				chosenAt.y -= theme.S(26.f * lift);
				if (h.dragged)
				{
					const ImVec2 hand = pointer.At();
					chosenAt = ImVec2(Lerp(chosenAt.x, hand.x, lift), Lerp(chosenAt.y, hand.y, lift));
				}
			}
			const float w = theme.S(Lerp(kTile, kFocusW, f)), bh = theme.S(Lerp(kTile, kFocusH, f));
			const float pw = theme.S(Lerp(kArt, kFocusArtW, f)), ph = theme.S(Lerp(kArt, kFocusArtH, f));
			const Rect box(chosenAt.x - w * 0.5f, chosenAt.y - bh * 0.5f, chosenAt.x + w * 0.5f, chosenAt.y + bh * 0.5f);
			const float radius = theme.S(36.f), inset = (w - pw) * 0.5f;
			kit::SoftShadow(dl, box.Offset(0, theme.S(6.f + 30.f * lift)), radius, theme.S(22.f + 16.f * lift), Fade(p.glassShadow, 1.6f), true);
			kit::GradientRect(dl, box, radius, p.frameTop, p.frameBottom);
			kit::RoundedRectOutline(dl, box.Expand(-theme.S(5.f)), radius - theme.S(5.f), Rgb(0xFFFFFF, 46), theme.S(8.f));
			kit::RoundedRectOutline(dl, box.Expand(-theme.S(1.5f)), radius - theme.S(1.5f), Fade(p.frameDeep, 0.6f), theme.S(3.f));
			const Rect picture(box.x0 + inset, box.y0 + inset * 0.95f, box.x0 + inset + pw, box.y0 + inset * 0.95f + ph);
			if (chosenArt.state == ArtState::Ready)
				kit::RoundedImage(dl, chosenArt.texture, picture, theme.S(16.f));
			else
				widget::Placeholder(ctx, picture, theme.S(16.f), chosen->name.c_str(), chosenArt.state == ArtState::Loading, theme.m.fontBody);
			Outlined(ctx, 48.f, ImVec2(box.Centre().x, (picture.y1 + box.y1) * 0.5f - theme.S(3.f)), h.grabbed ? "Move" : "Start", f);
			if (overlay == Overlay::None)
			{
				Corners(ctx, box, f);
				const bool under = (h.selected % perPage) < WiiUHome::kColumns; // the top row
				if (!h.grabbed) // it would hide where the game goes
					Bubble(ctx, ImVec2(chosenAt.x, under ? box.y1 - theme.S(2.f) : box.y0 + theme.S(4.f)), chosen->name.c_str(), f, under);
			}
		}
	}

	// The chosen game's own controllers (Game Settings) say it; then the game, when it supports only one of the
	// two (its meta.xml); for a game with both, or neither, it is what player 1 is set to.
	bool Launcher::Impl::GameUsesPro()
	{
		const LibraryEntry* game = Selected();
		const uint64_t title = game ? game->titleId : 0;
		if (gameSettings.Active())
			home.cornerTitle = ~0ull; // may change there: read again after it
		else if (title != home.cornerTitle)
		{
			home.cornerTitle = title;
			home.cornerOwn = title && env.controllers ? env.controllers->GameType(title) : -1;
		}
		if (home.cornerOwn > 0)
			return home.cornerOwn != 1;
		if (game && game->gamePad != game->proController)
			return game->proController;
		return env.controllers && env.controllers->Type(0) > 1;
	}

	void Launcher::Impl::DrawDock(float dt)
	{
		ImDrawList* dl = ctx.dl;
		const Palette& p = theme.colours;
		for (int i = 0; i < WiiUHome::kDockCount; ++i)
		{
			const DockItem& item = kDock[i];
			const bool focused = zone == Zone::Tabs && home.dock == i;
			home.dockFocus[i].Step(focused ? 1.f : 0.f, dt, ctx.reducedMotion ? 0.f : theme.t.focus * 0.45f);
			const float f = home.dockFocus[i].value;
			if (!home.grabbed)
				ctx.Point(ctx.R(960.f + (i - (WiiUHome::kDockCount - 1) * 0.5f) * kDockPitch - 95.f, kDockY - 66.f, 960.f + (i - (WiiUHome::kDockCount - 1) * 0.5f) * kDockPitch + 95.f, kDockY + 66.f), [this, i] {
					zone = Zone::Tabs;
					home.dock = i;
				});
			const ImVec2 o = theme.P(960.f + (i - (WiiUHome::kDockCount - 1) * 0.5f) * kDockPitch, kDockY);
			const float half = theme.S(kDockSize * 0.5f);
			const Rect r(o.x - half, o.y - half, o.x + half, o.y + half);
			// An update waits: the button flashes and jumps twice, again and again (Motion reduced: it only flashes).
			if (item.id == WiiUHome::Dock::Updates && (newPatches || systemUpdates.Waiting()))
			{
				const float t = std::fmod(ctx.time, 2.2f);
				float jump = 0.f;
				if (!ctx.reducedMotion && t < 0.8f)
					jump = t < 0.48f ? 44.f * std::sin(3.1415927f * t / 0.48f) : 18.f * std::sin(3.1415927f * (t - 0.48f) / 0.32f);
				const float flash = 0.5f - 0.5f * std::cos(6.2831853f * ctx.time / 1.1f);
				widget::ColourButton(ctx, r.Offset(0.f, -theme.S(jump)), item.icon, 0.35f + 0.65f * flash, 0.6f * flash);
			}
			else
				widget::ColourButton(ctx, r, item.icon, 0.f);
			if (f <= 0.01f)
				continue;
			const Rect around(o.x - theme.S(100.f), r.y0 - theme.S(6.f), o.x + theme.S(100.f), r.y1 + theme.S(10.f));
			const Rect strip(around.x0, around.y1 - theme.S(56.f), around.x1, around.y1);
			kit::GradientRect(dl, strip, theme.S(18.f), Fade(p.frameTop, 0.8f * f), Fade(p.frameBottom, 0.8f * f));
			Outlined(ctx, 48.f, ImVec2(o.x, strip.Centre().y - theme.S(2.f)), "Start", f);
			if (focused && overlay == Overlay::None)
			{
				Corners(ctx, around, f);
				Bubble(ctx, ImVec2(o.x, around.y0 - theme.S(8.f)), item.label, f);
			}
		}

		// The corner: the controller, and the button of the menu.
		const ImVec2 corner = theme.P(1816.f, 1008.f);
		const float radius = theme.S(134.f);
		for (int i = 0; i < 4; ++i)
			dl->AddCircleFilled(ImVec2(corner.x, corner.y), radius + theme.S(3.f + 3.f * static_cast<float>(i)), Fade(p.glassShadow, 0.35f), 96);
		dl->AddCircleFilled(corner, radius, p.bubble, 96);
		dl->AddCircle(corner, radius - theme.S(9.f), Fade(p.glassRim, 0.5f), 96, theme.S(2.f));
		const bool pro = GameUsesPro();
		if (pro != home.cornerPro)
		{
			home.cornerPro = pro;
			home.cornerShown.value = 0.f;
		}
		home.cornerShown.Step(1.f, dt, ctx.reducedMotion ? 0.f : 0.07f);
		const float grow = 0.82f + 0.18f * home.cornerShown.value;
		if (pro)
			DrawProController(dl, theme.P(1806.f, 968.f), theme.S(132.f) * grow, connected > 0);
		else
			DrawGamePad(dl, theme.P(1806.f, 968.f), theme.S(150.f) * grow, connected > 0);
		if (overlay != Overlay::None)
			return; // a menu over it has its own hints (DrawHints)
		if (!home.grabbed)
		{
			widget::Hint(ctx, theme.P(1754.f, 0).x, theme.P(0, 1044.f).y, Glyph::Options, "Menu", false);
			ctx.PointButton(ctx.R(1690.f, 880.f, 1920.f, 1080.f), kOptions);
		}

		// What the buttons do, in the free corner at the left.
		struct Item
		{
			Glyph glyph;
			const char* label;
		};
		static constexpr Item onGames[] = {{Glyph::Cross, "Start"}, {Glyph::Square, "Game Options"}, {Glyph::Triangle, "Info"}, {Glyph::Circle, "Hold: Close"}};
		static constexpr Item onGamesHold[] = {{Glyph::Cross, "Start (hold: Move)"}, {Glyph::Square, "Game Options"}, {Glyph::Triangle, "Info"}, {Glyph::Circle, "Hold: Close"}};
		static constexpr Item inHand[] = {{Glyph::DPad, "Move"}, {Glyph::Cross, "Put Down"}, {Glyph::Circle, "Cancel"}};
		static constexpr Item onDock[] = {{Glyph::Cross, "Open"}, {Glyph::Circle, "Back"}};
		const bool games = zone != Zone::Tabs;
		const Item* items = home.grabbed ? inHand : !games ? onDock : env.homeOrder && entries.size() > 1 ? onGamesHold : onGames;
		const int count = !games ? 2 : home.grabbed || !env.requestQuit ? 3 : 4;
		for (int i = 0; i < count; ++i)
			widget::Hint(ctx, theme.P(56.f, 0).x, theme.P(0, 1036.f - 46.f * static_cast<float>(count - 1 - i)).y, items[i].glyph, items[i].label, false);
	}
}
