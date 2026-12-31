// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a stand-in for Cemu's controllers in the PC preview (ui/Controllers.h): made-up players and
// mappings in Cemu's words, and a capture that takes the next scripted button.
#pragma once

#include "ui/Controllers.h"

#include <map>
#include <string>
#include <utility>
#include <vector>

namespace ps5::preview
{
	class FakeControllerSettings final : public ps5::ui::IControllerSettings
	{
	public:
		struct Player
		{
			int type = 0;
			int pads[kPads] = {-1, -1};
			int rumble[kPads] = {0, 0};
			bool motion[kPads] = {false, false};
			std::vector<ps5::ui::MappingRow> rows;
			bool extensions[kExtensions] = {false, false}; // a Wiimote's MotionPlus and Nunchuck
			bool sideways = true;
		};
		Player players[kPlayers];
		std::string captureButton = "Circle"; // what the next capture maps
		int captureAfter = 3;                 // polls before the button comes
		int saves = 0, captures = 0, clears = 0, defaults = 0;

		FakeControllerSettings()
		{
			players[0] = {1, {0, -1}, {0, 0}, {false, false}, DefaultRows(1)};
			players[1] = {2, {1, -1}, {50, 0}, {false, false}, DefaultRows(2)};
		}

		static std::vector<ps5::ui::MappingRow> DefaultRows(int type, bool pointed = false, bool nunchuck = false)
		{
			if (type == 4)
			{
				// WiimoteInputPanel's rows and the PS5Pad default's names (input/emulated/WiimoteController.cpp)
				std::vector<ps5::ui::MappingRow> w = {
					{"", "A", "Circle", 1}, {"", "B", "Y-Trigger+", 2}, {"", "1", "Square", 3}, {"", "2", "Cross", 4},
					{"", "+", "Touch Pad Right", 7}, {"", "-", "Touch Pad Left", 8}, {"", "home", "", 17},
				};
				if (pointed)
					w.insert(w.end(), {{"D-pad", "up", "Up", 9}, {"D-pad", "down", "Down", 10}, {"D-pad", "left", "Left", 11}, {"D-pad", "right", "Right", 12}});
				if (nunchuck)
					w.insert(w.end(), {{"Nunchuck", "C", "L1", 6}, {"Nunchuck", "Z", "X-Trigger+", 5}, {"Nunchuck", "up", "Y-Axis-", 13},
									   {"Nunchuck", "down", "Y-Axis+", 14}, {"Nunchuck", "left", "X-Axis-", 15}, {"Nunchuck", "right", "X-Axis+", 16}});
				if (!pointed)
					w.insert(w.end(), {{"D-pad", "up", "Left", 9}, {"D-pad", "down", "Right", 10}, {"D-pad", "left", "Down", 11}, {"D-pad", "right", "Up", 12}});
				return w;
			}
			// Cemu's panel rows and the default mapping's names (input/emulated/VPADController.cpp, PS5Pad)
			std::vector<ps5::ui::MappingRow> r = {
				{"", "A", "Circle", 0}, {"", "B", "Cross", 1}, {"", "X", "Triangle", 2}, {"", "Y", "Square", 3},
				{"", "L", "L1", 4}, {"", "R", "R1", 5}, {"", "ZL", "X-Trigger+", 6}, {"", "ZR", "Y-Trigger+", 7},
				{"", "+", "Touch Pad Right", 8}, {"", "-", "Touch Pad Left", 9},
				{"Left Axis", "click", "L3", 14}, {"Left Axis", "up", "Y-Axis-", 16}, {"Left Axis", "down", "Y-Axis+", 17},
				{"Left Axis", "left", "X-Axis-", 18}, {"Left Axis", "right", "X-Axis+", 19},
				{"Right Axis", "click", "R3", 15}, {"Right Axis", "up", "Y-Rotation-", 20}, {"Right Axis", "down", "Y-Rotation+", 21},
				{"Right Axis", "left", "X-Rotation-", 22}, {"Right Axis", "right", "X-Rotation+", 23},
				{"D-pad", "up", "Up", 10}, {"D-pad", "down", "Down", 11}, {"D-pad", "left", "Left", 12}, {"D-pad", "right", "Right", 13},
			};
			if (type == 1)
			{
				r.push_back({"", "blow mic", "", 24});
				r.push_back({"", "show screen", "", 25});
			}
			r.push_back({"", "home", "", 26});
			return r;
		}

		int Type(int player) override { return players[player].type; }
		uint64_t ownTitle = 0; // the game with its own controllers, player 1's of ownType
		int ownType = 0;
		int GameType(uint64_t titleId) override { return titleId && titleId == ownTitle ? ownType : -1; }
		void SetType(int player, int type) override
		{
			players[player].type = type;
			players[player].extensions[0] = players[player].extensions[1] = false;
			players[player].sideways = true;
			players[player].rows = DefaultRows(type);
			if (type != 0 && players[player].pads[0] < 0)
				players[player].pads[0] = player;
		}
		const char* TypeName(int type) override
		{
			static const char* const names[] = {"Disabled", "Wii U GamePad", "Wii U Pro Controller", "Wii U Classic Controller", "Wiimote"};
			return names[type < 0 || type >= kTypes ? 0 : type];
		}
		bool TypeAvailable(int player, int type) override
		{
			if (type != 1)
				return type >= 0 && type < kTypes;
			int gamepads = 0;
			for (const Player& p : players)
				gamepads += p.type == 1;
			return gamepads < 2 || players[player].type == 1;
		}
		bool Extension(int player, int extension) override { return players[player].type == 4 && players[player].extensions[extension]; }
		void SetExtension(int player, int extension, bool on) override
		{
			players[player].extensions[extension] = on;
			if (extension == 1)
				players[player].rows = DefaultRows(4, on || !players[player].sideways, on);
		}
		bool Sideways(int player) override { return players[player].type == 4 && players[player].sideways && !players[player].extensions[1]; }
		void SetSideways(int player, bool on) override
		{
			players[player].sideways = on;
			players[player].rows = DefaultRows(4, !Sideways(player), players[player].extensions[1]);
		}
		int PadCount() override { return 8; }
		std::string PadName(int pad) override { return pad >= 4 ? "Real Wii Remote " + std::to_string(pad - 3) : "DualSense " + std::to_string(pad + 1); }
		bool PadConnected(int pad) override { return pad < 2 || (pad >= 4 && real.places[pad - 4].connected); }
		bool PadOffered(int player, int pad) override { return pad < 4 || (PadConnected(pad) && players[player].type >= 3); }
		ps5::ui::RealRemotes real; // the real Wii Remotes' page
		int pairs = 0, forgets = 0;
		ps5::ui::RealGamePad gamePad;
		int gamePadForgets = 0;
		bool GamePad(ps5::ui::RealGamePad& view) override
		{
			view = gamePad;
			return true;
		}
		void PairGamePad(bool on) override
		{
			gamePad.state = on ? ps5::ui::RealGamePad::State::Pairing : ps5::ui::RealGamePad::State::Idle;
			gamePad.symbols = {0, 2, 1, 3};
			gamePad.secondsLeft = 112;
		}
		void ForgetGamePad() override
		{
			gamePad = {};
			++gamePadForgets;
		}
		bool Remotes(ps5::ui::RealRemotes& remotes) override
		{
			remotes = real;
			return true;
		}
		void PairRemote(bool on) override
		{
			pairs += on;
			real.result = on ? ps5::ui::RealRemotes::Result::Searching : real.result == ps5::ui::RealRemotes::Result::Searching ? ps5::ui::RealRemotes::Result::None : real.result;
			real.secondsLeft = on ? 47 : 0;
		}
		void ForgetRemote(int place) override
		{
			real.places[place] = {};
			++forgets;
		}
		void SetConsoleRadio(bool on) override { real.consoleRadio = on; }
		int Pad(int player, int index) override { return players[player].pads[index]; }
		void SetPad(int player, int index, int pad) override
		{
			auto& p = players[player];
			p.pads[index] = pad;
			if (p.pads[0] < 0)
				std::swap(p.pads[0], p.pads[1]);
			if (p.pads[1] < 0)
				for (auto& row : p.rows)
					row.controller = 0;
		}
		int captureFrom = 0; // whose button the next capture is: the first or the second controller's
		std::vector<ps5::ui::MappingRow> Rows(int player) override { return players[player].rows; }
		void BeginCapture(int player, uint64_t id) override
		{
			m_player = player;
			m_id = id;
			m_polls = 0;
		}
		ps5::ui::CaptureState PollCapture(float) override
		{
			if (++m_polls < captureAfter)
				return ps5::ui::CaptureState::Waiting;
			for (auto& row : players[m_player].rows)
				if (row.id == m_id)
				{
					row.value = captureButton;
					row.controller = captureFrom;
				}
			++captures;
			return ps5::ui::CaptureState::Mapped;
		}
		void Clear(int player, uint64_t id) override
		{
			for (auto& row : players[player].rows)
				if (row.id == id)
					row.value.clear();
			++clears;
		}
		void DefaultMapping(int player) override
		{
			players[player].rows = DefaultRows(players[player].type, !Sideways(player), players[player].extensions[1]);
			++defaults;
		}
		ps5::ui::MappingRow* StickRow(int player, int stick, const char* way)
		{
			for (auto& row : players[player].rows)
				if (row.label == way && row.group == (players[player].type == 4 ? "Nunchuck" : stick == 0 ? "Left Axis" : "Right Axis"))
					return &row;
			return nullptr;
		}
		int Inverted(int player, int stick, int axis) override
		{
			const auto* row = StickRow(player, stick, axis == 0 ? "up" : "left");
			return !row || (players[player].type == 4 && stick == 1) || row->value.empty() ? -1 : row->value.back() == '+';
		}
		void Invert(int player, int stick, int axis) override
		{
			auto *a = StickRow(player, stick, axis == 0 ? "up" : "left"), *b = StickRow(player, stick, axis == 0 ? "down" : "right");
			std::swap(a->value, b->value);
			std::swap(a->controller, b->controller);
		}
		int Rumble(int player, int index) override { return players[player].rumble[index]; }
		void SetRumble(int player, int index, int percent) override { players[player].rumble[index] = percent; }
		bool Motion(int player, int index) override { return players[player].motion[index]; }
		void SetMotion(int player, int index, bool on) override { players[player].motion[index] = on; }

		std::map<std::string, Player> profiles{{"One pad", {1, {0, -1}, {0, 0}, {false, false}, DefaultRows(1)}},
											   {"Pro Controller", {2, {1, -1}, {50, 0}, {false, false}, DefaultRows(2)}}};
		std::string used[kPlayers];
		int profileLoads = 0, profileSaves = 0, profileDeletes = 0;
		std::vector<std::string> Profiles() override
		{
			std::vector<std::string> names;
			for (const auto& [name, player] : profiles)
				names.push_back(name);
			return names;
		}
		std::string Profile(int player) override { return used[player]; }
		bool LoadProfile(int player, const std::string& name, std::string&) override
		{
			players[player] = profiles[name];
			used[player] = name;
			++profileLoads;
			return true;
		}
		bool SaveProfile(int player, const std::string& name, std::string& error) override
		{
			if (name.empty())
			{
				error = "invalid profile name";
				return false;
			}
			profiles[name] = players[player];
			used[player] = name;
			++profileSaves;
			return true;
		}
		bool DeleteProfile(const std::string& name, std::string&) override
		{
			profiles.erase(name);
			++profileDeletes;
			return true;
		}
		bool FromGameProfile(int) override { return false; }
		bool Save(int, std::string&) override
		{
			++saves;
			return true;
		}

	private:
		int m_player = 0;
		uint64_t m_id = 0;
		int m_polls = 0;
	};
}
