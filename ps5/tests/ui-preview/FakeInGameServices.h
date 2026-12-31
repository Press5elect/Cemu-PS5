// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a made-up IInGameServices for the PC preview: the In-Game Menu's facts and pages with
// invented values (the graphic packs of FakeGraphicPacks, a game profile, the overlay, the volumes, two
// controllers), changed as the console's are, so every page can be pictured and checked without Cemu.
// This is a test tool, not part of the title.
#pragma once

#include "FakeGameSettings.h"
#include "FakeGraphicPacks.h"
#include "FakePhonePad.h"

#include "ui/Controllers.h"
#include "ui/InGameMenu.h"

#include <algorithm>
#include <cstdio>
#include <string>
#include <vector>

namespace ps5::preview
{
	class FakeInGameServices final : public ps5::ui::IInGameServices
	{
	public:
		FakeInGameServices() { packs.running = true; }

		void Facts(std::vector<ps5::ui::MenuRow>& facts) override
		{
			facts.push_back(Row(K::Info, "Screen on the TV", "TV's screen"));
			facts.push_back(Row(K::Info, "Rendered at", "2560x1440 (game: 1280x720)", true));
			facts.push_back(Row(K::Info, "Frame rate", "59.9 FPS (paced to 120)", true));
			facts.push_back(Row(K::Info, "Community Patches", "3 active"));
			facts.push_back(Row(K::Info, "CPU", "Multi-core recompiler"));
			facts.push_back(Row(K::Info, "Title ID", "00050000-1FFFF001"));
		}
		double PlayedSeconds() override { return 47 * 60 + 12; }
		std::string Detail(const char* id) override
		{
			const std::string which = id;
			if (which == "packs")
				return "3 active";
			if (which == "states")
				return "3 saved";
			if (which == "overlay")
				return kPositions[position];
			if (which == "layout")
				{
					const std::string value = ps5::ui::ValueName(screen, Id::ScreenLayout);
					return value.substr(0, value.find(" (recommended)"));
				}
			if (which == "audio")
				return "TV " + std::to_string(tv) + "%  \xc2\xb7  Gamepad " + std::to_string(pad) + "%";
			if (which == "phone")
				return phone.on ? "Enabled" : "Disabled";
			if (which == "restart")
				return RestartPending() ? "A change waits for it" : "";
			return "";
		}
		// frontend/GameSettingsServices.cpp's AtOnce, by the rows' names
		static bool AtOnce(const ps5::ui::GameSettingRow& row)
		{
			for (const char* label : {"Load shared libraries", "Launch with gamepad view", "Use Update", "Mode", "Shader multiplication accuracy"})
				if (row.label == label)
					return false;
			return row.key != static_cast<int>(Id::TvChannels);
		}
		bool RestartPending() override { return packs.RestartPending() || profileChanged; }
		void Rows(ps5::ui::MenuPage page, std::vector<ps5::ui::MenuRow>& rows) override
		{
			using ps5::ui::MenuPage;
			switch (page)
			{
			case MenuPage::GraphicPacks:
				m_packs = packs.PacksFor(0);
				m_packRows = ps5::ui::MakePackRows(m_packs, false);
				for (const auto& r : m_packRows)
				{
					auto row = Row(r.kind == ps5::ui::PackRow::Kind::Folder ? K::Heading : r.kind == ps5::ui::PackRow::Kind::Pack ? K::Toggle : K::Choice,
								   r.label, r.value, r.kind == ps5::ui::PackRow::Kind::Pack && r.value == "On");
					row.indent = r.kind == ps5::ui::PackRow::Kind::Preset;
					rows.push_back(row);
				}
				break;
			case MenuPage::GameSettings:
				m_gameRows.clear();
				game.running = true;
				game.Rows(m_gameRows);
				for (const auto& r : m_gameRows)
				{
					using From = ps5::ui::GameSettingRow;
					auto row = Row(r.kind == From::Kind::Heading ? K::Heading : r.kind == From::Kind::Toggle ? K::Toggle : K::Choice, r.label,
								   r.kind == From::Kind::Heading ? "" : ps5::ui::GameRowValue(r), r.from == From::From::Own);
					row.own = r.from == From::From::Own;
					rows.push_back(row);
				}
				break;
			case MenuPage::ScreenLayout:
				for (const Id id : kScreenRows)
					if (ps5::ui::SettingApplies(screen, id))
						rows.push_back(Row(K::Choice, ps5::ui::Info(id).label, ps5::ui::ValueName(screen, id)));
				break;
			case MenuPage::Phone:
				rows.push_back(Row(K::Toggle, ps5::ui::kPhonePadLabel, phone.on ? "Enabled" : "Disabled", phone.on));
				if (phone.on)
				{
					rows.push_back(Row(K::Action, ps5::ui::kPhonePadNewKey, ""));
					rows.push_back(Row(K::Info, "Status", phone.Info().status));
				}
				break;
			case MenuPage::Overlay:
				rows.push_back(Row(K::Choice, "Position", kPositions[position]));
				rows.push_back(Row(K::Choice, "Scale", std::to_string(scale) + "%"));
				rows.push_back(Row(K::Toggle, "FPS", fps ? "Enabled" : "Disabled"));
				rows.push_back(Row(K::Toggle, "Draw calls per frame", "Disabled"));
				rows.push_back(Row(K::Toggle, "RAM usage", "Disabled"));
				rows.push_back(Row(K::Toggle, "VRAM usage", "Enabled"));
				break;
			case MenuPage::Audio:
				rows.push_back(Row(K::Heading, "TV"));
				rows.push_back(Row(K::Choice, "Volume", std::to_string(tv) + "%"));
				rows.push_back(Row(K::Heading, "Gamepad"));
				rows.push_back(Row(K::Choice, "Volume", std::to_string(pad) + "%"));
				break;
			case MenuPage::Controls:
				rows.push_back(Row(K::Heading, "Player 1"));
				rows.push_back(Row(K::Choice, "Controller", ps5::ui::held::Name(held[0])));
				rows.push_back(Row(K::Choice, "Rumble", std::to_string(rumble) + "%"));
				rows.push_back(Row(K::Toggle, "Use motion", "Enabled"));
				rows.push_back(Row(K::Heading, "Player 2"));
				rows.push_back(Row(K::Choice, "Controller", ps5::ui::held::Name(held[1])));
				rows.push_back(Row(K::Choice, "Rumble", "100%"));
				rows.push_back(Row(K::Toggle, "Use motion", "Enabled"));
				rows.push_back(Row(K::Heading, "Player 3"));
				rows.push_back(Row(K::Choice, "Controller", ps5::ui::held::Name(held[2])));
				rows.push_back(Row(K::Heading, "Player 4"));
				rows.push_back(Row(K::Choice, "Controller", ps5::ui::held::Name(held[3])));
				break;
			case MenuPage::NfcTags:
				if (nfcFolder.empty())
					for (const char* name : {"Animals", "Racers"})
						rows.push_back(Row(K::Action, name, "Folder"));
				for (const char* name : {"Blue Bird", "Green Turtle", "Red Fox"})
					rows.push_back(Row(K::Action, name, ""));
				break;
			case MenuPage::SaveStates:
			case MenuPage::None: break;
			}
		}
		// the NFC page: two folders with the same three files
		std::string nfcFolder, nfcTag;
		int nfcFocus = -1;
		bool nfcTouch = false;
		int TakeFocus() override { return std::exchange(nfcFocus, -1); }
		bool TakeTouch() override { return std::exchange(nfcTouch, false); }
		bool Back(ps5::ui::MenuPage page) override
		{
			if (page != ps5::ui::MenuPage::NfcTags || nfcFolder.empty())
				return false;
			nfcFocus = nfcFolder == "Racers";
			nfcFolder.clear();
			return true;
		}
		bool statesReading = false;
		bool StatesReading() override { return statesReading; }
		std::string Help(ps5::ui::MenuPage page, int row) override
		{
			if (page == ps5::ui::MenuPage::GraphicPacks && row >= 0 && row < static_cast<int>(m_packRows.size()))
				return ps5::ui::PackRowHelp(m_packs, m_packRows[static_cast<size_t>(row)], true);
			if (page == ps5::ui::MenuPage::Controls && row == 1)
				return ps5::ui::held::Help(held[0]);
			if (page == ps5::ui::MenuPage::Phone)
				return row == 0 && phone.Info().link.empty() ? ps5::ui::kPhonePadHelp : ps5::ui::kPhonePadScan;
			if (page == ps5::ui::MenuPage::ScreenLayout)
				return ps5::ui::Info(kScreenRows[row]).description;
			if (page == ps5::ui::MenuPage::Overlay && row == 0)
				return "Controls the overlay which displays technical information while playing";
			if (page == ps5::ui::MenuPage::GameSettings)
			{
				const auto& r = m_gameRows[static_cast<size_t>(row)];
				return r.help + (r.help.ends_with('.') ? " " : ". ") + (AtOnce(r) ? "It is used at once." : ps5::ui::kPackRestartRequired);
			}
			if (page == ps5::ui::MenuPage::NfcTags)
				return row < 2 && nfcFolder.empty() ? "Opens the folder." : "Choose it when the game asks for a figure: the menu closes, and the figure is held to the GamePad for a moment. A game may save to its file.";
			if (page == ps5::ui::MenuPage::Audio)
				return "Sets the volume of the TV's sound. The change is heard when the game resumes.";
			return "";
		}
		std::string Change(ps5::ui::MenuPage page, int row, int dir) override
		{
			++changes;
			const int step = dir < 0 ? -1 : 1;
			switch (page)
			{
			case ps5::ui::MenuPage::GraphicPacks:
			{
				if (row < 0 || row >= static_cast<int>(m_packRows.size()))
					return "";
				const auto& r = m_packRows[static_cast<size_t>(row)];
				const auto& p = m_packs[static_cast<size_t>(r.pack)];
				bool now = true;
				if (r.kind == ps5::ui::PackRow::Kind::Pack)
					now = packs.SetEnabled(p.id, !p.enabled);
				else if (r.kind == ps5::ui::PackRow::Kind::Preset)
				{
					const auto& box = p.presets[static_cast<size_t>(r.box)];
					const int n = static_cast<int>(box.presets.size());
					now = packs.SetPreset(p.id, box.category, box.presets[static_cast<size_t>((box.active + step + n) % n)]);
				}
				return now ? "" : ps5::ui::kPackRestartRequired;
			}
			case ps5::ui::MenuPage::GameSettings:
			{
				const bool now = AtOnce(m_gameRows[static_cast<size_t>(row)]);
				game.Change(m_gameRows[static_cast<size_t>(row)].key, dir);
				profileChanged = profileChanged || !now;
				return now ? "" : ps5::ui::kPackRestartRequired;
			}
			case ps5::ui::MenuPage::ScreenLayout:
				screen.Set(kScreenRows[row], ps5::ui::NextChoice(kScreenRows[row], screen.Get(kScreenRows[row]), dir));
				return "";
			case ps5::ui::MenuPage::Phone:
				if (row == 0)
					phone.SetOn(!phone.on);
				if (row != 1)
					return "";
				phone.NewKey();
				return ps5::ui::kPhonePadNewKeyMade;
			case ps5::ui::MenuPage::Overlay:
				if (row == 0)
					position = (position + step + 7) % 7;
				if (row == 1)
					scale = std::clamp(scale + step * 25, 50, 300);
				if (row == 2)
					fps = !fps;
				return "";
			case ps5::ui::MenuPage::Audio:
				if (row == 1)
					tv = std::clamp(tv + step * 5, 0, 100);
				if (row == 3)
					pad = std::clamp(pad + step * 5, 0, 100);
				return "";
			case ps5::ui::MenuPage::Controls:
				if (row == 1)
					held[0] = (held[0] + step + ps5::ui::held::kKinds) % ps5::ui::held::kKinds;
				if (row == 2)
					rumble = std::clamp(rumble + step * 10, 0, 100);
				return "";
			case ps5::ui::MenuPage::NfcTags:
				if (nfcFolder.empty() && row < 2)
				{
					nfcFolder = row ? "Racers" : "Animals";
					nfcFocus = 0;
				}
				else
				{
					nfcTag = nfcFolder + "/" + std::to_string(nfcFolder.empty() ? row - 2 : row);
					nfcTouch = true;
				}
				return "";
			case ps5::ui::MenuPage::SaveStates:
			case ps5::ui::MenuPage::None: break;
			}
			return "";
		}
		std::string PutBack(ps5::ui::MenuPage, int row) override
		{
			game.PutBack(m_gameRows[static_cast<size_t>(row)].key);
			return "";
		}
		std::string PutBackLabel(ps5::ui::MenuPage, int row) override
		{
			const auto& r = m_gameRows[static_cast<size_t>(row)];
			return ps5::ui::GameRowPutBack(r, game.HasGlobal(r.key));
		}
		bool AnyOwn(ps5::ui::MenuPage page) override { return page == ps5::ui::MenuPage::GameSettings && game.AnyOwn(); }
		std::string Code(ps5::ui::MenuPage page) override { return page == ps5::ui::MenuPage::Phone ? phone.Info().link : ""; }
		void ResetPage(ps5::ui::MenuPage) override { game.ResetAll(); }
		void Leave(ps5::ui::MenuPage) override { ++leaves; }
		const std::vector<ps5::ui::StateSlot>& States() override { return states; }
		void StartState(ps5::ui::StateAction action, int slot) override
		{
			stateAction = action;
			stateSlot = slot;
			++stateStarts;
		}
		std::string StatesSpace() override { return "412.0 MB"; }
		bool StateDone(std::string& says, ps5::ui::StateEnd& end) override
		{
			if (!stateOver)
				return false;
			stateOver = false;
			const bool loaded = stateAction == ps5::ui::StateAction::Load;
			end = !loaded ? ps5::ui::StateEnd::Stays : states[static_cast<size_t>(stateSlot)].restarts ? ps5::ui::StateEnd::StartAgain : ps5::ui::StateEnd::Loaded;
			if (stateAction == ps5::ui::StateAction::Save)
				states[static_cast<size_t>(stateSlot)] = states[0];
			if (stateAction == ps5::ui::StateAction::Delete)
				states[static_cast<size_t>(stateSlot)] = {};
			says = "Slot " + std::to_string(stateSlot + 1) + (loaded ? " loaded." : stateAction == ps5::ui::StateAction::Save ? " saved." : " deleted.");
			return true;
		}
		std::string Layout() override { return layout; }
		void SetLayout(const std::string& line) override { layout = line; }

		FakePhonePad phone;

		ps5::ui::UiSettings screen;
		FakeGraphicPacks packs;
		FakeGameSettings game;
		bool fps = true, profileChanged = false;
		int position = 1, scale = 100, tv = 50, pad = 50, rumble = 70;
		int held[4] = {ps5::ui::held::GamePad, ps5::ui::held::WiiRemoteNunchuck, ps5::ui::held::None, ps5::ui::held::None};
		int changes = 0, leaves = 0;
		std::string layout;
		std::vector<ps5::ui::StateSlot> states = std::vector<ps5::ui::StateSlot>(ps5::ui::kStateSlots);
		ps5::ui::StateAction stateAction{};
		int stateSlot = -1, stateStarts = 0;
		bool stateOver = false;

	private:
		using K = ps5::ui::MenuRow::Kind;
		using Id = ps5::ui::SettingId;
		static constexpr Id kScreenRows[] = {Id::ScreenLayout, Id::SecondScreenPosition, Id::SecondScreenSize};
		static constexpr const char* kPositions[] = {"Disabled", "Top left", "Top center", "Top right", "Bottom left", "Bottom center", "Bottom right"};
		static ps5::ui::MenuRow Row(K kind, const std::string& label, const std::string& value = {}, bool accent = false)
		{
			ps5::ui::MenuRow row;
			row.kind = kind;
			row.accent = accent;
			std::snprintf(row.label, sizeof(row.label), "%s", label.c_str());
			std::snprintf(row.value, sizeof(row.value), "%s", value.c_str());
			return row;
		}
		std::vector<ps5::ui::PackInfo> m_packs;
		std::vector<ps5::ui::PackRow> m_packRows;
		std::vector<ps5::ui::GameSettingRow> m_gameRows;
	};
}
