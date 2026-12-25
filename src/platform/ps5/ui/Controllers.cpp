// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Settings > Controls > Input settings. See Controllers.h.
#include "ui/Controllers.h"

#include "ui/Icons.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

#include <algorithm>
#include <cstdio>

namespace ps5::ui
{
	namespace
	{
		constexpr float kListX = 320.f;
		constexpr float kListW = 1280.f;
		constexpr float kRowH = 76.f;
		constexpr float kTopY = 150.f;
		constexpr float kFirstRow = 250.f;
		constexpr float kBottomY = 980.f;
		constexpr int kVisible = static_cast<int>((kBottomY - kFirstRow) / kRowH);
	}

	void ControllersUI::Open(const std::string& game)
	{
		if (!m_settings)
			return;
		m_open = true;
		m_game = game;
		m_player = -1;
		m_focus = m_scroll = 0;
		m_dirty = m_capturing = m_profilesOpen = false;
		m_entry.Close();
	}

	void ControllersUI::Close()
	{
		if (m_player >= 0)
			LeavePlayer();
		m_open = false;
	}

	void ControllersUI::Toast(const std::string& text)
	{
		m_message = text;
		m_messageTime = 2.5f;
	}

	void ControllersUI::LeavePlayer()
	{
		if (m_dirty)
		{
			std::string error;
			// Cemu's own words for the result (InputSettings2.cpp: "profile saved", "couldn't save profile")
			if (m_settings->Save(m_player, error))
				Toast("profile saved");
			else
				Toast(error.empty() ? std::string("couldn't save profile") : "couldn't save profile: " + error);
		}
		m_dirty = false;
		m_capturing = m_profilesOpen = false;
		m_entry.Close();
		m_focus = m_player;
		m_player = -1;
		m_scroll = 0;
	}

	std::vector<ControllersUI::Row> ControllersUI::PlayerRows()
	{
		std::vector<Row> rows;
		const int type = m_settings->Type(m_player);
		rows.push_back({RowKind::Profile, "", "Profile", m_settings->Profile(m_player)});
		rows.push_back({RowKind::Type, "", "Emulated controller", type == 0 ? "Disabled" : m_settings->TypeName(type)});
		if (type == 0)
			return rows;
		const int pads[] = {m_settings->Pad(m_player, 0), m_settings->Pad(m_player, 1)};
		for (int i = 0; i < IControllerSettings::kPads && (i == 0 || pads[0] >= 0); ++i)
		{
			std::string padName = pads[i] < 0 ? "Disabled" : m_settings->PadName(pads[i]);
			if (pads[i] >= 0 && !m_settings->PadConnected(pads[i]))
				padName += " (not connected)";
			rows.push_back({RowKind::Pad, "", i == 0 ? "Controller" : "Second Controller", padName, 0, i});
		}
		const bool two = pads[0] >= 0 && pads[1] >= 0;
		if (type == 4)
		{
			// the Wiimote panel's "Extensions:" checkboxes (its hidden "Classic" is not offered, as in Cemu)
			static const char* const kExtensionNames[IControllerSettings::kExtensions] = {"MotionPlus", "Nunchuck"};
			for (int e = 0; e < IControllerSettings::kExtensions; ++e)
				rows.push_back({RowKind::Extension, "Extensions:", kExtensionNames[e], m_settings->Extension(m_player, e) ? "Enabled" : "Disabled",
								static_cast<uint64_t>(e)});
		}
		if (pads[0] < 0)
			return rows;
		for (int i = 0; i < (two ? 2 : 1); ++i)
		{
			const std::string group = two ? m_settings->PadName(pads[i]) : "Options";
			rows.push_back({RowKind::Rumble, group, "Rumble", std::to_string(m_settings->Rumble(m_player, i)) + "%", 0, i});
			rows.push_back({RowKind::Motion, group, "Use motion", m_settings->Motion(m_player, i) ? "Enabled" : "Disabled", 0, i});
		}
		for (const MappingRow& m : m_settings->Rows(m_player))
			rows.push_back({RowKind::Mapping, m.group, m.label,
							two && !m.value.empty() ? m_settings->PadName(pads[m.controller]) + "  \xC2\xB7  " + m.value : m.value, m.id});
		rows.push_back({RowKind::Defaults, "", "Default Mapping", ""});
		return rows;
	}

	bool ControllersUI::Input(const NavFrame& in, float dt)
	{
		if (!m_open)
			return false;
		m_messageTime = std::max(0.f, m_messageTime - dt);
		if (m_capturing)
		{
			// The button for the mapping comes from the controller (Cemu's way); Options or 5 s give up.
			const CaptureState state = m_settings->PollCapture(dt);
			if (state != CaptureState::Waiting)
			{
				m_capturing = false;
				if (state == CaptureState::Mapped)
				{
					m_dirty = true;
					++m_focus; // the next mapping, as Cemu moves to the next box
				}
			}
			return true;
		}
		if (m_profilesOpen)
		{
			m_confirmTime = std::max(0.f, m_confirmTime - dt);
			if (m_confirmTime <= 0.f)
				m_confirm = 0;
			InputProfiles(in);
			return true;
		}
		if (m_player < 0)
		{
			if (in.Repeat(kUp))
				m_focus = (m_focus + IControllerSettings::kPlayers - 1) % IControllerSettings::kPlayers;
			else if (in.Repeat(kDown))
				m_focus = (m_focus + 1) % IControllerSettings::kPlayers;
			else if (in.Pressed(kCross))
			{
				m_player = m_focus;
				m_focus = m_scroll = 0;
				m_dirty = false;
			}
			else if (in.Pressed(kCircle))
				m_open = false;
			return true;
		}

		std::vector<Row> rows = PlayerRows();
		const int count = static_cast<int>(rows.size());
		m_focus = std::clamp(m_focus, 0, count - 1);
		if (in.Pressed(kCircle))
		{
			LeavePlayer();
			return true;
		}
		if (in.Repeat(kUp))
		{
			m_focus = (m_focus + count - 1) % count;
			return true;
		}
		if (in.Repeat(kDown))
		{
			m_focus = (m_focus + 1) % count;
			return true;
		}
		const Row& row = rows[m_focus];
		const bool left = in.Repeat(kLeft), right = in.Repeat(kRight) || in.Pressed(kCross);
		const int step = left ? -1 : 1;
		switch (row.kind)
		{
		case RowKind::Profile:
			if (in.Pressed(kCross))
				OpenProfiles();
			break;
		case RowKind::Type:
			if (left || right)
			{
				// the next type in Cemu's list that the player can have (a third GamePad is skipped)
				const int n = IControllerSettings::kTypes;
				int type = m_settings->Type(m_player);
				for (int tries = 0; tries < n; ++tries)
				{
					type = (type + n + step) % n;
					if (m_settings->TypeAvailable(m_player, type))
						break;
				}
				if (type != m_settings->Type(m_player))
				{
					m_settings->SetType(m_player, type);
					m_dirty = true;
				}
			}
			break;
		case RowKind::Extension:
			if (left || right)
			{
				const int e = static_cast<int>(row.id);
				m_settings->SetExtension(m_player, e, !m_settings->Extension(m_player, e));
				m_dirty = true;
			}
			break;
		case RowKind::Pad:
			if (left || right)
			{
				const int n = m_settings->PadCount();
				const int other = m_settings->Pad(m_player, 1 - row.index);
				int pad = m_settings->Pad(m_player, row.index); // -1 .. n-1, cycled as n+1 choices
				do
					pad = ((pad + 1 + (n + 1) + step) % (n + 1)) - 1;
				while (pad >= 0 && pad == other); // one DualSense is one of the player's two
				m_settings->SetPad(m_player, row.index, pad);
				m_dirty = true;
			}
			break;
		case RowKind::Rumble:
			if (left || right)
			{
				m_settings->SetRumble(m_player, row.index, std::clamp(m_settings->Rumble(m_player, row.index) + step * 10, 0, 100));
				m_dirty = true;
			}
			break;
		case RowKind::Motion:
			if (left || right)
			{
				m_settings->SetMotion(m_player, row.index, !m_settings->Motion(m_player, row.index));
				m_dirty = true;
			}
			break;
		case RowKind::Mapping:
			if (in.Pressed(kCross))
			{
				m_settings->BeginCapture(m_player, row.id);
				m_capturing = true;
				m_captureId = row.id;
			}
			else if (in.Pressed(kSquare))
			{
				m_settings->Clear(m_player, row.id);
				m_dirty = true;
			}
			break;
		case RowKind::Defaults:
			if (in.Pressed(kCross))
			{
				m_settings->DefaultMapping(m_player);
				m_dirty = true;
				Toast("The default mapping is set.");
			}
			break;
		}
		return true;
	}

	// ------------------------------------------------------------------ the named profiles

	void ControllersUI::OpenProfiles()
	{
		m_profilesOpen = true;
		m_confirm = 0;
		m_profiles = m_settings->Profiles();
		const auto it = std::find(m_profiles.begin(), m_profiles.end(), m_settings->Profile(m_player));
		m_profileFocus = it == m_profiles.end() ? 0 : static_cast<int>(it - m_profiles.begin()) + 1;
		m_profileScroll = 0;
	}

	// Cemu's own words for the results (InputSettings2.cpp on_profile_load, on_profile_save, on_profile_delete)
	void ControllersUI::InputProfiles(const NavFrame& in)
	{
		std::string error;
		const auto because = [&](const char* text) { return error.empty() ? std::string(text) : std::string(text) + ": " + error; };
		const auto save = [&](const std::string& name) {
			if (m_settings->SaveProfile(m_player, name, error))
			{
				Toast("profile saved");
				m_dirty = true; // controllerN.xml keeps the profile's name
			}
			else
				Toast(because("couldn't save profile"));
			OpenProfiles();
		};
		if (m_entry.Active())
		{
			if (m_entry.Input(in) != KeyAction::Done)
				return;
			const std::string name = m_entry.Text();
			const auto it = std::find(m_profiles.begin(), m_profiles.end(), name);
			if (it == m_profiles.end())
			{
				save(name);
				return;
			}
			m_profileFocus = static_cast<int>(it - m_profiles.begin()) + 1;
			m_confirm = kTriangle;
			m_confirmTime = 6.f;
			Toast(name + " exists. Press Triangle to save over it.");
			return;
		}
		const int count = static_cast<int>(m_profiles.size()) + 1;
		if (in.Pressed(kCircle))
		{
			m_profilesOpen = false;
			return;
		}
		if (in.Repeat(kUp) || in.Repeat(kDown))
		{
			m_profileFocus = (m_profileFocus + count + (in.Repeat(kUp) ? -1 : 1)) % count;
			m_confirm = 0;
			return;
		}
		if (m_profileFocus == 0)
		{
			if (in.Pressed(kCross) && m_settings->Type(m_player) == 0)
				Toast("Select an emulated controller first.");
			else if (in.Pressed(kCross))
				m_entry.Open("Profile name", m_settings->Profile(m_player), false, 40);
			return;
		}
		const std::string name = m_profiles[static_cast<size_t>(m_profileFocus - 1)];
		if (in.Pressed(kCross))
		{
			if (m_settings->LoadProfile(m_player, name, error))
			{
				m_dirty = true;
				m_profilesOpen = false;
				Toast("profile loaded");
			}
			else
				Toast(because("couldn't load profile"));
			return;
		}
		const uint32_t pressed = in.Pressed(kTriangle) ? kTriangle : in.Pressed(kSquare) ? kSquare : 0;
		if (!pressed)
			return;
		if (pressed == kTriangle && m_settings->Type(m_player) == 0)
		{
			Toast("Select an emulated controller first.");
			return;
		}
		if (m_confirm != pressed) // asked first: a profile is replaced or deleted
		{
			m_confirm = pressed;
			m_confirmTime = 4.f;
			Toast(pressed == kTriangle ? "Press Triangle again to save over " + name + "." : "Press Square again to delete " + name + ".");
			return;
		}
		m_confirm = 0;
		if (pressed == kTriangle)
		{
			save(name);
			return;
		}
		Toast(m_settings->DeleteProfile(name, error) ? std::string("profile deleted") : because("can't delete profile"));
		const int focus = m_profileFocus;
		OpenProfiles();
		m_profileFocus = std::min(focus, static_cast<int>(m_profiles.size()));
	}

	void ControllersUI::DrawProfiles(Ctx& ctx, Theme& theme)
	{
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		ImFont* body = ctx.F(Weight::SemiBold, theme.m.fontBody);
		ImFont* regular = ctx.F(Weight::Regular, theme.m.fontBody);
		ImFont* small = ctx.F(Weight::Regular, theme.m.fontSmall);
		const float size = theme.S(theme.m.fontBody);
		const std::string title = "Controller " + std::to_string(m_player + 1) + ": Profile";
		widget::PageTitle(ctx, Icon::Gamepad, title.c_str());
		const int count = static_cast<int>(m_profiles.size()) + 1;
		m_profileScroll = std::clamp(m_profileScroll, m_profileFocus - kVisible + 1, m_profileFocus);
		m_profileScroll = std::max(0, m_profileScroll);
		const std::string current = m_settings->Profile(m_player);
		for (int i = m_profileScroll; i < std::min(count, m_profileScroll + kVisible); ++i)
		{
			const float y = kFirstRow + static_cast<float>(i - m_profileScroll) * kRowH;
			const Rect r = ctx.R(kListX, y, kListX + kListW, y + kRowH - 10.f);
			const bool focus = i == m_profileFocus;
			widget::Row(ctx, r, focus);
			const std::string name = i ? m_profiles[static_cast<size_t>(i - 1)] : std::string("Save As\xE2\x80\xA6");
			kit::TextEllipsis(dl, body, size, ImVec2(r.x0 + theme.S(28.f), r.Centre().y - size * 0.6f), r.W() * 0.7f, p.text, name.c_str());
			if (i && name == current)
			{
				const ImVec2 ts = kit::TextSize(regular, size, "In Use");
				kit::Text(dl, regular, size, ImVec2(r.x1 - theme.S(28.f) - ts.x, r.Centre().y - size * 0.6f), p.accentText, "In Use");
			}
		}
		kit::Text(dl, small, theme.S(theme.m.fontSmall), theme.P(kListX, kBottomY - 6.f), p.textSecondary,
				  m_profileFocus == 0 ? "Saves this player's emulated controller, controllers and mappings under a name."
									  : "Loads the profile for this player: its emulated controller, controllers and mappings.");
	}

	void ControllersUI::Draw(Ctx& ctx, Theme& theme, Fonts& fonts, float dt)
	{
		(void)fonts;
		(void)dt;
		if (!m_open)
			return;
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		widget::PageBackground(ctx);
		if (m_entry.Active())
		{
			m_entry.Draw(ctx, theme);
			return;
		}
		ImFont* body = ctx.F(Weight::SemiBold, theme.m.fontBody);
		ImFont* regular = ctx.F(Weight::Regular, theme.m.fontBody);
		ImFont* small = ctx.F(Weight::Regular, theme.m.fontSmall);
		const float size = theme.S(theme.m.fontBody);
		const float smallSize = theme.S(theme.m.fontSmall);

		auto rowRect = [&](int i, bool focused) {
			const float y = kFirstRow + (i - m_scroll) * kRowH;
			const Rect r = ctx.R(kListX, y, kListX + kListW, y + kRowH - 10.f);
			widget::Row(ctx, r, focused);
			return r;
		};
		auto right = [&](const Rect& r, const char* text, bool accent) {
			const ImVec2 ts = kit::TextSize(regular, size, text);
			kit::Text(dl, regular, size, ImVec2(r.x1 - theme.S(28.f) - ts.x, r.Centre().y - size * 0.6f), accent ? p.accentText : p.textSecondary,
					  text);
		};

		if (m_profilesOpen)
			DrawProfiles(ctx, theme);
		else if (m_player < 0)
		{
			// Cemu's window title and its tabs, one row each
			widget::PageTitle(ctx, Icon::Gamepad, "Input settings");
			if (!m_game.empty())
				kit::TextEllipsis(dl, small, smallSize, theme.P(kListX, kTopY + 62.f), theme.S(kListW), p.textSecondary, ("Only for " + m_game).c_str());
			for (int i = 0; i < IControllerSettings::kPlayers; ++i)
			{
				const Rect r = rowRect(i, i == m_focus);
				char name[32];
				std::snprintf(name, sizeof(name), "Controller %d", i + 1);
				kit::Text(dl, body, size, ImVec2(r.x0 + theme.S(28.f), r.Centre().y - size * 0.6f), p.text, name);
				const int type = m_settings->Type(i);
				std::string value = type == 0 ? "Disabled" : m_settings->TypeName(type);
				for (int index = 0; index < IControllerSettings::kPads && type != 0; ++index)
					if (const int pad = m_settings->Pad(i, index); pad >= 0)
						value += (index ? ", " : "  \xC2\xB7  ") + m_settings->PadName(pad);
				right(r, value.c_str(), false);
			}
		}
		else
		{
			char title[64];
			std::snprintf(title, sizeof(title), "Controller %d", m_player + 1);
			widget::PageTitle(ctx, Icon::Gamepad, title);
			if (m_settings->FromGameProfile(m_player))
				kit::Text(dl, small, smallSize, theme.P(kListX, kTopY + 62.f), p.accentText,
						  "controller set by gameprofile. changes won't be saved permanently!");
			std::vector<Row> rows = PlayerRows();
			const int count = static_cast<int>(rows.size());
			m_focus = std::clamp(m_focus, 0, count - 1);
			if (m_focus < m_scroll)
				m_scroll = m_focus;
			if (m_focus >= m_scroll + kVisible)
				m_scroll = m_focus - kVisible + 1;
			for (int i = m_scroll; i < std::min(count, m_scroll + kVisible); ++i)
			{
				const Row& row = rows[i];
				const bool focused = i == m_focus;
				const Rect r = rowRect(i, focused);
				float x = r.x0 + theme.S(28.f);
				if (!row.group.empty())
					x += widget::Chip(ctx, ImVec2(x, r.Centre().y - theme.S(20.f)), theme.S(40.f), row.group.c_str(), false, Icon::Gamepad, false) +
						 theme.S(16.f);
				kit::Text(dl, body, size, ImVec2(x, r.Centre().y - size * 0.6f), p.text, row.label.c_str());
				if (row.kind == RowKind::Mapping && focused && m_capturing)
					right(r, "Press a button\xE2\x80\xA6", true);
				else if (row.kind != RowKind::Defaults)
					right(r, row.value.empty() ? "\xE2\x80\x94" : row.value.c_str(), row.kind != RowKind::Mapping);
			}
			m_mappingFocused = rows[m_focus].kind == RowKind::Mapping;
			m_defaultsFocused = rows[m_focus].kind == RowKind::Defaults;
			// The focused row's description, as the Settings rows have one
			const Row& row = rows[m_focus];
			const char* help = "";
			switch (row.kind)
			{
			case RowKind::Profile: help = "Saves this player's controllers and mappings under a name, and loads or deletes saved ones."; break;
			case RowKind::Type:
				help = m_settings->Type(m_player) == 4 ? "Selects the controller this player emulates. A finger on the touch pad points the Wiimote."
													   : "Selects the controller this player emulates.";
				break;
			case RowKind::Pad: help = row.index == 0 ? "Selects the controller that plays it."
									  : "Adds a second controller to this player. Each button below is mapped to a button of one of the two."; break;
			case RowKind::Extension:
				help = row.id == 0 ? "Attaches a Wii MotionPlus to the Wiimote: its gyro comes from the controller's motion (Use motion)."
								   : "Attaches a Nunchuck to the Wiimote: C, Z and its stick.";
				break;
			case RowKind::Rumble: help = "Sets the strength of the controller's vibration. 0% disables it."; break;
			case RowKind::Motion: help = "When enabled, the controller's motion sensors are the Wii U controller's."; break;
			case RowKind::Mapping:
				help = m_settings->Pad(m_player, 1) >= 0 ? "Cross maps a button: press it on either controller. Square clears the mapping."
														 : "Cross maps a button: press it on the controller. Square clears the mapping.";
				break;
			case RowKind::Defaults: help = "Sets Cemu's default mapping, all of it on the first controller."; break;
			}
			kit::Text(dl, small, smallSize, theme.P(kListX, kBottomY - 6.f), p.textSecondary, help);
		}

		if (m_messageTime > 0.f && !m_message.empty())
		{
			const ImVec2 ts = kit::TextSize(body, size, m_message.c_str());
			const float w = ts.x + theme.S(90.f), h = theme.S(60.f);
			const ImVec2 c = theme.P(960.f, kBottomY - 60.f);
			const Rect r(c.x - w * 0.5f, c.y - h * 0.5f, c.x + w * 0.5f, c.y + h * 0.5f);
			widget::Message(ctx, r, std::min(1.f, m_messageTime));
			kit::Text(dl, body, size, ImVec2(r.x0 + theme.S(45.f), c.y - ts.y * 0.5f), Fade(p.text, std::min(1.f, m_messageTime)),
					  m_message.c_str());
		}
	}

	void ControllersUI::Hints(Ctx& ctx, Theme& theme) const
	{
		if (!m_open)
			return;
		const float y = theme.P(0, theme.m.hintY).y;
		float x = theme.P(64.f, 0).x;
		const float gap = theme.S(40.f);
		auto hint = [&](Glyph g, const char* label) { x += widget::Hint(ctx, x, y, g, label, false) + gap; };
		if (m_capturing)
		{
			hint(Glyph::Options, "Cancel");
			return;
		}
		if (m_entry.Active())
		{
			m_entry.Hints(ctx, theme, x);
			return;
		}
		if (m_profilesOpen)
		{
			hint(Glyph::DPad, "Navigate");
			hint(Glyph::Cross, m_profileFocus == 0 ? "Save As" : "Load");
			if (m_profileFocus > 0)
			{
				hint(Glyph::Triangle, "Save");
				hint(Glyph::Square, "Delete");
			}
			hint(Glyph::Circle, "Back");
			return;
		}
		hint(Glyph::DPad, "Navigate");
		if (m_player < 0)
		{
			hint(Glyph::Cross, "Open");
			hint(Glyph::Circle, "Back");
			return;
		}
		hint(Glyph::Cross, m_focus == 0 ? "Open" : m_defaultsFocused ? "Set" : "Change"); // the first row: Profile
		if (m_mappingFocused)
			hint(Glyph::Square, "Clear");
		hint(Glyph::Circle, "Back");
	}
}
