// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Cemu's controllers on the console: the defaults that make a game playable with no setup,
// and Settings > Controls > Input settings (ui/Controllers.h) on Cemu's InputManager.
//
// The defaults (EnsureDefaultControllers): a player with no profile of its own (no controllerN.xml, as
// Cemu's InputManager::load finds them) gets one, as Cemu's input settings window makes one when a
// controller is chosen: player 1 a Wii U GamePad on the first DualSense, players 2 to 4 a Wii U Pro
// Controller on their DualSense when one is connected, each with Cemu's default mapping
// (set_default_mapping, the PS5Pad case in VPADController.cpp and ProController.cpp). Cemu's own
// controller defaults are kept: rumble 0 and motion off (ControllerBase::Settings). A default is not
// saved; Input settings saves a player when it is changed there.
//
// Input settings offers every emulated controller Cemu's window offers: the Wii U GamePad, the Wii U
// Pro Controller, the Wii U Classic Controller and the Wiimote with its extensions (MotionPlus,
// Nunchuck: WiimoteController's device type, saved in controllerN.xml as Cemu saves it). Each has a
// default mapping on the DualSense (the PS5Pad cases in VPADController.cpp, ProController.cpp,
// ClassicController.cpp and WiimoteController.cpp). At each Play the boot log names every player's
// emulated controller ("input: player N: ...").
//
// A player's second controller is the second PS5Pad controller of Cemu's list for that player. A DualSense
// that plays for one player gives no other player a default. The named profiles are Cemu's
// (InputManager::get_profiles); a game's own controllers are files of the same folder and are not listed.
#pragma once

#include "ui/Controllers.h"

namespace ps5::ui
{
	class PadHubPS5;
}

namespace ps5::frontend
{
	// The pad hub the controllers read (the DualSense speaker's user, the Options press of a capture).
	void SetInputHub(ps5::ui::PadHubPS5* hub);

	// A default controller for each player that has none; `why` goes in the boot log line.
	void EnsureDefaultControllers(const char* why);

	// A game's own controllers (ui/GameSettings.h, Own Controllers): Cemu's controller profiles named after the
	// title, controllerProfiles/game-<title id>-controllerN.xml. Make writes them from the controllers in use
	// when the game has none yet; Use loads them, and Input settings and the In-Game Menu then change those;
	// UseGlobal loads everyone's (controllerN.xml) again.
	bool MakeGameControllers(uint64_t titleId);
	void UseGameControllers(uint64_t titleId, const char* why);
	void UseGlobalControllers(const char* why);
	void RemoveGameControllers(uint64_t titleId);
	bool GameControllersInUse();
	bool GameProfileControllers(); // a player has one from Cemu's game profile (controllerN in gameProfiles/)

	// Real Wii Remotes (input/WiiRemotes.h; started and stopped by RealRemotes.h). Four times a second at most, on the
	// main thread, in the launcher and in a game: a Remote that comes goes to its player, and one that is gone gives the
	// player the DualSense until it is back. Neither is saved: the player's profile is what the player chose.
	//   - to the player who has it (chosen under Buttons and More, or before it went away);
	//   - else to the first player with a Wii Remote whose DualSense is not there or plays for another one as well;
	//   - else to the first player with a Wii Remote at all: who takes a real one in the hand wants to play with it;
	//   - else to the first player who does not take part, who gets a Wii Remote.
	// What is plugged into it (Nunchuck, Classic Controller) becomes the player's when it changes.
	void RemotesTick();
	// After a game: the DualSense that played beside a real GamePad is the GamePad again.
	void EndBesideGamePad();

	class ControllerSettings final : public ps5::ui::IControllerSettings
	{
	public:
		int Type(int player) override;
		void SetType(int player, int type) override;
		int GameType(uint64_t titleId) override;
		const char* TypeName(int type) override;
		bool TypeAvailable(int player, int type) override;
		bool Extension(int player, int extension) override;
		void SetExtension(int player, int extension, bool on) override;
		bool Sideways(int player) override;
		void SetSideways(int player, bool on) override;
		int PadCount() override { return 8; } // the DualSense controllers, then the real Wii Remotes
		std::string PadName(int pad) override;
		bool PadConnected(int pad) override;
		bool PadOffered(int player, int pad) override;
		int Pad(int player, int index) override;
		void SetPad(int player, int index, int pad) override;
		std::vector<ps5::ui::MappingRow> Rows(int player) override;
		void BeginCapture(int player, uint64_t id) override;
		ps5::ui::CaptureState PollCapture(float dt) override;
		void Clear(int player, uint64_t id) override;
		void DefaultMapping(int player) override;
		int Inverted(int player, int stick, int axis) override;
		void Invert(int player, int stick, int axis) override;
		int Rumble(int player, int index) override;
		void SetRumble(int player, int index, int percent) override;
		bool Motion(int player, int index) override;
		void SetMotion(int player, int index, bool on) override;
		std::vector<std::string> Profiles() override;
		std::string Profile(int player) override;
		bool LoadProfile(int player, const std::string& name, std::string& error) override;
		bool SaveProfile(int player, const std::string& name, std::string& error) override;
		bool DeleteProfile(const std::string& name, std::string& error) override;
		bool Remotes(ps5::ui::RealRemotes& remotes) override;
		void PairRemote(bool on) override;
		void ForgetRemote(int place) override;
		void SetConsoleRadio(bool on) override;
		bool GamePad(ps5::ui::RealGamePad& view) override;
		void PairGamePad(bool on) override;
		void ForgetGamePad() override;
		bool FromGameProfile(int player) override;
		bool Save(int player, std::string& error) override;

	private:
		int m_capturePlayer = -1;
		uint64_t m_captureId = 0;
		bool m_captureIdle[kPads] = {};
		float m_captureTime = 0.f;
	};
}
