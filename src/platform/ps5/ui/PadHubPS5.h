// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the console's pad hub: the only code of the title that calls scePad* (research/07 6.2).
//
// After Crux2's ps5/frontend/ps5_input_source.cpp (Press5elect, GPL-3.0-or-later): the same calls, the
// same 120-byte sample, the same rules. Console functions used, each already called by the owner's
// titles (Crux2 ps5_input_source.cpp:67-77; PS5_VulkanTemplate's ps5/src/platform.c; PSFlycast's
// shell/ps5/ps5_pad.cpp for the motors, the light bar, the motion sensors and the touch pad's size),
// declared here as they declare them (no SDK header has them):
//   sceUserServiceInitialize, sceUserServiceGetInitialUser, sceUserServiceGetLoginUserIdList
//   scePadInit, scePadOpen(user, 0, 0, nullptr), scePadGetHandle(user, 0, 0), scePadRead(handle, s, 16),
//   scePadClose, scePadSetVibrationMode(handle, 2), scePadSetVibration, scePadSetLightBar,
//   scePadSetMotionSensorState, scePadGetControllerInformation
// Rules carried over: player 1 is the user who started the title; the handles stay open for the life
// of the title (a second scePadOpen for the same user fails, so scePadGetHandle takes the open one);
// a sample with PAD_INTERCEPTED (0x80000000: the shell has the pad) is no input and says nothing about
// the connection; a read error closes the handle and the users are scanned again (every 2 s while a
// slot is missing).
//
// M7: a thread of its own reads every pad every 2 ms (every sample, for the motion), so a game sees a
// press within a few milliseconds whatever the launcher's or the session's pace. The launcher's Poll
// gets the merged state of the newest samples (a press shorter than a poll is still seen once). Cemu's
// PS5 pad controller reads a slot's frame and motion through ps5::input::IPadSource; while the in-game
// menu or a keyboard is up, the game sees no input (SetGameInputBlocked).
#pragma once

#include "input/PadSource.h"
#include "ui/Input.h"

#include <atomic>
#include <cstdint>
#include <mutex>
#include <thread>

namespace ps5::ui
{
	class PadHubPS5 final : public IInputHub, public ps5::input::IPadSource
	{
	public:
		~PadHubPS5() override;
		bool Init(); // sceUserServiceInitialize + scePadInit, the first user scan, the reading thread
		void Poll(PadState& out) override;
		const char* Describe() const override { return m_description; }
		// The raw libScePad buttons of a slot's newest sample.
		uint32_t RawButtons(int slot) const;
		int32_t UserId(int slot) const; // -1: none

		// The game's side (Cemu's PS5 pad controller)
		bool Frame(int slot, ps5::input::PadFrame& out) override;
		int TakeMotion(int slot, ps5::input::MotionSample* out, int capacity) override;
		void SetRumble(int slot, uint8_t large, uint8_t small) override;
		ps5::input::TouchConfig Touch(int slot) const override;

		// The session's side: no game input while its menus are up (the motors stop); a press given to
		// the game for a moment (the + of a short Options press when the menu needs a hold); the light
		// bars in the players' colours while a game runs, the console's own otherwise.
		void SetGameInputBlocked(bool blocked);
		// The In-Game Menu (or another of the session's overlays over the game) opened or closed: while it
		// is open no pad reaches the game; once it closes, each pad reaches it again only when every button
		// on it has been let go (MenuGate), so the press that closed the menu stays out of the game.
		void SetMenuOpen(bool open);
		void PulseGameButton(int slot, uint32_t button, uint64_t durationUs);
		void SetPlayerLights(bool on);

		static constexpr int kSlots = 4;

	private:
		struct Slot
		{
			int32_t user = -1;
			int32_t handle = -1;
			bool connected = false;
			uint32_t navButtons = 0, navLatched = 0;
			uint32_t raw = 0;
			float lx = 0, ly = 0, ry = 0;
			TouchState finger; // on the touch pad, for the pages
			ps5::input::PadFrame frame;
			ps5::input::TouchFilter touch;
			ps5::input::TouchConfig touchConfig;
			ps5::input::MotionSample motion[64];
			int motionHead = 0, motionCount = 0;
			uint64_t lastMotionUs = 0;
			uint32_t pulseButton = 0;
			uint64_t pulseUntil = 0;
			uint8_t rumbleLarge = 0, rumbleSmall = 0;
			int lightShown = -1;
			ps5::input::MenuGate gate;
		};
		void Run();
		void FindUsers();
		void Open(Slot& slot, int index);
		void ReadSlot(Slot& slot, uint64_t nowUs);
		void UpdateDescription();
		void ShowLight(Slot& slot, int index);

		mutable std::mutex m_mutex;
		Slot m_slots[kSlots];
		uint64_t m_lastScanUs = 0;
		uint32_t m_reopens = 0;
		int m_initUser = 0;
		int m_initPad = 0;
		bool m_blocked = false;
		bool m_menuOpen = false;
		bool m_playerLights = false;
		std::atomic<bool> m_quit{false};
		std::thread m_thread;
		char m_description[200] = "not started";
	};
}
