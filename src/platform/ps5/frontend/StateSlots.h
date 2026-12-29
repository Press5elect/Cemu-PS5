// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a game's save states (Cafe/SaveState) in slots, for the In-Game Menu: saveStates/<title ID>/slot<N>.state
// in the folder for them (StateFolder.h), each with a small picture of the game. Making and loading one takes some seconds, so it is
// done on a thread of its own while the menu stays. A state that was made with other Community Patches needs the game
// started with them: Done says so, and GameSession.cpp starts it from the state. Boot-log lines start with "states:".
#pragma once

#include "ui/Image.h"
#include "ui/InGameMenu.h"
#include "ui/StatesPage.h"

#include <atomic>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace ps5::frontend
{
	class StateSlots
	{
	public:
		// `picture`: the game's picture as it stands, asked for on the states' thread; an empty one when there is none.
		using TakePicture = std::function<ps5::ui::Image()>;

		StateSlots(uint64_t titleId, TakePicture picture);
		~StateSlots(); // waits for what is being done

		// All on the main thread.
		const std::vector<ps5::ui::StateSlot>& Slots(); // read once, then kept
		void Start(ps5::ui::StateAction action, int slot);
		bool Done(std::string& says, ps5::ui::StateEnd& end); // true once, when what was started is over
		bool Reading() const { return m_reader.joinable() && !m_readOver.load(); } // they are on a share: Slots() has them after it
		const std::string& Space();	// what the game's states take together, "" for none
		void Wait();								// before the title is shut down for another reason than the menu's

		static std::string File(uint64_t titleId, int slot);
		static std::string SpaceOf(uint64_t titleId); // Space, looked up

	private:
		static ps5::ui::StateSlot Look(uint64_t titleId, int slot);
		void Read();

		uint64_t m_titleId;
		TakePicture m_picture;
		bool m_read = false;
		std::vector<ps5::ui::StateSlot> m_slots;
		std::string m_space;
		std::vector<ps5::ui::StateSlot> m_found; // the reader's, until m_readOver
		std::string m_foundSpace;
		std::thread m_reader;
		std::atomic<bool> m_readOver{false};
		std::thread m_thread;
		std::atomic<bool> m_over{false};
		ps5::ui::StateAction m_action{};
		ps5::ui::StateSlot m_changed; // the slot after it: the thread's, until m_over
		int m_slot = -1; // being worked on; -1: nothing is
		std::string m_why; // the thread's, until m_over
		bool m_startAgain = false; // the same
	};

	// A game that starts from a save state: with the Community Patches the state was made with, and the state in the place
	// of its own first step. While it exists; after it the player's own patches are back.
	class StateStart
	{
	public:
		~StateStart();
		std::string Begin(uint64_t titleId, int slot); // before the title is prepared; "" when it will, else why not
		bool Waits(); // over and over on the main thread as the title runs: true until the state is in and the title goes on
		const std::string& Why() const { return m_why; } // after that: why the state is not in, and the game starts from the beginning
		void Join();  // the title is about to be shut down

	private:
		std::string m_file, m_why;
		bool m_begun = false, m_waits = false;
		std::thread m_thread;
		std::atomic<bool> m_over{false};
	};

	ps5::ui::IStates& States(); // for the launcher's Save States page

	// The slots' pictures as textures, on the GPU thread, outside a render pass: made while the
	// page is `shown`, deleted when it is not any more.
	void PrepareStatePictures(bool shown);
	void UseStatePictures(ps5::ui::InGameMenu::View& view);
	void ForgetStatePictures(); // the renderer is gone, and they with it
	// A picture made as small as a slot's is.
	ps5::ui::Image SmallPicture(const std::vector<uint8_t>& rgb, int width, int height);
}
