// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Cemu's "Scan NFC tag/amiibo from file" for the In-Game Menu: the player's own tag files, from the folder of
// Settings > Folders > NFC Tag Folder (or nfc/ in Cemu's data), picked on a page of the menu and held to the GamePad once
// the game goes on. Folders are read on a thread: it may be a network share. A game that writes to a figure changes its
// file, as on a PC. Boot-log lines start with "nfc:".
#pragma once

#include "ui/InGameMenu.h"

#include <atomic>
#include <string>
#include <thread>
#include <vector>

namespace ps5::frontend
{
	std::string NfcTagRoot(); // the folder with the files

	class NfcTags
	{
	public:
		~NfcTags();
		void Rows(std::vector<ps5::ui::MenuRow>& rows); // the page's
		std::string Help(int row) const;
		void Choose(int row); // Cross on it
		bool Up();			  // false: it is the top folder already
		int TakeFocus();
		bool TakeTouch();
		std::string Touch(); // on the main thread, as the game goes on: what to say

	private:
		struct Entry
		{
			std::string name;
			bool folder = false;
		};
		void Read(const std::string& below, const std::string& focus);
		void Take();
		std::string Path(const std::string& name) const;

		std::string m_root, m_below; // m_below: "", or "/one/two"
		bool m_read = false, m_there = false, m_touch = false;
		std::vector<Entry> m_entries;
		std::string m_wanted; // the entry the focus goes to once they are read
		int m_focus = -1;
		std::string m_tag; // the file chosen
		std::thread m_thread;
		std::atomic<bool> m_over{false};
		std::vector<Entry> m_found; // the thread's, until m_over
		bool m_foundThere = false;
	};
}
