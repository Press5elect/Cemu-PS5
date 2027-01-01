// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Settings > Folders on the console (ui/Folders.h's IFolderServices). It reaches Cemu's game
// paths and MLC folder (the config, saved through Cemu's own handle), the network shares (ps5_shares, the
// virtual file layer's mounts) and the file system (ps5::vfs, so a share or a USB drive is browsed like
// the console's own storage). The slow work - testing a share, finding servers, listing a server or a
// folder on a share, copying a system file in - runs on a thread (FolderJobs.h) and is polled, so the
// launcher never blocks; what a job needs is copied on the launcher's thread before it starts. The system
// files are copied once into the data folder (or the MLC), whole, and never written empty
// (SystemFileCopy.h); a keys.txt copied in is read again at once (KeyCache's PS5 hunk).
#pragma once

#include "frontend/FolderJobs.h"
#include "frontend/OnlineFiles.h"
#include "frontend/OnlineSignIn.h"
#include "ui/Folders.h"

#include <map>
#include <memory>
#include <string>
#include <vector>

namespace ps5::frontend
{
	class FolderServices final : public ps5::ui::IFolderServices
	{
	public:
		FolderServices() = default;
		~FolderServices() override = default;
		FolderServices(const FolderServices&) = delete;
		FolderServices& operator=(const FolderServices&) = delete;

		std::vector<ps5::ui::FolderPlace> Places() override;
		bool List(const std::string& path, bool foldersOnly, std::vector<ps5::ui::FsEntry>& out, std::string& error) override;
		bool ListsSlowly(const std::string& path) override;

		std::vector<std::string> GamePaths() override;
		void AddGamePath(const std::string& path) override;
		void RemoveGamePath(const std::string& path) override;
		void RescanGames() override;

		std::vector<std::string> GraphicPackFolders() override;
		void AddGraphicPackFolder(const std::string& path) override;
		void RemoveGraphicPackFolder(const std::string& path) override;

		std::string MlcPath() override;
		std::string DefaultMlcPath() override;
		bool SetMlcPath(const std::string& path, std::string& error) override;

		ps5::ui::DataFolderNow DataFolder() override;
		std::vector<ps5::ui::DataPlace> DataPlaces() override;
		bool CheckDataFolder(const std::string& path, std::string& error) override;
		void MoveDataFolder() override;
		void UseDataFolder() override;
		void CancelDataFolder() override;
		bool RetryDataFolder() override;
		void DataFolderForNow() override;
		ps5::ui::DataFolderStatus PollDataFolder() override;

		std::vector<ps5::ui::DataPlace> StatePlaces() override;
		std::string StateFolder() override;
		std::string MissingStateFolder() override;
		bool ChooseStateFolder(const std::string& path, std::string& error) override;
		ps5::ui::DataFolderStatus PollStateFolder() override;
		void CancelStateFolder() override;
		std::string NfcFolder() override;
		std::string DefaultNfcFolder() override;
		void SetNfcFolder(const std::string& path) override;

		std::vector<ps5::ui::ShareRow> Shares() override;
		ps5::ui::ShareAccount DefaultAccount() override;
		void SetDefaultAccount(const ps5::ui::ShareAccount& account) override;
		bool SaveShare(int index, const ps5::ui::ShareRow& share, std::string& error) override;
		void RemoveShare(int index) override;

		std::vector<ps5::ui::SystemFileRow> SystemFiles() override;
		bool RestoreSystemFile(const std::string& id, std::string& error) override;

		std::vector<ps5::ui::AccountRow> Accounts() override;
		std::vector<ps5::ui::CountryRow> Countries() override;
		ps5::ui::OnlineRow Online() override;
		bool SetNetworkService(int service, std::string& error) override;
		bool SignOut(uint32_t persistentId, std::string& error) override;
		bool ChooseAccount(uint32_t persistentId, std::string& error) override;
		bool CreateAccount(const std::string& miiName, std::string& error) override;
		bool AccountQuestion() override;
		void AccountAnswered() override;
		bool DeleteAccount(uint32_t persistentId, std::string& error) override;
		bool SaveAccount(const ps5::ui::AccountRow& account, std::string& error) override;
		bool DefaultMii(uint32_t persistentId, std::string& error) override;

		int StartJob(const JobRequest& job) override;
		bool PollJob(int token, ps5::ui::FolderJobResult& out) override;
		void CancelJob(int token) override;

	private:
		static void RebuildScanPaths(); // Cemu's scan paths from the game paths and the USB drives, then a refresh
		void AfterSystemFile(const std::string& id); // a system file changed: keys read again, games looked for again

		FolderJobRunner m_jobs;
		std::map<int, JobRequest> m_requests; // the jobs started, for what follows their result
		std::shared_ptr<OnlineFilesFound> m_onlineFound; // FindOnlineFiles' job fills it
		std::shared_ptr<OnlineSignIn> m_signIn;			// SignIn's job fills it
	};
}
