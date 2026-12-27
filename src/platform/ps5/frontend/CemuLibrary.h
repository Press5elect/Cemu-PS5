// SPDX-License-Identifier: MPL-2.0
// Derived from Cemu's game list (src/gui/wxgui/components/wxGameList.cpp: the title list callback, the
// rows from GameInfo2, names, play time, the icon read through a temporary mount),
// Copyright (C) Cemu project contributors, MPL-2.0; it keeps that licence.
// PS5 changes Copyright (C) 2026 Press5elect (Cemu-PS5 by Press5elect; see ps5/notices/NOTICE).
//
// Cemu-PS5 - the launcher's library on the console: CafeTitleList's titles as ui::LibraryEntry rows,
// with each title's parts (what a launch mounts) and save, and the SystemSnapshot: CafeSaveList's
// saves, the accounts, and the folders the scan left out (CafeTitleList::PS5NotListed).
//
// Needs the core started (HeadlessInit: CafeTitleList initialised and scanning, iosu::pdm loaded,
// the config read): M2. The rows are built on a thread of this class, never in the title list's
// callback (it runs with the list's lock held) and never on the UI thread.
#pragma once

#include "ui/Library.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <thread>
#include <vector>

struct CafeTitleListCallbackEvent; // Cafe/TitleList/TitleList.h
struct CafeSaveListCallbackEvent;  // Cafe/TitleList/SaveList.h

namespace ps5::frontend
{
	// Cemu's account list (Account::GetAccounts) is replaced whole when the MLC changes
	// (Account::RefreshAccounts): the library copies it, and Settings > Folders refreshes it, under this lock.
	std::mutex& AccountsLock();
	// The list or the active account changed: the library takes its copy again.
	void AccountsChanged();

	class CemuLibrary final : public ps5::ui::ILibrary
	{
	public:
		CemuLibrary() = default;
		~CemuLibrary() override;
		CemuLibrary(const CemuLibrary&) = delete;
		CemuLibrary& operator=(const CemuLibrary&) = delete;

		void Start(); // registers with CafeTitleList (which reports every title it knows at once)
		void Stop();

		uint64_t Generation() const override { return m_generation.load(); }
		void Snapshot(std::vector<ps5::ui::LibraryEntry>& out) const override;
		bool Scanning() const override;
		void Rescan() override;
		bool LoadArt(uint64_t titleId, ps5::ui::ArtKind kind, ps5::ui::Image& out) override;
		const char* Describe() const override;
		void System(ps5::ui::SystemSnapshot& out) const override;

	private:
		friend void AccountsChanged();
		static void OnTitleList(::CafeTitleListCallbackEvent* event, void* self);
		static void OnSaveList(::CafeSaveListCallbackEvent* event, void* self);
		void Worker();
		void CoverRead(bool kept, std::chrono::steady_clock::time_point start);
		void Rebuild(std::vector<ps5::ui::LibraryEntry>& rows, ps5::ui::SystemSnapshot& system);

		mutable std::mutex m_mutex;
		std::condition_variable m_wake;
		std::vector<ps5::ui::LibraryEntry> m_rows;
		ps5::ui::SystemSnapshot m_system;
		std::vector<uint64_t> m_saveIds; // CafeSaveList's saves (under m_mutex)
		uint64_t m_changes = 0;	 // bumped by the callback (under m_mutex)
		uint64_t m_built = 0;	 // the m_changes the rows were built at
		bool m_stop = false;
		std::atomic<bool> m_building{false};
		std::atomic<uint64_t> m_generation{0};
		uint64_t m_callback = 0;
		uint64_t m_saveCallback = 0;
		std::thread m_thread;
		// the artwork thread's: covers read from the games, and from the covers folder
		unsigned m_covers[2] = {};
		double m_coverMs[2] = {};
		bool m_coversTold = false;
		char m_description[160] = "Cemu's title list (not started)"; // under m_mutex
	};
}
