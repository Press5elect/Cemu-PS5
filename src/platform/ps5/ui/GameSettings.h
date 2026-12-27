// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a game's own settings: the page (the launcher's, and its rows in the In-Game Menu) and the
// values a game keeps for itself.
//
// As OGBox and Crux2 have them: a game keeps only the values set for it; everything else follows Settings,
// also when Settings changes later. Two files keep them, in Cemu's config folder:
//   gameProfiles/<title id>.ini   what Cemu keeps for a game (its game profile: CPU mode, thread quantum,
//                                 shader multiplication, the shared libraries, the gamepad view)
//   gameSettings/<title id>.ini   the values of Settings a game has its own of (GameOwnSettings), under the
//                                 section and key they have in settings.xml; no file when there are none
// The display's rows are not among them: the video output is opened once, when Cemu starts.
#pragma once

#include "ui/Icons.h"
#include "ui/Controllers.h"
#include "ui/Input.h"
#include "ui/Settings.h"

#include <cstdint>
#include <string>
#include <vector>

namespace ps5::ui
{
	struct Ctx;
	class Theme;
	class Fonts;

	// The values of Settings a game has of its own.
	class GameOwnSettings
	{
	public:
		// Those a game can have, in the page's order.
		static const std::vector<SettingId>& Allowed();
		static bool IsAllowed(SettingId id);

		bool Has(SettingId id) const { return m_choice[static_cast<int>(id)] >= 0; }
		int Get(SettingId id) const { return m_choice[static_cast<int>(id)]; } // -1: it follows Settings
		void Set(SettingId id, int choice);										 // out-of-range values are ignored
		void Clear(SettingId id) { m_choice[static_cast<int>(id)] = -1; }
		void ClearAll();
		bool Any() const;
		bool ownControllers = false; // the game's own controller settings are used
		int useUpdate = -1;			 // whether it starts with its installed update; -1: UpdateWorks

		// Settings with the game's own values in them.
		UiSettings Over(const UiSettings& global) const;

		void Parse(const std::string& text);
		std::string Text() const; // "" when there is nothing of its own
		// The file: Load gives none of its own when there is no file; Save removes it when there are none.
		void Load(const std::string& path);
		bool Save(const std::string& path) const;

		bool operator==(const GameOwnSettings& o) const { return Text() == o.Text(); }

	private:
		struct Choices
		{
			int v[kSettingCount];
			Choices() { for (int& i : v) i = -1; }
			int& operator[](int i) { return v[i]; }
			int operator[](int i) const { return v[i]; }
		} m_choice;
	};

	// False for a game whose update stops it in Cemu, on every machine: it starts without it unless its
	// settings say otherwise.
	bool UpdateWorks(uint64_t titleId);
	inline bool UsesUpdate(const GameOwnSettings& own, uint64_t titleId) { return own.useUpdate < 0 ? UpdateWorks(titleId) : own.useUpdate != 0; }

	struct GameSettingRow
	{
		enum class Kind : uint8_t { Heading, Choice, Toggle, Open } kind = Kind::Choice;
		enum class From : uint8_t
		{
			Global,	 // it follows Settings
			Default, // Settings has no such row: Cemu's default for the game
			Own,	 // the game's own value
		} from = From::Default;
		int key = 0;
		std::string label, value, help;
		bool enabled = true;
	};
	inline bool GameRowFocusable(const GameSettingRow& row) { return row.kind != GameSettingRow::Kind::Heading; }
	// "Use Global Setting (Stereo)", "Default (45000 cycles)", or the game's own value.
	std::string GameRowValue(const GameSettingRow& row);
	// What Triangle does on a row of its own.
	const char* GameRowPutBack(const GameSettingRow& row, bool hasGlobal);

	// The row of a value of Settings; its key is its SettingId.
	// The rows of those that do something with the values the game starts with, and of those the game has a value
	// of its own for (it can be put back).
	void AddGameRows(std::vector<GameSettingRow>& rows, std::initializer_list<SettingId> ids, const GameOwnSettings& own, const UiSettings& global);
	GameSettingRow GameRowOf(SettingId id, const GameOwnSettings& own, const UiSettings& global);
	// The next value with left (-1), right or Cross (+1), from the one in use: a volume by 5%, the others around.
	int NextChoice(SettingId id, int now, int dir);

	constexpr const char* kGameSettingsNote = "Only for this game. A setting that is not set here follows Settings.";
	constexpr const char* kGameSettingsAsk = "Press " UI_SQUARE " again to remove all of this game's own settings.";
	constexpr const char* kGameSettingsRemoved = "This game follows Settings again.";

	// A game's settings; frontend/GameSettingsServices.cpp's on the console, a stand-in in the preview.
	class IGameSettings
	{
	public:
		virtual ~IGameSettings() = default;
		virtual void Open(uint64_t titleId) = 0;
		virtual void Rows(std::vector<GameSettingRow>& rows) = 0; // built again after each change
		virtual void Change(int key, int dir) = 0;				  // left -1, right or Cross +1
		virtual void PutBack(int key) = 0;						  // the row follows Settings (or is Cemu's default) again
		virtual bool HasGlobal(int key) = 0;
		virtual bool AnyOwn() = 0;
		virtual void ResetAll() = 0;
		virtual bool Save() = 0; // writes what changed; false when it could not
		// The Input settings page edits this game's controllers (true) or everyone's again (false).
		virtual void EditControllers(bool on) = 0;
	};

	// The launcher's page, full-screen while open.
	class GameSettingsUI
	{
	public:
		void Bind(IGameSettings* settings, IControllerSettings* controllers)
		{
			m_settings = settings;
			m_controllers.Bind(controllers);
		}
		void Open(uint64_t titleId, const std::string& gameName);
		bool Active() const { return m_open; }
		void Input(const NavFrame& in, float dt);
		void Draw(Ctx& ctx, Theme& theme, Fonts& fonts, float dt);
		void Hints(Ctx& ctx, Theme& theme) const;
		// For the preview's checks.
		int Focus() const { return m_focus; }
		const std::vector<GameSettingRow>& Rows() const { return m_rows; }
		const std::string& Message() const { return m_message; }

	private:
		void Reload();
		void Say(const std::string& text);

		IGameSettings* m_settings = nullptr;
		ControllersUI m_controllers;
		bool m_open = false;
		bool m_editing = false; // the Input settings page is over this one
		bool m_asked = false;	// Square was pressed once
		std::string m_gameName;
		std::vector<GameSettingRow> m_rows;
		int m_focus = 0, m_scroll = 0;
		std::string m_message;
		float m_messageTime = 0.f;
	};
}
