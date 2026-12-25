// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a game's own settings on the console (ui/GameSettings.h): Cemu's game profile and the game's
// own values of Settings, for the launcher's Game Settings page, the In-Game Menu's and the game's start.
#pragma once

#include "ui/GameSettings.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class GameProfile;

namespace ps5::frontend
{
	class GameSettingsServices final : public ps5::ui::IGameSettings
	{
	public:
		GameSettingsServices();
		~GameSettingsServices() override;

		void Open(uint64_t titleId) override;
		void Rows(std::vector<ps5::ui::GameSettingRow>& rows) override;
		void Change(int key, int dir) override;
		void PutBack(int key) override;
		bool HasGlobal(int key) override;
		bool AnyOwn() override;
		void ResetAll() override;
		bool Save() override;
		void EditControllers(bool on) override;

		// The game this belongs to runs: what AtOnce names applies at once (the rest when it starts
		// again), and there is no Input settings row.
		void SetRunning(bool running) { m_running = running; }
		// Whether a change waits for the game's next start.
		bool RestartPending();
		static bool AtOnce(int key);

		const ps5::ui::GameOwnSettings& Own() const { return m_own; }
		// A value of the game's own changed from another page (the In-Game Menu's Audio): kept with Save.
		void SetOwn(ps5::ui::SettingId id, int choice);
		// What is the game's own, for the boot log; "" for nothing.
		std::string Describe();

		// While the game runs: the value in use of a row that needs no start of the game.
		void ApplyAtOnce(int key);

	private:
		std::string Signature(); // the values that need a start of the game

		uint64_t m_titleId = 0;
		bool m_running = false, m_changed = false;
		ps5::ui::GameOwnSettings m_own;
		std::unique_ptr<GameProfile> m_profile, m_shipped; // the game's, and the one Cemu ships for it
		bool m_hasUpdate = false;
		std::string m_started; // Signature() when the game was opened
	};
}
