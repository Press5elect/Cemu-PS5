// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a game's Save States page (Options on a game): the slots of the In-Game Menu with their pictures. Cross
// starts the game from one, Triangle twice deletes it. The work is frontend/StateSlots.cpp's.
#pragma once

#include "ui/Image.h"
#include "ui/InGameMenu.h"
#include "ui/Input.h"
#include "ui/Widgets.h"

#include <string>
#include <vector>

namespace ps5::ui
{
	class IStates
	{
	public:
		virtual ~IStates() = default;
		struct Item
		{
			StateSlot slot;
			Image picture;
		};
		virtual std::vector<Item> List(uint64_t titleId) = 0; // kStateSlots of them
		virtual bool Reading() { return false; }	  // List had to ask a network share: once this is false, List has them
		virtual std::string Missing() { return {}; } // the folder for save states when it is not there now, else ""
		virtual std::string Space(uint64_t titleId) = 0;	  // all of them together; "" for none
		virtual std::string Delete(uint64_t titleId, int slot) = 0; // "" done, else why not
	};

	class StatesUI
	{
	public:
		void Bind(IStates* states) { m_states = states; }
		void Open(uint64_t titleId, const std::string& gameName);
		bool Active() const { return m_open; }
		void Input(const NavFrame& in);
		int TakeStart(); // the slot the game is to start from, once; -1: none
		void Draw(Ctx& ctx, Theme& theme);
		void Hints(Ctx& ctx, Theme& theme) const;
		// Each frame, also while the page is closed: its pictures go up while it is open, and go after it.
		void Upload(TextureQueue& queue, ITextureHost& host);
		void Release(TextureQueue& queue);

	private:
		void Reload();
		void FocusFirst();
		bool Usable() const;

		IStates* m_states = nullptr;
		bool m_open = false, m_asked = false, m_reading = false;
		uint64_t m_titleId = 0;
		std::string m_gameName, m_missing, m_space, m_message;
		std::vector<IStates::Item> m_items;
		std::vector<StateSlot> m_slots;
		std::vector<Texture> m_textures;
		int m_focus = 0, m_start = -1;
	};
}
