// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a game's save states (Cafe/SaveState) in slots, for the In-Game Menu: saveStates/<title ID>/slot<N>.state
// in Cemu's user data, each with a small picture of the game. Making and loading one takes some seconds, so it is
// done on a thread of its own while the menu stays. Boot-log lines start with "states:".
#pragma once

#include "ui/Image.h"
#include "ui/InGameMenu.h"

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
		bool Done(std::string& says, bool& loaded); // true once, when what was started is over
		void Wait();								// before the title is shut down for another reason than the menu's

	private:
		std::string File(int slot) const;
		ps5::ui::StateSlot Look(int slot) const;

		uint64_t m_titleId;
		TakePicture m_picture;
		bool m_read = false;
		std::vector<ps5::ui::StateSlot> m_slots;
		std::thread m_thread;
		std::atomic<bool> m_over{false};
		ps5::ui::StateAction m_action{};
		int m_slot = -1; // being worked on; -1: nothing is
		std::string m_why; // the thread's, until m_over
	};

	// The slots' pictures as textures, on the GPU thread, outside a render pass: made while the
	// page is `shown`, deleted when it is not any more.
	void PrepareStatePictures(bool shown);
	void UseStatePictures(ps5::ui::InGameMenu::View& view);
	void ForgetStatePictures(); // the renderer is gone, and they with it
	// A picture made as small as a slot's is.
	ps5::ui::Image SmallPicture(const std::vector<uint8_t>& rgb, int width, int height);
}
