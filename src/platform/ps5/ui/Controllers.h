// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Controllers. First the four players side by side, each with a picture of what they hold; Cross on one, then
// a picture below, and it is chosen, saved and in use. Triangle opens Remap Buttons: every button of the emulated
// controller with the DualSense's (its picture), and the sticks' inversion. Options opens More Settings, all the rest:
//
// Settings > Controls > Input settings: Cemu's input settings window (src/gui/wxgui/input/
// InputSettings2.cpp at the pin) on the pad. Its words are Cemu's: "Input settings", "Controller {}",
// "Emulated controller", "Controller", "Disabled", the emulated controllers' names in its list's order
// ("Wii U GamePad", "Wii U Pro Controller", "Wii U Classic Controller", "Wiimote"; the GamePad only while
// fewer than two players have one, InputSettings2::on_emulated_controller_dropdown), the Wiimote panel's
// "Extensions:" ("MotionPlus", "Nunchuck"; its "Classic" box is hidden in Cemu and here), the button
// names of Cemu's panels ("A", "+", "1", "up", "click", "blow mic", "show screen") in their boxes ("Left
// Axis", "Right Axis", "D-pad", "Nunchuck"), and its controller settings ("Rumble", "Use motion"). A button is mapped as in Cemu:
// the mapping is chosen, then the button on the controller is pressed ("Clear" deletes it, as Cemu's
// right click). The emulated controller changes at once and is saved as Cemu saves it
// (controllerProfiles/controllerN.xml) when its page is left, only if something changed.
//
// A player can have a second controller, as Cemu's "+" adds one: each button of the Wii U controller is
// mapped to one button of one of the two. "Profile" is Cemu's profile box: the controllers and mappings
// saved under a name (controllerProfiles/<name>.xml), loaded for any player, deleted.
//
// The pages draw over Settings, full-screen, as Settings > Folders (ui/Folders.h); the data comes from
// IControllerSettings (frontend/InputSetup.cpp on the console, a stand-in in the PC preview).
#pragma once

#include "ui/DrawKit.h"
#include "ui/Fonts.h"
#include "ui/Input.h"
#include "ui/TextEntry.h"
#include "ui/Theme.h"
#include "ui/Widgets.h" // Ctx

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace ps5::ui
{
	// A mapping row of an emulated controller: its box ("" for the buttons, "Left Axis", ...), Cemu's
	// name of the button and the controller's button mapped to it ("" when none).
	struct MappingRow
	{
		std::string group;
		std::string label;
		std::string value;
		uint64_t id = 0; // the emulated controller's mapping id
		int controller = 0; // whose button it is: the player's first controller (0) or second (1)
	};

	enum class CaptureState : uint8_t
	{
		Waiting,   // no button yet
		Mapped,    // a button was mapped
		Cancelled, // Options, or 5 s without a press
	};

	// Real Wii Remotes, for the page about them (ControllersUI): what the radio does, and the four places.
	struct RealRemotes
	{
		enum class Radio : uint8_t { NoAccess, NoAdapter, BarMode, Unsure, NeedsFirmware, FirmwareComing, FirmwareMissing, Busy, Failed, Starting, Ready, Resting };
		enum class Result : uint8_t { None, Searching, Connecting, Connected, NotFound, Refused, Full };
		struct Place
		{
			bool connected = false, paired = false, lowBattery = false;
			int player = -1;
		};
		Radio radio = Radio::NoAdapter;
		bool consoleRadio = false;	 // the setting: the console's own Bluetooth
		bool sandboxed = false;		 // the helper did not run: nothing of USB can be opened
		bool bar = false;			 // a DolphinBar: it pairs its Remotes itself
		std::string adapter;		 // "0a12:0001"
		Result result = Result::None;
		int secondsLeft = 0;
		int place = -1; // the Remote that was paired
		Place places[4];
	};

	// A real Wii U GamePad, for its page.
	struct RealGamePad
	{
		enum class State : uint8_t { Idle, NoAdapter, Starting, Pairing, Waiting, Connected, Failed };
		State state = State::Idle;
		bool sandboxed = false; // nothing of USB can be opened
		bool paired = false;
		std::string adapter, detail; // detail: why, in a sentence
		std::array<uint8_t, 4> symbols{}; // 0 spade, 1 heart, 2 diamond, 3 club
		int secondsLeft = 0;
		int battery = -1; // 0..6; -1: not known
	};

	class IControllerSettings
	{
	public:
		virtual ~IControllerSettings() = default;
		static constexpr int kPlayers = 4;

		// 0 Disabled, 1 Wii U GamePad, 2 Wii U Pro Controller, 3 Wii U Classic Controller, 4 Wiimote (Cemu's list)
		static constexpr int kTypes = 5;
		virtual int Type(int player) = 0;
		virtual void SetType(int player, int type) = 0;
		virtual int GameType(uint64_t titleId) = 0; // player 1's in the game's own controllers (Game Settings); -1: it has none
		virtual const char* TypeName(int type) = 0; // Cemu's own names (EmulatedController::type_to_string)
		// Whether the type can be chosen for the player: Cemu offers the GamePad only while fewer than two
		// players have one (InputManager::kMaxVPADControllers), unless the player has it.
		virtual bool TypeAvailable(int player, int type) = 0;
		// A Wiimote's extensions, the checkboxes of Cemu's Wiimote panel: 0 "MotionPlus", 1 "Nunchuck".
		static constexpr int kExtensions = 2;
		virtual bool Extension(int player, int extension) = 0;
		virtual void SetExtension(int player, int extension, bool on) = 0;
		// How a Wiimote is held: sideways, or pointed at the TV (always with a Nunchuck).
		virtual bool Sideways(int player) = 0;
		virtual void SetSideways(int player, bool on) = 0;
		// The controllers to choose from (the DualSense controllers by slot: "DualSense 1"), and the one used.
		virtual int PadCount() = 0;
		virtual std::string PadName(int pad) = 0;
		virtual bool PadConnected(int pad) = 0;
		virtual bool PadOffered(int, int) { return true; } // player, pad: whether the player can choose it now
		// A player's controllers: `index` 0 is the first, 1 the second (none without a first).
		static constexpr int kPads = 2;
		virtual int Pad(int player, int index) = 0; // -1: none
		// Another one in its place keeps the mappings; -1 takes it away, and its buttons go to the one left.
		virtual void SetPad(int player, int index, int pad) = 0;

		virtual std::vector<MappingRow> Rows(int player) = 0;
		virtual void BeginCapture(int player, uint64_t id) = 0;
		virtual CaptureState PollCapture(float dt) = 0;
		virtual void Clear(int player, uint64_t id) = 0;
		virtual void DefaultMapping(int player) = 0;
		// A stick of the emulated controller (0 left or the Nunchuck's, 1 right) turned over, up with down (axis 0) or
		// left with right (1): the two mappings change places. 1 inverted, 0 not, -1: there is no such stick, or no
		// stick or D-pad is mapped to it.
		virtual int Inverted(int player, int stick, int axis) = 0;
		virtual void Invert(int player, int stick, int axis) = 0;

		virtual int Rumble(int player, int index) = 0; // percent, 0..100
		virtual void SetRumble(int player, int index, int percent) = 0;
		virtual bool Motion(int player, int index) = 0;
		virtual void SetMotion(int player, int index, bool on) = 0;

		// The named profiles (InputManager::get_profiles), and the one the player's controllers came from or were
		// saved as ("" for none). False and a sentence when nothing was done.
		virtual std::vector<std::string> Profiles() = 0;
		virtual std::string Profile(int player) = 0;
		virtual bool LoadProfile(int player, const std::string& name, std::string& error) = 0;
		virtual bool SaveProfile(int player, const std::string& name, std::string& error) = 0;
		virtual bool DeleteProfile(const std::string& name, std::string& error) = 0;

		// Real Wii Remotes; false: not in this build.
		virtual bool Remotes(RealRemotes&) { return false; }
		virtual void PairRemote(bool) {}
		virtual void ForgetRemote(int) {}
		virtual void SetConsoleRadio(bool) {}
		// A real Wii U GamePad; false: not in this build.
		virtual bool GamePad(RealGamePad&) { return false; }
		virtual void PairGamePad(bool) {}
		virtual void ForgetGamePad() {}

		virtual bool FromGameProfile(int player) = 0;
		// Writes controllerN.xml; false and a sentence when it could not.
		virtual bool Save(int player, std::string& error) = 0;
	};

	// What a player can hold, as pictures to choose from: Cemu's emulated controllers, the Wii Remote in its three ways.
	namespace held
	{
		enum Kind : int { None, GamePad, Pro, Classic, WiiRemote, WiiRemoteSideways, WiiRemoteNunchuck, kKinds };
		const char* Name(int kind);
		const char* Help(int kind); // which button is which
		int Of(IControllerSettings& settings, int player);
		bool Available(IControllerSettings& settings, int player, int kind);
		// With its default mapping. A Wii Remote gets motion, which its pointer and its shakes need.
		void Set(IControllerSettings& settings, int player, int kind);
	}

	class ControllersUI
	{
	public:
		void Bind(IControllerSettings* settings) { m_settings = settings; }
		bool Active() const { return m_open; }
		void Open(const std::string& game = {}); // game: whose own controllers these are, "" for everyone's
		void Close();
		bool Input(const NavFrame& in, float dt);
		void Draw(Ctx& ctx, Theme& theme, Fonts& fonts, float dt);
		void Hints(Ctx& ctx, Theme& theme) const;

		// For the preview: the page and row in focus, and a mapping waiting for its button.
		int Player() const { return m_player; }
		int Focus() const { return m_focus; }
		int Choosing() const { return m_choosing ? m_kind : -1; } // the picture in focus
		bool Capturing() const { return m_capturing; }
		bool Buttons() const { return m_player >= 0 && m_buttonsOpen; }
		bool Profiles() const { return m_profilesOpen; }
		bool Remotes() const { return m_remotesOpen; }
		bool Asking() const { return m_askRadio; }
		bool Typing() const { return m_entry.Active(); }
		const std::string& Message() const { return m_message; }

	private:
		enum class RowKind : uint8_t { Profile, Type, Pad, Extension, Sideways, Rumble, Motion };
		struct Row
		{
			RowKind kind;
			std::string group, label, value;
			uint64_t id = 0;
			int index = 0; // Pad, Rumble, Motion: the player's first or second controller
		};
		std::vector<Row> PlayerRows();
		// Remap Buttons: every button of the emulated controller in columns, the sticks' inversion, the default mapping
		struct Cell
		{
			enum class Kind : uint8_t { Heading, Mapping, Invert, Defaults };
			Kind kind;
			int column = 0;
			float y = 0.f; // its top
			std::string label, value;
			uint64_t id = 0;
			int controller = 0;		 // Mapping: whose button it is
			int stick = 0, axis = 0; // Invert
		};
		std::vector<Cell> Cells(int& columns);
		void InputButtons(const NavFrame& in);
		void DrawButtons(Ctx& ctx, Theme& theme);
		void OpenProfiles();
		void InputProfiles(const NavFrame& in);
		void DrawProfiles(Ctx& ctx, Theme& theme);
		void InputRemotes(const NavFrame& in);
		void InputGamePad(const NavFrame& in);
		void DrawGamePad(Ctx& ctx, Theme& theme);
		void LeaveGamePad();
		void DrawRealTabs(Ctx& ctx, Theme& theme, int shown);
		void DrawRemotes(Ctx& ctx, Theme& theme);
		void LeavePlayer();
		void InputPlayers(const NavFrame& in);
		void DrawPlayers(Ctx& ctx, Theme& theme);
		void Toast(const std::string& text);

		IControllerSettings* m_settings = nullptr;
		bool m_open = false;
		std::string m_game;
		int m_player = -1; // -1: the list of players
		int m_focus = 0, m_scroll = 0;
		bool m_choosing = false; // the pictures under the players
		int m_kind = 0;
		bool m_buttonsOpen = false; // the player's page is Remap Buttons, not More Settings
		bool m_dirty = false;
		bool m_capturing = false;
		Cell::Kind m_cell = Cell::Kind::Heading; // the one in focus, for the hints
		// the real Wii Remotes: pairing, the console's own Bluetooth, the four places
		bool m_remotesOpen = false;
		bool m_askRadio = false; // the console's Bluetooth is to be turned on: what that can cost, first
		int m_remoteFocus = 0;
		bool m_gamePadOpen = false; // the real GamePad's page
		// the player's profiles: "Save As...", then each name
		bool m_profilesOpen = false;
		std::vector<std::string> m_profiles;
		int m_profileFocus = 0, m_profileScroll = 0;
		uint32_t m_confirm = 0; // the button pressed once (Triangle or Square) on m_profileFocus
		float m_confirmTime = 0.f;
		TextEntry m_entry;
		std::string m_message;
		float m_messageTime = 0.f;
	};
}
