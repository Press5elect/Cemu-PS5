// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
// The layout (the paused game's header, a row of tiles, two panels, More chosen and ordered with
// Triangle) is Crux2's quick menu (ps5/frontend/bigpicture/bp_quick.cpp; keep the attribution "Crux2 by
// Press5elect"), which follows OGBox's (keep the attribution "OGBox by Press5elect"); GPL-3.0-or-later,
// the same author's.
//
// Cemu-PS5 - the In-Game Menu: what Interface > In-Game Menu Button opens while a game runs.
//
// At the foot of the paused game's picture: the game's name and how long it was played this time; a
// row of tiles, always there (Resume, Save States, the screen on the TV, Phone GamePad, Community Patches,
// Return to Library); the NOW panel (what the game runs with: the screen shown, the size it is rendered at, its
// frame rate, its graphic packs, Cemu's CPU mode); and More, the menu's other entries (Game
// Settings, Overlay, Audio, Controls, Save Boot Log, Capture Frame, Restart Game), which Triangle chooses and orders
// (ui/QuickLayout.h; kept in the launcher's config). While a real Wii U GamePad is what the first player uses
// (kit::WiiUButtons) only the tiles are there, spread over the screen, and Triangle (its X) opens More in their place. An entry with settings opens its page over the
// menu: rows changed with left and right (and Cross), each with its description below, as the
// launcher's Settings are. Save States opens its slots (frontend/StateSlots.h), each with a picture of the game.
//
// The game is paused while the menu is open (CafeSystem::PauseTitle: no core runs, the guest clock
// stands still, the audio is silent) and the controllers do not reach it. The menu opens with the
// In-Game Menu Button setting, and by itself when the console's own menu (the PS button) has come up
// over the game, so the game waits for the player's return.
//
// Split as the launcher is (ui/Launcher.h): the state is driven on the main thread, which polls the
// pads (frontend/GameSession.cpp) and asks IInGameServices for the pages' rows and their changes; a
// View of it (plain data, copied) is drawn on the GPU thread, into the game's own ImGui frame over
// Cemu's overlay, with one of Cemu's fonts. The PC preview (ps5/tests/ui-preview) drives it with a
// stand-in for the services and draws the same View.
#pragma once

#include "ui/Image.h"
#include "ui/Input.h"
#include "ui/PhonePad.h"
#include "ui/QuickLayout.h"
#include "ui/Settings.h"

#include "imgui.h"

#include <cstdint>
#include <string>
#include <vector>

namespace ps5::ui
{
	enum class InGameChoice : uint8_t
	{
		None,
		Resume,
		ReturnToLibrary,
		ToggleScreen, // the GamePad's screen on the TV, or the TV's again (the menu stays open)
		ShortOptions, // Hold Options: Options pressed and let go before the menu opened (the game's +)
		CaptureFrame, // the menu closes, and the game's next whole frame is recorded (vulkan/DrawCapture.h)
		SaveBootLog,  // the boot log written out (the menu stays open)
		RestartGame,  // the game ended and started again
		StateLoaded,  // the menu closes, and the game goes on from the save state
		TouchTag,	  // the menu closes, and the chosen tag's file is held to the GamePad
		StartState,	  // the game ended and started from the slot in focus, with the Community Patches the state has
	};

	// The pages an entry opens.
	enum class MenuPage : uint8_t
	{
		None,
		GraphicPacks,
		ScreenLayout,
		Phone,
		GameSettings,
		Overlay,
		Audio,
		Controls,
		SaveStates, // slots, not rows
		NfcTags,	// a figure's file for the GamePad's NFC reader
	};

	// A save state's slot (frontend/StateSlots.h).
	constexpr int kStateSlots = 6;
	enum class StateAction : uint8_t
	{
		Save,
		Load,
		Delete,
	};
	struct StateSlot
	{
		bool used = false;
		bool usable = false; // else another version of Cemu PS5 made it
		bool restarts = false; // made with other Community Patches than the game runs with: it is started again with them
		char when[48] = "";	 // "2026-12-29, 18:05"
		uint32_t picture = 0; // a number of its own for each picture; 0: none
		Texture texture;	  // of that picture, set where the View is drawn
	};
	// The slots are two rows of three.
	int MoveStateFocus(const NavFrame& in, int focus);
	enum class StateEnd : uint8_t
	{
		Stays,
		Loaded,		// the game goes on from it
		StartAgain, // InGameChoice::StartState
	};

	// A row of a page: plain data, so the View is copied without allocating.
	struct MenuRow
	{
		enum class Kind : uint8_t
		{
			Heading, // a group's name (Cemu's box: "TV", "Gamepad", a pack's folder); not focused
			Choice,	 // left and right step through its choices (Cross too)
			Toggle,	 // Cross, left or right turn it on or off
			Info,	 // shown, not changed
			Action,	 // Cross does it
		};
		Kind kind = Kind::Choice;
		bool enabled = true;
		bool accent = false; // the value is not Cemu's default, or a change waits for a restart
		bool own = false;	 // the game's own value (Game Settings): Triangle puts it back
		bool indent = false; // under the row before it (a pack's presets)
		char label[72] = "";
		char value[64] = "";
	};

	// What the menu shows of the running game and changes in it; frontend/GameSession.cpp's on the
	// console (Cemu's config, GraphicPack2, the game profile, the controllers), a stand-in in the preview.
	// Called on the main thread only, while the game is paused.
	class IInGameServices
	{
	public:
		virtual ~IInGameServices() = default;
		// The NOW panel: label and value, a few rows.
		virtual void Facts(std::vector<MenuRow>& facts) = 0;
		// Seconds played since the game started (this time).
		virtual double PlayedSeconds() = 0;
		// A tile's or an entry's detail ("2 active", "TV"); "" for none.
		virtual std::string Detail(const char* id) = 0;
		// A change waits for a restart of the game (a graphic pack, the game profile).
		virtual bool RestartPending() = 0;
		// The page's rows, built again after each change.
		virtual void Rows(MenuPage page, std::vector<MenuRow>& rows) = 0;
		// The words under the focused row.
		virtual std::string Help(MenuPage page, int row) = 0;
		// Left (-1), right (+1) or Cross (0) on a row; a sentence to show for a moment ("" for none).
		virtual std::string Change(MenuPage page, int row, int dir) = 0;
		// Game Settings: Triangle on a row of the game's own, and what the button is called there; Square twice
		// for all of them (AnyOwn: whether there are any).
		virtual std::string PutBack(MenuPage page, int row) = 0;
		virtual std::string PutBackLabel(MenuPage page, int row) = 0;
		virtual bool AnyOwn(MenuPage page) = 0;
		// What the page's QR code holds (Phone GamePad); "" for none.
		virtual std::string Code(MenuPage) { return {}; }
		virtual void ResetPage(MenuPage page) = 0;
		// After a change: the row the focus goes to (-1: it stays), and whether the menu closes with TouchTag (once).
		virtual int TakeFocus() { return -1; }
		virtual bool TakeTouch() { return false; }
		// Circle on a page: true when it went up inside the page.
		virtual bool Back(MenuPage) { return false; }
		// The page closes: what changed is saved, once.
		virtual void Leave(MenuPage page) = 0;
		// Save States: the slots; what is done with one, apart from this thread; and whether that is over (true
		// once), what the menu says then, and how the game goes on.
		virtual const std::vector<StateSlot>& States() = 0;
		virtual void StartState(StateAction action, int slot) = 0;
		virtual bool StateDone(std::string& says, StateEnd& end) = 0;
		virtual bool StatesReading() { return false; } // from a network share: the slots are empty until it is over
		virtual std::string StatesSpace() = 0; // what the game's states take together, "" for none
		// More's layout (quicklayout::Parse / Serialise), kept in the launcher's config.
		virtual std::string Layout() = 0;
		virtual void SetLayout(const std::string& line) = 0;
	};

	class InGameMenu
	{
	public:
		static constexpr int kTiles = 6;
		static constexpr int kTileColumns = 3; // with a real Wii U GamePad: two rows over the whole screen
		static constexpr int kMoreMax = 9;
		static constexpr int kFactsMax = 8;
		static constexpr int kRowsMax = 200;

		// What is drawn: a copy, so the GPU thread never reads the state while the main thread changes it.
		struct View
		{
			bool open = false;
			float opened = 0.f; // 0..1, the fade-in
			float hold = 0.f;	// 0..1, Options held (Hold Options), shown as a ring
			char title[128] = ""; // the game's name
			char paused[96] = ""; // "PAUSED · 12 MIN THIS TIME"
			bool tilesOnly = false; // the look for a real Wii U GamePad
			bool gamepadScreen = false; // the GamePad's screen is the one on the TV
			// 0 the tiles, 1 More, 2 a page, 3 More being chosen (Triangle)
			int zone = 0;
			int tile = 0;
			struct Tile
			{
				char label[40] = "";
				char detail[64] = "";
			} tiles[kTiles];
			int facts = 0;
			MenuRow fact[kFactsMax];
			int more = 0, moreFocus = 0, moreFirst = 0;
			struct Entry
			{
				char id[16] = "";
				char label[48] = "";
				char detail[64] = "";
				bool shown = true;	// while More is chosen: shown in More or not
				bool accent = false; // Restart Game while a change waits for it
			} entry[kMoreMax];
			char help[400] = ""; // the focused tile's, entry's or row's description
			// the page
			MenuPage page = MenuPage::None;
			char pageTitle[48] = "";
			int rows = 0, rowFocus = 0, rowFirst = 0;
			bool anyOwn = false;	// Game Settings: the game has values of its own (Square)
			char putBack[32] = ""; // and what Triangle does on the focused row; "" for nothing
			MenuRow row[kRowsMax];
			QrCode code;				 // Phone GamePad's, in its tile while that is open
			char codeText[64] = ""; // and the link it holds
			// Save States
			StateSlot state[kStateSlots];
			int stateFocus = 0;
			bool stateAsked = false; // the button is to be pressed once more
			StateAction stateAction = StateAction::Save; // what is asked, or being done
			char stateSpace[24] = ""; // what the game's states take
			bool stateBusy = false; // no button does anything until it is over
			// a sentence shown for a few seconds at the foot ("Screenshot saved", a restart needed)
			char message[200] = "";
			float messageTime = 0.f;
			// (the old menu's focus, for the preview's checks: the tile in focus)
			int focus = 0;
		};

		void Configure(MenuButton button) { m_button = button; }
		void SetServices(IInGameServices* services) { m_services = services; }
		void SetTitle(const char* name);
		// One step on the main thread: the pads' navigation and the time since the last step. Returns the
		// choice made in this step (Resume closes the menu; Return to Library and Restart Game leave it open
		// while the game shuts down).
		InGameChoice Update(const NavFrame& in, float dt);
		// The Wii Remote's cursor came to this (Pointer.h: kind and value).
		void Aim(int kind, int value);
		// Opened by the session (the console's menu came up over the game).
		void OpenNow();
		void SetGamePadScreen(bool on) { m_view.gamepadScreen = on; }
		// A sentence at the foot for a few seconds (the boot log written, ...).
		void ShowMessage(const char* text);
		// The game is saving, so it still runs behind the menu; `leaves`: it ends once the save is complete. Nothing
		// that needs the game paused opens meanwhile.
		void SetSaving(bool saving, bool leaves);
		// The game is connected to the network: it goes on behind the menu.
		void SetOnline(bool online);
		bool Open() const { return m_view.open; }
		const View& Snapshot() const { return m_view; }

	private:
		void Opened();
		void Refresh();	   // the tiles, the facts, More and the help, from the services
		void RefreshPage();
		void OpenPage(MenuPage page, const char* title);
		void ClosePage();
		InGameChoice Choose(const char* id);
		InGameChoice PageInput(const NavFrame& in);
		void StatesInput(const NavFrame& in);
		void RefreshStates();
		void EditInput(const NavFrame& in);

		MenuButton m_button = MenuButton::Options;
		bool m_saving = false;
		bool m_online = false;
		IInGameServices* m_services = nullptr;
		View m_view;
		float m_held = 0.f;
		bool m_holdUsed = false; // the hold that opened the menu: its release does nothing
		std::vector<std::string> m_layout; // More's entries shown, in order
		quicklayout::Edit m_edit;
		bool m_reading = false; // the slots, when the menu last looked
		float m_looked = 0.f; // Phone GamePad's page: since its rows were last built (a phone comes and goes)
		bool m_resetAsked = false; // Game Settings: Square was pressed once
		std::vector<MenuRow> m_scratch;
		int m_pageFrom = 0; // the zone a page was opened from (the tiles or More)
	};

	// Seconds Options is held to open the menu with Hold Options.
	constexpr float kInGameMenuHold = 0.5f;

	// The overlay's two fonts are made at these sizes of a 1080p layout, times the picture's scale.
	constexpr float kGameTextFont = 28.f, kGameLargeFont = 54.f;

	// The menu over a frame of width x height pixels, with `font` (scaled from a 1080p layout) and, for the
	// largest text, `large` (null: `font`).
	void DrawInGameMenu(ImDrawList* dl, ImFont* font, float width, float height, const InGameMenu::View& view, ImFont* large = nullptr);
	// A sentence over the game while the menu is closed (where a captured frame went), at the menu's place for
	// its own; `left` is the seconds it still stays, the last of them fading.
	void DrawInGameMessage(ImDrawList* dl, ImFont* font, float width, float height, const char* text, float left);
}
