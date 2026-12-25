// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the PC preview's library: a folder of made-up test titles (make-test-titles.py).
//
// The same ILibrary the console's CemuLibrary implements, fed from <folder>/*/meta/meta.xml (read with
// pugixml the way Cemu's ParsedMetaXml reads it), meta/iconTex.tga and meta/bootTvTex.tga, and a
// preview.ini standing in for iosu::pdm (play time, last played) and GameInfo2 (update, DLC, format).
// The saves and the account are made up from the same: a title played has a save of the default
// account, and one save belongs to no title in the list.
// The scan runs on a thread of its own, as CafeTitleList's does, so the UI sees Scanning() and a
// generation bump.
#pragma once

#include "ui/Library.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class DirectoryLibrary final : public ps5::ui::ILibrary
{
public:
	explicit DirectoryLibrary(std::string folder) : m_folder(std::move(folder)) {}
	~DirectoryLibrary() override;
	void Start(); // the first scan
	void WaitForScan();

	uint64_t Generation() const override { return m_generation.load(); }
	void Snapshot(std::vector<ps5::ui::LibraryEntry>& out) const override;
	bool Scanning() const override { return m_scanning.load(); }
	void Rescan() override;
	bool LoadArt(uint64_t titleId, ps5::ui::ArtKind kind, ps5::ui::Image& out) override;
	const char* Describe() const override { return m_description; }
	void System(ps5::ui::SystemSnapshot& out) const override;

private:
	void Scan();

	std::string m_folder;
	mutable std::mutex m_mutex;
	std::vector<ps5::ui::LibraryEntry> m_entries;
	ps5::ui::SystemSnapshot m_system;
	std::vector<std::pair<uint64_t, std::string>> m_paths; // title ID → folder
	std::atomic<uint64_t> m_generation{0};
	std::atomic<bool> m_scanning{false};
	std::thread m_thread;
	char m_description[200] = "test titles (not scanned yet)";
};
