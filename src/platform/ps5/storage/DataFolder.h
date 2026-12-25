// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional terms (GPL-3.0 section 7(b)): keep the attributions "Cemu-PS5 by Press5elect" and "OGBox by
// Press5elect"; see ps5/notices/NOTICE. After OGBox's ogbox_storage.
//
// Cemu-PS5 - where Cemu keeps its data. The settings, the controller profiles, the network shares, the
// title list's cache and games/ stay in the home folder, /data/cemu (small, or the player's own); the data
// (the MLC with the saves, the caches, the graphic packs, screenshots, dumps, the SD card's folder, the
// keys and the hardware files) goes in the data folder the player chose at the first start: the console's
// storage, a USB drive, an M.2 drive, or any folder. The choice is one line in the home folder's
// data-folder.txt. Chosen again in Settings > Folders > Data Folder, which moves the data.
//
// A move renames each part when both folders are on one drive (nothing is written then), else copies it.
// The old copy is deleted only after everything is there, each file flushed and as large as its source, and
// data-folder.txt names the new folder. A move that stops puts back what it renamed; one cut off by a power
// cut is put back at the next start, from its journal. A copy that stopped goes on when it is begun again.
//
// No Cemu headers: the PC test (ps5/tests/data_folder_test.cpp) runs it on a temporary folder.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace ps5::storage
{
	class DataFolder
	{
	public:
		using Log = std::function<void(const std::string&)>;
		// `home`: /data/cemu (the PC test's: a temporary folder). `mounts`: where the drives are mounted.
		DataFolder(std::string home, Log log, std::string mounts = "/mnt");
		~DataFolder();
		DataFolder(const DataFolder&) = delete;
		DataFolder& operator=(const DataFolder&) = delete;

		// Read at the start, once: puts back what a cut-off move renamed, then reads the choice.
		struct Start
		{
			std::string folder;	 // the data folder for this start
			bool chosen = false; // the player has chosen one
			std::string missing; // the one chosen, when it is not there (its drive is not plugged in): `folder` is the home folder then
		};
		Start Begin();

		const std::string& Home() const { return m_home; }
		// The data folder in use, and the one data-folder.txt names ("" for none yet).
		std::string Current() const;
		std::string Chosen() const;
		// Used for this start only; the choice is kept.
		void UseForNow(const std::string& folder);
		// The chosen folder where it is now: itself, or the same folder on another USB port. "" when not there.
		std::string FindChosen() const;

		// The parts that belong to the data folder.
		static const std::vector<const char*>& Parts();
		// How much of them a folder holds.
		uint64_t Bytes(const std::string& folder) const;
		// A folder the title can write in (made with its parents). False with the reason: a sentence's end.
		bool Writable(const std::string& folder, std::string& why) const;
		// Made the data folder without moving anything (data-folder.txt written and read back).
		bool Choose(const std::string& folder, std::string& why);
		// Why data cannot be moved from the data folder to `to`; "" when it can.
		std::string Refusal(const std::string& to) const;

		struct Progress
		{
			bool running = false, done = false, ok = false;
			bool removing = false; // everything is there; the old copy is being deleted (bytes of total)
			uint64_t bytes = 0, total = 0;
			std::string file;  // the file being copied or deleted
			std::string error; // done and not ok
			std::string note;  // done and ok: what is left in the old folder, if anything
			std::string from, to;
		};
		// Moves the data on a thread of its own. False when one is under way.
		bool StartMove(const std::string& to);
		// Stops the copying (not the deleting: everything is there by then).
		void Cancel() { m_cancel.store(true); }
		Progress GetProgress() const;
		// Waits for the thread (the PC test, the title's end).
		void Join();

		static bool FreeBytes(const std::string& path, uint64_t& free);
		// A drive is mounted at the path: another device than the folder above it.
		static bool Mounted(const std::string& path);

	private:
		struct Copier;
		std::string NotePath() const { return m_home + "/data-folder.txt"; }
		std::string JournalPath() const { return NotePath() + ".moving"; }
		bool Journal(const std::string& line, bool fresh) const;
		void FinishCutOffMove() const;
		std::string ReadNote() const;
		bool Run(const std::string& from, const std::string& to, std::string& why, std::string& note);
		void Say(const std::string& line) const;

		std::string m_home, m_mounts;
		Log m_log;
		mutable std::mutex m_mutex; // m_current, m_progress
		std::string m_current;
		Progress m_progress;
		std::atomic<bool> m_cancel{false};
		std::thread m_thread;
	};
}
