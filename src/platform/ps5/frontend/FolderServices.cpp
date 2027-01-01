// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Settings > Folders on the console (FolderServices.h).

#include "frontend/FolderServices.h"
#include "frontend/DataFolderServices.h"
#include "frontend/GraphicPackServices.h"
#include "frontend/LauncherConfig.h"

#include "frontend/AccountServices.h"
#include "frontend/CemuLibrary.h" // AccountsLock
#include "frontend/KeysText.h"
#include "frontend/StateFolder.h"
#include "frontend/OnlineFiles.h"
#include "frontend/SystemFileCopy.h"
#include "storage/MiiFiles.h"
#include "sys/Sandbox.h"
#include "vfs/CemuVfs.h"
#include "vfs/ps5_shares.h"

#include "Cafe/Account/Account.h"
#include "Cafe/Filesystem/FST/KeyCache.h"
#include "Cafe/TitleList/SaveList.h"
#include "Cafe/TitleList/TitleList.h"
#include "config/ActiveSettings.h"
#include "config/CemuConfig.h"
#include "config/LaunchSettings.h"
#include "util/helpers/helpers.h" // _utf8ToPath / _pathToUtf8

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>

namespace fs = std::filesystem;

namespace ps5::frontend
{
	namespace
	{
		// One system file Cemu can use: where it lives and what it shows when it is not supplied.
		enum class SysFileKind { Data, Font, Mii };

		struct SysFileDef
		{
			const char* id;
			const char* label;
			const char* fileName; // under the data folder, or in the MLC's shared-font or Mii title
			SysFileKind kind;
			const char* defaultNote; // shown when the file is not supplied
		};

		const SysFileDef kSystemFiles[] = {
			{"keys", "keys.txt", "keys.txt", SysFileKind::Data, "default (commented)"},
			{"CafeStd", "Shared Font (Standard)", "CafeStd.ttf", SysFileKind::Font, "default"},
			{"CafeCn", "Shared Font (Chinese)", "CafeCn.ttf", SysFileKind::Font, "default"},
			{"CafeKr", "Shared Font (Korean)", "CafeKr.ttf", SysFileKind::Font, "default"},
			{"CafeTw", "Shared Font (Taiwanese)", "CafeTw.ttf", SysFileKind::Font, "default"},
			{"otp", "otp.bin", "otp.bin", SysFileKind::Data, "not set"},
			{"seeprom", "seeprom.bin", "seeprom.bin", SysFileKind::Data, "not set"},
			{"FFLResHigh", "FFLResHigh.dat", "FFLResHigh.dat", SysFileKind::Mii, "not set"},
			{"FFLResHighLG", "FFLResHighLG.dat", "FFLResHighLG.dat", SysFileKind::Mii, "not set"},
			{"FFLResMiddle", "FFLResMiddle.dat", "FFLResMiddle.dat", SysFileKind::Mii, "not set"},
			{"FFLResMiddleLG", "FFLResMiddleLG.dat", "FFLResMiddleLG.dat", SysFileKind::Mii, "not set"},
		};

		// The shared fonts override the MLC's system title (CafeSystem's LoadSharedData reads it there), so
		// a real font chosen in the settings is used in place of Cemu's substitute; the others sit in the
		// data folder next to keys.txt.
		fs::path SystemFileTarget(const SysFileDef& def)
		{
			if (def.kind == SysFileKind::Mii)
				return ActiveSettings::GetMlcPath() / ps5::mii::kFolder / def.fileName;
			if (def.kind == SysFileKind::Font)
				return ActiveSettings::GetMlcPath("sys/title/0005001b/10042400/content/{}", def.fileName);
			return ActiveSettings::GetUserDataPath(def.fileName);
		}

		// The targets Settings > Folders copied in (SystemFileCopy.h): Restore is offered for those only.
		fs::path CopiedInList()
		{
			return ActiveSettings::GetConfigPath("system-files.txt");
		}

		// keys.txt is "supplied" once it holds a key of the player's (KeysText.h: the example key on the
		// commented one Cemu makes does not count); the other files are supplied once they are there.
		bool KeysSupplied(const fs::path& path)
		{
			std::error_code ec;
			if (!fs::exists(path, ec))
				return false;
			std::vector<uint8_t> bytes;
			if (!ps5::vfs::ReadWholeFile(path, bytes, kMaxSystemFile))
				return false;
			return CountUserKeys(std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size())) > 0;
		}

		const SysFileDef* FindSystemFile(const std::string& id)
		{
			for (const SysFileDef& def : kSystemFiles)
				if (id == def.id)
					return &def;
			return nullptr;
		}

		// A network share path: the layer's, or under /smb whether or not it is mounted now.
		bool IsSharePath(const std::string& path)
		{
			return ps5::vfs::IsVirtual(_utf8ToPath(path)) || path == "/smb" || path.rfind("/smb/", 0) == 0;
		}

		PS5Shares::Share ToShare(const ps5::ui::ShareRow& row)
		{
			PS5Shares::Share s;
			s.name = row.name;
			s.nfs = row.nfs;
			s.host = row.host;
			s.path = row.path;
			s.user = row.user;
			s.password = row.password;
			return s;
		}

		// The default account the job is asked with, over a copy of the file made on the launcher's thread.
		PS5Shares::ShareFile WithAccount(const ps5::ui::ShareAccount& account)
		{
			PS5Shares::ShareFile file = PS5Shares::Current();
			file.user = account.user;
			file.password = account.password;
			file.uid = account.uid;
			file.gid = account.gid;
			return file;
		}
	}

	// ------------------------------------------------------------------ places and listing

	std::vector<ps5::ui::FolderPlace> FolderServices::Places()
	{
		using Place = ps5::ui::FolderPlace;
		std::vector<Place> places;
		// The console's data partition (where /data/cemu is); the title's own sandbox reaches it.
		places.push_back({"Console Storage", "/data", Place::Console});
		for (const ps5::sys::Drive& drive : ps5::sys::Drives())
			places.push_back({drive.label, drive.root, drive.removable ? Place::Usb : Place::Console});
		for (const PS5Shares::Share& s : PS5Shares::Current().shares)
			if (!s.mount.empty())
				places.push_back({s.name + " (share)", s.mount, Place::Share});
		return places;
	}

	bool FolderServices::List(const std::string& path, bool foldersOnly, std::vector<ps5::ui::FsEntry>& out, std::string& error)
	{
		std::vector<ps5::vfs::Entry> entries;
		std::error_code ec;
		if (!ps5::vfs::ListFolder(_utf8ToPath(path), entries, ec))
		{
			error = "This folder could not be read.";
			return false;
		}
		for (const ps5::vfs::Entry& e : entries)
		{
			if (foldersOnly && !e.isDirectory)
				continue;
			if (!e.name.empty() && e.name[0] == '.') // the hidden entries, "." and ".."
				continue;
			out.push_back({e.name, e.isDirectory, e.size});
		}
		return true;
	}

	bool FolderServices::ListsSlowly(const std::string& path)
	{
		return IsSharePath(path);
	}

	// ------------------------------------------------------------------ game paths and the MLC folder

	std::vector<std::string> FolderServices::GamePaths()
	{
		return GetConfig().game_paths;
	}

	void FolderServices::AddGamePath(const std::string& path)
	{
		auto& paths = GetConfig().game_paths;
		if (std::find(paths.begin(), paths.end(), path) == paths.end())
		{
			paths.push_back(path);
			GetConfigHandle().Save();
		}
	}

	void FolderServices::RemoveGamePath(const std::string& path)
	{
		auto& paths = GetConfig().game_paths;
		const auto it = std::find(paths.begin(), paths.end(), path);
		if (it != paths.end())
		{
			paths.erase(it);
			GetConfigHandle().Save();
		}
	}

	void FolderServices::RebuildScanPaths()
	{
		CafeTitleList::ClearScanPaths();
		for (const std::string& p : GetConfig().game_paths)
			CafeTitleList::AddScanPath(_utf8ToPath(p));
		// The game folders at the top of each USB drive when Search USB Drives is on (none when it is off, or
		// when the elevation did not succeed); ext0/ext1 only through Game Paths.
		for (const std::string& folder : ps5::sys::UsbGameFolders())
			CafeTitleList::AddScanPath(_utf8ToPath(folder));
		CafeTitleList::Refresh();
	}

	void FolderServices::RescanGames()
	{
		RebuildScanPaths();
	}

	std::vector<std::string> FolderServices::GraphicPackFolders()
	{
		return ps5::frontend::GraphicPackFolders();
	}

	void FolderServices::AddGraphicPackFolder(const std::string& path)
	{
		std::vector<std::string> folders = ps5::frontend::GraphicPackFolders();
		if (std::find(folders.begin(), folders.end(), path) != folders.end())
			return;
		folders.push_back(path);
		SetGraphicPackFolders(folders);
		ReloadGraphicPacks("a Graphic Pack Folder was added");
	}

	void FolderServices::RemoveGraphicPackFolder(const std::string& path)
	{
		std::vector<std::string> folders = ps5::frontend::GraphicPackFolders();
		folders.erase(std::remove(folders.begin(), folders.end(), path), folders.end());
		SetGraphicPackFolders(folders);
		ReloadGraphicPacks("a Graphic Pack Folder was removed");
	}

	std::vector<ps5::ui::DataPlace> FolderServices::StatePlaces() { return ps5::frontend::StatePlaces(); }
	std::string FolderServices::StateFolder() { return StateRoot(); }
	std::string FolderServices::MissingStateFolder() { return ps5::frontend::MissingStateFolder(); }
	bool FolderServices::ChooseStateFolder(const std::string& path, std::string& error) { return ps5::frontend::ChooseStateFolder(path, error); }
	ps5::ui::DataFolderStatus FolderServices::PollStateFolder() { return ps5::frontend::PollStateFolder(); }
	void FolderServices::CancelStateFolder() { ps5::frontend::CancelStateFolder(); }

	std::string FolderServices::NfcFolder() { return NfcTagFolder(); }
	std::string FolderServices::DefaultNfcFolder() { return _pathToUtf8(ActiveSettings::GetUserDataPath("nfc")); }
	void FolderServices::SetNfcFolder(const std::string& path) { SetNfcTagFolder(path); }

	std::string FolderServices::MlcPath()
	{
		return GetConfig().mlc_path.GetValue();
	}

	std::string FolderServices::DefaultMlcPath()
	{
		return _pathToUtf8(ActiveSettings::GetDefaultMLCPath());
	}

	bool FolderServices::SetMlcPath(const std::string& path, std::string& error)
	{
		if (!path.empty())
		{
			// A network share cannot hold the MLC (read-only, and mounted after the MLC is needed at a start)
			if (IsSharePath(path))
			{
				error = "A network share cannot hold the MLC. Choose a folder on the console or a USB drive.";
				return false;
			}
			// The folder must be there and take a file (a USB drive that is read-only or full is refused now,
			// not at the next start). One small file, made and removed at once.
			const fs::path folder = _utf8ToPath(path);
			std::error_code ec;
			if (!fs::is_directory(folder, ec))
			{
				error = "That folder is not there.";
				return false;
			}
			const fs::path probe = folder / ".cemu-write-test";
			FILE* f = std::fopen(_pathToUtf8(probe).c_str(), "wb");
			const bool wrote = f && std::fwrite("x", 1, 1, f) == 1;
			const bool closed = f && std::fclose(f) == 0;
			fs::remove(probe, ec);
			if (!wrote || !closed)
			{
				error = "Cemu cannot write to that folder.";
				return false;
			}
		}
		GetConfig().mlc_path = path; // "" restores the default (ActiveSettings::GetMlcPath falls back)
		GetConfigHandle().Save();
		// a default used for this start only (Init.cpp: the Custom MLC path could not be used) ends here
		LaunchSettings::PS5SetMLCPathForThisStart(std::nullopt);
		const fs::path mlc = ActiveSettings::GetMlcPath();
		{
			// As CemuConfig::SetMLCPath: the accounts read from the new MLC (under the library's lock: its
			// worker copies the list)
			std::lock_guard lock(AccountsLock());
			Account::RefreshAccounts();
		}
		CafeTitleList::SetMLCPath(mlc);
		CafeSaveList::SetMLCPath(mlc);
		CafeTitleList::Refresh();
		CafeSaveList::Refresh();
		return true;
	}

	// ------------------------------------------------------------------ the data folder (DataFolderServices.cpp)

	ps5::ui::DataFolderNow FolderServices::DataFolder() { return GetDataFolder(); }
	std::vector<ps5::ui::DataPlace> FolderServices::DataPlaces() { return ps5::frontend::DataPlaces(); }
	bool FolderServices::CheckDataFolder(const std::string& path, std::string& error) { return ps5::frontend::CheckDataFolder(path, error); }
	void FolderServices::MoveDataFolder() { ps5::frontend::MoveDataFolder(); }
	void FolderServices::UseDataFolder() { ps5::frontend::UseDataFolder(); }
	void FolderServices::CancelDataFolder() { ps5::frontend::CancelDataFolder(); }
	bool FolderServices::RetryDataFolder() { return ps5::frontend::RetryDataFolder(); }
	void FolderServices::DataFolderForNow() { ps5::frontend::DataFolderForNow(); }
	ps5::ui::DataFolderStatus FolderServices::PollDataFolder() { return ps5::frontend::PollDataFolder(&RebuildScanPaths); }

	// ------------------------------------------------------------------ network shares

	std::vector<ps5::ui::ShareRow> FolderServices::Shares()
	{
		std::vector<ps5::ui::ShareRow> rows;
		for (const PS5Shares::Share& s : PS5Shares::Current().shares)
		{
			ps5::ui::ShareRow row;
			row.name = s.name;
			row.host = s.host;
			row.path = s.path;
			row.user = s.user;
			row.password = s.password;
			row.nfs = s.nfs;
			row.mount = s.mount;
			row.status = s.mount.empty() ? "not mounted" : "mounted";
			rows.push_back(row);
		}
		return rows;
	}

	ps5::ui::ShareAccount FolderServices::DefaultAccount()
	{
		const PS5Shares::ShareFile& file = PS5Shares::Current();
		ps5::ui::ShareAccount account;
		account.user = file.user;
		account.password = file.password;
		account.uid = file.uid.empty() ? "1000" : file.uid;
		account.gid = file.gid.empty() ? "1000" : file.gid;
		return account;
	}

	void FolderServices::SetDefaultAccount(const ps5::ui::ShareAccount& account)
	{
		PS5Shares::ShareFile& file = PS5Shares::Current();
		const std::string user = account.user.empty() ? "guest" : account.user;
		if (file.user == user && file.password == account.password && file.uid == account.uid && file.gid == account.gid)
			return; // unchanged: network.cfg is not written
		file.user = user;
		file.password = account.password;
		file.uid = account.uid;
		file.gid = account.gid;
		PS5Shares::Save();
	}

	bool FolderServices::SaveShare(int index, const ps5::ui::ShareRow& share, std::string& error)
	{
		if (share.host.empty() || share.path.empty())
		{
			error = "A share needs a server and a share or export.";
			return false;
		}
		PS5Shares::ShareFile& file = PS5Shares::Current();
		PS5Shares::Share s = ToShare(share);
		if (s.name.empty())
			s.name = PS5Shares::shareDefaultName(s);

		const bool replacing = index >= 0 && index < static_cast<int>(file.shares.size());
		// the share being replaced is unmounted first, so its mount point is free for the new one
		if (replacing)
			PS5Shares::unmountShare(file.shares[index]);

		std::string mountError;
		const std::vector<std::string> taken = PS5Shares::MountsTaken(replacing ? &file.shares[index] : nullptr);
		if (!PS5Shares::mountShare(s, file, taken, &mountError))
		{
			error = mountError.empty() ? "The share could not be mounted." : mountError;
			// keep the entry so the user can fix it, but leave it unmounted
		}
		if (replacing)
			file.shares[index] = s;
		else
			file.shares.push_back(s);
		std::string saveError;
		if (!PS5Shares::Save(&saveError))
		{
			error = saveError.empty() ? "The shares could not be saved." : saveError;
			return false;
		}
		RebuildScanPaths(); // a game folder may point into the new mount
		return error.empty();
	}

	void FolderServices::RemoveShare(int index)
	{
		PS5Shares::ShareFile& file = PS5Shares::Current();
		if (index < 0 || index >= static_cast<int>(file.shares.size()))
			return;
		PS5Shares::unmountShare(file.shares[index]);
		file.shares.erase(file.shares.begin() + index);
		PS5Shares::Save();
		RebuildScanPaths();
	}

	// ------------------------------------------------------------------ system files

	std::vector<ps5::ui::SystemFileRow> FolderServices::SystemFiles()
	{
		std::vector<ps5::ui::SystemFileRow> rows;
		const fs::path list = CopiedInList();
		for (const SysFileDef& def : kSystemFiles)
		{
			const fs::path target = SystemFileTarget(def);
			std::error_code ec;
			bool present = false;
			if (std::string(def.id) == "keys")
				present = KeysSupplied(target);
			else if (def.kind == SysFileKind::Mii)
				present = ps5::mii::HasMiiFile(target);
			else
				present = fs::exists(target, ec) && fs::file_size(target, ec) > 0;
			ps5::ui::SystemFileRow row;
			row.id = def.id;
			row.label = def.label;
			row.note = present ? "supplied" : def.defaultNote;
			row.present = present;
			// only a copy this page made can be taken back; a file put in place another way is the player's
			row.restorable = WasCopiedIn(list, target);
			rows.push_back(row);
		}
		return rows;
	}

	bool FolderServices::RestoreSystemFile(const std::string& id, std::string& error)
	{
		const SysFileDef* def = FindSystemFile(id);
		if (!def)
		{
			error = "That system file is not one Cemu uses.";
			return false;
		}
		const fs::path target = SystemFileTarget(*def);
		if (!WasCopiedIn(CopiedInList(), target))
		{
			error = "Only a file copied in here can be restored.";
			return false;
		}
		std::error_code ec;
		fs::remove(target, ec);
		if (ec)
		{
			error = "The copied file could not be deleted.";
			return false;
		}
		RecordCopiedIn(CopiedInList(), target, false);
		// keys.txt: KeyCache makes the commented one again when it next reads it; the keys it knew stay until
		// the next start
		AfterSystemFile(id);
		return true;
	}

	void FolderServices::AfterSystemFile(const std::string& id)
	{
		if (id == "keys")
		{
			KeyCache_PS5Reload();
			RebuildScanPaths(); // a disc whose key was missing is listed now
		}
	}

	// ------------------------------------------------------------------ the accounts (AccountServices.cpp)

	std::vector<ps5::ui::AccountRow> FolderServices::Accounts() { return ps5::frontend::Accounts(); }
	std::vector<ps5::ui::CountryRow> FolderServices::Countries() { return ps5::frontend::Countries(); }
	ps5::ui::OnlineRow FolderServices::Online() { return ps5::frontend::Online(); }
	bool FolderServices::SetNetworkService(int service, std::string& error) { return ps5::frontend::SetNetworkService(service, error); }
	bool FolderServices::SignOut(uint32_t id, std::string& error) { return ps5::frontend::SignOut(id, error); }
	bool FolderServices::ChooseAccount(uint32_t id, std::string& error) { return ps5::frontend::ChooseAccount(id, error); }
	bool FolderServices::CreateAccount(const std::string& miiName, std::string& error) { return ps5::frontend::CreateAccount(miiName, error); }
	bool FolderServices::AccountQuestion() { return ps5::frontend::AccountQuestion(); }
	void FolderServices::AccountAnswered() { ps5::frontend::AccountAnswered(); }
	bool FolderServices::DeleteAccount(uint32_t id, std::string& error) { return ps5::frontend::DeleteAccount(id, error); }
	bool FolderServices::SaveAccount(const ps5::ui::AccountRow& account, std::string& error) { return ps5::frontend::SaveAccount(account, error); }
	bool FolderServices::DefaultMii(uint32_t id, std::string& error) { return ps5::frontend::DefaultMii(id, error); }

	// ------------------------------------------------------------------ background jobs

	int FolderServices::StartJob(const JobRequest& request)
	{
		// Everything the work needs is copied here, on the launcher's thread: the shares' file (which the
		// launcher's thread changes), the paths of the system file. The work reaches nothing of this object.
		FolderJobRunner::Work work;
		switch (request.kind)
		{
		case ps5::ui::FolderJobKind::TestShare:
			work = [share = ToShare(request.share), file = WithAccount(request.account)](const std::atomic<bool>&) {
				ps5::ui::FolderJobResult result;
				std::string detail;
				const PS5SharesProblem::Problem problem = PS5Shares::testShare(share, file, &detail);
				result.ok = problem == PS5SharesProblem::Problem::None;
				result.message = result.ok ? "It works: Cemu can read the share."
										   : std::string(PS5SharesProblem::Text(problem)) + (detail.empty() ? "" : "  " + detail);
				return result;
			};
			break;
		case ps5::ui::FolderJobKind::DiscoverServers:
			work = [](const std::atomic<bool>&) {
				ps5::ui::FolderJobResult result;
				const std::vector<PS5Shares::FoundServer> servers = PS5Shares::findServers();
				for (const PS5Shares::FoundServer& srv : servers)
				{
					result.servers.push_back({srv.ip, srv.name, srv.smb, srv.nfs});
					std::string line = srv.ip;
					if (!srv.name.empty())
						line += "  (" + srv.name + ")";
					line += srv.smb && srv.nfs ? "  SMB, NFS" : srv.nfs ? "  NFS" : "  SMB";
					result.list.push_back(line);
				}
				result.ok = !servers.empty();
				result.message = result.ok ? "Found " + std::to_string(servers.size()) + " servers." : "No file servers answered.";
				return result;
			};
			break;
		case ps5::ui::FolderJobKind::ListShares:
			work = [share = ToShare(request.share), file = WithAccount(request.account)](const std::atomic<bool>&) {
				ps5::ui::FolderJobResult result;
				std::string detail;
				const PS5SharesProblem::Problem problem = PS5Shares::listOnServer(share, file, result.list, &detail);
				result.ok = problem == PS5SharesProblem::Problem::None;
				result.message = result.ok ? std::to_string(result.list.size()) + (share.nfs ? " exports." : " shares.")
										   : std::string(PS5SharesProblem::Text(problem)) + (detail.empty() ? "" : "  " + detail);
				return result;
			};
			break;
		case ps5::ui::FolderJobKind::CopySystemFile:
		{
			const SysFileDef* def = FindSystemFile(request.systemFileId);
			if (!def)
				return -1;
			work = [source = _utf8ToPath(request.path), target = SystemFileTarget(*def), mii = def->kind == SysFileKind::Mii](const std::atomic<bool>&) {
				ps5::ui::FolderJobResult result;
				std::string error;
				result.ok = CopySystemFileIn(source, target, error, mii);
				result.message = result.ok ? "Copied to the console." : error;
				return result;
			};
			break;
		}
		case ps5::ui::FolderJobKind::ReadMii:
			work = [path = _utf8ToPath(request.path)](const std::atomic<bool>&) {
				ps5::ui::FolderJobResult result;
				std::vector<uint8_t> bytes;
				result.ok = ps5::vfs::ReadWholeFile(path, bytes, 4096);
				if (result.ok)
					result.list.emplace_back(bytes.begin(), bytes.end()); // for PollJob, on the launcher's thread
				else
					result.message = "This is not a Mii file, or it could not be read.";
				return result;
			};
			break;
		case ps5::ui::FolderJobKind::FindOnlineFiles:
			m_onlineFound = std::make_shared<OnlineFilesFound>();
			work = [path = _utf8ToPath(request.path), names = OnlineCertificateNames(), found = m_onlineFound](const std::atomic<bool>& cancelled) {
				ps5::ui::FolderJobResult result;
				result.ok = FindOnlineFiles(path, names, cancelled, *found);
				result.message = result.ok ? "" : "This folder could not be read.";
				return result;
			};
			break;
		case ps5::ui::FolderJobKind::SignIn:
			if (std::string problem; !(m_signIn = PrepareSignIn(request.signInId, request.password, problem)))
				work = [problem](const std::atomic<bool>&) { return ps5::ui::FolderJobResult{false, problem}; };
			else
				work = [ask = m_signIn](const std::atomic<bool>&) {
					AskSignIn(*ask);
					return ps5::ui::FolderJobResult{true};
				};
			break;
		case ps5::ui::FolderJobKind::ListFolder:
			work = [path = request.path, foldersOnly = request.foldersOnly](const std::atomic<bool>&) {
				ps5::ui::FolderJobResult result;
				std::vector<ps5::vfs::Entry> entries;
				std::error_code ec;
				result.ok = ps5::vfs::ListFolder(_utf8ToPath(path), entries, ec);
				if (!result.ok)
					result.message = "This folder could not be read.";
				for (const ps5::vfs::Entry& e : entries)
					if ((!foldersOnly || e.isDirectory) && !(!e.name.empty() && e.name[0] == '.'))
						result.entries.push_back({e.name, e.isDirectory, e.size});
				return result;
			};
			break;
		}
		if (!work)
			return -1;
		const int token = m_jobs.Start(std::move(work));
		if (token >= 0)
		{
			m_requests[token] = request;
			m_requests[token].password.clear();
		}
		return token;
	}

	bool FolderServices::PollJob(int token, ps5::ui::FolderJobResult& out)
	{
		if (!m_jobs.Poll(token, out))
			return false;
		const auto it = m_requests.find(token);
		if (it != m_requests.end())
		{
			// What follows a system file copied in happens here, on the launcher's thread: the list of copies
			// written, keys.txt read again
			if (it->second.kind == ps5::ui::FolderJobKind::CopySystemFile && out.ok)
			{
				if (const SysFileDef* def = FindSystemFile(it->second.systemFileId))
					RecordCopiedIn(CopiedInList(), SystemFileTarget(*def), true);
				AfterSystemFile(it->second.systemFileId);
			}
			if (it->second.kind == ps5::ui::FolderJobKind::ReadMii && out.ok)
			{
				const std::string bytes = out.list.front();
				out.list.clear();
				out.ok = SetMii(it->second.persistentId, {reinterpret_cast<const uint8_t*>(bytes.data()), bytes.size()}, out.message);
			}
			if (it->second.kind == ps5::ui::FolderJobKind::FindOnlineFiles && m_onlineFound)
			{
				if (out.ok)
					out.ok = TakeOnlineFiles(*m_onlineFound, CopiedInList(), out.message);
				m_onlineFound.reset();
			}
			if (it->second.kind == ps5::ui::FolderJobKind::SignIn && m_signIn)
			{
				out.ok = TakeSignIn(it->second.persistentId, *m_signIn, out.message);
				m_signIn.reset();
			}
			m_requests.erase(it);
		}
		return true;
	}

	void FolderServices::CancelJob(int token)
	{
		m_jobs.Cancel(token);
		m_requests.erase(token);
	}
}
