// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the data folder with Cemu. See DataFolderServices.h.
#include "frontend/DataFolderServices.h"

#include "diag/bootlog.h"
#include "frontend/CemuLibrary.h" // AccountsLock
#include "frontend/GraphicPackServices.h"
#include "frontend/ModServices.h"
#include "frontend/StateFolder.h"
#include "frontend/ShaderCacheServices.h"
#include "frontend/UpdateServices.h"
#include "frontend/Init.h"
#include "frontend/LauncherConfig.h"
#include "storage/DataFolder.h"
#include "sys/Sandbox.h"
#include "vfs/CemuVfs.h"
#include "vulkan/RadvEnv.h"

#include "Cafe/Account/Account.h"
#include "Cafe/CafeSystem.h"
#include "Cafe/Filesystem/FST/KeyCache.h"
#include "Cafe/TitleList/SaveList.h"
#include "Cafe/TitleList/TitleList.h"
#include "config/ActiveSettings.h"
#include "config/CemuConfig.h"
#include "config/LaunchSettings.h"
#include "util/helpers/helpers.h"

#include <atomic>
#include <memory>
#include <thread>

namespace ps5::frontend
{
	namespace
	{
		using ps5::ui::DataFolderStage;

		// What a new installation makes at its first start (the MLC's empty folders, the default account, the
		// commented keys.txt) is well below this: nothing worth a question.
		constexpr uint64_t kWorthAsking = 1ull << 20;

		std::unique_ptr<ps5::storage::DataFolder> s_data;
		std::string s_missing;

		// The choice under way (the launcher's thread; the measuring thread writes the two counts and `measured`).
		struct Choice
		{
			std::string target;
			std::thread measure;
			std::atomic<bool> measured{false};
			uint64_t have = 0, there = 0;
			bool move = false; // begins once the title list's scan has ended
			ps5::ui::DataFolderStatus status;
		};
		Choice s_choice;

		void EndMeasure()
		{
			if (s_choice.measure.joinable())
				s_choice.measure.join();
		}

		// A path of Cemu's settings that pointed into a part that moved
		bool Follow(std::string& path, const std::string& from, const std::string& to)
		{
			for (const char* part : ps5::storage::DataFolder::Parts())
			{
				const std::string old = from + "/" + part;
				if (path == old || path.rfind(old + "/", 0) == 0)
				{
					path = to + "/" + part + path.substr(old.size());
					return true;
				}
			}
			return false;
		}

		// Cemu in the data folder as it is now.
		void Apply(const std::string& from, bool moved, void (*rescan)())
		{
			const std::string to = s_data->Current();
			s_missing.clear();
			const fs::path folder = _utf8ToPath(to);
			ActiveSettings::PS5SetDataFolder(folder, folder / "cache");
			DataFolderChanged();
			auto& config = GetConfig();
			bool changed = false;
			if (moved)
			{
				std::string mlc = config.mlc_path.GetValue();
				if (!mlc.empty() && Follow(mlc, from, to))
				{
					config.mlc_path = mlc == to + "/mlc01" ? std::string() : mlc;
					changed = true;
				}
				for (std::string& path : config.game_paths)
					changed |= Follow(path, from, to);
				std::vector<std::string> packs = GraphicPackFolders();
				bool packsChanged = false;
				for (std::string& path : packs)
					packsChanged |= Follow(path, from, to);
				if (packsChanged)
					SetGraphicPackFolders(packs);
			}
			if (changed)
				GetConfigHandle().Save();
			// the default MLC used for this start in place of a Custom MLC path that is not there (Init.cpp)
			if (LaunchSettings::GetMLCPath().has_value())
				LaunchSettings::PS5SetMLCPathForThisStart(ActiveSettings::GetDefaultMLCPath());
			if (!PrepareMlc())
				ps5::bootlog::Line("data: Cemu failed to write to the mlc directory. The path is: %s", _pathToUtf8(ActiveSettings::GetMlcPath()).c_str());
			std::error_code ec;
			if (LauncherSettings().shaderDump)
				fs::create_directories(ActiveSettings::GetUserDataPath("dump/shaders"), ec);
			ps5::vulkan::SetDriverCacheFolder(to.c_str());
			const fs::path mlc = ActiveSettings::GetMlcPath();
			{
				std::lock_guard lock(AccountsLock()); // as for a new Custom MLC path (FolderServices::SetMlcPath)
				Account::RefreshAccounts();
			}
			CafeTitleList::SetMLCPath(mlc);
			CafeSaveList::SetMLCPath(mlc);
			KeyCache_PS5Reload();
			rescan();
			CafeSaveList::Refresh();
			ReloadGraphicPacks("the data folder changed");
			ps5::bootlog::Line("data: Cemu's user data %s, cache %s, mlc01 %s", _pathToUtf8(ActiveSettings::GetUserDataPath()).c_str(),
							   _pathToUtf8(ActiveSettings::GetCachePath()).c_str(), _pathToUtf8(mlc).c_str());
		}

		void Finish(DataFolderStage stage, const std::string& message)
		{
			s_choice.status = {};
			s_choice.status.stage = stage;
			s_choice.status.message = message;
		}

		std::string FreeText(const std::string& path)
		{
			uint64_t free = 0;
			return ps5::storage::DataFolder::FreeBytes(path, free) ? ps5::ui::SizeText(free) + " free" : std::string();
		}
	}

	std::string DataFolderAtStart(const char* homeFolder)
	{
		s_data = std::make_unique<ps5::storage::DataFolder>(homeFolder, [](const std::string& line) { ps5::bootlog::Line("data: %s", line.c_str()); });
		const ps5::storage::DataFolder::Start start = s_data->Begin();
		s_missing = start.missing;
		return start.folder;
	}

	ps5::ui::DataFolderNow GetDataFolder()
	{
		ps5::ui::DataFolderNow now;
		now.path = s_data->Current();
		now.free = FreeText(now.path);
		now.chosen = !s_data->Chosen().empty();
		now.missing = s_missing;
		return now;
	}

	std::vector<ps5::ui::DataPlace> DataPlaces()
	{
		using Place = ps5::ui::FolderPlace;
		std::vector<ps5::ui::DataPlace> places;
		const std::string current = s_missing.empty() ? s_data->Current() : std::string();
		auto add = [&](const std::string& label, const std::string& path, const std::string& drive, Place::Kind kind) {
			places.push_back({label, path, FreeText(drive), path == current, kind});
		};
		add("Console Storage", s_data->Home(), "/data", Place::Console);
		for (const ps5::sys::Drive& drive : ps5::sys::Drives())
			if (ps5::storage::DataFolder::Mounted(drive.root))
				add(drive.label, drive.root + "/Cemu", drive.root, drive.removable ? Place::Usb : Place::Console);
		bool listed = current.empty();
		for (const auto& place : places)
			listed |= place.current;
		if (!listed)
			places.push_back({"The folder in use", current, FreeText(current), true, current.rfind("/mnt/usb", 0) == 0 ? Place::Usb : Place::Console});
		return places;
	}

	bool CheckDataFolder(const std::string& path, std::string& error)
	{
		if (CafeSystem::IsTitleRunning() || s_data->GetProgress().running)
			return false;
		if (path == "/smb" || path.rfind("/smb/", 0) == 0 || ps5::vfs::IsVirtual(_utf8ToPath(path)))
		{
			error = "A network share cannot hold Cemu's data. Choose a folder on the console or a drive.";
			return false;
		}
		std::string why;
		if (!s_data->Writable(path, why) || (path != s_data->Current() && !(why = s_data->Refusal(path)).empty()))
		{
			error = path + " cannot be used: " + why + ".";
			ps5::bootlog::Line("data: %s", error.c_str());
			return false;
		}
		EndMeasure();
		s_choice.target = path;
		s_choice.move = false;
		s_choice.have = s_choice.there = 0;
		s_choice.measured.store(path == s_data->Current());
		s_choice.status = {};
		s_choice.status.stage = DataFolderStage::Checking;
		if (!s_choice.measured.load())
			s_choice.measure = std::thread([path] {
				s_choice.have = s_data->Bytes(s_data->Current());
				s_choice.there = s_data->Bytes(path);
				s_choice.measured.store(true);
			});
		return true;
	}

	void MoveDataFolder()
	{
		s_choice.status = {};
		s_choice.status.stage = DataFolderStage::Moving;
		s_choice.status.total = s_choice.have;
		s_choice.move = true;
		// nothing reads or writes the folder while it moves: the packs' settings saved, a download ended
		GraphicPacks().Save();
		StopGraphicPackDownload(false);
		StopShaderCacheDownload(false);
		StopModWork();
		StopGameUpdate(false);
	}

	void UseDataFolder()
	{
		GraphicPacks().Save();
		StopGraphicPackDownload(false);
		StopShaderCacheDownload(false);
		StopModWork();
		StopGameUpdate(false);
		s_choice.status.stage = DataFolderStage::Using;
	}

	void CancelDataFolder()
	{
		if (s_choice.status.stage == DataFolderStage::Moving && !s_choice.move)
			s_data->Cancel(); // the move ends by itself, and says so
		else if (s_choice.status.stage == DataFolderStage::Moving)
		{
			s_choice.move = false; // not begun
			Finish(DataFolderStage::Failed, "Cancelled. Cemu's data is still in " + s_data->Current() + ".");
		}
		else if (s_choice.status.stage != DataFolderStage::Removing)
			s_choice.status = {};
	}

	bool RetryDataFolder()
	{
		const ps5::storage::DataFolder::Start start = s_data->Begin();
		if (!start.missing.empty())
			return false;
		s_choice.status = {};
		s_choice.status.stage = DataFolderStage::Returned;
		return true;
	}

	void DataFolderForNow()
	{
		ps5::bootlog::Line("data: the player goes on without %s for now", s_missing.c_str());
		s_missing.clear(); // asked once a start, not again after each game (the launcher is made anew then)
		s_choice.status = {};
	}

	ps5::ui::DataFolderStatus PollDataFolder(void (*rescan)())
	{
		ps5::ui::DataFolderStatus& status = s_choice.status;
		status.target = s_choice.target;
		switch (status.stage)
		{
		case DataFolderStage::Checking:
			if (!s_choice.measured.load())
				break;
			EndMeasure();
			status.have = s_choice.have;
			status.there = s_choice.there >= kWorthAsking ? s_choice.there : 0;
			ps5::bootlog::Line("data: %s: %llu KiB there, %llu KiB in %s", s_choice.target.c_str(), static_cast<unsigned long long>(s_choice.there >> 10),
							   static_cast<unsigned long long>(s_choice.have >> 10), s_data->Current().c_str());
			if (s_choice.target == s_data->Current() || (s_choice.have < kWorthAsking && s_choice.there >= kWorthAsking))
				UseDataFolder(); // the one in use, or a data folder of an earlier installation
			else if (s_choice.have < kWorthAsking)
				MoveDataFolder(); // a new installation: its empty MLC goes along
			else
				status.stage = DataFolderStage::Question;
			break;
		case DataFolderStage::Using:
		case DataFolderStage::Returned:
		{
			const bool returned = status.stage == DataFolderStage::Returned;
			const std::string from = _pathToUtf8(ActiveSettings::GetUserDataPath());
			std::string why;
			if (!returned && !s_data->Choose(s_choice.target, why))
			{
				Finish(DataFolderStage::Failed, "The folder cannot be used: " + why + ".");
				break;
			}
			if (s_data->Current() != from)
				Apply(from, false, rescan);
			s_missing.clear();
			Finish(DataFolderStage::Done, "Cemu keeps its data in " + s_data->Current() + ".");
			break;
		}
		case DataFolderStage::Moving:
		case DataFolderStage::Removing:
		{
			if (s_choice.move)
			{
				if (CafeTitleList::IsScanning())
					break; // it reads the MLC: the move begins when it has ended
				s_choice.move = false;
				if (!s_data->StartMove(s_choice.target))
				{
					Finish(DataFolderStage::Failed, "A move is under way already.");
					break;
				}
			}
			const ps5::storage::DataFolder::Progress p = s_data->GetProgress();
			if (!p.done)
			{
				status.stage = p.removing ? DataFolderStage::Removing : DataFolderStage::Moving;
				status.bytes = p.bytes;
				status.total = p.total;
				status.file = p.file;
				break;
			}
			s_data->Join();
			if (p.ok)
			{
				Apply(p.from, true, rescan);
				Finish(DataFolderStage::Done, "Cemu keeps its data in " + p.to + " now." + (p.note.empty() ? "" : " " + p.note));
			}
			else if (p.error == "cancelled")
				Finish(DataFolderStage::Failed, "Cancelled. Cemu's data is still in " + p.from + ". Moving it to the same folder again goes on where this stopped.");
			else
				Finish(DataFolderStage::Failed, "The data was not moved: " + p.error + ". It is still in " + p.from + ".");
			break;
		}
		default: break;
		}
		return status;
	}
}
