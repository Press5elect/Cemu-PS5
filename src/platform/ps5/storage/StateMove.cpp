// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the save states moved to another folder. See StateMove.h.
#include "storage/StateMove.h"

#include "Common/FileStream.h"
#include "util/helpers/helpers.h"
#include "vfs/CemuVfs.h"

#include <algorithm>
#include <sys/stat.h>

namespace ps5::storage
{
	namespace files = SaveState::files;

	namespace
	{
		bool OneDrive(const fs::path& a, const fs::path& b)
		{
			struct stat first, second;
			return !ps5::vfs::IsVirtual(a) && !ps5::vfs::IsVirtual(b) && stat(a.c_str(), &first) == 0 && stat(b.c_str(), &second) == 0 && first.st_dev == second.st_dev;
		}
	}

	StateMove::StateMove(fs::path from, fs::path to, SaveState::Storage storage) : m_from(std::move(from)), m_to(std::move(to)), m_storage(std::move(storage))
	{
		m_thread = std::thread([this] { Copy(); });
	}

	StateMove::~StateMove()
	{
		m_cancel = true;
		if (m_thread.joinable())
			m_thread.join();
	}

	StateMove::Progress StateMove::Now() const
	{
		std::lock_guard lock(m_mutex);
		return m_progress;
	}

	void StateMove::Enter(Step step, const std::string& error)
	{
		std::lock_guard lock(m_mutex);
		m_progress.step = step;
		m_progress.error = error;
		m_progress.file.clear();
	}

	void StateMove::Copy()
	{
		// can it be written to at all?
		const fs::path probe = m_to / ".cemu-write-test";
		const std::span<const uint8> one(reinterpret_cast<const uint8*>("x"), 1);
		if (!files::MakeFolders(m_to) || !files::Write(m_storage, probe, {&one, 1}))
			return Enter(Step::Failed, "Cemu cannot write to it");
		files::Remove(probe);

		std::vector<files::Entry> folders;
		uint64 total = 0;
		int stayed = 0;
		if (!m_from.empty())
			files::List(m_from, folders);
		const bool oneDrive = !m_from.empty() && OneDrive(m_from, m_to);
		for (const files::Entry& folder : folders)
		{
			Game game{folder.name};
			std::vector<files::Entry> there;
			if (!folder.folder)
				continue;
			if (!files::List(m_from / _utf8ToPath(folder.name), game.files))
				return Enter(Step::Failed, "the save states could not be read");
			std::erase_if(game.files, [](const files::Entry& file) { return file.folder || file.name.ends_with(".new"); });
			if (game.files.empty())
				continue;
			// the packs before the states that name them
			std::ranges::stable_partition(game.files, [](const files::Entry& file) { return file.name.ends_with(".pack"); });
			files::List(m_to / _utf8ToPath(folder.name), there);
			if (std::ranges::any_of(there, [](const files::Entry& file) { return file.name.ends_with(".state"); }))
			{
				stayed++;
				continue;
			}
			game.rename = oneDrive;
			for (const files::Entry& file : game.files)
				total += oneDrive ? 0 : file.size;
			m_games.push_back(std::move(game));
		}
		constexpr uint64 kLeaveFree = 64 * 1024 * 1024;
		if (uint64 free = 0; total && m_storage.free && m_storage.free(m_to, free) && free < total + kLeaveFree)
			return Enter(Step::Failed, "it needs " + std::to_string((total + kLeaveFree) / 1000000 + 1) + " MB, and " + std::to_string(free / 1000000) + " MB are free");
		{
			std::lock_guard lock(m_mutex);
			m_progress.step = Step::Copying;
			m_progress.total = total;
			m_progress.stayed = stayed;
		}
		for (Game& game : m_games)
			if (!game.rename && !CopyGame(game))
			{
				Undo();
				return Enter(Step::Failed, m_cancel ? "the move was cancelled" : "a save state could not be copied");
			}
		if (m_cancel)
		{
			Undo();
			return Enter(Step::Failed, "the move was cancelled");
		}
		Enter(Step::Copied);
	}

	bool StateMove::CopyGame(Game& game)
	{
		const fs::path name = _utf8ToPath(game.name);
		if (!files::MakeFolders(m_to / name))
			return false;

		uint64 done = Now().bytes;
		for (const files::Entry& file : game.files)
		{
			std::unique_ptr<FileStream> source(FileStream::openFile2(m_from / name / _utf8ToPath(file.name)));
			if (!source || source->GetSize() != file.size)
				return false;
			{
				std::lock_guard lock(m_mutex);
				m_progress.file = game.name + "/" + file.name;
			}
			if (!files::Write(m_storage, m_to / name / _utf8ToPath(file.name), file.size, [&](void* to, size_t size, uint64 offset) {
					if (m_cancel)
						return false;
					source->SetPosition(offset);
					if (source->readData(to, static_cast<uint32>(size)) != size)
						return false;
					std::lock_guard lock(m_mutex);
					m_progress.bytes = done + offset + size;
					return true;
				}))
				return false;
			game.copied++;
			done += file.size;
		}
		return true;
	}

	// what was copied goes again
	void StateMove::Undo()
	{
		for (const Game& game : m_games)
		{
			const fs::path folder = m_to / _utf8ToPath(game.name);
			for (size_t i = 0; i < game.copied; i++)
				files::Remove(folder / _utf8ToPath(game.files[i].name));
			if (!game.rename)
				files::Remove(folder, true); // when it is empty
		}
	}

	void StateMove::Finish()
	{
		if (m_thread.joinable())
			m_thread.join();
		Enter(Step::Removing);
		m_thread = std::thread([this] { Remove(); });
	}

	void StateMove::Remove()
	{
		int moved = 0;
		for (const Game& game : m_games)
		{
			const fs::path name = _utf8ToPath(game.name), old = m_from / name;
			bool right = true;
			if (game.rename)
			{
				files::MakeFolders(m_to / name);
				std::error_code ec;
				for (const files::Entry& file : game.files)
				{
					fs::rename(old / _utf8ToPath(file.name), m_to / name / _utf8ToPath(file.name), ec);
					right &= !ec;
				}
			}
			else // the states before the packs they name
				for (size_t i = game.files.size(); i-- > 0;)
					files::Remove(old / _utf8ToPath(game.files[i].name));
			files::Remove(old, true); // when it is empty
			moved += right;
		}
		std::lock_guard lock(m_mutex);
		m_progress.moved = moved;
		m_progress.step = Step::Done;
	}
}
