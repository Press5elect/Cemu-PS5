// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Settings > Controls > Input settings. See Controllers.h.
#include "ui/Controllers.h"

#include "ui/ControllerArt.h"
#include "ui/Icons.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

#include <algorithm>
#include <cstdio>
#include <utility>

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

	namespace held
	{
		namespace
		{
			struct Info
			{
				const char* name;
				int type;
				bool sideways, nunchuck;
				const char* help;
			};
			constexpr Info kInfo[kKinds] = {
				{"No Controller", 0, false, false, "This player does not take part."},
				{"Wii U GamePad", 1, false, false,
				 "A is " DUALSENSE_CIRCLE ", B " DUALSENSE_CROSS ", X " DUALSENSE_TRIANGLE ", Y " DUALSENSE_SQUARE ". The touch pad is the touch screen; pressed, its right half is + and its left half -."},
				{"Wii U Pro Controller", 2, false, false, "A is " DUALSENSE_CIRCLE ", B " DUALSENSE_CROSS ", X " DUALSENSE_TRIANGLE ", Y " DUALSENSE_SQUARE ". + and - are the touch pad's " DUALSENSE_TOUCHPAD_RIGHT " and " DUALSENSE_TOUCHPAD_LEFT ", pressed."},
				{"Wii U Classic Controller", 3, false, false,
				 "A is " DUALSENSE_CIRCLE ", B " DUALSENSE_CROSS ", X " DUALSENSE_TRIANGLE ", Y " DUALSENSE_SQUARE ". + and - are the touch pad's " DUALSENSE_TOUCHPAD_RIGHT " and " DUALSENSE_TOUCHPAD_LEFT ", pressed."},
				{"Wii Remote", 4, false, false,
				 "Tilt the controller to point, or use the right stick; " DUALSENSE_R3 " centers. A is " DUALSENSE_CIRCLE ", B " DUALSENSE_R2 ", 1 " DUALSENSE_SQUARE ", 2 " DUALSENSE_CROSS "."},
				{"Wii Remote Sideways", 4, true, false, "For games that hold it like a gamepad: the D-pad moves, 2 is " DUALSENSE_CROSS ", 1 " DUALSENSE_SQUARE ", A " DUALSENSE_CIRCLE ", B " DUALSENSE_R2 "."},
				{"Wii Remote + Nunchuck", 4, false, true,
				 "The left stick moves; C is " DUALSENSE_L1 ", Z " DUALSENSE_L2 ". Tilt to point, or use the right stick; " DUALSENSE_R3 " centers. A is " DUALSENSE_CIRCLE ", B " DUALSENSE_R2 "."},
			};
			const Info& At(int kind) { return kInfo[std::clamp(kind, 0, kKinds - 1)]; }
		}
		const char* Name(int kind) { return At(kind).name; }
		const char* Help(int kind) { return At(kind).help; }

		int Of(IControllerSettings& settings, int player)
		{
			const int type = settings.Type(player);
			if (type != 4)
				return type;
			return settings.Extension(player, 1) ? WiiRemoteNunchuck : settings.Sideways(player) ? WiiRemoteSideways : WiiRemote;
		}

		bool Available(IControllerSettings& settings, int player, int kind) { return settings.TypeAvailable(player, At(kind).type); }

		void Set(IControllerSettings& settings, int player, int kind)
		{
			const Info& info = At(kind);
			if (Of(settings, player) == kind || !Available(settings, player, kind))
				return;
			settings.SetType(player, info.type);
			if (info.type != 4)
				return;
			settings.SetExtension(player, 1, info.nunchuck);
			settings.SetSideways(player, info.sideways);
			settings.SetMotion(player, 0, true);
		}
	}

	void ControllersUI::Open(const std::string& game)
	{
		if (!m_settings)
			return;
		m_remotesOpen = m_askRadio = m_gamePadOpen = false;
		m_open = true;
		m_game = game;
		m_player = -1;
		m_focus = m_scroll = 0;
		m_dirty = m_capturing = m_profilesOpen = m_choosing = m_buttonsOpen = false;
		m_entry.Close();
	}

	void ControllersUI::Close()
	{
		if (m_player >= 0)
			LeavePlayer();
		if (m_open && m_remotesOpen)
			m_settings->PairRemote(false);
		if (m_open && m_gamePadOpen)
			LeaveGamePad();
		m_remotesOpen = m_askRadio = m_gamePadOpen = false;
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
			if (!m_settings->Extension(m_player, 1))
				rows.push_back({RowKind::Sideways, "", "Held Sideways", m_settings->Sideways(m_player) ? "Enabled" : "Disabled"});
		}
		if (pads[0] < 0)
			return rows;
		for (int i = 0; i < (two ? 2 : 1); ++i)
		{
			const std::string group = two ? m_settings->PadName(pads[i]) : "Options";
			rows.push_back({RowKind::Rumble, group, "Rumble", std::to_string(m_settings->Rumble(m_player, i)) + "%", 0, i});
			rows.push_back({RowKind::Motion, group, "Use motion", m_settings->Motion(m_player, i) ? "Enabled" : "Disabled", 0, i});
		}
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
					int columns;
					const std::vector<Cell> cells = Cells(columns);
					const size_t next = static_cast<size_t>(m_focus) + 1; // the next mapping, as Cemu moves to the next box
					if (next < cells.size() && cells[next].kind == Cell::Kind::Mapping && cells[next].column == cells[next - 1].column)
						++m_focus;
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
		if (m_gamePadOpen)
		{
			m_confirmTime = std::max(0.f, m_confirmTime - dt);
			if (m_confirmTime <= 0.f)
				m_confirm = 0;
			InputGamePad(in);
			return true;
		}
		if (m_remotesOpen)
		{
			m_confirmTime = std::max(0.f, m_confirmTime - dt);
			if (m_confirmTime <= 0.f)
				m_confirm = 0;
			InputRemotes(in);
			return true;
		}
		if (m_player < 0)
		{
			InputPlayers(in);
			return true;
		}

		if (in.Pressed(kCircle))
		{
			LeavePlayer();
			return true;
		}
		if (m_buttonsOpen)
		{
			InputButtons(in);
			return true;
		}
		std::vector<Row> rows = PlayerRows();
		const int count = static_cast<int>(rows.size());
		m_focus = std::clamp(m_focus, 0, count - 1);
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
		case RowKind::Sideways:
			if (left || right)
			{
				m_settings->SetSideways(m_player, !m_settings->Sideways(m_player));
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
				while (pad >= 0 && (pad == other || !m_settings->PadOffered(m_player, pad))); // one DualSense is one of the player's two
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
		}
		return true;
	}

	// ------------------------------------------------------------------ Remap Buttons

	namespace
	{
		constexpr float kCellW = 336.f, kCellPitch = 350.f, kCellH = 56.f, kCellStep = 64.f, kCellsY = 188.f;
	}

	std::vector<ControllersUI::Cell> ControllersUI::Cells(int& columns)
	{
		using Kind = Cell::Kind;
		constexpr size_t kMain = 10; // A to -; the rest of the buttons stand under the D-pad
		const std::vector<MappingRow> rows = m_settings->Rows(m_player);
		std::vector<Cell> cells;
		columns = 0;
		float y = kCellsY;
		const auto heading = [&](const char* text) {
			cells.push_back({Kind::Heading, columns, y, text, ""});
			y += 40.f;
		};
		const auto add = [&](Cell cell) {
			cell.column = columns;
			cell.y = y;
			cells.push_back(std::move(cell));
			y += kCellStep;
		};
		const auto mappings = [&](const std::string& group, size_t from, size_t to) {
			size_t n = 0;
			for (const MappingRow& m : rows)
				if (m.group == group && n++ >= from && n <= to)
					add({Kind::Mapping, 0, 0.f, m.label, m.value, m.id, m.controller});
		};
		heading("Buttons");
		mappings("", 0, kMain);
		++columns;
		y = kCellsY;
		heading("D-pad");
		mappings("D-pad", 0, rows.size());
		mappings("", kMain, rows.size());
		add({Kind::Defaults, 0, 0.f, "Default Mapping", ""});
		++columns;
		for (const auto& [group, stick] : {std::pair{"Left Axis", 0}, std::pair{"Nunchuck", 0}, std::pair{"Right Axis", 1}})
		{
			if (std::none_of(rows.begin(), rows.end(), [&, name = group](const MappingRow& m) { return m.group == name; }))
				continue;
			y = kCellsY;
			heading(group);
			mappings(group, 0, rows.size());
			for (int axis = 0; axis < 2; ++axis)
			{
				Cell cell{Kind::Invert, 0, 0.f, "Invert", ""};
				const int inverted = m_settings->Inverted(m_player, stick, axis);
				cell.value = inverted < 0 ? "\xE2\x80\x94" : inverted ? "Enabled" : "Disabled";
				cell.stick = stick;
				cell.axis = axis;
				add(std::move(cell));
			}
			++columns;
		}
		return cells;
	}

	void ControllersUI::InputButtons(const NavFrame& in)
	{
		using Kind = Cell::Kind;
		int columns;
		const std::vector<Cell> cells = Cells(columns);
		const int count = static_cast<int>(cells.size());
		m_focus = std::clamp(m_focus, 0, count - 1);
		if (cells[m_focus].kind == Kind::Heading)
			++m_focus;
		const Cell& cell = cells[m_focus];
		// the nearest one in another column, or the next one in this
		const auto nearest = [&](int column) {
			int best = m_focus;
			float distance = 1e9f;
			for (int i = 0; i < count; ++i)
				if (const float d = std::abs(cells[i].y - cell.y); cells[i].column == column && cells[i].kind != Kind::Heading && d < distance)
				{
					best = i;
					distance = d;
				}
			return best;
		};
		if (in.Repeat(kUp) || in.Repeat(kDown))
		{
			const int step = in.Repeat(kUp) ? count - 1 : 1;
			do
				m_focus = (m_focus + step) % count;
			while (cells[m_focus].kind == Kind::Heading || cells[m_focus].column != cell.column);
			return;
		}
		if (in.Repeat(kLeft) || in.Repeat(kRight))
		{
			m_focus = nearest((cell.column + columns + (in.Repeat(kLeft) ? -1 : 1)) % columns);
			return;
		}
		if (cell.kind == Kind::Mapping && in.Pressed(kCross))
		{
			m_settings->BeginCapture(m_player, cell.id);
			m_capturing = true;
		}
		else if (cell.kind == Kind::Mapping && in.Pressed(kSquare))
		{
			m_settings->Clear(m_player, cell.id);
			m_dirty = true;
		}
		else if (cell.kind == Kind::Invert && in.Pressed(kCross))
		{
			if (m_settings->Inverted(m_player, cell.stick, cell.axis) < 0)
			{
				Toast("Map the stick's directions first.");
				return;
			}
			m_settings->Invert(m_player, cell.stick, cell.axis);
			m_dirty = true;
		}
		else if (cell.kind == Kind::Defaults && in.Pressed(kCross))
		{
			m_settings->DefaultMapping(m_player);
			m_dirty = true;
			Toast("The default mapping is set.");
		}
	}

	void ControllersUI::DrawButtons(Ctx& ctx, Theme& theme)
	{
		using Kind = Cell::Kind;
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		ImFont* body = ctx.F(Weight::SemiBold, theme.m.fontBody);
		ImFont* small = ctx.F(Weight::Regular, theme.m.fontSmall);
		ImFont* marks = ctx.F(Weight::SemiBold, 38.f); // the buttons
		const float size = theme.S(theme.m.fontBody), smallSize = theme.S(theme.m.fontSmall);
		const std::string title = "Player " + std::to_string(m_player + 1) + ": Remap Buttons";
		widget::PageTitle(ctx, Icon::Gamepad, title.c_str());
		int columns;
		const std::vector<Cell> cells = Cells(columns);
		m_focus = std::clamp(m_focus, 0, static_cast<int>(cells.size()) - 1);
		if (cells[m_focus].kind == Kind::Heading)
			++m_focus;
		m_cell = cells[m_focus].kind;
		const float left = 960.f - (kCellPitch * static_cast<float>(columns) - (kCellPitch - kCellW)) * 0.5f;
		const bool two = m_settings->Pad(m_player, 1) >= 0;
		for (int i = 0; i < static_cast<int>(cells.size()); ++i)
		{
			const Cell& cell = cells[i];
			const float x = left + kCellPitch * static_cast<float>(cell.column);
			if (cell.kind == Kind::Heading)
			{
				kit::Text(dl, small, smallSize, theme.P(x + 8.f, cell.y), p.textSecondary, cell.label.c_str());
				continue;
			}
			const Rect r = ctx.R(x, cell.y, x + kCellW, cell.y + kCellH);
			const bool focus = i == m_focus;
			if (!m_capturing)
				ctx.Point(r, &m_focus, i);
			look::Raised(dl, p, r, theme.S(14.f), theme.Scale());
			if (focus)
				look::Focus(dl, p, r, theme.S(14.f), theme.Scale());
			const float middle = r.Centre().y;
			if (cell.kind == Kind::Defaults)
			{
				kit::TextCentred(dl, body, size, r.Centre(), p.text, cell.label.c_str());
				continue;
			}
			kit::Text(dl, body, size, ImVec2(r.x0 + theme.S(20.f), middle - size * 0.6f), p.text, cell.label.c_str());
			float end = r.x1 - theme.S(18.f);
			const auto right = [&](const std::string& text, ImU32 colour) {
				const float w = std::min(kit::TextSize(small, smallSize, text.c_str()).x, theme.S(200.f));
				end -= w;
				kit::TextEllipsis(dl, small, smallSize, ImVec2(end, middle - smallSize * 0.6f), w + 1.f, colour, text.c_str());
			};
			if (cell.kind == Kind::Invert)
			{
				right(cell.value, cell.value == "Enabled" ? p.accentText : p.textSecondary);
				const Glyph axis = cell.stick == 0 ? (cell.axis == 0 ? Glyph::LeftStickUpDown : Glyph::LeftStickLeftRight)
												   : (cell.axis == 0 ? Glyph::RightStickUpDown : Glyph::RightStickLeftRight);
				DrawGlyph(dl, axis, ImVec2(r.x0 + theme.S(150.f), middle), theme.S(28.f), p.text, marks, true);
				continue;
			}
			if (focus && m_capturing)
			{
				right("Press\xE2\x80\xA6", p.accentText);
				continue;
			}
			Glyph glyph;
			if (cell.value.empty())
				right("\xE2\x80\x94", p.textSecondary);
			else if (m_settings->Pad(m_player, cell.controller) < 4 && // a DualSense
					  GlyphOf(cell.value, glyph))
			{
				const float mark = theme.S(32.f);
				DrawGlyph(dl, glyph, ImVec2(end - theme.S(28.f), middle), mark, p.text, marks, true);
				end -= theme.S(66.f);
			}
			else
				right(cell.value, p.text); // a real Wii Remote's button, by its name
			if (two && !cell.value.empty())
			{
				end -= theme.S(8.f);
				right(m_settings->PadName(m_settings->Pad(m_player, cell.controller)), p.textSecondary);
			}
		}
		const char* help = "";
		if (m_capturing)
			help = two ? "Press the button on either controller, or move the stick." : "Press the button, or move the stick.";
		else if (m_cell == Kind::Mapping)
			help = "Press " UI_CROSS ", then the button that is to do this. " UI_SQUARE " clears it.";
		else if (m_cell == Kind::Invert)
			help = cells[m_focus].axis == 0 ? "Turns the stick over: up is down." : "Turns the stick over: left is right.";
		else if (m_cell == Kind::Defaults)
			help = "Sets all buttons and sticks back to the default mapping, on the first controller.";
		kit::Text(dl, small, smallSize, theme.P(left + 8.f, 892.f), p.textSecondary, help);
		if (m_settings->FromGameProfile(m_player))
			kit::Text(dl, small, smallSize, theme.P(left + 8.f, 926.f), p.accentText, "controller set by gameprofile. changes won't be saved permanently!");
	}

	// ------------------------------------------------------------------ the players and their pictures

	void ControllersUI::InputPlayers(const NavFrame& in)
	{
		if (m_choosing)
		{
			const int step = in.Repeat(kLeft) ? -1 : in.Repeat(kRight) ? 1 : 0;
			if (step)
			{
				do
					m_kind = (m_kind + held::kKinds + step) % held::kKinds;
				while (!held::Available(*m_settings, m_focus, m_kind)); // a third GamePad is passed over
			}
			else if (in.Pressed(kCircle) || in.Pressed(kUp))
				m_choosing = false;
			else if (in.Pressed(kCross))
			{
				m_choosing = false;
				if (held::Of(*m_settings, m_focus) == m_kind)
					return;
				held::Set(*m_settings, m_focus, m_kind);
				std::string error;
				const std::string player = "Player " + std::to_string(m_focus + 1) + ": ";
				if (m_settings->Save(m_focus, error))
					Toast(player + held::Name(m_kind));
				else
					Toast(error.empty() ? std::string("couldn't save profile") : "couldn't save profile: " + error);
			}
			return;
		}
		if (in.Repeat(kLeft))
			m_focus = (m_focus + IControllerSettings::kPlayers - 1) % IControllerSettings::kPlayers;
		else if (in.Repeat(kRight))
			m_focus = (m_focus + 1) % IControllerSettings::kPlayers;
		else if (in.Pressed(kCross) || in.Pressed(kDown))
		{
			m_choosing = true;
			m_kind = held::Of(*m_settings, m_focus);
		}
		else if (in.Pressed(kTriangle) && (m_settings->Type(m_focus) == 0 || m_settings->Pad(m_focus, 0) < 0))
			Toast("Choose a controller for this player first.");
		else if (in.Pressed(kTriangle) || in.Pressed(kOptions))
		{
			m_buttonsOpen = in.Pressed(kTriangle);
			m_player = m_focus;
			m_focus = m_scroll = 0;
			m_dirty = false;
		}
		else if (RealRemotes remotes; in.Pressed(kSquare) && m_settings->Remotes(remotes))
		{
			m_remotesOpen = true;
			m_remoteFocus = 0;
			m_confirm = 0;
		}
		else if (in.Pressed(kCircle))
			m_open = false;
	}

	// ------------------------------------------------------------------ real Wii Remotes

	namespace
	{
		constexpr int kRemoteRows = 6; // Pair, the console's Bluetooth, the four places

		bool CanSearch(const RealRemotes& r)
		{
			using Radio = RealRemotes::Radio;
			return r.radio == Radio::Ready || r.radio == Radio::Starting || r.radio == Radio::Resting || (r.consoleRadio && (r.radio == Radio::Failed || r.radio == Radio::Busy));
		}

		bool Searching(const RealRemotes& r) { return r.result == RealRemotes::Result::Searching || r.result == RealRemotes::Result::Connecting; }

		std::string RadioText(const RealRemotes& r)
		{
			using Radio = RealRemotes::Radio;
			if (r.sandboxed && r.radio != Radio::Ready)
				return "Cemu cannot use USB devices now. Start the console's payload loader, then start Cemu again.";
			switch (r.radio)
			{
			case Radio::NoAccess: return "The console does not let Cemu see its USB devices.";
			case Radio::NoAdapter:
				return "No USB Bluetooth adapter or DolphinBar is plugged in. Adapters with a CSR8510 or a Realtek RTL8761B chip work. A DolphinBar has to be in mode 4.";
			case Radio::BarMode: return "The DolphinBar is in another mode. Press its MODE button until light 4 is on.";
			case Radio::Unsure:
				return "Cemu cannot tell this Bluetooth controller (" + r.adapter + ") from the console's own, so it does not use it.";
			case Radio::NeedsFirmware: return "This Bluetooth adapter (" + r.adapter + ") needs firmware that Cemu does not have. Use one with a CSR8510 or a Realtek RTL8761B chip.";
			case Radio::FirmwareComing: return "Cemu is downloading the firmware for this Bluetooth adapter (" + r.adapter + "). This happens only once.";
			case Radio::FirmwareMissing:
				return "This Bluetooth adapter (" + r.adapter + ") needs firmware, and it could not be downloaded. Connect the console to the internet: Cemu tries again by itself.";
			case Radio::Busy: return r.bar ? "Another program uses the DolphinBar. Close it and try again." : "Another program uses this Bluetooth controller. Close it and try again.";
			case Radio::Failed:
				if (r.bar)
					return "The DolphinBar does not answer. Unplug it and plug it in again.";
				return "The Bluetooth controller (" + r.adapter + ") does not answer. Unplug the adapter and plug it in again.";
			default: break;
			}
			if (r.bar && r.result != RealRemotes::Result::Connected)
			{
				if (r.result == RealRemotes::Result::NotFound)
					return "No Wii Remote came. Press SYNC on the DolphinBar first, then the red SYNC button under the Remote's battery cover.";
				if (r.result == RealRemotes::Result::Searching)
					return "Press SYNC on the DolphinBar, then the red SYNC button under the Remote's battery cover.";
				return "The DolphinBar is ready. It pairs the Wii Remotes itself, with its SYNC button.";
			}
			switch (r.result)
			{
			case RealRemotes::Result::Searching:
				return "Press the red SYNC button under the battery cover: the Remote is remembered. Or hold 1 and 2: only for this time.";
			case RealRemotes::Result::Connecting: return "A Wii Remote answered. Connecting\xE2\x80\xA6 Hold 1 and 2 if you used them.";
			case RealRemotes::Result::Connected: return "Real Wii Remote " + std::to_string(r.place + 1) + " is connected.";
			case RealRemotes::Result::NotFound: return "No Wii Remote answered. Its lights blink while it can be found: about 20 seconds after SYNC.";
			case RealRemotes::Result::Refused: return "A Wii Remote answered, but it could not be connected. Hold its power button until its lights are off, then try again with SYNC.";
			case RealRemotes::Result::Full: return "Four Wii Remotes are connected already.";
			default: break;
			}
			return "A Wii Remote that was paired connects by itself when one of its buttons is pressed.";
		}
	}

	void ControllersUI::InputRemotes(const NavFrame& in)
	{
		RealRemotes remotes;
		(void)m_settings->Remotes(remotes);
		if (m_askRadio)
		{
			if (in.Pressed(kCross))
			{
				m_settings->SetConsoleRadio(true);
				m_askRadio = false;
			}
			else if (in.Pressed(kCircle))
				m_askRadio = false;
			return;
		}
		if (in.Pressed(kCircle))
		{
			m_settings->PairRemote(false);
			m_remotesOpen = false;
			return;
		}
		if (RealGamePad pad; (in.Pressed(kR1) || in.Pressed(kL1)) && m_settings->GamePad(pad))
		{
			m_settings->PairRemote(false);
			m_remotesOpen = false;
			m_gamePadOpen = true;
			m_confirm = 0;
			return;
		}
		if (in.Repeat(kUp) || in.Repeat(kDown))
		{
			m_remoteFocus = (m_remoteFocus + kRemoteRows + (in.Repeat(kUp) ? -1 : 1)) % kRemoteRows;
			m_confirm = 0;
			return;
		}
		if (m_remoteFocus == 0)
		{
			if (!in.Pressed(kCross))
				return;
			if (Searching(remotes))
				m_settings->PairRemote(false);
			else if (CanSearch(remotes) && !remotes.sandboxed)
				m_settings->PairRemote(true);
			return;
		}
		if (m_remoteFocus == 1)
		{
			if (!in.Pressed(kCross) && !in.Pressed(kLeft) && !in.Pressed(kRight))
				return;
			if (remotes.consoleRadio)
				m_settings->SetConsoleRadio(false);
			else
				m_askRadio = true;
			return;
		}
		const int place = m_remoteFocus - 2;
		if (remotes.bar || !in.Pressed(kSquare) || (!remotes.places[place].paired && !remotes.places[place].connected))
			return;
		if (!m_confirm)
		{
			m_confirm = kSquare;
			m_confirmTime = 4.f;
			Toast("Press " UI_SQUARE " again to forget Real Wii Remote " + std::to_string(place + 1) + ".");
			return;
		}
		m_confirm = 0;
		m_settings->ForgetRemote(place);
		Toast("Real Wii Remote " + std::to_string(place + 1) + " is forgotten.");
	}

	void ControllersUI::DrawRemotes(Ctx& ctx, Theme& theme)
	{
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		ImFont* body = ctx.F(Weight::SemiBold, theme.m.fontBody);
		ImFont* regular = ctx.F(Weight::Regular, theme.m.fontBody);
		ImFont* small = ctx.F(Weight::Regular, theme.m.fontSmall);
		const float size = theme.S(theme.m.fontBody), smallSize = theme.S(theme.m.fontSmall);
		RealRemotes remotes;
		(void)m_settings->Remotes(remotes);
		widget::PageTitle(ctx, Icon::Gamepad, "Real Wii Remotes");
		DrawRealTabs(ctx, theme, 0);
		constexpr float kY = 200.f;
		for (int i = 0; i < kRemoteRows; ++i)
		{
			const float y = kY + static_cast<float>(i) * kRowH + (i >= 2 ? 24.f : 0.f);
			const Rect r = ctx.R(kListX, y, kListX + kListW, y + kRowH - 10.f);
			widget::Row(ctx, r, i == m_remoteFocus && !m_askRadio);
			ctx.Point(r, &m_remoteFocus, i);
			std::string label, value;
			bool accent = false;
			if (i == 0)
			{
				label = Searching(remotes) ? "Stop Searching" : "Pair a Wii Remote";
				value = remotes.result == RealRemotes::Result::Connecting ? "Connecting\xE2\x80\xA6"
						: Searching(remotes)							  ? "Searching\xE2\x80\xA6 " + std::to_string(remotes.secondsLeft) + " s"
						: CanSearch(remotes) && !remotes.sandboxed		  ? ""
																		  : "Not available";
				accent = Searching(remotes);
			}
			else if (i == 1)
			{
				label = "PS5 Bluetooth for Wii Remotes";
				value = remotes.consoleRadio ? "Enabled" : "Disabled";
				accent = remotes.consoleRadio;
			}
			else
			{
				const RealRemotes::Place& place = remotes.places[i - 2];
				label = "Real Wii Remote " + std::to_string(i - 1);
				value = place.connected ? (place.player >= 0 ? "Player " + std::to_string(place.player + 1) : std::string("Connected")) + (place.lowBattery ? ", low battery" : "")
						: place.paired	? "Press a button on it"
										: "\xE2\x80\x94";
				accent = place.connected;
			}
			kit::Text(dl, body, size, ImVec2(r.x0 + theme.S(28.f), r.Centre().y - size * 0.6f), p.text, label.c_str());
			const ImVec2 ts = kit::TextSize(regular, size, value.c_str());
			kit::Text(dl, regular, size, ImVec2(r.x1 - theme.S(28.f) - ts.x, r.Centre().y - size * 0.6f), accent ? p.accentText : p.textSecondary, value.c_str());
		}
		const char* help = nullptr;
		std::string text;
		if (m_remoteFocus == 1)
			help = "Uses the console's own Bluetooth when no USB adapter is plugged in. Experimental: it can disconnect the DualSense until the console is restarted.";
		else if (m_remoteFocus >= 2 && remotes.places[m_remoteFocus - 2].connected && remotes.places[m_remoteFocus - 2].player < 0)
			help = "No player uses it. Give a player a Wii Remote, or choose it as that player's Controller under More Settings.";
		else
			help = (text = RadioText(remotes)).c_str();
		kit::TextWrapped(dl, regular, size, theme.P(kListX, 712.f), theme.S(kListW), p.text, help);
		kit::TextWrapped(dl, small, smallSize, theme.P(kListX, 868.f), theme.S(kListW), p.textSecondary,
						 "The Remote points with infrared light: put a sensor bar above or below the TV. One that has its own power (USB or batteries) works; the "
						 "Wii's bar has to be plugged into a Wii or Wii U that is on. Nunchuck, Classic Controller and Wii MotionPlus are used as they are plugged in.");
		if (!m_askRadio)
			return;
		constexpr float x0 = 430.f, x1 = 1490.f, y0 = 270.f, y1 = 770.f;
		dl->AddRectFilled(ImVec2(0, 0), ImVec2(theme.OutputW(), theme.OutputH()), p.dim);
		widget::Dialog(ctx, x0, y0, x1, y1, "Use the PS5's own Bluetooth?");
		kit::TextWrapped(dl, regular, size, theme.P(x0 + 60.f, y0 + 116.f), theme.S(x1 - x0 - 120.f), p.text,
						 "This is experimental. Cemu then shares the console's Bluetooth with your DualSense.\n\n"
						 "Keep the DualSense turned on. If it turns off while this is in use, it may not connect again until the console is restarted.\n\n"
						 "A USB Bluetooth adapter does not have this problem.");
		widget::CloseBar(ctx, 750.f, y1, Glyph::Cross, "Turn On");
		widget::CloseBar(ctx, 1170.f, y1, Glyph::Circle, "Cancel");
	}

	// ------------------------------------------------------------------ a real Wii U GamePad

	namespace
	{
		using PadIs = RealGamePad::State;
		bool Busy(const RealGamePad& pad) { return pad.state == PadIs::Starting || pad.state == PadIs::Pairing; }

		// The GamePad's own four symbols, drawn: no font of the frontend has them.
		void DrawSuit(ImDrawList* dl, int suit, ImVec2 c, float size, ImU32 colour)
		{
			const float u = size * 0.5f;
			const auto at = [&](float x, float y) { return ImVec2(c.x + x * u, c.y + y * u); };
			const auto stem = [&] { dl->AddTriangleFilled(at(0.f, 0.1f), at(-0.38f, 1.f), at(0.38f, 1.f), colour); };
			switch (suit)
			{
			case 0: // spade: a heart upside down on its stem
				dl->AddCircleFilled(at(-0.44f, 0.22f), 0.46f * u, colour, 32);
				dl->AddCircleFilled(at(0.44f, 0.22f), 0.46f * u, colour, 32);
				dl->AddTriangleFilled(at(-0.82f, -0.04f), at(0.82f, -0.04f), at(0.f, -1.f), colour);
				dl->AddTriangleFilled(at(-0.82f, -0.05f), at(0.82f, -0.05f), at(0.f, 0.6f), colour);
				stem();
				break;
			case 1:
				dl->AddCircleFilled(at(-0.44f, -0.36f), 0.49f * u, colour, 32);
				dl->AddCircleFilled(at(0.44f, -0.36f), 0.49f * u, colour, 32);
				dl->AddTriangleFilled(at(-0.86f, -0.1f), at(0.86f, -0.1f), at(0.f, 0.96f), colour);
				dl->AddTriangleFilled(at(-0.5f, -0.09f), at(0.5f, -0.09f), at(0.f, -0.45f), colour);
				break;
			case 2:
				dl->AddQuadFilled(at(0.f, -1.f), at(0.76f, 0.f), at(0.f, 1.f), at(-0.76f, 0.f), colour);
				break;
			default:
				dl->AddCircleFilled(at(0.f, -0.5f), 0.45f * u, colour, 32);
				dl->AddCircleFilled(at(-0.5f, 0.2f), 0.45f * u, colour, 32);
				dl->AddCircleFilled(at(0.5f, 0.2f), 0.45f * u, colour, 32);
				dl->AddCircleFilled(at(0.f, 0.f), 0.3f * u, colour, 24);
				stem();
				break;
			}
		}

		std::string GamePadText(const RealGamePad& pad)
		{
			if (pad.sandboxed)
				return "Cemu cannot use USB devices now. Start the console's payload loader, then start Cemu again.";
			switch (pad.state)
			{
			case PadIs::NoAdapter:
				return !pad.detail.empty() ? pad.detail : std::string("No Wi-Fi adapter that Cemu can use is plugged in. It needs one with a Realtek RTL8821AU or RTL8811AU chip.");
			case PadIs::Starting: return "The adapter starts. This takes a few seconds.";
			case PadIs::Pairing: return "Press the SYNC button on the back of the GamePad, then press these four symbols on its screen.";
			case PadIs::Waiting: return "Turn the GamePad on. It connects by itself.";
			case PadIs::Connected: return "The GamePad is connected. In games it is the Wii U GamePad, and the DualSense that was it plays as a Wii U Pro Controller. HOME opens the In-Game Menu.";
			case PadIs::Failed: return !pad.detail.empty() ? pad.detail : std::string("The GamePad did not connect. Try again.");
			default: break;
			}
			return "Plug a USB Wi-Fi adapter with a Realtek RTL8821AU chip into the console, then press " UI_CROSS " to pair your Wii U GamePad.";
		}
	}

	void ControllersUI::DrawRealTabs(Ctx& ctx, Theme& theme, int shown)
	{
		RealGamePad pad;
		if (!m_settings->GamePad(pad))
			return;
		const Palette& p = theme.colours;
		static const char* const kNames[2] = {"Wii Remotes", "Wii U GamePad"};
		ImFont* bold = ctx.F(Weight::SemiBold, theme.m.fontBody);
		const float size = theme.S(theme.m.fontBody);
		for (int i = 0; i < 2; ++i)
		{
			const float x = kListX + kListW - 560.f + 285.f * static_cast<float>(i);
			const Rect r = ctx.R(x, 88.f, x + 275.f, 138.f);
			look::Raised(ctx.dl, p, r, theme.S(26.f), theme.Scale(), i == shown ? 1.f : 0.45f);
			if (i == shown)
				look::Focus(ctx.dl, p, r, theme.S(26.f), theme.Scale(), 0.5f);
			kit::TextCentred(ctx.dl, bold, size * 0.86f, r.Centre(), i == shown ? p.text : p.textSecondary, kNames[i]);
		}
	}

	void ControllersUI::LeaveGamePad()
	{
		if (RealGamePad pad; m_settings->GamePad(pad) && (Busy(pad) || pad.state == PadIs::NoAdapter || pad.state == PadIs::Failed))
			m_settings->PairGamePad(false);
		m_gamePadOpen = false;
	}

	void ControllersUI::InputGamePad(const NavFrame& in)
	{
		RealGamePad pad;
		(void)m_settings->GamePad(pad);
		if (in.Pressed(kCircle))
			LeaveGamePad();
		else if (in.Pressed(kL1) || in.Pressed(kR1))
		{
			LeaveGamePad();
			m_remotesOpen = true;
			m_remoteFocus = 0;
			m_confirm = 0;
		}
		else if (in.Pressed(kCross) && !pad.sandboxed)
			m_settings->PairGamePad(!Busy(pad));
		else if (in.Pressed(kSquare) && pad.paired && !Busy(pad))
		{
			if (!m_confirm)
			{
				m_confirm = kSquare;
				m_confirmTime = 4.f;
				Toast("Press " UI_SQUARE " again to forget this GamePad.");
				return;
			}
			m_confirm = 0;
			m_settings->ForgetGamePad();
			Toast("The GamePad is forgotten.");
		}
	}

	void ControllersUI::DrawGamePad(Ctx& ctx, Theme& theme)
	{
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		ImFont* bold = ctx.F(Weight::SemiBold, 40.f);
		ImFont* regular = ctx.F(Weight::Regular, theme.m.fontBody);
		ImFont* small = ctx.F(Weight::Regular, theme.m.fontSmall);
		RealGamePad pad;
		(void)m_settings->GamePad(pad);
		widget::PageTitle(ctx, Icon::Gamepad, "Real Wii U GamePad");
		DrawRealTabs(ctx, theme, 1);
		const Rect card = ctx.R(kListX, 210.f, kListX + kListW, 690.f);
		look::Raised(dl, p, card, theme.S(26.f), theme.Scale());
		const char* title = pad.state == PadIs::Pairing	 ? "Pair the GamePad"
							: pad.state == PadIs::Connected ? "Connected"
							: pad.state == PadIs::Waiting	  ? "Paired"
							: pad.state == PadIs::Starting  ? "Starting\xE2\x80\xA6"
							: pad.paired					  ? "Not connected"
															  : "No GamePad is paired";
		kit::TextCentred(dl, bold, theme.S(40.f), ImVec2(card.Centre().x, card.y0 + theme.S(56.f)), pad.state == PadIs::Connected ? p.accentText : p.text, title);
		if (pad.state == PadIs::Pairing)
		{
			constexpr float kSide = 210.f, kGap = 34.f;
			for (int i = 0; i < 4; ++i)
			{
				const float x = kListX + kListW * 0.5f - (4.f * kSide + 3.f * kGap) * 0.5f + (kSide + kGap) * static_cast<float>(i);
				const Rect r = ctx.R(x, 316.f, x + kSide, 316.f + kSide);
				kit::RoundedRect(dl, r, theme.S(24.f), Rgb(0xFFFFFF)); // as on the GamePad's screen, whatever the theme is
				const int suit = pad.symbols[static_cast<size_t>(i)] & 3;
				DrawSuit(dl, suit, r.Centre(), theme.S(118.f), suit == 1 || suit == 2 ? Rgb(0xD8263C) : Rgb(0x20242A));
				const char number[2] = {static_cast<char>('1' + i), 0};
				kit::Text(dl, small, theme.S(24.f), ImVec2(r.x0 + theme.S(16.f), r.y0 + theme.S(10.f)), Rgb(0x8A9099), number);
			}
			const std::string left = std::to_string(pad.secondsLeft / 60) + (pad.secondsLeft % 60 < 10 ? ":0" : ":") + std::to_string(pad.secondsLeft % 60) + " left";
			kit::TextCentred(dl, regular, theme.S(theme.m.fontBody), ImVec2(card.Centre().x, card.y0 + theme.S(400.f)), p.textSecondary, left.c_str());
		}
		else
			DrawHeldController(dl, static_cast<HeldArt>(held::GamePad), ImVec2(card.Centre().x, card.y0 + theme.S(250.f)), theme.S(480.f), theme.S(270.f), pad.state == PadIs::Connected, p.textSecondary);
		std::string line = pad.adapter;
		if (pad.state == PadIs::Connected && pad.battery >= 0)
			line = "Battery " + std::to_string(pad.battery) + " of 6";
		if (!line.empty() && pad.state != PadIs::Pairing)
			kit::TextCentred(dl, small, theme.S(theme.m.fontSmall), ImVec2(card.Centre().x, card.y1 - theme.S(40.f)), p.textSecondary, line.c_str());
		kit::TextWrapped(dl, regular, theme.S(theme.m.fontBody), theme.P(kListX, 718.f), theme.S(kListW), p.text, GamePadText(pad).c_str());
		kit::TextWrapped(dl, small, theme.S(theme.m.fontSmall), theme.P(kListX, 850.f), theme.S(kListW), p.textSecondary,
						 "Experimental. The GamePad then belongs to this adapter: to use it with your Wii U again, pair it there again. Cemu uses the adapter only for the GamePad.");
	}

	void ControllersUI::DrawPlayers(Ctx& ctx, Theme& theme)
	{
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		ImFont* bold = ctx.F(Weight::SemiBold, theme.m.fontBody);
		ImFont* small = ctx.F(Weight::Regular, theme.m.fontSmall);
		const float size = theme.S(theme.m.fontBody), smallSize = theme.S(theme.m.fontSmall);
		widget::PageTitle(ctx, Icon::Gamepad, "Controllers");
		if (!m_game.empty())
		{
			const std::string only = "Only for " + m_game;
			const float w = std::min(kit::TextSize(small, smallSize, only.c_str()).x, theme.S(700.f));
			kit::TextEllipsis(dl, small, smallSize, ImVec2(theme.P(1640.f, 0).x - w, theme.P(0, 110.f).y), theme.S(700.f) + 1.f, p.textSecondary, only.c_str());
		}
		// the text in one line, no wider than its card
		const auto fitted = [&](ImFont* font, float wanted, ImVec2 centre, float width, ImU32 colour, const char* text) {
			const float w = kit::TextSize(font, wanted, text).x;
			kit::TextCentred(dl, font, w > width ? wanted * width / w : wanted, centre, colour, text);
		};
		bool gamePad = false;
		constexpr float kCardW = 318.f, kCardH = 340.f, kPitch = 340.f, kX = 291.f, kY = 206.f;
		for (int i = 0; i < IControllerSettings::kPlayers; ++i)
		{
			const float x = kX + kPitch * static_cast<float>(i);
			const Rect r = ctx.R(x, kY, x + kCardW, kY + kCardH);
			const int kind = held::Of(*m_settings, i);
			gamePad = gamePad || kind == held::GamePad;
			if (!m_choosing)
				ctx.Point(r, &m_focus, i);
			look::Raised(dl, p, r, theme.S(22.f), theme.Scale());
			if (i == m_focus)
				look::Focus(dl, p, r, theme.S(22.f), theme.Scale(), m_choosing ? 0.5f : 1.f);
			const float middle = r.Centre().x;
			// the Wii U's four player lights
			for (int light = 0; light < 4; ++light)
			{
				const ImVec2 c(middle + theme.S((static_cast<float>(light) - 1.5f) * 30.f), r.y0 + theme.S(32.f));
				const bool on = light == i && kind != held::None;
				if (on)
					kit::Glow(dl, Rect(c.x - theme.S(9.f), c.y - theme.S(5.f), c.x + theme.S(9.f), c.y + theme.S(5.f)), theme.S(3.f), theme.S(10.f), Rgb(0x2E8BFF, 120));
				kit::RoundedRect(dl, Rect(c.x - theme.S(9.f), c.y - theme.S(5.f), c.x + theme.S(9.f), c.y + theme.S(5.f)), theme.S(3.f),
								 on ? Rgb(0x2E8BFF) : p.hairline);
			}
			char name[16];
			std::snprintf(name, sizeof(name), "Player %d", i + 1);
			kit::TextCentred(dl, bold, size, ImVec2(middle, r.y0 + theme.S(66.f)), p.text, name);
			const int pad = m_settings->Pad(i, 0);
			const bool connected = kind != held::None && pad >= 0 && m_settings->PadConnected(pad);
			DrawHeldController(dl, static_cast<HeldArt>(kind), ImVec2(middle, r.y0 + theme.S(165.f)), theme.S(210.f), theme.S(126.f), connected, p.textSecondary);
			fitted(bold, size, ImVec2(middle, r.y0 + theme.S(256.f)), r.W() - theme.S(36.f), p.text, held::Name(kind));
			std::string with = kind == held::None ? "Press " DUALSENSE_CROSS " to join" : pad < 0 ? "no DualSense" : m_settings->PadName(pad);
			if (const int second = m_settings->Pad(i, 1); second >= 0 && second != pad)
				with += " and " + (pad < 4 && second < 4 ? std::to_string(second + 1) : m_settings->PadName(second));
			if (kind != held::None && pad >= 0 && !connected)
				with += " (not connected)";
			fitted(small, smallSize, ImVec2(middle, r.y0 + theme.S(294.f)), r.W() - theme.S(36.f), connected ? p.accentText : p.textSecondary, with.c_str());
		}
		// the pictures
		const int now = held::Of(*m_settings, m_focus);
		const int shown = m_choosing ? m_kind : now;
		char ask[48];
		std::snprintf(ask, sizeof(ask), "Player %d holds", m_focus + 1);
		kit::Text(dl, bold, size, theme.P(kX, 584.f), m_choosing ? p.text : p.textSecondary, ask);
		constexpr float kPicW = 182.f, kPicH = 184.f, kPicPitch = 192.7f, kPicY = 630.f;
		for (int k = 0; k < held::kKinds; ++k)
		{
			const float x = kX + kPicPitch * static_cast<float>(k);
			const Rect r = ctx.R(x, kPicY, x + kPicW, kPicY + kPicH);
			const bool can = held::Available(*m_settings, m_focus, k);
			if (m_choosing && can)
				ctx.Point(r, &m_kind, k);
			look::Raised(dl, p, r, theme.S(16.f), theme.Scale(), can ? 1.f : 0.4f);
			if (m_choosing && k == m_kind)
				look::Focus(dl, p, r, theme.S(16.f), theme.Scale());
			DrawHeldController(dl, static_cast<HeldArt>(k), ImVec2(r.Centre().x, r.y0 + theme.S(80.f)), theme.S(140.f), theme.S(118.f), can, p.textSecondary);
			static const char* const kShort[held::kKinds] = {"None", "GamePad", "Pro", "Classic", "Wii Remote", "Sideways", "+ Nunchuck"};
			fitted(bold, theme.S(22.f), ImVec2(r.Centre().x, r.y1 - theme.S(24.f)), r.W() - theme.S(16.f), Fade(p.text, can ? 1.f : 0.4f), kShort[k]);
			if (k == now) // what the player has
			{
				const ImVec2 c(r.x1 - theme.S(20.f), r.y0 + theme.S(20.f));
				dl->AddCircleFilled(c, theme.S(13.f), p.accent, 24);
				const ImVec2 tick[] = {ImVec2(c.x - theme.S(6.f), c.y), ImVec2(c.x - theme.S(1.5f), c.y + theme.S(5.f)), ImVec2(c.x + theme.S(6.f), c.y - theme.S(5.f))};
				dl->AddPolyline(tick, 3, Rgb(0xFFFFFF), ImDrawFlags_None, theme.S(3.f));
			}
		}
		kit::TextWrapped(dl, ctx.F(Weight::Regular, theme.m.fontBody), size, theme.P(kX + 60.f, 846.f), theme.S(1240.f), p.text,
						 shown >= held::Classic && shown == held::Of(*m_settings, m_focus) && m_settings->Pad(m_focus, 0) >= 4
							 ? "A real Wii Remote, with its own buttons and motion. It points at the sensor bar by the TV."
							 : held::Help(shown));
		RealRemotes remotes;
		if (shown >= held::WiiRemote && m_settings->Remotes(remotes))
			kit::Text(dl, small, smallSize, theme.P(kX + 60.f, 922.f), p.accentText,
					  std::any_of(std::begin(remotes.places), std::end(remotes.places), [](const RealRemotes::Place& r) { return r.connected; })
						  ? "A real Wii Remote is connected. " UI_SQUARE " shows the real controllers."
						  : "It can be a real Wii Remote, too: " UI_SQUARE " pairs one.");
		else if (!gamePad)
			kit::Text(dl, small, smallSize, theme.P(kX + 60.f, 922.f), p.textSecondary, "Nobody has the GamePad now. Many games need one for their menus or their second screen.");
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
			Toast(name + " exists. Press " UI_TRIANGLE " to save over it.");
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
			Toast(pressed == kTriangle ? "Press " UI_TRIANGLE " again to save over " + name + "." : "Press " UI_SQUARE " again to delete " + name + ".");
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
		const std::string title = "Player " + std::to_string(m_player + 1) + ": Profile";
		widget::PageTitle(ctx, Icon::Gamepad, title.c_str());
		const int count = static_cast<int>(m_profiles.size()) + 1;
		m_profileScroll = std::clamp(m_profileScroll, m_profileFocus - kVisible + 1, m_profileFocus);
		m_profileScroll = std::max(0, m_profileScroll);
		const std::string current = m_settings->Profile(m_player);
		ctx.PointMore(ctx.R(kListX, kFirstRow, kListX + kListW, kFirstRow + kVisible * kRowH - 10.f), m_profileScroll > 0, m_profileScroll + kVisible < count);
		for (int i = m_profileScroll; i < std::min(count, m_profileScroll + kVisible); ++i)
		{
			const float y = kFirstRow + static_cast<float>(i - m_profileScroll) * kRowH;
			const Rect r = ctx.R(kListX, y, kListX + kListW, y + kRowH - 10.f);
			widget::Row(ctx, r, i, &m_profileFocus);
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
			ctx.Point(r, &m_focus, i);
			return r;
		};
		auto right = [&](const Rect& r, const char* text, bool accent) {
			const ImVec2 ts = kit::TextSize(regular, size, text);
			kit::Text(dl, regular, size, ImVec2(r.x1 - theme.S(28.f) - ts.x, r.Centre().y - size * 0.6f), accent ? p.accentText : p.textSecondary,
					  text);
		};

		if (m_profilesOpen)
			DrawProfiles(ctx, theme);
		else if (m_gamePadOpen)
			DrawGamePad(ctx, theme);
		else if (m_remotesOpen)
			DrawRemotes(ctx, theme);
		else if (m_player < 0)
			DrawPlayers(ctx, theme);
		else if (m_buttonsOpen)
			DrawButtons(ctx, theme);
		else
		{
			char title[64];
			std::snprintf(title, sizeof(title), "Player %d: More Settings", m_player + 1);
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
			ctx.PointMore(ctx.R(kListX, kFirstRow, kListX + kListW, kFirstRow + kVisible * kRowH - 10.f), m_scroll > 0, m_scroll + kVisible < count);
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
				right(r, row.value.empty() ? "\xE2\x80\x94" : row.value.c_str(), true);
			}
			// The focused row's description, as the Settings rows have one
			const Row& row = rows[m_focus];
			const char* help = "";
			switch (row.kind)
			{
			case RowKind::Profile: help = "Saves this player's controllers and mappings under a name, and loads or deletes saved ones."; break;
			case RowKind::Type:
				help = m_settings->Type(m_player) == 4 ? "Selects the controller this player emulates. The motion, the right stick and the touch pad point the Wiimote."
													   : "Selects the controller this player emulates.";
				break;
			case RowKind::Pad: help = row.index == 0 ? "Selects the controller that plays it."
									  : "Adds a second controller to this player. Each button is mapped to a button of one of the two (Remap Buttons)."; break;
			case RowKind::Extension:
				help = row.id == 0 ? "Attaches a Wii MotionPlus to the Wiimote: its gyro comes from the controller's motion (Use motion)."
								   : "Attaches a Nunchuck to the Wiimote: C, Z and its stick.";
				break;
			case RowKind::Sideways: help = "Turns the D-pad and the motion for games that hold the Wiimote sideways."; break;
			case RowKind::Rumble: help = "Sets the strength of the controller's vibration. 0% disables it."; break;
			case RowKind::Motion: help = "When enabled, the controller's motion sensors are the Wii U controller's."; break;
			}
			kit::Text(dl, small, smallSize, theme.P(kListX, kBottomY - 6.f), p.textSecondary, help);
		}

		if (m_messageTime > 0.f && !m_message.empty())
		{
			const ImVec2 ts = kit::TextSize(body, size, m_message.c_str());
			const float w = ts.x + theme.S(90.f), h = theme.S(60.f);
			const ImVec2 c = theme.P(960.f, Buttons() ? 958.f : kBottomY - 60.f);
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
		if (m_askRadio)
			return; // the question has its own buttons
		if (m_gamePadOpen)
		{
			RealGamePad pad;
			(void)m_settings->GamePad(pad);
			if (!pad.sandboxed)
				hint(Glyph::Cross, Busy(pad) ? "Stop" : pad.paired ? "Pair Again" : "Pair");
			if (pad.paired && !Busy(pad))
				hint(Glyph::Square, "Forget");
			hint(Glyph::L1, "Wii Remotes");
			hint(Glyph::Circle, "Back");
			return;
		}
		hint(Glyph::DPad, "Navigate");
		if (m_remotesOpen)
		{
			RealRemotes remotes;
			(void)m_settings->Remotes(remotes);
			if (m_remoteFocus < 2)
				hint(Glyph::Cross, m_remoteFocus == 1 ? "Change" : Searching(remotes) ? "Stop" : "Pair");
			else if (!remotes.bar) // a DolphinBar remembers its Remotes itself
				hint(Glyph::Square, "Forget");
			if (RealGamePad pad; m_settings->GamePad(pad))
				hint(Glyph::R1, "Wii U GamePad");
			hint(Glyph::Circle, "Back");
			return;
		}
		if (m_player < 0)
		{
			hint(Glyph::Cross, m_choosing ? "Choose" : "Change");
			if (!m_choosing)
			{
				hint(Glyph::Triangle, "Remap Buttons");
				hint(Glyph::Options, "More Settings");
				if (RealRemotes remotes; m_settings->Remotes(remotes))
					hint(Glyph::Square, "Real Controllers");
			}
			hint(Glyph::Circle, "Back");
			return;
		}
		if (m_buttonsOpen)
		{
			hint(Glyph::Cross, m_cell == Cell::Kind::Defaults ? "Set" : "Change");
			if (m_cell == Cell::Kind::Mapping)
				hint(Glyph::Square, "Clear");
		}
		else
			hint(Glyph::Cross, m_focus == 0 ? "Open" : "Change"); // the first row: Profile
		hint(Glyph::Circle, "Back");
	}
}
