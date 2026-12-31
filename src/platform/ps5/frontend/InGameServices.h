// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - what the In-Game Menu (ui/InGameMenu.h) shows of the running game and changes in it, with
// Cemu's own state: the graphic packs (GraphicPack2, through GraphicPackServices), the game profile
// (GameProfile, saved as Cemu's game profile window saves it), the overlay and the volumes (CemuConfig,
// applied at once as Cemu's settings window applies them), the controllers' rumble and motion
// (Cemu's controllers, through ControllerSettings), and More's layout (the launcher's config).
//
// Runs on the main thread, while the game is paused under the menu. Boot-log lines start with "menu:".
#pragma once

#include "frontend/GameSettingsServices.h"
#include "frontend/InputSetup.h"
#include "frontend/NfcTags.h"
#include "frontend/StateSlots.h"
#include "ui/GraphicPacks.h"
#include "ui/InGameMenu.h"

#include <cstdint>
#include <string>
#include <vector>

namespace ps5::frontend
{
	// What the game session measured, for the NOW panel.
	struct InGameFacts
	{
		double playedSeconds = 0.0;
		double frameRate = 0.0;	   // TV pictures a second, before the pause
		uint32_t nativeSize = 0;   // the TV picture's size as the game made it (width << 16 | height)
		uint32_t renderSize = 0;   // and as it is rendered
		bool gamepadScreen = false;
		bool bothScreens = false;  // Screen Layout shows both, and both have a picture
		double pacing = 59.94;	   // the guest pacing (119.88 with a 60 FPS pack)
	};

	class InGameServices final : public ps5::ui::IInGameServices
	{
	public:
		InGameServices(uint64_t titleId, StateSlots::TakePicture picture);
		~InGameServices() override;

		void SetFacts(const InGameFacts& facts) { m_facts = facts; }
		// A change waits for a restart (the packs' or the profile's).
		bool RestartPending() override;

		void Facts(std::vector<ps5::ui::MenuRow>& facts) override;
		double PlayedSeconds() override { return m_facts.playedSeconds; }
		std::string Detail(const char* id) override;
		void Rows(ps5::ui::MenuPage page, std::vector<ps5::ui::MenuRow>& rows) override;
		std::string Help(ps5::ui::MenuPage page, int row) override;
		std::string Change(ps5::ui::MenuPage page, int row, int dir) override;
		std::string PutBack(ps5::ui::MenuPage page, int row) override;
		std::string PutBackLabel(ps5::ui::MenuPage page, int row) override;
		bool AnyOwn(ps5::ui::MenuPage page) override;
		std::string Code(ps5::ui::MenuPage page) override;
		void ResetPage(ps5::ui::MenuPage page) override;
		void Leave(ps5::ui::MenuPage page) override;
		const std::vector<ps5::ui::StateSlot>& States() override { return m_states.Slots(); }
		void StartState(ps5::ui::StateAction action, int slot) override { m_states.Start(action, slot); }
		bool StateDone(std::string& says, ps5::ui::StateEnd& end) override { return m_states.Done(says, end); }
		std::string StatesSpace() override { return m_states.Space(); }
		bool StatesReading() override { return m_states.Reading(); }
		void WaitForState() { m_states.Wait(); }
		int TakeFocus() override { return m_tags.TakeFocus(); }
		bool TakeTouch() override { return m_tags.TakeTouch(); }
		bool Back(ps5::ui::MenuPage page) override { return page == ps5::ui::MenuPage::NfcTags && m_tags.Up(); }
		std::string TouchTag() { return m_tags.Touch(); }
		std::string Layout() override;
		void SetLayout(const std::string& line) override;

	private:
		uint64_t m_titleId = 0;
		StateSlots m_states;
		NfcTags m_tags;
		InGameFacts m_facts;
		void ChangeSetting(ps5::ui::SettingId id, int step);
		const ps5::ui::GameSettingRow* GameRow(int row) const;
		GameSettingsServices m_game; // the game's own settings
		std::vector<ps5::ui::GameSettingRow> m_gameRows;
		bool m_configChanged = false;
		bool m_controllersChanged[ps5::ui::IControllerSettings::kPlayers] = {};
		ControllerSettings m_controllers;
		// the page's rows as last built: what a row index means
		std::vector<int> m_rowKeys;
		std::vector<ps5::ui::PackInfo> m_packs;
		std::vector<ps5::ui::PackRow> m_packRows;
	};
}
