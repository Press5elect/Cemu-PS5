// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - NFC tags from files. See NfcTags.h.

#include "frontend/NfcTags.h"

#include "diag/bootlog.h"
#include "frontend/LauncherConfig.h"
#include "ui/Library.h"
#include "vfs/CemuVfs.h"

#include "Cafe/OS/libs/nfc/nfc.h"
#include "Cafe/OS/libs/nn_nfp/nn_nfp.h"
#include "config/ActiveSettings.h"
#include "util/helpers/helpers.h"

#include <algorithm>
#include <cstdio>
#include <utility>

namespace ps5::frontend
{
	using ps5::ui::MenuRow;

	namespace
	{
		// A tag's file: the 512 bytes of the older kind, or the 540 of a figure's, with a little after them at most
		constexpr uint64_t kSmallest = 512, kLargest = 2048;

		bool TagName(const std::string& name)
		{
			const size_t dot = name.rfind('.');
			std::string type = dot == std::string::npos ? "" : name.substr(dot);
			std::ranges::transform(type, type.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; });
			return type == ".bin" || type == ".dat" || type == ".nfc"; // Cemu's "All NFC files"
		}

		MenuRow Row(MenuRow::Kind kind, const std::string& label, const char* value)
		{
			MenuRow row;
			row.kind = kind;
			std::snprintf(row.label, sizeof(row.label), "%s", label.c_str());
			std::snprintf(row.value, sizeof(row.value), "%s", value);
			return row;
		}

		std::string Shown(const std::string& name) { return name.substr(0, name.rfind('.')); }
	}

	std::string NfcTagRoot()
	{
		const std::string chosen = NfcTagFolder();
		return chosen.empty() ? _pathToUtf8(ActiveSettings::GetUserDataPath("nfc")) : chosen;
	}

	NfcTags::~NfcTags()
	{
		if (m_thread.joinable())
			m_thread.join();
	}

	std::string NfcTags::Path(const std::string& name) const { return m_root + m_below + "/" + name; }

	void NfcTags::Read(const std::string& below, const std::string& focus)
	{
		if (m_thread.joinable())
			m_thread.join();
		m_below = below;
		m_wanted = focus;
		m_read = false;
		m_over = false;
		m_entries.clear();
		m_thread = std::thread([this, folder = m_root + below] {
			m_found.clear();
			std::vector<ps5::vfs::Entry> entries;
			std::error_code ec;
			m_foundThere = ps5::vfs::ListFolder(_utf8ToPath(folder), entries, ec);
			ps5::vfs::SortByName(entries);
			for (const ps5::vfs::Entry& entry : entries)
				if (!entry.name.starts_with('.') && (entry.isDirectory || (TagName(entry.name) && entry.size >= kSmallest && entry.size <= kLargest)))
					m_found.push_back({entry.name, entry.isDirectory});
			std::ranges::stable_partition(m_found, [](const Entry& entry) { return entry.folder; });
			m_over = true;
		});
	}

	void NfcTags::Take()
	{
		if (m_root != NfcTagRoot())
		{
			m_root = NfcTagRoot();
			Read("", "");
		}
		if (m_read || !m_over)
			return;
		m_thread.join();
		m_read = true;
		m_there = m_foundThere;
		m_entries = std::move(m_found);
		m_focus = 0;
		for (size_t i = 0; i < m_entries.size(); i++)
			if (m_entries[i].name == m_wanted)
				m_focus = static_cast<int>(i);
	}

	void NfcTags::Rows(std::vector<MenuRow>& rows)
	{
		Take();
		if (!m_read)
			rows.push_back(Row(MenuRow::Kind::Info, "Reading the folder\xE2\x80\xA6", ""));
		else if (m_entries.empty())
			rows.push_back(Row(MenuRow::Kind::Info, m_there ? "No NFC files in this folder" : "The folder is not there", ""));
		for (const Entry& entry : m_entries)
		{
			if (rows.size() + 1 >= ps5::ui::InGameMenu::kRowsMax && &entry != &m_entries.back())
			{
				rows.push_back(Row(MenuRow::Kind::Info, "There are more: sort the files into folders to see all of them", ""));
				break;
			}
			rows.push_back(Row(MenuRow::Kind::Action, entry.folder ? entry.name : Shown(entry.name), entry.folder ? "Folder" : ""));
		}
	}

	std::string NfcTags::Help(int row) const
	{
		if (!m_read)
			return {};
		if (m_entries.empty())
			return "Your own NFC tag and amiibo files (.bin, .dat, .nfc) go in " + m_root + ", or choose their folder in Settings \xE2\x80\xBA Folders \xE2\x80\xBA NFC Tag Folder.";
		if (row < 0 || row >= static_cast<int>(m_entries.size()))
			return {};
		return m_entries[static_cast<size_t>(row)].folder ? "Opens the folder." : "Choose it when the game asks for a figure: the menu closes, and the figure is held to the GamePad for a moment. A game may save to its file.";
	}

	void NfcTags::Choose(int row)
	{
		if (!m_read || row < 0 || row >= static_cast<int>(m_entries.size()))
			return;
		const Entry entry = m_entries[static_cast<size_t>(row)];
		if (entry.folder)
			return Read(m_below + "/" + entry.name, "");
		m_tag = Path(entry.name);
		m_wanted = entry.name; // the focus when the page is opened again
		m_focus = row;
		m_touch = true;
	}

	bool NfcTags::Up()
	{
		if (m_below.empty())
			return false;
		const size_t slash = m_below.rfind('/');
		Read(m_below.substr(0, slash), m_below.substr(slash + 1));
		return true;
	}

	int NfcTags::TakeFocus() { return std::exchange(m_focus, -1); }
	bool NfcTags::TakeTouch() { return std::exchange(m_touch, false); }

	std::string NfcTags::Touch()
	{
		const std::string name = Shown(m_tag.substr(m_tag.rfind('/') + 1));
		uint32 error = NFC_TOUCH_TAG_ERROR_NONE;
		const bool forFigures = nnNfp_isInitialized();
		const bool touched = nfc::TouchTagFromFile(_utf8ToPath(m_tag), &error);
		ps5::bootlog::Line("nfc: %s %s", touched ? "held to the GamePad:" : error == NFC_TOUCH_TAG_ERROR_NO_ACCESS ? "cannot be opened:" : forFigures ? "not a valid file:" : "the game takes no figures now:", m_tag.c_str());
		if (touched)
			return name + " is on the GamePad.";
		if (error == NFC_TOUCH_TAG_ERROR_NO_ACCESS)
			return "Cannot open file"; // Cemu's words, as the next
		return forFigures ? "Not a valid NFC file" : "The game is not asking for a figure right now. Choose it when the game does.";
	}
}
