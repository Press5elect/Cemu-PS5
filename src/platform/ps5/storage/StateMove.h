// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the save states moved from one folder to another (frontend/StateFolder.h), on a thread of its own. First
// everything is copied, or left to be renamed where both are on one drive; then it waits for Finish, which the caller
// calls once the new folder is the one in use; then the old copies go. Until then nothing was taken away, so a move that
// stops leaves the states as they were, and what was copied is deleted again.
#pragma once

#include "Cafe/SaveState/StateFiles.h"

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace ps5::storage
{
	class StateMove
	{
	public:
		enum class Step
		{
			Looking,
			Copying,
			Copied, // Finish is waited for
			Removing,
			Done,
			Failed, // `error`: a sentence's end
		};
		struct Progress
		{
			Step step = Step::Looking;
			uint64 bytes = 0, total = 0;
			std::string file, error;
			int moved = 0, stayed = 0; // games
		};

		StateMove(fs::path from, fs::path to, SaveState::Storage storage); // `from` empty: there is nothing to move
		~StateMove();
		Progress Now() const;
		void Cancel() { m_cancel = true; } // while it looks or copies
		void Finish();

	private:
		struct Game
		{
			std::string name;
			std::vector<SaveState::files::Entry> files;
			bool rename = false;
			size_t copied = 0; // files of it
		};
		void Copy();
		bool CopyGame(Game& game);
		void Remove();
		void Undo();
		void Enter(Step step, const std::string& error = {});

		const fs::path m_from, m_to;
		const SaveState::Storage m_storage;
		std::vector<Game> m_games;
		std::atomic<bool> m_cancel{false};
		mutable std::mutex m_mutex;
		Progress m_progress;
		std::thread m_thread;
	};
}
