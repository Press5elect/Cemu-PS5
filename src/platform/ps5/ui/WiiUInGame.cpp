// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the In-Game Menu, its messages and the software keyboard in the Wii U Menu's look: the light over the
// paused game, glass tiles and panels, the pages framed as the launcher's, the dark corner for Circle.
// What the menu holds and does is InGameMenu.cpp's; only the drawing is here.

#include "ui/WiiUInGame.h"

#include "ui/ControllerArt.h"
#include "ui/OnScreenKeyboard.h"
#include "ui/Widgets.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace ps5::ui
{
	namespace
	{
		// The launcher's drawing context over a game: the overlay's two fonts, no movement.
		struct GameCtx
		{
			GameCtx(ImDrawList* dl, ImFont* text, ImFont* large, float width, float height)
			{
				theme.colours = ActivePalette();
				theme.SetOutput(width, height);
				fonts.Use(text, kGameTextFont, large ? large : text, large ? kGameLargeFont : kGameTextFont);
				ctx.dl = dl;
				ctx.theme = &theme;
				ctx.fonts = &fonts;
				ctx.reducedMotion = true;
			}
			// A screen the Wii Remote's cursor is used on.
			void Pointed(float width, float height)
			{
				ctx.pointer = &GamePointer();
				ctx.pointer->Begin(width, height, ctx.P(0.f, 0.f).x, ctx.P(1920.f, 0.f).x);
			}
			void Hand()
			{
				ctx.pointer->End();
				ctx.pointer->Draw(ctx.dl, theme.Scale());
			}
			Theme theme;
			Fonts fonts;
			Ctx ctx;
		};

		void Veil(const Ctx& c, float alpha)
		{
			const Palette& p = c.C();
			const ImU32 a = Fade(p.background, alpha), b = Fade(p.secondary, alpha), m = Fade(Mix(p.background, p.secondary, 0.55f), alpha);
			c.dl->AddRectFilledMultiColor(ImVec2(0, 0), ImVec2(c.theme->OutputW(), c.theme->OutputH()), a, m, b, m);
		}

		// Text with its middle at `y` (logical), from `x` or ending there.
		float Label(const Ctx& c, float x, float y, float size, float room, ImU32 colour, const char* text, bool right = false, Weight weight = Weight::SemiBold)
		{
			ImFont* font = c.F(weight, size);
			const float s = c.S(size), w = std::min(kit::TextSize(font, s, text).x, c.S(room)), h = kit::TextSize(font, s, "Ag").y;
			const ImVec2 at = c.P(x, y);
			kit::TextEllipsis(c.dl, font, s, ImVec2(right ? at.x - w : at.x, at.y - h * 0.5f), c.S(room) + 1.f, colour, text);
			return w / c.theme->Scale();
		}

		void Centred(const Ctx& c, float x, float y, float size, float room, ImU32 colour, const char* text)
		{
			const float w = std::min(kit::TextSize(c.F(Weight::SemiBold, size), c.S(size), text).x / c.theme->Scale(), room);
			Label(c, x - w * 0.5f, y, size, room, colour, text);
		}

		void Hairline(const Ctx& c, float x0, float x1, float y)
		{
			kit::RoundedRect(c.dl, c.R(x0, y - 1.f, x1, y + 1.f), 0.f, c.C().hairline);
		}

		struct GameHint
		{
			Glyph glyph;
			const char* label;
		};
		void Hints(const Ctx& c, const GameHint* list, int count)
		{
			float x = c.P(350.f, 0).x; // beside the corner, as on the launcher's pages
			for (int i = 0; i < count; ++i)
				x += widget::Hint(c, x, c.P(0, 1038.f).y, list[i].glyph, list[i].label, false) + c.S(40.f);
		}

		void Pill(const Ctx& c, float y, const char* text, float alpha, bool right = false)
		{
			ImFont* font = c.F(Weight::SemiBold, 26.f);
			const float w = std::min(kit::TextSize(font, c.S(26.f), text).x / c.theme->Scale(), 1400.f);
			const float x = right ? 1864.f - 45.f - w : 960.f - w * 0.5f;
			const Rect r = c.R(x - 45.f, y - 30.f, x + w + 45.f, y + 30.f);
			widget::Message(c, r, alpha);
			Label(c, x, y, 26.f, 1400.f, Fade(c.C().text, alpha), text);
		}

		constexpr Icon kTileIcons[InGameMenu::kTiles] = {Icon::Play, Icon::Clock, Icon::Display, Icon::Gamepad, Icon::Download, Icon::Home};
		constexpr float kX0 = 84.f, kX1 = 1836.f;

		bool PhoneOpen(const InGameMenu::View& view) { return view.zone == 2 && view.page == MenuPage::Phone; }

		void DrawTiles(const Ctx& c, const InGameMenu::View& view)
		{
			constexpr float gap = 24.f;
			// one row above the panels, or alone and spread over the screen (kTileColumns in a row)
			const bool large = view.tilesOnly;
			const int columns = large ? InGameMenu::kTileColumns : InGameMenu::kTiles;
			const float w = (kX1 - kX0 - gap * static_cast<float>(columns - 1)) / static_cast<float>(columns), h = large ? 336.f : 206.f, side = large ? 170.f : 84.f;
			if (large && PhoneOpen(view))
				return; // the code has the screen
			const Palette& p = c.C();
			for (int i = 0; i < InGameMenu::kTiles; ++i)
			{
				const float x = kX0 + static_cast<float>(i % columns) * (w + gap), mid = x + w * 0.5f;
				const float y0 = 150.f + static_cast<float>(i / columns) * (h + gap), y1 = y0 + h, top = y0 + (large ? 38.f : 22.f);
				if (PhoneOpen(view) && std::abs(view.tile - i) <= 1)
					continue; // it is opened over these (DrawPhoneTile)
				const bool on = view.zone == 0 && view.tile == i;
				const Rect r = c.R(x, y0, x + w, y1), button = c.R(mid - side * 0.5f, top, mid + side * 0.5f, top + side);
				if (view.zone == 0 || (view.zone == 1 && !large))
					c.PointGame(r, kTargetTile, i);
				if (on)
				{
					kit::Glow(c.dl, r.Expand(c.S(4.f)), c.S(30.f), c.S(18.f), Fade(p.selection, 0.6f));
					look::Filled(c.dl, p, r.Expand(c.S(4.f)), c.S(30.f), c.theme->Scale());
					// the button stands on white inside the frame, as a game's picture does on Home
					kit::RoundedRect(c.dl, large ? button.Expand(c.S(18.f)) : c.R(mid - 66.f, y0 + 12.f, mid + 66.f, y0 + 118.f), c.S(large ? 28.f : 20.f), p.tileBottom);
				}
				else
					look::Raised(c.dl, p, r, c.S(26.f), c.theme->Scale());
				widget::ColourButton(c, button, kTileIcons[i], 0.f);
				const bool detail = view.tiles[i].detail[0] != 0;
				Centred(c, mid, y0 + (large ? (detail ? 254.f : 272.f) : detail ? 143.f : 156.f), large ? 36.f : 26.f, w - 24.f, on ? p.textOnAccent : p.text, view.tiles[i].label);
				if (detail)
					Centred(c, mid, y0 + (large ? 298.f : 178.f), large ? 27.f : 21.f, w - 36.f, on ? p.textOnAccent : p.textSecondary, view.tiles[i].detail);
			}
		}

		// The Phone GamePad tile, opened over the tiles beside it: the code a phone scans, inside it.
		void DrawPhoneTile(const Ctx& c, const InGameMenu::View& view)
		{
			constexpr float half = (kX1 - kX0 - 24.f * (InGameMenu::kTiles - 1)) / InGameMenu::kTiles * 1.5f + 24.f, y0 = 150.f, side = 420.f;
			const float y1 = view.code.size ? 870.f : 440.f;
			const Palette& p = c.C();
			const float mid = view.tilesOnly ? 960.f : kX0 + (kX1 - kX0 + 24.f) / InGameMenu::kTiles * (static_cast<float>(view.tile) + 0.5f) - 12.f;
			const Rect r = c.R(mid - half, y0, mid + half, y1).Expand(c.S(4.f));
			kit::Glow(c.dl, r, c.S(30.f), c.S(18.f), Fade(p.selection, 0.6f));
			look::Filled(c.dl, p, r, c.S(30.f), c.theme->Scale());
			kit::RoundedRect(c.dl, c.R(mid - 66.f, y0 + 12.f, mid + 66.f, y0 + 118.f), c.S(20.f), p.tileBottom);
			widget::ColourButton(c, c.R(mid - 42.f, y0 + 22.f, mid + 42.f, y0 + 106.f), Icon::Gamepad, 0.f);
			Centred(c, mid, y0 + 143.f, 28.f, half * 2.f - 36.f, p.textOnAccent, view.tiles[view.tile].label);
			const char* status = view.rows > 2 ? view.row[2].value : "";
			if (!view.code.size) // no phone could open it: why
			{
				Centred(c, mid, y0 + 215.f, 28.f, half * 2.f - 60.f, p.textOnAccent, status);
				return;
			}
			Centred(c, mid, y0 + 178.f, 21.f, half * 2.f - 36.f, p.textOnAccent, status);
			DrawQrCode(c.dl, c.R(mid - side * 0.5f, y0 + 208.f, mid + side * 0.5f, y0 + 208.f + side), view.code);
			Centred(c, mid, y0 + 648.f, 20.f, half * 2.f - 36.f, p.textOnAccent, view.codeText);
			Centred(c, mid, y0 + 686.f, 26.f, half * 2.f - 60.f, p.textOnAccent, view.help);
		}

		void DrawPanels(const Ctx& c, const InGameMenu::View& view)
		{
			constexpr float mid = 960.f, y0 = 384.f, y1 = 836.f, top = y0 + 62.f, pitch = 63.f;
			constexpr int shown = 6;
			const Palette& p = c.C();
			const bool edit = view.zone == 3;
			widget::Panel(c, c.R(kX0, y0, mid - 12.f, y1), c.S(24.f));
			widget::Panel(c, c.R(mid + 12.f, y0, kX1, y1), c.S(24.f));
			const float lx0 = kX0 + 32.f, lx1 = mid - 12.f - 32.f, rx0 = mid + 12.f + 32.f, rx1 = kX1 - 32.f;
			Label(c, lx0, y0 + 32.f, 22.f, 600.f, p.textSecondary, edit ? "How It Is Chosen" : "Now");
			Label(c, rx0, y0 + 32.f, 22.f, 600.f, p.textSecondary, edit ? "More: Shown or Not" : "More");
			if (edit)
				kit::TextWrapped(c.dl, c.F(Weight::Regular, 26.f), c.S(26.f), c.P(lx0, top + 8.f), c.S(lx1 - lx0), p.text,
								 UI_CROSS " shows an entry in More or takes it out; left and right move it up and down; " UI_SQUARE " brings back More as it comes. "
								 "Resume, Save States, the screen, Phone GamePad, Community Patches and Return to Library are always there, as tiles.");
			else
				for (int i = 0; i < std::min(view.facts, shown); ++i)
				{
					const MenuRow& f = view.fact[i];
					const float y = top + pitch * (static_cast<float>(i) + 0.5f) - 4.f;
					const float vw = Label(c, lx1, y, 26.f, 480.f, f.accent ? p.accentText : p.text, f.value, true);
					Label(c, lx0, y, 26.f, lx1 - lx0 - vw - 20.f, p.textSecondary, f.label);
					if (i + 1 < std::min(view.facts, shown))
						Hairline(c, lx0, lx1, top + pitch * static_cast<float>(i + 1) - 4.f);
				}

			const int first = std::clamp(view.moreFirst, std::max(0, view.moreFocus - shown + 1), std::max(0, view.moreFocus));
			const int last = std::min(view.more, first + shown);
			for (int i = first; i < last; ++i)
			{
				const InGameMenu::View::Entry& e = view.entry[i];
				const float y = top + pitch * static_cast<float>(i - first), middle = y + pitch * 0.5f - 4.f;
				const bool on = (view.zone == 1 || edit) && view.moreFocus == i;
				c.PointGame(c.R(rx0 - 20.f, y - 1.f, rx1 + 20.f, y + pitch - 7.f), kTargetMore, i);
				if (on)
					look::Focus(c.dl, p, c.R(rx0 - 20.f, y - 1.f, rx1 + 20.f, y + pitch - 7.f), c.S(16.f), c.theme->Scale());
				else if (i + 1 < last && !((view.zone == 1 || edit) && view.moreFocus == i + 1))
					Hairline(c, rx0, rx1, y + pitch - 4.f);
				float right = rx1;
				if (edit)
				{
					const Rect sw = c.R(right - 64.f, middle - 17.f, right, middle + 17.f);
					kit::RoundedRect(c.dl, sw, c.S(17.f), e.shown ? p.accent : p.disabled);
					c.dl->AddCircleFilled(ImVec2(e.shown ? sw.x1 - c.S(17.f) : sw.x0 + c.S(17.f), sw.Centre().y), c.S(13.f), Rgb(0xFFFFFF), 24);
					right -= 84.f;
				}
				else if (e.detail[0])
					right -= Label(c, right, middle, 24.f, 420.f, e.accent ? p.accentText : p.textSecondary, e.detail, true) + 20.f;
				Label(c, rx0, middle, 28.f, right - rx0, e.accent ? p.accentText : edit && !e.shown ? p.textSecondary : p.text, e.label);
			}
			if (view.more > shown)
			{
				const float h = pitch * shown - 12.f, n = static_cast<float>(view.more);
				c.PointMore(c.R(rx0 - 20.f, top, rx1 + 20.f, top + h), first > 0, last < view.more);
				kit::RoundedRect(c.dl, c.R(rx1 + 22.f, top, rx1 + 26.f, top + h), c.S(2.f), p.hairline);
				kit::RoundedRect(c.dl, c.R(rx1 + 21.f, top + h * static_cast<float>(first) / n, rx1 + 27.f, top + h * static_cast<float>(last) / n), c.S(3.f), p.accent);
			}
			if (view.more == 0 && !edit)
				kit::TextWrapped(c.dl, c.F(Weight::Regular, 26.f), c.S(26.f), c.P(rx0, top + 8.f), c.S(rx1 - rx0), p.textSecondary,
								 "Nothing else is chosen to be here: " UI_TRIANGLE " chooses.");
		}

		// With a real Wii U GamePad: More in place of the tiles while it is open.
		void DrawMore(const Ctx& c, const InGameMenu::View& view)
		{
			constexpr float x0 = 460.f, x1 = 1460.f, y0 = 168.f, top = y0 + 62.f, pitch = 63.f, rx0 = x0 + 32.f, rx1 = x1 - 32.f;
			static_assert(top + pitch * InGameMenu::kMoreMax < 850.f, "every entry fits");
			const Palette& p = c.C();
			const bool edit = view.zone == 3;
			widget::Panel(c, c.R(x0, y0, x1, top + pitch * static_cast<float>(std::max(view.more, 1)) + 12.f), c.S(24.f));
			Label(c, rx0, y0 + 32.f, 22.f, 600.f, p.textSecondary, edit ? "More: Shown or Not" : "More");
			for (int i = 0; i < view.more; ++i)
			{
				const InGameMenu::View::Entry& e = view.entry[i];
				const float y = top + pitch * static_cast<float>(i), middle = y + pitch * 0.5f - 4.f;
				const Rect row = c.R(rx0 - 20.f, y - 1.f, rx1 + 20.f, y + pitch - 7.f);
				c.PointGame(row, kTargetMore, i);
				if (view.moreFocus == i)
					look::Focus(c.dl, p, row, c.S(16.f), c.theme->Scale());
				else if (i + 1 < view.more && view.moreFocus != i + 1)
					Hairline(c, rx0, rx1, y + pitch - 4.f);
				float right = rx1;
				if (edit)
				{
					const Rect sw = c.R(right - 64.f, middle - 17.f, right, middle + 17.f);
					kit::RoundedRect(c.dl, sw, c.S(17.f), e.shown ? p.accent : p.disabled);
					c.dl->AddCircleFilled(ImVec2(e.shown ? sw.x1 - c.S(17.f) : sw.x0 + c.S(17.f), sw.Centre().y), c.S(13.f), Rgb(0xFFFFFF), 24);
					right -= 84.f;
				}
				else if (e.detail[0])
					right -= Label(c, right, middle, 24.f, 420.f, e.accent ? p.accentText : p.textSecondary, e.detail, true) + 20.f;
				Label(c, rx0, middle, 28.f, right - rx0, e.accent ? p.accentText : edit && !e.shown ? p.textSecondary : p.text, e.label);
			}
		}

		void DrawStates(const Ctx& c, const InGameMenu::View& view)
		{
			const Palette& p = c.C();
			widget::Panel(c, c.R(230.f, 30.f, 1690.f, 950.f), c.S(24.f));
			Hairline(c, 238.f, 1682.f, 118.f);
			widget::PageTitle(c, Icon::Clock, view.pageTitle);
			DrawStateSlots(c, 0.f, view.state, view.stateFocus, view.title, view.stateSpace, [&](const Rect& r, int i) {
				if (!view.stateBusy)
					c.PointGame(r, kTargetState, i);
			});
			kit::TextWrapped(c.dl, c.F(Weight::Regular, 26.f), c.S(26.f), c.P(294.f, 858.f), c.S(1332.f), view.stateAsked ? p.accentText : p.textSecondary, view.help);
			if (view.stateBusy)
				return; // no button does anything
			const StateSlot& slot = view.state[view.stateFocus];
			GameHint hints[3];
			int count = 0;
			hints[count++] = {Glyph::Cross, slot.used ? "Replace" : "Save"};
			if (slot.used && slot.usable)
				hints[count++] = {Glyph::Square, "Load"};
			if (slot.used)
				hints[count++] = {Glyph::Triangle, "Delete"};
			Hints(c, hints, count);
			widget::BackCorner(c, "Back");
		}

		Icon PageIcon(MenuPage page)
		{
			switch (page)
			{
			case MenuPage::GraphicPacks: return Icon::Download;
			case MenuPage::Controls: return Icon::Gamepad;
			default: return Icon::Gear;
			}
		}

		void DrawMenuPage(const Ctx& c, const InGameMenu::View& view)
		{
			constexpr float x0 = 290.f, x1 = 1630.f, top = 138.f, pitch = 66.f;
			constexpr int shown = 10; // as InGameMenu.cpp scrolls
			const Palette& p = c.C();
			widget::Panel(c, c.R(230.f, 30.f, 1690.f, 950.f), c.S(24.f));
			Hairline(c, 238.f, 1682.f, 118.f);
			widget::PageTitle(c, PageIcon(view.page), view.pageTitle);
			Label(c, x1, 77.f, 24.f, 620.f, p.textSecondary, view.title, true);

			int first = std::clamp(view.rowFirst, std::max(0, view.rowFocus - shown + 1), std::max(0, view.rowFocus));
			if (first > 0 && first == view.rowFocus && view.row[first - 1].kind == MenuRow::Kind::Heading)
				--first; // a heading just above the focused row is shown with it
			const int last = std::min(view.rows, first + shown);
			c.PointMore(c.R(x0, top, x1, top + pitch * shown - 8.f), first > 0, last < view.rows);
			for (int i = first; i < last; ++i)
			{
				const MenuRow& r = view.row[i];
				const float y = top + pitch * static_cast<float>(i - first), middle = y + pitch * 0.5f - 4.f;
				if (r.kind == MenuRow::Kind::Heading)
				{
					Label(c, x0, y + pitch - 24.f, 22.f, 900.f, p.accentText, r.label);
					Hairline(c, x0, x1, y + pitch - 4.f);
					continue;
				}
				const bool on = view.rowFocus == i;
				const float left = x0 + 28.f + (r.indent ? 48.f : 0.f);
				c.PointGame(c.R(left - 28.f, y, x1, y + pitch - 8.f), kTargetRow, i);
				if (on)
					look::Focus(c.dl, p, c.R(left - 28.f, y, x1, y + pitch - 8.f), c.S(16.f), c.theme->Scale());
				else if (i + 1 < last && view.rowFocus != i + 1)
					Hairline(c, left - 16.f, x1 - 12.f, y + pitch - 4.f);
				const bool arrows = on && r.enabled && r.kind == MenuRow::Kind::Choice;
				float right = x1 - 28.f;
				if (arrows)
				{
					DrawIcon(c.dl, Icon::ChevronRight, c.P(right - 6.f, middle), c.S(18.f), p.accent);
					right -= 30.f;
				}
				right -= Label(c, right, middle, 26.f, 640.f, !r.enabled ? p.disabled : r.accent ? p.accentText : p.textSecondary, r.value, true);
				if (arrows)
				{
					DrawIcon(c.dl, Icon::ChevronLeft, c.P(right - 24.f, middle), c.S(18.f), p.accent);
					right -= 40.f;
				}
				Label(c, left, middle, 30.f, right - left - 20.f, r.enabled ? p.text : p.disabled, r.label);
			}
			if (view.rows == 0)
				Label(c, x0 + 28.f, top + 30.f, 28.f, 1200.f, p.textSecondary, "Nothing to show.");
			if (view.rows > shown)
			{
				const float h = pitch * shown - 12.f, n = static_cast<float>(view.rows);
				kit::RoundedRect(c.dl, c.R(1653.f, top, 1659.f, top + h), c.S(3.f), p.hairline);
				kit::RoundedRect(c.dl, c.R(1651.f, top + h * static_cast<float>(first) / n, 1661.f, top + h * static_cast<float>(last) / n), c.S(5.f), p.accent);
			}
			if (view.help[0])
				kit::TextWrapped(c.dl, c.F(Weight::Regular, 24.f), c.S(24.f), c.P(x0 + 28.f, 812.f), c.S(x1 - x0 - 56.f), p.textSecondary, view.help);

			GameHint hints[3];
			int count = 0;
			const MenuRow* focused = view.rows > 0 ? &view.row[view.rowFocus] : nullptr;
			if (focused && focused->enabled && (focused->kind == MenuRow::Kind::Choice || focused->kind == MenuRow::Kind::Toggle))
				hints[count++] = {Glyph::Cross, "Change"};
			if (focused && focused->enabled && focused->kind == MenuRow::Kind::Action)
				hints[count++] = {Glyph::Cross, "Select"};
			if (view.putBack[0])
				hints[count++] = {Glyph::Triangle, view.putBack};
			if (view.anyOwn && count < 3)
				hints[count++] = {Glyph::Square, "Reset All"};
			Hints(c, hints, count);
			widget::BackCorner(c, "Back");
		}
	}

	void DrawWiiUInGameMenu(ImDrawList* dl, ImFont* text, ImFont* large, float width, float height, const InGameMenu::View& view)
	{
		GameCtx game(dl, text, large, width, height);
		game.Pointed(width, height);
		const Ctx& c = game.ctx;
		const Palette& p = c.C();
		const float t = std::clamp(view.opened, 0.f, 1.f);
		const bool phone = PhoneOpen(view), page = view.zone == 2 && !phone;
		Veil(c, (page ? 0.96f : 0.92f) * t);
		if (t < 0.5f)
			return; // the light first (0.15 s in all), then what stands on it
		if (page && view.page == MenuPage::SaveStates)
			DrawStates(c, view);
		else if (page)
			DrawMenuPage(c, view);
		else
		{
			Label(c, kX0 + 4.f, 44.f, 22.f, 1200.f, view.zone == 3 ? p.accentText : p.good, view.paused);
			Label(c, kX0 + 2.f, 96.f, 54.f, 1700.f, p.text, view.title[0] ? view.title : "Game");
			const bool large = view.tilesOnly, more = large && (view.zone == 1 || view.zone == 3);
			if (more)
				DrawMore(c, view);
			else
				DrawTiles(c, view);
			if (phone)
				DrawPhoneTile(c, view);
			else if (!large)
				DrawPanels(c, view);
			if (view.help[0] && !phone)
				kit::TextWrapped(dl, c.F(Weight::Regular, 26.f), c.S(26.f), more ? c.P(462.f, 868.f) : c.P(372.f, 872.f), c.S(more ? 996.f : 1450.f), p.textSecondary, view.help);
			constexpr GameHint edit[] = {{Glyph::Cross, "Show"}, {Glyph::DPad, "Move"}, {Glyph::Square, "As It Comes"}};
			constexpr GameHint list[] = {{Glyph::DPad, "Navigate"}, {Glyph::Cross, "Select"}, {Glyph::Triangle, "Edit More"}};
			const GameHint menu[] = {{Glyph::DPad, "Navigate"}, {Glyph::Cross, "Select"}, {Glyph::Triangle, large ? "More" : "Edit This Menu"}};
			const GameHint code[] = {{Glyph::Cross, "Hide Code"}, {Glyph::Square, "Turn Off"}, {Glyph::Triangle, kPhonePadNewKey}};
			Hints(c, phone ? code : view.zone == 3 ? edit : more ? list : menu, 3);
			widget::BackCorner(c, phone || (large && view.zone == 1) ? "Back" : view.zone == 3 ? "Done" : "Resume");
		}
		if (view.message[0] && view.messageTime > 0.f)
			Pill(c, page ? 1034.f : 44.f, view.message, std::min(1.f, view.messageTime / 0.3f), page); // a page's: beside its hints
		game.Hand();
	}

	void DrawStateSlots(const Ctx& c, float down, const StateSlot* slots, int focus, const std::string& game, const std::string& space, const std::function<void(const Rect&, int)>& point)
	{
		constexpr float x0 = 290.f, x1 = 1630.f, top = 142.f, gap = 28.f, w = (x1 - x0 - gap * 2.f) / 3.f, picture = (w - 24.f) * 9.f / 16.f, h = picture + 98.f;
		const Palette& p = c.C();
		Label(c, x1, 77.f + down, 24.f, 760.f, p.textSecondary, (space.empty() ? game : game + "  \xE2\x80\xA2  " + space).c_str(), true);
		for (int i = 0; i < kStateSlots; ++i)
		{
			const StateSlot& slot = slots[i];
			const float x = x0 + static_cast<float>(i % 3) * (w + gap), y = down + top + static_cast<float>(i / 3) * (h + 20.f);
			const bool on = focus == i;
			const Rect r = c.R(x, y, x + w, y + h), at = c.R(x + 12.f, y + 12.f, x + w - 12.f, y + 12.f + picture);
			point(r, i);
			if (on)
			{
				kit::Glow(c.dl, r, c.S(24.f), c.S(14.f), Fade(p.selection, 0.6f));
				look::Filled(c.dl, p, r, c.S(24.f), c.theme->Scale());
			}
			else
				look::Raised(c.dl, p, r, c.S(24.f), c.theme->Scale());
			if (slot.texture.Valid())
			{
				kit::RoundedRect(c.dl, at, c.S(14.f), Rgb(0x000000));
				kit::RoundedImage(c.dl, slot.texture, at, c.S(14.f), slot.usable ? IM_COL32_WHITE : IM_COL32(255, 255, 255, 110));
			}
			else
			{
				kit::GradientRect(c.dl, at, c.S(14.f), p.placeholderTop, p.placeholderBottom);
				Centred(c, x + w * 0.5f, y + 12.f + picture * 0.5f, 28.f, w - 60.f, p.textSecondary, slot.used ? "No picture" : "Empty");
			}
			char name[16];
			std::snprintf(name, sizeof(name), "Slot %d", i + 1);
			Label(c, x + 24.f, y + picture + 37.f, 28.f, w - 48.f, on ? p.textOnAccent : p.text, name);
			if (slot.used)
				Label(c, x + 24.f, y + picture + 71.f, 24.f, w - 48.f, on ? p.textOnAccent : p.textSecondary, slot.usable ? slot.when : "From another version of Cemu PS5");
		}
	}

	// Under the picture: the name, what is being done and how far it is
	static void LoadingText(const Ctx& c, const LoadingView& view)
	{
		constexpr float x0 = 480.f, x1 = 1440.f; // the picture's
		const Palette& p = c.C();
		ImDrawList* dl = c.dl;
		if (view.picture)
			Centred(c, 960.f, 730.f, 44.f, 1500.f, p.text, view.game);
		if (!view.doing[0])
		{
			Centred(c, 960.f, 800.f, 28.f, 1500.f, p.textSecondary, "Starting\xE2\x80\xA6");
			return;
		}
		// what is being done and how far it is, over the bar
		if (view.total == 0)
		{
			Centred(c, 960.f, 800.f, 28.f, 1500.f, p.textSecondary, view.doing);
			return;
		}
		const float part = std::clamp(static_cast<float>(view.loaded) / static_cast<float>(view.total), 0.f, 1.f);
		char line[128];
		Label(c, x0, 812.f, 28.f, 560.f, p.text, view.doing);
		std::snprintf(line, sizeof(line), "%u/%u (%d%%)", view.loaded, view.total, static_cast<int>(part * 100.f));
		Label(c, x1, 812.f, 28.f, 380.f, p.textSecondary, line, true);
		const Rect track = c.R(x0, 846.f, x1, 872.f);
		const float radius = track.H() * 0.5f;
		look::Raised(dl, p, track.Expand(c.S(6.f)), radius + c.S(6.f), c.theme->Scale(), 1.f, 0.7f);
		kit::RoundedRect(dl, track, radius, p.chip);
		if (part > 0.f)
			kit::GradientRect(dl, Rect(track.x0, track.y0, track.x0 + std::max(track.H(), track.W() * part), track.y1), radius, p.accentLight, p.accentDeep);
		std::snprintf(line, sizeof(line), "Vertex shaders %d     Pixel shaders %d     Geometry shaders %d", view.vertexShaders, view.pixelShaders, view.geometryShaders);
		Centred(c, 960.f, 926.f, 24.f, 1500.f, p.textSecondary, line);
	}

	void DrawLoadingScreen(ImDrawList* dl, ImFont* text, ImFont* large, float width, float height, const LoadingView& view)
	{
		GameCtx game(dl, text, large, width, height);
		game.ctx.time = view.time;
		game.ctx.reducedMotion = view.reducedMotion;
		const Ctx& c = game.ctx;
		const Palette& p = c.C();
		widget::WiiUBackground(c);

		// the game's picture in its glass
		constexpr float x0 = 480.f, x1 = 1440.f, y0 = 104.f, y1 = 644.f; // 960x540
		const Rect picture = c.R(x0, y0, x1, y1);
		look::Raised(dl, p, picture.Expand(c.S(18.f)), c.S(28.f), c.theme->Scale());
		LoadingText(c, view);
		if (!view.picture)
			widget::Placeholder(c, picture, c.S(14.f), view.game, false, kGameLargeFont); // with the name

		// All is loaded: the picture grows over the rest; without movement it comes up over it. Without a picture
		// the screen goes out.
		const float t = std::clamp(view.into, 0.f, 1.f), eased = t * t * t * (t * (t * 6.f - 15.f) + 10.f);
		const auto whole = [&](float alpha) { DrawBootPicture(dl, width, height, view.picture, view.lastLineFirst, alpha); };
		if (view.picture)
		{
			const float grown = view.reducedMotion ? 0.f : eased;
			const auto edge = [&](float from, float to) { return from + (to - from) * grown; };
			dl->AddRectFilled(ImVec2(0.f, 0.f), ImVec2(width, height), IM_COL32(0, 0, 0, static_cast<int>(grown * 160.f)));
			dl->AddImageRounded(view.picture, ImVec2(edge(picture.x0, 0.f), edge(picture.y0, 0.f)), ImVec2(edge(picture.x1, width), edge(picture.y1, height)),
								ImVec2(0.f, view.lastLineFirst ? 1.f : 0.f), ImVec2(1.f, view.lastLineFirst ? 0.f : 1.f), IM_COL32_WHITE, c.S(14.f) * (1.f - grown));
		}
		if (t > 0.f && (!view.picture || view.reducedMotion || t >= 1.f))
			whole(eased);
		if (view.shown < 1.f)
			dl->AddRectFilled(ImVec2(0.f, 0.f), ImVec2(width, height), IM_COL32(0, 0, 0, static_cast<int>((1.f - std::max(view.shown, 0.f)) * 255.f)));
	}

	void DrawBootPicture(ImDrawList* dl, float width, float height, ImTextureID picture, bool lastLineFirst, float alpha)
	{
		const int a = static_cast<int>(std::clamp(alpha, 0.f, 1.f) * 255.f + 0.5f);
		if (picture)
			dl->AddImage(picture, ImVec2(0.f, 0.f), ImVec2(width, height), ImVec2(0.f, lastLineFirst ? 1.f : 0.f), ImVec2(1.f, lastLineFirst ? 0.f : 1.f), IM_COL32(255, 255, 255, a));
		else
			dl->AddRectFilled(ImVec2(0.f, 0.f), ImVec2(width, height), IM_COL32(0, 0, 0, a));
	}

	void DrawWiiUInGameMessage(ImDrawList* dl, ImFont* text, float width, float height, const char* message, float left)
	{
		const GameCtx game(dl, text, nullptr, width, height);
		Pill(game.ctx, 90.f, message, std::min(1.f, left));
	}

	void DrawGameStart(ImDrawList* dl, ImFont* text, float width, float height, const GameStartView& view, float seconds)
	{
		if (!dl || !text || seconds < 0.f || seconds >= kGameStartSeconds)
			return;
		const GameCtx game(dl, text, nullptr, width, height);
		const Ctx& c = game.ctx;
		const Palette& p = c.C();
		const float in = EaseOutCubic(std::min(1.f, seconds / 0.35f)), out = std::min(1.f, (kGameStartSeconds - seconds) / 0.35f), alpha = in * out;
		constexpr float edge = 56.f, pad = 26.f, head = 92.f, row = 60.f, icon = 56.f;
		auto wide = [&](float size, const char* s) { return kit::TextSize(c.F(Weight::SemiBold, size), c.S(size), s).x / c.theme->Scale(); };
		float inner = icon + 20.f + wide(30.f, view.name);
		for (int i = 0; i < view.players; ++i)
		{
			const GameStartView::Player& player = view.player[i];
			inner = std::max(inner, icon + 20.f + wide(24.f, player.controller) + 30.f + wide(20.f, "Player 8"));
			if (player.profile[0])
				inner = std::max(inner, icon + 20.f + wide(24.f, player.controller) + 14.f + wide(20.f, player.profile) + 30.f + wide(20.f, "Player 8"));
		}
		const float w = std::clamp(inner + pad * 2.f, 380.f, 900.f), h = head + static_cast<float>(view.players) * row + (view.players ? 14.f : 0.f);
		const float slide = view.reducedMotion ? 0.f : (1.f - in) * -40.f;
		const float x = view.atCentre ? 960.f - w * 0.5f : view.atRight ? 1920.f - edge - w - slide : edge + slide, y = view.atBottom ? 1080.f - edge - h - view.below : edge + view.below;
		const Rect r = c.R(x, y, x + w, y + h);
		const float radius = view.players ? 30.f : head * 0.5f;
		look::Raised(dl, p, r, c.S(radius), c.theme->Scale(), alpha);
		kit::RoundedRect(dl, r.Expand(-c.S(4.f)), look::Round(c.S(radius), c.theme->Scale()) - c.S(4.f), Fade(p.panel, 0.8f * alpha));
		// the player, on a disc in the theme's colour
		const float left = x + pad, mid = y + head * 0.5f;
		const ImVec2 disc = c.P(left + icon * 0.5f, mid);
		dl->AddCircleFilled(disc, c.S(icon * 0.5f), Fade(p.accent, alpha), 48);
		DrawIcon(dl, Icon::Person, disc, c.S(34.f), Fade(p.textOnAccent, alpha), Fade(p.accent, alpha));
		Label(c, left + icon + 20.f, mid, 30.f, w - pad * 2.f - icon - 20.f, Fade(p.text, alpha), view.name);
		if (view.players)
			kit::RoundedRect(dl, c.R(left, y + head - 1.f, x + w - pad, y + head + 1.f), 0.f, Fade(p.hairline, alpha));
		for (int i = 0; i < view.players; ++i)
		{
			const GameStartView::Player& player = view.player[i];
			const float line = y + head + 7.f + (static_cast<float>(i) + 0.5f) * row, room = w - pad * 2.f - icon - 20.f - 30.f - wide(20.f, "Player 8");
			const ImVec2 at = c.P(left + icon * 0.5f, line);
			DrawHeldIcon(dl, player.held, at, c.S(46.f), Fade(p.accentText, alpha), Fade(p.panel, alpha));
			const float used = Label(c, left + icon + 20.f, line, 24.f, room, Fade(p.text, alpha), player.controller);
			if (player.profile[0] && room - used > 30.f)
				Label(c, left + icon + 20.f + used + 14.f, line, 20.f, room - used - 14.f, Fade(p.accentText, alpha), player.profile);
			char number[16];
			std::snprintf(number, sizeof(number), "Player %d", player.number);
			Label(c, x + w - pad, line, 20.f, 160.f, Fade(p.textSecondary, alpha), number, true);
		}
	}

	void DrawWiiUGameKeyboard(ImDrawList* dl, ImFont* text, ImFont* large, float width, float height, const GameKeyboardView& view)
	{
		GameCtx game(dl, text, large, width, height);
		game.Pointed(width, height);
		const Ctx& c = game.ctx;
		const Palette& p = c.C();
		Veil(c, 0.55f);
		widget::Dialog(c, 300.f, 110.f, 1620.f, 960.f, "Software Keyboard");
		const Rect field = c.R(344.f, 226.f, 1576.f, 310.f);
		look::Focus(dl, p, field, c.S(16.f), c.theme->Scale());
		char shown[272];
		std::snprintf(shown, sizeof(shown), "%s_", view.text);
		Label(c, 372.f, 268.f, 38.f, 1040.f, p.text, shown);
		if (view.maxLength > 0)
		{
			char count[32];
			std::snprintf(count, sizeof(count), "%d/%d", static_cast<int>(std::strlen(view.text)), view.maxLength);
			Label(c, 1548.f, 268.f, 24.f, 160.f, p.textSecondary, count, true);
		}
		int rowCount = 0;
		const char* const* rows = KeyboardRows(false, view.cursor.symbols, rowCount);
		constexpr float keyW = 108.f, keyH = 84.f, startY = 342.f;
		for (int r = 0; r < rowCount; ++r)
		{
			const int cols = static_cast<int>(std::strlen(rows[r]));
			const bool spaceBar = cols == 1 && rows[r][0] == ' ';
			const float w = spaceBar ? keyW * 6.f : keyW, x0 = 960.f - static_cast<float>(cols) * w * 0.5f, y = startY + static_cast<float>(r) * (keyH + 12.f);
			for (int k = 0; k < cols; ++k)
			{
				const float x = x0 + static_cast<float>(k) * w;
				const bool on = r == view.cursor.row && k == view.cursor.col;
				widget::Key(c, c.R(x + 6.f, y, x + w - 6.f, y + keyH), on);
				c.PointGame(c.R(x + 6.f, y, x + w - 6.f, y + keyH), kTargetKey, r * 100 + k);
				char label[2] = {rows[r][k], 0};
				if (view.cursor.shift && !view.cursor.symbols && label[0] >= 'a' && label[0] <= 'z')
					label[0] = static_cast<char>(label[0] - 'a' + 'A');
				Centred(c, x + w * 0.5f, y + keyH * 0.5f, spaceBar ? 28.f : 38.f, w, on ? p.textOnAccent : p.text, spaceBar ? "Space" : label);
			}
		}
		const GameHint hints[] = {{Glyph::Cross, "Type"}, {Glyph::Square, "Delete"}, {Glyph::Triangle, "Shift"}, {Glyph::L1, view.cursor.symbols ? "Letters" : "Symbols"}, {Glyph::R1, "Done"}};
		float x = c.P(470.f, 0).x;
		for (const GameHint& hint : hints)
			if (hint.glyph != Glyph::Triangle || !view.cursor.symbols)
				x += widget::Hint(c, x, c.P(0, 902.f).y, hint.glyph, hint.label, false) + c.S(56.f);
		game.Hand();
	}
}
