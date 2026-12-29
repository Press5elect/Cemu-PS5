// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - where the save states are kept. See StateFolder.h.

#include "frontend/StateFolder.h"

#include "diag/bootlog.h"
#include "frontend/DataFolderServices.h"
#include "frontend/LauncherConfig.h"
#include "frontend/ModServices.h" // ConsoleFiles
#include "vfs/ps5_shares.h"
#include "storage/DataFolder.h"
#include "storage/StateMove.h"
#include "sys/Sandbox.h"
#include "vfs/CemuVfs.h"

#include "Cafe/CafeSystem.h"
#include "config/ActiveSettings.h"
#include "util/helpers/helpers.h"

#include <memory>

namespace ps5::frontend
{
	namespace
	{
		using ps5::ui::DataFolderStage;
		using ps5::storage::DataFolder;

		constexpr const char* kFolder = "/saveStates";

		bool OnShare(const std::string& path) { return path == "/smb" || path.starts_with("/smb/"); }

		// A chosen folder where it is now: itself, or the same one on another USB port. "" when not there.
		std::string Located(const std::string& chosen)
		{
			if (OnShare(chosen))
				return ps5::vfs::IsVirtual(_utf8ToPath(chosen)) ? chosen : std::string();
			std::error_code ec;
			if (!chosen.starts_with("/mnt/"))
				return chosen;
			const size_t rest = chosen.find('/', 5);
			const std::string drive = chosen.substr(0, rest), below = rest == std::string::npos ? "" : chosen.substr(rest);
			if (DataFolder::Mounted(drive) && fs::is_directory(_utf8ToPath(chosen), ec))
				return chosen;
			if (!chosen.starts_with("/mnt/usb"))
				return {};
			std::string found;
			for (int port = 0; port < 8; ++port)
			{
				const std::string other = "/mnt/usb" + std::to_string(port);
				if (!DataFolder::Mounted(other) || !fs::is_directory(_utf8ToPath(other + below + kFolder), ec))
					continue;
				if (!found.empty())
					return {}; // two: the player says which
				found = other + below;
			}
			return found;
		}

		std::string WithData() { return _pathToUtf8(ActiveSettings::GetUserDataPath("saveStates")); }
		std::string RootOf(const std::string& chosen) { return chosen.empty() ? WithData() : chosen + kFolder; }

		std::unique_ptr<ps5::storage::StateMove> s_move;
		std::string s_target; // chosen, "" with Cemu's data
		ps5::ui::DataFolderStatus s_status;
	}

	std::string StateRoot()
	{
		const std::string chosen = SaveStateFolder(), there = chosen.empty() ? chosen : Located(chosen);
		return RootOf(there.empty() ? chosen : there);
	}

	std::string MissingStateFolder()
	{
		const std::string chosen = SaveStateFolder();
		return chosen.empty() || !Located(chosen).empty() ? std::string() : chosen;
	}

	bool StatesSlow() { return OnShare(SaveStateFolder()); }

	SaveState::Storage ConsoleStorage()
	{
		const ps5::mods::Files files = ConsoleFiles();
		SaveState::Storage storage;
		storage.write = files.write;
		storage.replace = [replace = files.replace](const fs::path& from, const fs::path& to) { return replace(_pathToUtf8(from), _pathToUtf8(to)); };
		storage.free = [free = files.free](const fs::path& folder, uint64& bytes) {
			uint64_t left = 0;
			const bool known = !OnShare(_pathToUtf8(folder)) && free(_pathToUtf8(folder), left); // a share does not say
			bytes = left;
			return known;
		};
		return storage;
	}

	std::vector<ps5::ui::DataPlace> StatePlaces()
	{
		using Place = ps5::ui::FolderPlace;
		const std::string chosen = SaveStateFolder(), now = chosen.empty() ? chosen : Located(chosen);
		std::vector<ps5::ui::DataPlace> places;
		const ps5::ui::DataFolderNow data = GetDataFolder();
		places.push_back({"With Cemu's Data", "", data.free, chosen.empty(), Place::Console});
		for (ps5::ui::DataPlace place : DataPlaces())
			if (place.path != data.path)
			{
				place.current = !now.empty() && place.path == now;
				places.push_back(std::move(place));
			}
		for (const PS5Shares::Share& share : PS5Shares::Current().shares)
			if (!share.mount.empty())
				places.push_back({share.name + " (share)", share.mount + "/Cemu", "", now == share.mount + "/Cemu", Place::Share});
		if (!now.empty() && std::ranges::none_of(places, [](const auto& place) { return place.current; }))
			places.push_back({"The folder in use", now, "", true, OnShare(now) ? Place::Share : Place::Console});
		return places;
	}

	bool ChooseStateFolder(const std::string& path, std::string& error)
	{
		if (CafeSystem::IsTitleRunning() || s_move)
			return false;
		s_target = path == GetDataFolder().path ? std::string() : path;
		s_status = {};
		if (RootOf(s_target) == StateRoot() && MissingStateFolder().empty())
		{
			error = "The save states are kept there already.";
			return false;
		}
		if (path == "/smb")
		{
			error = "Choose one of the shares.";
			return false;
		}
		const std::string from = MissingStateFolder().empty() ? StateRoot() : std::string();
		ps5::bootlog::Line("states: from %s to %s", from.empty() ? "a folder that is not there now" : from.c_str(), RootOf(s_target).c_str());
		s_status.stage = DataFolderStage::Checking;
		s_move = std::make_unique<ps5::storage::StateMove>(_utf8ToPath(from), _utf8ToPath(RootOf(s_target)), ConsoleStorage());
		return true;
	}

	ps5::ui::DataFolderStatus PollStateFolder()
	{
		s_status.target = RootOf(s_target);
		if (!s_move)
			return s_status;
		using Step = ps5::storage::StateMove::Step;
		const auto progress = s_move->Now();
		s_status.bytes = progress.bytes;
		s_status.total = progress.total;
		s_status.file = progress.file;
		switch (progress.step)
		{
		case Step::Looking: s_status.stage = DataFolderStage::Checking; break;
		case Step::Copying: s_status.stage = DataFolderStage::Moving; break;
		case Step::Copied: // all of them are there: from here on it is the folder
			if (!SetSaveStateFolder(s_target))
				ps5::bootlog::Line("states: the setting could NOT be saved");
			s_status.stage = DataFolderStage::Removing;
			s_move->Finish();
			break;
		case Step::Removing: s_status.stage = DataFolderStage::Removing; break;
		case Step::Done:
			s_status = {.stage = DataFolderStage::Done, .message = "The save states are kept in " + RootOf(s_target) + "." +
				(progress.stayed ? " Those of " + std::to_string(progress.stayed) + (progress.stayed == 1 ? " game" : " games") + " stay where they were: the folder has save states of the same game already." : "")};
			ps5::bootlog::Line("states: moved %d games, %d stayed", progress.moved, progress.stayed);
			s_move.reset();
			break;
		case Step::Failed:
			s_status = {.stage = DataFolderStage::Failed, .message = "The folder cannot be used: " + progress.error + ". The save states are where they were."};
			ps5::bootlog::Line("states: not moved: %s", progress.error.c_str());
			s_move.reset();
			break;
		}
		return s_status;
	}

	void CancelStateFolder()
	{
		if (s_move)
			s_move->Cancel();
		else
			s_status = {};
	}

	void DataFolderChanged()
	{
		if (!SaveStateFolder().empty() && SaveStateFolder() == GetDataFolder().path)
			SetSaveStateFolder("");
	}
}
