// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a made-up IFolderServices for the PC preview: Settings > Folders with invented game paths,
// shares, a folder/file tree and system files, so every page, the browser and the on-screen keyboard can
// be pictured without a console, a network or a real file system. This is a test tool, not part of the
// title.
#pragma once

#include "ui/Folders.h"

#include <algorithm>
#include <map>
#include <string>
#include <vector>

namespace ps5::preview
{
	class FakeFolderServices final : public ps5::ui::IFolderServices
	{
	public:
		FakeFolderServices()
		{
			m_gamePaths = {"/data/cemu/games", "/mnt/usb0/wiiu/games"};
			m_shares.push_back({"nas", "192.168.1.20", "Games/WiiU", "", "", false, "/smb/nas", "mounted"});
			m_shares.push_back({"shield", "192.168.1.31", "/volume1/wiiu", "", "", true, "", "not mounted"});
			// a small invented tree
			m_tree["/data"] = {{"cemu", true, 0}, {"system", true, 0}};
			m_tree["/data/cemu"] = {{"games", true, 0}, {"mlc01", true, 0}, {"keys.txt", false, 92}};
			m_tree["/data/cemu/games"] = {{"New Super Mario Bros U [ARPE01]", true, 0}, {"Game.wua", false, 1572864000ull}};
			m_tree["/mnt/usb0"] = {{"wiiu", true, 0}, {"keys", true, 0}, {"mods", true, 0}};
			m_tree["/mnt/usb0/mods"] = {{"HD Textures", true, 0}, {"New Courses.zip", false, 734003200ull}, {"readme.txt", false, 300}, {"Voices.ZIP", false, 52428800ull}};
			m_tree["/mnt/usb0/mods/HD Textures"] = {{"content", true, 0}};
			m_tree["/mnt/usb0/wiiu"] = {{"games", true, 0}};
			m_tree["/mnt/usb0/keys"] = {{"keys.txt", false, 92}, {"otp.bin", false, 1024}, {"seeprom.bin", false, 512}};
			m_tree["/smb/nas"] = {{"WiiU", true, 0}};
			m_tree["/smb/nas/WiiU"] = {{"Game A [ARPE01]", true, 0}, {"Game B [BRPE01]", true, 0}};
			m_tree["/mnt/ext1"] = {{"Player.ffsd", false, 96}, {"notes.txt", false, 300}};
			RebuildSystemFiles();
		}

		std::vector<ps5::ui::FolderPlace> Places() override
		{
			using K = ps5::ui::FolderPlace;
			std::vector<ps5::ui::FolderPlace> p;
			p.push_back({"Console Storage", "/data", K::Console});
			p.push_back({"USB Drive 1", "/mnt/usb0", K::Usb});
			p.push_back({"M.2 Storage", "/mnt/ext1", K::Console});
			p.push_back({"nas (share)", "/smb/nas", K::Share});
			return p;
		}

		bool List(const std::string& path, bool foldersOnly, std::vector<ps5::ui::FsEntry>& out, std::string& error) override
		{
			auto it = m_tree.find(path);
			if (it == m_tree.end())
			{
				error = "This folder could not be read.";
				return false;
			}
			for (const ps5::ui::FsEntry& e : it->second)
				if (!foldersOnly || e.isDirectory)
					out.push_back(e);
			return true;
		}
		bool ListsSlowly(const std::string& path) override { return path.rfind("/smb", 0) == 0; }

		std::vector<std::string> GamePaths() override { return m_gamePaths; }
		void AddGamePath(const std::string& path) override
		{
			if (std::find(m_gamePaths.begin(), m_gamePaths.end(), path) == m_gamePaths.end())
				m_gamePaths.push_back(path);
		}
		void RemoveGamePath(const std::string& path) override
		{
			m_gamePaths.erase(std::remove(m_gamePaths.begin(), m_gamePaths.end(), path), m_gamePaths.end());
		}
		void RescanGames() override {}

		std::vector<std::string> GraphicPackFolders() override { return m_packFolders; }
		void AddGraphicPackFolder(const std::string& path) override { m_packFolders.push_back(path); }
		void RemoveGraphicPackFolder(const std::string& path) override
		{
			m_packFolders.erase(std::remove(m_packFolders.begin(), m_packFolders.end(), path), m_packFolders.end());
		}
		std::vector<std::string> m_packFolders{"/mnt/usb0/graphic-packs"};

		std::string MlcPath() override { return m_mlc; }
		std::string DefaultMlcPath() override { return "/data/cemu/mlc01"; }
		bool SetMlcPath(const std::string& path, std::string& error) override
		{
			if (ListsSlowly(path))
			{
				error = "A network share cannot hold the MLC. Choose a folder on the console or a USB drive.";
				return false;
			}
			m_mlc = path;
			return true;
		}

		// The save states' folder: moved in 20 polls
		std::string stateFolder; // "" with Cemu's data
		std::string stateGone;
		bool holdStates = false;
		int stateMoves = 0, statePolls = 0;
		std::string m_stateTarget;
		ps5::ui::DataFolderStatus m_stateStatus;
		std::string StateRootOf(const std::string& folder) { return (folder.empty() ? data.path : folder) + "/saveStates"; }
		std::vector<ps5::ui::DataPlace> StatePlaces() override
		{
			using K = ps5::ui::FolderPlace;
			std::vector<ps5::ui::DataPlace> places{{"Data Folder", "", "412 GB free", stateFolder.empty(), K::Console}};
			for (auto& place : DataPlaces())
				if (place.path != data.path)
				{
					place.current = place.path == stateFolder;
					places.push_back(place);
				}
			places.push_back({"NAS (share)", "/smb/NAS/Cemu", "", stateFolder == "/smb/NAS/Cemu", K::Share});
			return places;
		}
		std::string StateFolder() override { return StateRootOf(stateFolder); }
		std::string MissingStateFolder() override { return stateGone; }
		bool ChooseStateFolder(const std::string& path, std::string& error) override
		{
			if (path == stateFolder)
			{
				error = "The save states are kept there already.";
				return false;
			}
			m_stateTarget = path;
			statePolls = 0;
			m_stateStatus = {};
			m_stateStatus.stage = ps5::ui::DataFolderStage::Checking;
			return true;
		}
		ps5::ui::DataFolderStatus PollStateFolder() override
		{
			using Stage = ps5::ui::DataFolderStage;
			m_stateStatus.target = StateRootOf(m_stateTarget);
			if (m_stateStatus.stage == Stage::Checking || m_stateStatus.stage == Stage::Moving)
			{
				m_stateStatus.stage = Stage::Moving;
				m_stateStatus.total = 1ull << 30;
				m_stateStatus.bytes = m_stateStatus.total * static_cast<uint64_t>(statePolls = holdStates ? 12 : statePolls + 1) / 20;
				m_stateStatus.file = "0005000010100000/shared1.pack";
				if (statePolls == 20)
				{
					stateFolder = m_stateTarget;
					stateGone.clear();
					++stateMoves;
					m_stateStatus = {};
					m_stateStatus.stage = Stage::Done;
					m_stateStatus.message = "The save states are kept in " + StateRootOf(stateFolder) + ".";
				}
			}
			return m_stateStatus;
		}
		void CancelStateFolder() override { m_stateStatus = {}; }
		std::string nfcFolder;
		std::string NfcFolder() override { return nfcFolder; }
		std::string DefaultNfcFolder() override { return "/data/cemu/nfc"; }
		void SetNfcFolder(const std::string& path) override { nfcFolder = path; }

		// The data folder: measured in 3 polls, moved in 40, the old copy deleted in 10 (unless held).
		ps5::ui::DataFolderNow data{"/data/cemu", "412 GB free", true, ""};
		uint64_t dataHave = 3ull << 30, dataThere = 0;
		bool holdData = false, driveBack = false;
		int dataMoves = 0, dataUses = 0, dataForNow = 0;
		ps5::ui::DataFolderNow DataFolder() override { return data; }
		std::vector<ps5::ui::DataPlace> DataPlaces() override
		{
			using K = ps5::ui::FolderPlace;
			return {{"Console Storage", "/data/cemu", "412 GB free", data.path == "/data/cemu", K::Console},
					{"USB Drive 1", "/mnt/usb0/Cemu", "831 GB free", data.path == "/mnt/usb0/Cemu", K::Usb},
					{"M.2 Storage", "/mnt/ext1/Cemu", "1204 GB free", data.path == "/mnt/ext1/Cemu", K::Console}};
		}
		bool CheckDataFolder(const std::string& path, std::string& error) override
		{
			if (ListsSlowly(path))
			{
				error = "A network share cannot hold the data folder. Choose a folder on the console or a drive.";
				return false;
			}
			m_data = {};
			m_data.target = path;
			m_data.stage = ps5::ui::DataFolderStage::Checking;
			m_dataPolls = 0;
			return true;
		}
		void MoveDataFolder() override
		{
			++dataMoves;
			m_data.stage = ps5::ui::DataFolderStage::Moving;
			m_data.total = dataHave;
			m_data.file = "mlc01/usr/save/00050000/10100000/user/common/save.dat";
			m_dataPolls = 0;
		}
		void UseDataFolder() override
		{
			++dataUses;
			DataDone("Cemu keeps its data in " + m_data.target + ".");
		}
		void CancelDataFolder() override
		{
			if (m_data.stage != ps5::ui::DataFolderStage::Moving)
			{
				m_data = {};
				return;
			}
			m_data.stage = ps5::ui::DataFolderStage::Failed;
			m_data.message = "Cancelled. Your data is still in " + data.path + ". Moving it to the same folder again goes on where this stopped.";
		}
		bool RetryDataFolder() override
		{
			if (!driveBack)
				return false;
			m_data.target = data.missing;
			DataDone("Cemu keeps its data in " + data.missing + ".");
			return true;
		}
		void DataFolderForNow() override { ++dataForNow; }
		ps5::ui::DataFolderStatus PollDataFolder() override
		{
			using Stage = ps5::ui::DataFolderStage;
			if (!holdData)
				++m_dataPolls;
			if (m_data.stage == Stage::Checking && m_dataPolls >= 3)
			{
				m_data.have = dataHave;
				m_data.there = dataThere;
				if (m_data.target == data.path || dataHave < (1u << 20))
					UseDataFolder();
				else
					m_data.stage = Stage::Question;
			}
			else if (m_data.stage == Stage::Moving || m_data.stage == Stage::Removing)
			{
				const int steps = m_data.stage == Stage::Moving ? 40 : 10;
				m_data.bytes = m_data.total * static_cast<uint64_t>(std::min(m_dataPolls, steps)) / static_cast<uint64_t>(steps);
				if (m_dataPolls >= steps && m_data.stage == Stage::Moving)
				{
					m_data.stage = Stage::Removing;
					m_dataPolls = 0;
				}
				else if (m_dataPolls >= steps)
					DataDone("Cemu keeps its data in " + m_data.target + " now.");
			}
			return m_data;
		}

		std::vector<ps5::ui::AccountRow> accounts{{0x80000001, "default", "", 0, "", 0, "NN", true, false}};
		int accountChanges = 0;
		ps5::ui::AccountRow* AccountOf(uint32_t id)
		{
			for (auto& a : accounts)
				if (a.persistentId == id)
					return &a;
			return nullptr;
		}
		std::vector<ps5::ui::AccountRow> Accounts() override { return accounts; }
		std::vector<ps5::ui::CountryRow> Countries() override { return {{0, "NN"}, {1, "JP"}, {49, "US"}, {97, "PL"}, {110, "GB"}}; }
		ps5::ui::OnlineRow online{0, false, false, false, false, "Online play is not set up. It needs files from your own Wii U."};
		ps5::ui::OnlineRow Online() override { return online; }
		bool SetNetworkService(int service, std::string& error) override
		{
			if (service && !online.ready)
			{
				error = online.problem;
				return false;
			}
			online.service = service;
			return true;
		}
		bool SignOut(uint32_t, std::string&) override
		{
			online.accountId.clear();
			online.ready = false;
			online.service = 0;
			online.problem = "Not signed in. Choose Pretendo Network ID below.";
			return true;
		}
		bool ChooseAccount(uint32_t id, std::string&) override
		{
			for (auto& a : accounts)
				a.active = a.persistentId == id;
			++accountChanges;
			return true;
		}
		bool CreateAccount(const std::string& name, std::string& error) override
		{
			if (name.empty())
			{
				error = "Account name may not be empty!";
				return false;
			}
			const uint32_t id = accounts.back().persistentId + 1;
			accounts.push_back({id, name, "", 0, "", 0, "NN", false, false});
			return ChooseAccount(id, error);
		}
		bool DeleteAccount(uint32_t id, std::string& error) override
		{
			std::erase_if(accounts, [&](const ps5::ui::AccountRow& a) { return a.persistentId == id; });
			return ChooseAccount(accounts.front().persistentId, error);
		}
		bool SaveAccount(const ps5::ui::AccountRow& account, std::string&) override
		{
			*AccountOf(account.persistentId) = account;
			for (const auto& c : Countries())
				if (c.index == account.country)
					AccountOf(account.persistentId)->countryCode = c.code;
			++accountChanges;
			return true;
		}
		bool askAccount = false; // a first start
		int accountAnswers = 0;
		bool AccountQuestion() override { return askAccount && accountAnswers == 0; }
		void AccountAnswered() override { ++accountAnswers; }
		bool DefaultMii(uint32_t id, std::string&) override
		{
			AccountOf(id)->ownMii = false;
			++accountChanges;
			return true;
		}

		std::vector<ps5::ui::ShareRow> Shares() override { return m_shares; }
		ps5::ui::ShareAccount DefaultAccount() override { return m_account; }
		void SetDefaultAccount(const ps5::ui::ShareAccount& account) override
		{
			m_account = account;
			++accountSaves;
		}
		bool SaveShare(int index, const ps5::ui::ShareRow& share, std::string& error) override
		{
			++shareSaves;
			lastSaved = share;
			if (share.host.empty() || share.path.empty())
			{
				error = "A share needs a server and a share or export.";
				return false;
			}
			ps5::ui::ShareRow row = share;
			if (row.name.empty())
				row.name = share.host;
			row.mount = "/smb/" + row.name;
			row.status = "mounted";
			if (index < 0 || index >= static_cast<int>(m_shares.size()))
				m_shares.push_back(row);
			else
				m_shares[index] = row;
			return true;
		}
		void RemoveShare(int index) override
		{
			if (index >= 0 && index < static_cast<int>(m_shares.size()))
				m_shares.erase(m_shares.begin() + index);
		}

		std::vector<ps5::ui::SystemFileRow> SystemFiles() override { return m_systemFiles; }
		bool RestoreSystemFile(const std::string& id, std::string& error) override
		{
			if (!(m_supplied.count(id) && m_supplied[id]))
			{
				error = "Only a file copied in here can be restored.";
				return false;
			}
			m_supplied[id] = false;
			++restores;
			RebuildSystemFiles();
			return true;
		}

		int StartJob(const JobRequest& job) override
		{
			Job j;
			j.kind = job.kind;
			j.remaining = 6; // a few frames of "working..."
			kinds.push_back(job.kind);
			lastJob = job;
			if (job.kind == ps5::ui::FolderJobKind::TestShare)
				j.result = {true, "It works: Cemu can read the share.", {}};
			else if (job.kind == ps5::ui::FolderJobKind::DiscoverServers)
			{
				// a NAS with both, an NFS-only server without a NetBIOS name, a Windows PC; then made-up ones
				if (!noServers)
				{
					j.result.servers = {{"192.168.1.20", "NAS", true, true}, {"192.168.1.31", "", false, true}, {"192.168.1.40", "DESKTOP-PC", true, false}};
					for (int i = 0; i < moreServers; ++i)
						j.result.servers.push_back({"192.168.1." + std::to_string(100 + i), "PC-" + std::to_string(i + 1), true, false});
				}
				j.result.ok = !j.result.servers.empty();
				j.result.message = j.result.ok ? "Found " + std::to_string(j.result.servers.size()) + " servers." : "No file servers answered.";
			}
			else if (job.kind == ps5::ui::FolderJobKind::ListShares)
			{
				if (noShares)
					j.result = {true, job.share.nfs ? "0 exports." : "0 shares.", {}};
				else if (job.share.nfs)
					j.result = {true, "2 exports.", {"/volume1/games", "/volume1/media"}};
				else
					j.result = {true, "3 shares.", {"Games", "Media", "Public"}};
			}
			else if (job.kind == ps5::ui::FolderJobKind::ListFolder)
			{
				std::string error;
				j.result.ok = List(job.path, job.foldersOnly, j.result.entries, error);
				j.result.message = error;
			}
			else if (job.kind == ps5::ui::FolderJobKind::ReadMii)
			{
				j.result.ok = job.path.ends_with(".ffsd");
				j.result.message = j.result.ok ? "" : "This is not a Mii file (.ffsd or .cfsd: 96 bytes with a right checksum).";
				if (j.result.ok)
					AccountOf(job.persistentId)->ownMii = true;
			}
			else if (job.kind == ps5::ui::FolderJobKind::FindOnlineFiles)
			{
				online.files = online.started = true;
				online.problem = "Not signed in. Choose Pretendo Network ID below.";
				j.result = {true, "Copied otp.bin, seeprom.bin and 49 certificate files. " + online.problem, {}};
			}
			else if (job.kind == ps5::ui::FolderJobKind::SignIn)
			{
				if (job.password != "qqw") // typed by the walk
					j.result = {false, "The password is wrong.", {}};
				else
				{
					online.accountId = job.signInId;
					online.ready = true;
					online.service = 2;
					online.problem.clear();
					j.result = {true, "", {}};
				}
			}
			else if (job.kind == ps5::ui::FolderJobKind::CopySystemFile)
			{
				m_supplied[job.systemFileId] = true;
				RebuildSystemFiles();
				j.result = {true, "Copied to the console.", {}};
			}
			const int token = m_next++;
			m_jobs[token] = j;
			return token;
		}
		bool PollJob(int token, ps5::ui::FolderJobResult& out) override
		{
			auto it = m_jobs.find(token);
			if (it == m_jobs.end())
				return false;
			if (it->second.remaining-- > 0)
				return false;
			out = it->second.result;
			m_jobs.erase(it);
			return true;
		}
		void CancelJob(int token) override { m_jobs.erase(token); }
		// the jobs asked for and neither ended nor cancelled
		size_t Running() const { return m_jobs.size(); }

		// what the screens asked for (the preview's Folders checks)
		int shareSaves = 0;
		int accountSaves = 0;
		int restores = 0;
		std::vector<ps5::ui::FolderJobKind> kinds;
		JobRequest lastJob;            // the last job asked for
		ps5::ui::ShareRow lastSaved;   // the last share saved
		bool noServers = false;        // DiscoverServers finds nothing
		int moreServers = 0;           // DiscoverServers finds this many more (a long list)
		bool noShares = false;         // ListShares lists nothing

		// a file copied in already (as the console would list it)
		void Supply(const std::string& id)
		{
			m_supplied[id] = true;
			RebuildSystemFiles();
		}

	private:
		void DataDone(const std::string& message)
		{
			m_data.stage = ps5::ui::DataFolderStage::Done;
			m_data.message = message;
			data.path = m_data.target;
			data.chosen = true;
			data.missing.clear();
		}
		ps5::ui::DataFolderStatus m_data;
		int m_dataPolls = 0;
		void RebuildSystemFiles()
		{
			m_systemFiles.clear();
			// Restore is offered for a file copied in here only (FolderServices: system-files.txt)
			auto add = [&](const char* id, const char* label, const char* defNote) {
				const bool on = m_supplied.count(id) && m_supplied[id];
				m_systemFiles.push_back({id, label, on ? "supplied" : defNote, on, on});
			};
			add("keys", "keys.txt", "default (commented)");
			add("CafeStd", "Shared Font (Standard)", "default");
			add("CafeCn", "Shared Font (Chinese)", "default");
			add("CafeKr", "Shared Font (Korean)", "default");
			add("CafeTw", "Shared Font (Taiwanese)", "default");
			add("otp", "otp.bin", "not set");
			add("seeprom", "seeprom.bin", "not set");
			for (const char* name : {"FFLResHigh", "FFLResHighLG", "FFLResMiddle", "FFLResMiddleLG"})
				add(name, (std::string(name) + ".dat").c_str(), "not set");
		}

		struct Job
		{
			ps5::ui::FolderJobKind kind = ps5::ui::FolderJobKind::TestShare;
			int remaining = 0;
			ps5::ui::FolderJobResult result;
		};

		std::vector<std::string> m_gamePaths;
		std::string m_mlc;
		std::vector<ps5::ui::ShareRow> m_shares;
		ps5::ui::ShareAccount m_account;
		std::vector<ps5::ui::SystemFileRow> m_systemFiles;
		std::map<std::string, std::vector<ps5::ui::FsEntry>> m_tree;
		std::map<std::string, bool> m_supplied;
		std::map<int, Job> m_jobs;
		int m_next = 1;
	};
}
