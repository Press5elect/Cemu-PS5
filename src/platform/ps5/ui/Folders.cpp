// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Settings > Folders (Folders.h): the pages, the folder/file browser, and the on-screen
// keyboard and number pad. The design follows Crux2's Settings > Folders: a folder is chosen by walking
// into it and pressing "Choose this folder"; a server, a share and an account are typed on the on-screen
// keyboard, or the server picked from the file servers found on the network and the share from the
// server's own list; a share is tested before it is saved. The look reuses the launcher's widget kit. A folder on a
// network share is listed as a job (a share can take seconds to answer), so the launcher never waits.
#include "ui/Folders.h"

#include "ui/Icons.h"
#include "ui/OnScreenKeyboard.h"
#include "ui/Theme.h"
#include "ui/Widgets.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace ps5::ui
{
	namespace
	{
		constexpr float kListX = 320.f;      // the pages and lists sit in a centred column
		constexpr float kListW = 1280.f;
		constexpr float kRowH = 76.f;
		constexpr float kTopY = 150.f;
		constexpr float kFirstRow = 250.f;
		constexpr float kBottomY = 980.f;

		int Clamp(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
	}

	// ------------------------------------------------------------------ opening and data

	void FoldersUI::Open(Page page)
	{
		if (!m_services)
			return;
		m_stack.clear();
		m_picked = nullptr;
		m_dataAsked = false;
		m_accountAsked = false;
		m_messageTime = 0.f; // what the page before said
		m_confirmRestore.clear();
		ReloadFor(page);
		View v;
		v.kind = View::Kind::Page;
		v.page = page;
		m_stack.push_back(v);
	}

	void FoldersUI::OpenPicker(const std::string& fileType, std::function<void(const std::string&)> picked)
	{
		if (!m_services)
			return;
		Close();
		m_dataAsked = false;
		m_accountAsked = false;
		m_messageTime = 0.f;
		m_picked = std::move(picked);
		m_pickType = fileType;
		PushBrowser("", false, "");
	}

	void FoldersUI::Close()
	{
		if (m_job >= 0 && m_services)
			m_services->CancelJob(m_job);
		if (m_listJob >= 0 && m_services)
			m_services->CancelJob(m_listJob);
		m_job = -1;
		m_listJob = -1;
		m_picked = nullptr;
		m_stack.clear();
		m_editTarget = nullptr;
		m_confirmRestore.clear();
		m_deleteAccount = 0;
	}

	void FoldersUI::ReloadFor(Page page)
	{
		if (!m_services)
			return;
		switch (page)
		{
		case Page::GamePaths: m_gamePaths = m_services->GamePaths(); break;
		case Page::GraphicPackFolders: m_packFolders = m_services->GraphicPackFolders(); break;
		case Page::DataFolder:
		case Page::StateFolder:
			m_dataStates = page == Page::StateFolder;
			ReloadData();
			break;
		case Page::NfcFolder:
			m_mlc = m_services->NfcFolder();
			m_mlcDefault = m_services->DefaultNfcFolder();
			break;
		case Page::Mlc:
			m_mlc = m_services->MlcPath();
			m_mlcDefault = m_services->DefaultMlcPath();
			break;
		case Page::Shares:
			m_shares = m_services->Shares();
			m_account = m_services->DefaultAccount();
			break;
		case Page::ShareForm: break;
		case Page::SystemFiles: m_systemFiles = m_services->SystemFiles(); break;
		case Page::Account: ReloadAccounts(); break;
		}
	}

	void FoldersUI::SetMessage(const std::string& text)
	{
		m_message = text;
		m_messageTime = 4.f;
	}

	bool FoldersUI::SquareAgain(const std::string& what, const std::string& question)
	{
		if (m_confirmRestore == what)
		{
			m_confirmRestore.clear();
			m_confirmTime = 0.f;
			return true;
		}
		m_confirmRestore = what;
		m_confirmTime = 4.f;
		SetMessage(question);
		return false;
	}

	// ------------------------------------------------------------------ the browser

	void FoldersUI::PushBrowser(const std::string& startPath, bool foldersOnly, const char*)
	{
		m_browseFoldersOnly = foldersOnly;
		m_places = m_services->Places();
		if (m_picked && m_pickType.empty())
			std::erase_if(m_places, [](const FolderPlace& place) { return place.kind == FolderPlace::Share; }); // they are only read
		OpenBrowseFolder(startPath);
		View v;
		v.kind = View::Kind::Browser;
		m_stack.push_back(v);
	}

	void FoldersUI::OpenBrowseFolder(const std::string& path)
	{
		if (m_listJob >= 0)
		{
			m_services->CancelJob(m_listJob); // the folder left before it was read
			m_listJob = -1;
		}
		m_browsePath = path;
		m_browseEntries.clear();
		m_browseError.clear();
		if (path.empty())
			return; // the places list
		if (m_services->ListsSlowly(path))
		{
			// a share: listed on a thread, polled each frame (PollJob)
			IFolderServices::JobRequest req;
			req.kind = FolderJobKind::ListFolder;
			req.path = path;
			req.foldersOnly = m_browseFoldersOnly;
			m_listJob = m_services->StartJob(req);
			if (m_listJob < 0)
				m_browseError = "This folder could not be read.";
			return;
		}
		if (!m_services->List(path, m_browseFoldersOnly, m_browseEntries, m_browseError))
			m_browseEntries.clear();
		SortBrowseEntries();
	}

	void FoldersUI::SortBrowseEntries()
	{
		if (m_picked) // the folders, and the files it takes
			std::erase_if(m_browseEntries, [this](const FsEntry& e) {
				for (size_t at = 0; at < m_pickType.size();)
				{
					const size_t end = std::min(m_pickType.find(';', at), m_pickType.size()), n = end - at;
					if (e.name.size() >= n && std::equal(m_pickType.begin() + static_cast<std::ptrdiff_t>(at), m_pickType.begin() + static_cast<std::ptrdiff_t>(end), e.name.end() - static_cast<std::ptrdiff_t>(n),
														 [](char a, char b) { return a == (b >= 'A' && b <= 'Z' ? b + 32 : b); }))
						return false;
					at = end + 1;
				}
				return !e.isDirectory;
			});
		std::sort(m_browseEntries.begin(), m_browseEntries.end(), [](const FsEntry& a, const FsEntry& b) {
			if (a.isDirectory != b.isDirectory)
				return a.isDirectory > b.isDirectory;
			return a.name < b.name;
		});
	}

	// ------------------------------------------------------------------ the keyboard

	void FoldersUI::PushKeyboard(const std::string& title, std::string& target, bool numberPad, EditCommit commit, size_t maxLength, bool secret)
	{
		m_editTarget = &target;
		m_editCommit = commit;
		m_entry.Open(title, target, numberPad, maxLength, secret);
		View v;
		v.kind = View::Kind::Keyboard;
		m_stack.push_back(v);
	}

	// ------------------------------------------------------------------ jobs

	void FoldersUI::StartJob(FolderJobKind kind)
	{
		if (m_job >= 0)
			m_services->CancelJob(m_job);
		IFolderServices::JobRequest req;
		req.kind = kind;
		req.share = m_form;
		req.account = m_account;
		m_jobKind = kind;
		m_jobNfs = m_formNfs;
		m_jobList.clear();
		m_job = m_services->StartJob(req);
		m_jobText = m_job >= 0 ? "working..." : "could not start";
	}

	void FoldersUI::PollJob()
	{
		if (m_listJob >= 0)
		{
			FolderJobResult listed;
			if (m_services->PollJob(m_listJob, listed))
			{
				m_listJob = -1;
				m_browseEntries = std::move(listed.entries);
				m_browseError = listed.ok ? std::string() : (listed.message.empty() ? "This folder could not be read." : listed.message);
				SortBrowseEntries();
			}
		}
		if (m_job < 0)
			return;
		FolderJobResult result;
		if (!m_services->PollJob(m_job, result))
			return;
		m_job = -1;
		m_jobText = result.message;
		m_jobList = result.list;
		if (m_jobKind == FolderJobKind::CopySystemFile)
		{
			m_systemFiles = m_services->SystemFiles();
			SetMessage(result.message);
		}
		else if (m_jobKind == FolderJobKind::ReadMii)
			AccountChanged(result.ok, result.message, "The Mii is set.");
		else if (m_jobKind == FolderJobKind::FindOnlineFiles)
		{
			ReloadAccounts();
			(result.ok ? m_accountNote : m_accountError) = result.message;
		}
		else if (m_jobKind == FolderJobKind::SignIn)
			AccountChanged(result.ok, result.message, "Signed in. Games play online with this account now.");
		else if (m_jobKind == FolderJobKind::DiscoverServers)
		{
			// the servers found, one picked as the form's server (Crux2's FindNetShareServers)
			m_jobList.clear();
			if (result.servers.empty())
			{
				m_jobText = "No computer answered on the SMB or NFS port on this network. Type its address instead.";
				return;
			}
			m_jobText.clear();
			std::vector<std::string> rows;
			for (const ServerRow& f : result.servers)
			{
				const char* what = (f.smb && f.nfs) ? "SMB and NFS" : f.nfs ? "NFS" : "SMB";
				rows.push_back(f.name.empty() ? f.ip + "  (" + what + ")" : f.name + "  (" + f.ip + ", " + what + ")");
			}
			m_pickServers = result.servers;
			PushPick(PickFor::Server, "The file servers on this network", std::move(rows));
		}
		else if (m_jobKind == FolderJobKind::ListShares)
		{
			// the server's shares or exports, one picked as the form's Share/Export (Crux2's PickFromNetShareServer)
			m_jobList.clear();
			if (!result.ok)
				return; // the job's message names the problem (PS5SharesProblem::Text)
			if (result.list.empty())
			{
				m_jobText = m_jobNfs ? "The server exports no folder." : "The server shares no folder this account can see.";
				return;
			}
			m_jobText.clear();
			m_pickNfs = m_jobNfs;
			PushPick(PickFor::Share, m_jobNfs ? "The server's exports" : "The server's shares", std::move(result.list));
		}
	}

	void FoldersUI::PushPick(PickFor what, const char* title, std::vector<std::string> rows)
	{
		m_pickFor = what;
		m_pickTitle = title;
		m_pickRows = std::move(rows);
		View v;
		v.kind = View::Kind::Pick;
		m_stack.push_back(v);
	}

	// Triangle on the share form: the Share/Export row lists the server's shares or exports; any other row
	// finds the file servers on the network.
	void FoldersUI::ShareFormTriangle(const View& view)
	{
		if (view.focus != kShareFormPathRow)
		{
			StartJob(FolderJobKind::DiscoverServers);
			return;
		}
		if (m_form.host.empty())
		{
			SetMessage("Give the share's server first.");
			return;
		}
		StartJob(FolderJobKind::ListShares);
	}

	// ------------------------------------------------------------------ input

	bool FoldersUI::Input(const NavFrame& in, float dt)
	{
		m_messageTime = std::max(0.f, m_messageTime - dt);
		m_confirmTime = std::max(0.f, m_confirmTime - dt);
		if (m_confirmTime <= 0.f)
			m_confirmRestore.clear();
		m_jobSpin += dt;
		PollJob();
		if (m_stack.empty())
			return false;
		View& view = m_stack.back();
		switch (view.kind)
		{
		case View::Kind::Page: InputPage(in, view); break;
		case View::Kind::Browser: InputBrowser(in, view); break;
		case View::Kind::Keyboard: InputKeyboard(in); break;
		case View::Kind::Pick: InputPick(in, view); break;
		}
		return !m_stack.empty();
	}

	int FoldersUI::RowCount(const View& view) const
	{
		switch (view.kind)
		{
		case View::Kind::Page:
			switch (view.page)
			{
			case Page::GamePaths: return static_cast<int>(m_gamePaths.size()) + 1; // + "Add a folder"
			case Page::NfcFolder:
			case Page::Mlc: return 2;                                              // choose, restore default
			case Page::Shares: return static_cast<int>(m_shares.size()) + 3;       // + add, the default account's user and password
			case Page::ShareForm: return kShareFormRows;                           // fields + Test Share, Save
			case Page::SystemFiles: return static_cast<int>(m_systemFiles.size());
			case Page::GraphicPackFolders: return static_cast<int>(m_packFolders.size()) + 1; // + "Add a folder"
			case Page::StateFolder:
			case Page::DataFolder: return DataRows();
			case Page::Account: return AccountRows();
			}
			return 0;
		case View::Kind::Browser:
			if (m_browsePath.empty())
				return static_cast<int>(m_places.size());
			return static_cast<int>(m_browseEntries.size()) + BrowseHead(); // + "Choose This Folder" (a folder picker), "Up One Folder"
		case View::Kind::Keyboard:
			return 1;
		case View::Kind::Pick:
			return static_cast<int>(m_pickRows.size());
		}
		return 0;
	}

	void FoldersUI::InputPage(const NavFrame& in, View& view)
	{
		if (view.page == Page::DataFolder || view.page == Page::StateFolder)
		{
			InputData(in, view);
			return;
		}
		if (view.page == Page::Account)
		{
			InputAccount(in, view);
			return;
		}
		const int rows = RowCount(view);
		if (in.Repeat(kDown))
			view.focus = Clamp(view.focus + 1, 0, rows - 1);
		if (in.Repeat(kUp))
			view.focus = Clamp(view.focus - 1, 0, rows - 1);
		if (view.page == Page::ShareForm && m_job >= 0)
		{
			// a test or a question to the network is running ("working..."): Circle cancels it; nothing else
			// is taken until it ends, so its answer lands on the form that asked
			if (in.Pressed(kCircle))
			{
				m_services->CancelJob(m_job);
				m_job = -1;
				m_jobList.clear();
				m_jobText = "Cancelled.";
			}
			return;
		}
		if (in.Pressed(kCircle))
		{
			m_messageTime = 0.f;
			m_stack.pop_back();
			if (!m_stack.empty())
				ReloadFor(m_stack.back().page);
			return;
		}

		if (view.page == Page::GamePaths)
		{
			if (in.Pressed(kCross))
			{
				if (view.focus == static_cast<int>(m_gamePaths.size()))
					PushBrowser("", true, "Add a Game Folder"); // the last row: add
			}
			else if (in.Pressed(kSquare) && view.focus < static_cast<int>(m_gamePaths.size()))
			{
				if (!SquareAgain(m_gamePaths[view.focus], "Press " UI_SQUARE " again to remove this folder from the list. Its files stay."))
					return;
				m_services->RemoveGamePath(m_gamePaths[view.focus]);
				m_services->RescanGames();
				m_gamePaths = m_services->GamePaths();
				view.focus = Clamp(view.focus, 0, RowCount(view) - 1);
				SetMessage("Game folder removed. Looking for games again.");
			}
		}
		else if (view.page == Page::GraphicPackFolders)
		{
			if (in.Pressed(kCross))
			{
				if (view.focus == static_cast<int>(m_packFolders.size()))
					PushBrowser("", true, "Add a Community Patch Folder"); // the last row: add
			}
			else if (in.Pressed(kSquare) && view.focus < static_cast<int>(m_packFolders.size()))
			{
				if (!SquareAgain(m_packFolders[view.focus], "Press " UI_SQUARE " again to remove this folder from the list. Its files stay."))
					return;
				m_services->RemoveGraphicPackFolder(m_packFolders[view.focus]);
				m_packFolders = m_services->GraphicPackFolders();
				view.focus = Clamp(view.focus, 0, RowCount(view) - 1);
				SetMessage("Community patch folder removed. The community patches are loaded again.");
			}
		}
		else if (view.page == Page::Mlc)
		{
			if (in.Pressed(kCross))
			{
				if (view.focus == 0)
					PushBrowser("", true, "Choose the Custom MLC path");
				else
				{
					std::string error;
					if (m_services->SetMlcPath("", error))
						SetMessage("The MLC folder is the default again.");
					else
						SetMessage(error);
					m_mlc = m_services->MlcPath();
				}
			}
		}
		else if (view.page == Page::NfcFolder)
		{
			if (in.Pressed(kCross) && view.focus == 0)
				PushBrowser("", true, "Choose the NFC Tag Folder");
			else if (in.Pressed(kCross))
			{
				m_services->SetNfcFolder("");
				m_mlc = m_services->NfcFolder();
				SetMessage("The NFC tag folder is the default again.");
			}
		}
		else if (view.page == Page::Shares)
		{
			const int add = static_cast<int>(m_shares.size());
			const int accountUser = add + 1;
			const int accountPassword = add + 2;
			if (in.Pressed(kCross))
			{
				if (view.focus == add)
				{
					m_form = ShareRow{};
					m_formIndex = -1;
					m_formNfs = false;
					m_jobText.clear();
					m_jobList.clear();
					View v;
					v.kind = View::Kind::Page;
					v.page = Page::ShareForm;
					m_stack.push_back(v);
				}
				else if (view.focus == accountUser)
					PushKeyboard("Default Share Account: User", m_account.user, false, EditCommit::Account);
				else if (view.focus == accountPassword)
					PushKeyboard("Default Share Account: Password", m_account.password, false, EditCommit::Account);
				else if (view.focus < add)
				{
					m_form = m_shares[view.focus];
					m_formIndex = view.focus;
					m_formNfs = m_form.nfs;
					m_jobText.clear();
					m_jobList.clear();
					View v;
					v.kind = View::Kind::Page;
					v.page = Page::ShareForm;
					m_stack.push_back(v);
				}
			}
			else if (in.Pressed(kSquare) && view.focus < add)
			{
				if (!SquareAgain("share " + std::to_string(view.focus), "Press " UI_SQUARE " again to remove " + m_shares[view.focus].name + ". Its files stay."))
					return;
				m_services->RemoveShare(view.focus);
				m_shares = m_services->Shares();
				view.focus = Clamp(view.focus, 0, RowCount(view) - 1);
				SetMessage("Share removed.");
			}
		}
		else if (view.page == Page::ShareForm)
		{
			// rows: 0 Type, 1 Server, 2 Share/Export, 3 Name, 4 User or User ID, 5 Password or Group ID, 6 Test, 7 Save
			const int actionsBase = kShareFormFields;
			if (in.Pressed(kCross))
			{
				const int f = view.focus;
				if (f == 0)
				{
					m_formNfs = !m_formNfs;
					m_form.nfs = m_formNfs;
				}
				else if (f == 1)
					PushKeyboard(m_formNfs ? "NFS Server (IP address)" : "SMB Server (IP address)", m_form.host, false);
				else if (f == 2)
					PushKeyboard(m_formNfs ? "Export (e.g. /volume1/games)" : "Share and Folder (e.g. Games/WiiU)", m_form.path, false);
				else if (f == 3)
					PushKeyboard("Name (shown in the list)", m_form.name, false);
				else if (f == 4 && !m_formNfs)
					PushKeyboard("User (blank: the default account)", m_form.user, false);
				else if (f == 5 && !m_formNfs)
					PushKeyboard("Password", m_form.password, false);
				else if (m_formNfs && f == 4)
					PushKeyboard("User ID (uid)", m_account.uid, true);
				else if (m_formNfs && f == 5)
					PushKeyboard("Group ID (gid)", m_account.gid, true);
				else if (f == actionsBase)
					StartJob(FolderJobKind::TestShare);
				else if (f == actionsBase + 1)
				{
					std::string error;
					// an NFS share is asked as the file's uid and gid: they are saved with it
					if (m_formNfs)
						m_services->SetDefaultAccount(m_account);
					if (m_services->SaveShare(m_formIndex, m_form, error))
					{
						m_shares = m_services->Shares();
						m_stack.pop_back();
						SetMessage(m_formIndex < 0 ? "Share added." : "Share saved.");
					}
					else
						m_jobText = error.empty() ? "The share could not be saved." : error;
				}
			}
			else if (in.Pressed(kTriangle))
				ShareFormTriangle(view);
		}
		else if (view.page == Page::SystemFiles)
		{
			if (view.focus < static_cast<int>(m_systemFiles.size()))
			{
				const SystemFileRow file = m_systemFiles[view.focus];
				if (in.Pressed(kCross))
				{
					m_confirmRestore.clear();
					PushBrowser("", false, "Choose a File"); // a file picker
				}
				else if (in.Pressed(kSquare) && file.restorable)
				{
					if (SquareAgain(file.id, "Press " UI_SQUARE " again to delete the copied " + file.label + "."))
					{
						std::string error;
						if (m_services->RestoreSystemFile(file.id, error))
							SetMessage(file.label + " restored: the copy was deleted.");
						else
							SetMessage(error);
						m_systemFiles = m_services->SystemFiles();
					}
				}
			}
		}
	}

	void FoldersUI::InputBrowser(const NavFrame& in, View& view)
	{
		const int rows = RowCount(view);
		if (in.Repeat(kDown))
			view.focus = Clamp(view.focus + 1, 0, rows - 1);
		if (in.Repeat(kUp))
			view.focus = Clamp(view.focus - 1, 0, rows - 1);
		if (in.Pressed(kCircle))
		{
			if (m_listJob >= 0)
			{
				m_services->CancelJob(m_listJob);
				m_listJob = -1;
			}
			m_stack.pop_back();
			return;
		}
		if (!in.Pressed(kCross))
			return;

		if (m_browsePath.empty())
		{
			// the places list
			if (view.focus >= 0 && view.focus < static_cast<int>(m_places.size()))
			{
				OpenBrowseFolder(m_places[view.focus].path);
				view.focus = 0;
			}
			return;
		}

		const auto pick = [this](const std::string& path) {
			const auto picked = std::move(m_picked);
			Close();
			picked(path);
		};
		const int upRow = BrowseHead() - 1;
		const int chooseRow = upRow - 1; // a folder picker's
		const int entry = view.focus - BrowseHead();
		if (view.focus == chooseRow)
		{
			// "Choose this folder" (folder picker) or nothing for a file picker
			if (m_picked)
			{
				pick(m_browsePath);
				return;
			}
			if (m_browseFoldersOnly)
			{
				// which page asked?
				Page asker = Page::GamePaths;
				for (auto it = m_stack.rbegin(); it != m_stack.rend(); ++it)
					if (it->kind == View::Kind::Page)
					{
						asker = it->page;
						break;
					}
				if (asker == Page::Account)
				{
					const std::string folder = m_browsePath;
					m_stack.pop_back();
					ChooseOnlineFolder(folder);
					return;
				}
				if (asker == Page::DataFolder || asker == Page::StateFolder)
				{
					const std::string folder = m_browsePath;
					m_stack.pop_back();
					ChooseData(folder);
					return;
				}
				if (asker == Page::Mlc)
				{
					std::string error;
					if (!m_services->SetMlcPath(m_browsePath, error))
					{
						SetMessage(error); // the browser stays open on the folder
						return;
					}
					m_mlc = m_services->MlcPath();
					SetMessage("MLC folder set.");
				}
				else if (asker == Page::NfcFolder)
				{
					m_services->SetNfcFolder(m_browsePath);
					m_mlc = m_services->NfcFolder();
					SetMessage("NFC tag folder set.");
				}
				else if (asker == Page::GraphicPackFolders)
				{
					m_services->AddGraphicPackFolder(m_browsePath);
					m_packFolders = m_services->GraphicPackFolders();
					SetMessage("Community patch folder added. The community patches are loaded again.");
				}
				else
				{
					m_services->AddGamePath(m_browsePath);
					m_services->RescanGames();
					m_gamePaths = m_services->GamePaths();
					SetMessage("Game folder added. Looking for games.");
				}
				m_stack.pop_back();
			}
		}
		else if (view.focus == upRow)
		{
			const size_t slash = m_browsePath.find_last_of('/');
			if (slash == std::string::npos || slash == 0 || IsPlaceRoot())
			{
				OpenBrowseFolder(""); // back to the places
			}
			else
			{
				OpenBrowseFolder(m_browsePath.substr(0, slash));
			}
			view.focus = 0;
		}
		else if (entry >= 0 && entry < static_cast<int>(m_browseEntries.size()))
		{
			const FsEntry& e = m_browseEntries[entry];
			const std::string child = m_browsePath + "/" + e.name;
			if (e.isDirectory)
			{
				OpenBrowseFolder(child);
				view.focus = 0;
			}
			else if (m_picked)
			{
				pick(child);
				return;
			}
			else if (!m_browseFoldersOnly)
			{
				// a file picked: copy it in as the system file the page's row named (or read as the account's Mii)
				int row = 0;
				Page asker = Page::SystemFiles;
				for (auto it = m_stack.rbegin(); it != m_stack.rend(); ++it)
					if (it->kind == View::Kind::Page)
					{
						row = it->focus;
						asker = it->page;
						break;
					}
				if (asker == Page::Account)
					ChooseMiiFile(child);
				else if (row >= 0 && row < static_cast<int>(m_systemFiles.size()))
				{
					IFolderServices::JobRequest req;
					req.kind = FolderJobKind::CopySystemFile;
					req.systemFileId = m_systemFiles[row].id;
					req.path = child;
					if (m_job >= 0)
						m_services->CancelJob(m_job);
					m_jobKind = FolderJobKind::CopySystemFile;
					m_job = m_services->StartJob(req);
					m_jobText = "copying...";
					SetMessage(m_job >= 0 ? "Copying " + m_systemFiles[row].label + "..." : "The file could not be copied.");
				}
				if (m_listJob >= 0)
				{
					m_services->CancelJob(m_listJob);
					m_listJob = -1;
				}
				m_stack.pop_back();
			}
		}
	}

	void FoldersUI::InputPick(const NavFrame& in, View& view)
	{
		const int rows = RowCount(view);
		if (in.Repeat(kDown))
			view.focus = Clamp(view.focus + 1, 0, rows - 1);
		if (in.Repeat(kUp))
			view.focus = Clamp(view.focus - 1, 0, rows - 1);
		if (in.Pressed(kCircle))
		{
			m_stack.pop_back(); // nothing picked: the form as it was
			return;
		}
		if (!in.Pressed(kCross) || view.focus < 0 || view.focus >= rows)
			return;
		const size_t i = static_cast<size_t>(view.focus);
		if (m_pickFor == PickFor::Server && i < m_pickServers.size())
		{
			const ServerRow& f = m_pickServers[i];
			m_form.host = f.ip;
			if (f.smb != f.nfs) // a server that offers one kind only: the form's type follows it
			{
				m_formNfs = f.nfs;
				m_form.nfs = f.nfs;
			}
			m_jobText.clear();
		}
		else if (m_pickFor == PickFor::Account || m_pickFor == PickFor::Country)
		{
			const PickFor what = m_pickFor;
			m_stack.pop_back();
			AccountPicked(what, i);
			return;
		}
		else if (m_pickFor == PickFor::Share)
		{
			m_form.path = m_pickRows[i];
			m_jobText = m_pickNfs ? "Add a folder inside the export to the path if the games are in one."
								  : "Add the folder with the games after the share (Games/WiiU) if they are in one.";
		}
		m_stack.pop_back();
	}

	bool FoldersUI::IsPlaceRoot() const
	{
		for (const FolderPlace& p : m_places)
			if (p.path == m_browsePath)
				return true;
		return false;
	}

	void FoldersUI::InputKeyboard(const NavFrame& in)
	{
		const KeyAction action = m_entry.Input(in);
		if (action != KeyAction::Done && action != KeyAction::Cancel)
			return;
		std::string* target = m_editTarget;
		const EditCommit commit = m_editCommit;
		m_editTarget = nullptr;
		m_editCommit = EditCommit::None;
		m_stack.pop_back();
		if (action == KeyAction::Cancel)
			return;
		if (target)
			*target = m_entry.Text();
		m_entry.Forget();
		if (commit == EditCommit::Account)
			m_services->SetDefaultAccount(m_account); // the default share account, saved in network.cfg
		else if (commit != EditCommit::None)
			AccountTyped(commit);
	}

	// ------------------------------------------------------------------ drawing

	void FoldersUI::Draw(Ctx& ctx, Theme& theme, Fonts& fonts, float dt)
	{
		(void)dt;
		if (m_stack.empty())
			return;
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		// dim the Settings screen behind
		widget::PageBackground(ctx);

		View& view = m_stack.back();
		switch (view.kind)
		{
		case View::Kind::Page: DrawPage(ctx, theme, fonts, dt, view); break;
		case View::Kind::Browser: DrawBrowser(ctx, theme, fonts, view); break;
		case View::Kind::Keyboard: m_entry.Draw(ctx, theme); break;
		case View::Kind::Pick: DrawPick(ctx, theme, view); break;
		}

		if (m_messageTime > 0.f && !m_message.empty())
		{
			ImFont* font = ctx.F(Weight::SemiBold, theme.m.fontBody);
			const float size = theme.S(theme.m.fontBody);
			const ImVec2 ts = kit::TextSize(font, size, m_message.c_str());
			const float w = ts.x + theme.S(90.f), h = theme.S(60.f);
			const ImVec2 c = theme.P(960.f, kBottomY - 40.f); // above the button hints, which are drawn over this
			const Rect r(c.x - w * 0.5f, c.y - h * 0.5f, c.x + w * 0.5f, c.y + h * 0.5f);
			widget::Message(ctx, r, std::min(1.f, m_messageTime));
			kit::Text(dl, font, size, ImVec2(r.x0 + theme.S(45.f), c.y - ts.y * 0.5f), Fade(p.text, std::min(1.f, m_messageTime)),
					  m_message.c_str());
		}
	}

	namespace
	{
		const char* PageTitle(FoldersUI::Page page)
		{
			switch (page)
			{
			case FoldersUI::Page::GamePaths: return "Game Paths";
			case FoldersUI::Page::Mlc: return "Custom MLC path"; // Cemu's words (GeneralSettings2.cpp)
			case FoldersUI::Page::Shares: return "Network Shares";
			case FoldersUI::Page::ShareForm: return "Network Share";
			case FoldersUI::Page::SystemFiles: return "System Files";
			case FoldersUI::Page::GraphicPackFolders: return "Community Patch Folders";
			case FoldersUI::Page::DataFolder: return "Data Folder";
			case FoldersUI::Page::StateFolder: return "Save State Folder";
			case FoldersUI::Page::NfcFolder: return "NFC Tag Folder";
			case FoldersUI::Page::Account: return "Account settings"; // Cemu's words (GeneralSettings2.cpp)
			}
			return "";
		}

		// A list row with a selection highlight; returns the row's rectangle.
		Rect ListRect(const Ctx& ctx, int visible)
		{
			return ctx.R(kListX, kFirstRow, kListX + kListW, kFirstRow + static_cast<float>(visible) * kRowH - 10.f);
		}

		Rect DrawListRow(Ctx& ctx, Theme& theme, int i, int& focus, int topScroll)
		{
			const float y = kFirstRow + (i - topScroll) * kRowH;
			const Rect r = ctx.R(kListX, y, kListX + kListW, y + kRowH - 10.f);
			widget::Row(ctx, r, i == focus);
			const int visible = static_cast<int>((kBottomY - kFirstRow) / kRowH);
			if (i >= topScroll && i < topScroll + visible)
				ctx.Point(r, &focus, i);
			else if (i == topScroll - 1 || i == topScroll + visible) // a page that hands over all its rows
				ctx.PointMore(ListRect(ctx, visible), i < topScroll, i > topScroll);
			return r;
		}

		void RowText(Ctx& ctx, Theme& theme, const Rect& r, const char* left, const char* right, bool dim = false)
		{
			const Palette& p = theme.colours;
			ImFont* font = ctx.F(Weight::SemiBold, theme.m.fontBody);
			const float size = theme.S(theme.m.fontBody);
			kit::TextEllipsis(ctx.dl, font, size, ImVec2(r.x0 + theme.S(28.f), r.Centre().y - size * 0.6f), r.W() * 0.62f,
							  dim ? p.textSecondary : p.text, left);
			if (right && right[0])
			{
				ImFont* rf = ctx.F(Weight::Regular, theme.m.fontBody);
				const ImVec2 ts = kit::TextSize(rf, size, right);
				kit::Text(ctx.dl, rf, size, ImVec2(r.x1 - theme.S(28.f) - ts.x, r.Centre().y - size * 0.6f), p.textSecondary, right);
			}
		}
	}

	void FoldersUI::DrawPage(Ctx& ctx, Theme& theme, Fonts& fonts, float dt, View& view)
	{
		(void)fonts;
		(void)dt;
		if (view.page == Page::DataFolder || view.page == Page::StateFolder)
		{
			DrawData(ctx, theme, view);
			return;
		}
		if (view.page == Page::Account)
		{
			DrawAccount(ctx, theme, view);
			return;
		}
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		widget::PageTitle(ctx, Icon::Folder, PageTitle(view.page));

		const int visible = static_cast<int>((kBottomY - kFirstRow) / kRowH);
		if (view.focus < view.scroll)
			view.scroll = view.focus;
		if (view.focus >= view.scroll + visible)
			view.scroll = view.focus - visible + 1;

		// a list longer than the page: the rows scrolled away are not drawn over the title or the button hints
		const bool list = view.page != Page::Mlc && view.page != Page::NfcFolder && view.page != Page::ShareForm;
		if (list)
			dl->PushClipRect(theme.P(0.f, kFirstRow - 9.f), theme.P(1920.f, kFirstRow + visible * kRowH), true);
		if (view.page == Page::GamePaths)
		{
			for (int i = 0; i < static_cast<int>(m_gamePaths.size()); ++i)
			{
				const Rect r = DrawListRow(ctx, theme, i, view.focus, view.scroll);
				RowText(ctx, theme, r, m_gamePaths[i].c_str(), "");
			}
			const int addRow = static_cast<int>(m_gamePaths.size());
			const Rect r = DrawListRow(ctx, theme, addRow, view.focus, view.scroll);
			RowText(ctx, theme, r, "Add a Game Folder...", "");
		}
		else if (view.page == Page::GraphicPackFolders)
		{
			for (int i = 0; i < static_cast<int>(m_packFolders.size()); ++i)
			{
				const Rect r = DrawListRow(ctx, theme, i, view.focus, view.scroll);
				RowText(ctx, theme, r, m_packFolders[i].c_str(), "");
			}
			const int addRow = static_cast<int>(m_packFolders.size());
			const Rect r = DrawListRow(ctx, theme, addRow, view.focus, view.scroll);
			RowText(ctx, theme, r, "Add a Community Patch Folder...", "");
		}
		else if (view.page == Page::Mlc || view.page == Page::NfcFolder)
		{
			kit::Text(dl, ctx.F(Weight::Regular, theme.m.fontBody), theme.S(theme.m.fontBody), theme.P(kListX, kTopY + 54.f),
					  p.textSecondary, ("Current: " + (m_mlc.empty() ? m_mlcDefault : m_mlc)).c_str());
			const Rect r0 = DrawListRow(ctx, theme, 0, view.focus, view.scroll);
			RowText(ctx, theme, r0, "Choose a folder...", "");
			const Rect r1 = DrawListRow(ctx, theme, 1, view.focus, view.scroll);
			RowText(ctx, theme, r1, "Restore the default folder", m_mlcDefault.c_str());
		}
		else if (view.page == Page::Shares)
		{
			for (int i = 0; i < static_cast<int>(m_shares.size()); ++i)
			{
				const Rect r = DrawListRow(ctx, theme, i, view.focus, view.scroll);
				char left[256];
				std::snprintf(left, sizeof(left), "%s   %s://%s/%s", m_shares[i].name.c_str(), m_shares[i].nfs ? "nfs" : "smb",
							  m_shares[i].host.c_str(), m_shares[i].path.c_str());
				RowText(ctx, theme, r, left, m_shares[i].status.c_str());
			}
			const int add = static_cast<int>(m_shares.size());
			RowText(ctx, theme, DrawListRow(ctx, theme, add, view.focus, view.scroll), "Add a Network Share...", "");
			RowText(ctx, theme, DrawListRow(ctx, theme, add + 1, view.focus, view.scroll), "Default Share Account: User",
					m_account.user.empty() ? "guest" : m_account.user.c_str());
			const std::string stars = m_account.password.empty() ? std::string("(none)") : std::string(m_account.password.size(), '*');
			RowText(ctx, theme, DrawListRow(ctx, theme, add + 2, view.focus, view.scroll), "Default Share Account: Password", stars.c_str());
		}
		else if (view.page == Page::ShareForm)
			DrawShareForm(ctx, theme, view);
		else if (view.page == Page::SystemFiles)
		{
			for (int i = 0; i < static_cast<int>(m_systemFiles.size()); ++i)
			{
				const Rect r = DrawListRow(ctx, theme, i, view.focus, view.scroll);
				const SystemFileRow& f = m_systemFiles[i];
				RowText(ctx, theme, r, f.label.c_str(), f.note.c_str(), !f.present);
			}
		}
		if (list)
			dl->PopClipRect();
	}

	void FoldersUI::DrawShareForm(Ctx& ctx, Theme& theme, View& view)
	{
		const Palette& p = theme.colours;
		struct Field { const char* label; std::string value; };
		std::vector<Field> fields;
		fields.push_back({"Type", m_formNfs ? "NFS" : "SMB"});
		fields.push_back({"Server", m_form.host});
		fields.push_back({m_formNfs ? "Export" : "Share / Folder", m_form.path});
		fields.push_back({"Name", m_form.name});
		if (m_formNfs)
		{
			fields.push_back({"User ID (uid)", m_account.uid});
			fields.push_back({"Group ID (gid)", m_account.gid});
		}
		else
		{
			fields.push_back({"User", m_form.user.empty() ? "(default account)" : m_form.user});
			fields.push_back({"Password", std::string(m_form.password.size(), '*')});
		}
		for (int i = 0; i < static_cast<int>(fields.size()); ++i)
		{
			const Rect r = DrawListRow(ctx, theme, i, view.focus, 0);
			RowText(ctx, theme, r, fields[i].label, fields[i].value.c_str());
		}
		const int base = static_cast<int>(fields.size());
		RowText(ctx, theme, DrawListRow(ctx, theme, base, view.focus, 0), "Test Share", "");
		RowText(ctx, theme, DrawListRow(ctx, theme, base + 1, view.focus, 0), m_formIndex < 0 ? "Add This Share" : "Save Changes", "");
		// the test/discover result
		if (!m_jobText.empty())
		{
			const ImVec2 at = theme.P(kListX, kBottomY - 70.f);
			std::string line = m_jobText;
			if (m_job >= 0)
				line = std::string("working") + std::string(1 + (static_cast<int>(m_jobSpin * 2) % 3), '.');
			kit::Text(ctx.dl, ctx.F(Weight::Regular, theme.m.fontSmall), theme.S(theme.m.fontSmall), at, p.textSecondary, line.c_str());
			for (int i = 0; i < static_cast<int>(m_jobList.size()) && i < 3; ++i)
				kit::Text(ctx.dl, ctx.F(Weight::Regular, theme.m.fontSmall), theme.S(theme.m.fontSmall),
						  theme.P(kListX, kBottomY - 40.f + i * 28.f), p.textSecondary, m_jobList[i].c_str());
		}
	}

	void FoldersUI::DrawBrowser(Ctx& ctx, Theme& theme, Fonts& fonts, View& view)
	{
		(void)fonts;
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		const char* title = m_browsePath.empty() ? "Choose a Place" : m_browsePath.c_str();
		widget::PageTitle(ctx, Icon::Folder, title);

		const int visible = static_cast<int>((kBottomY - kFirstRow) / kRowH);
		if (view.focus < view.scroll)
			view.scroll = view.focus;
		if (view.focus >= view.scroll + visible)
			view.scroll = view.focus - visible + 1;

		if (m_browsePath.empty())
		{
			for (int i = 0; i < static_cast<int>(m_places.size()); ++i)
			{
				const Rect r = DrawListRow(ctx, theme, i, view.focus, view.scroll);
				const char* kind = m_places[i].kind == FolderPlace::Usb ? "USB" : m_places[i].kind == FolderPlace::Share ? "Share" : "Console";
				RowText(ctx, theme, r, m_places[i].label.c_str(), kind);
			}
			return;
		}

		int row = 0;
		if (m_browseFoldersOnly || m_picked)
			RowText(ctx, theme, DrawListRow(ctx, theme, row++, view.focus, view.scroll), "Choose This Folder", "");
		RowText(ctx, theme, DrawListRow(ctx, theme, row++, view.focus, view.scroll), "Up One Folder", "");
		if (m_listJob >= 0)
		{
			const std::string reading = std::string("Reading the folder") + std::string(1 + (static_cast<int>(m_jobSpin * 2) % 3), '.');
			kit::Text(dl, ctx.F(Weight::Regular, theme.m.fontBody), theme.S(theme.m.fontBody), theme.P(kListX + 28.f, kFirstRow + BrowseHead() * kRowH + 18.f),
					  p.textSecondary, reading.c_str());
		}
		if (!m_browseError.empty())
		{
			kit::Text(dl, ctx.F(Weight::Regular, theme.m.fontSmall), theme.S(theme.m.fontSmall), theme.P(kListX, kBottomY - 30.f),
					  p.bad, m_browseError.c_str());
		}
		ctx.PointMore(ListRect(ctx, visible), view.scroll > 0, view.scroll + visible < BrowseHead() + static_cast<int>(m_browseEntries.size()));
		for (int i = 0; i < static_cast<int>(m_browseEntries.size()); ++i)
		{
			const int idx = i + BrowseHead();
			if (idx < view.scroll || idx >= view.scroll + visible)
				continue;
			const Rect r = DrawListRow(ctx, theme, idx, view.focus, view.scroll);
			const FsEntry& e = m_browseEntries[i];
			if (e.isDirectory)
				DrawIcon(dl, Icon::Folder, ImVec2(r.x0 + theme.S(34.f), r.Centre().y), theme.S(30.f), p.accent);
			char right[48] = "";
			if (!e.isDirectory)
				std::snprintf(right, sizeof(right), "%llu KiB", static_cast<unsigned long long>((e.size + 1023) / 1024));
			ImFont* font = ctx.F(Weight::SemiBold, theme.m.fontBody);
			kit::TextEllipsis(dl, font, theme.S(theme.m.fontBody), ImVec2(r.x0 + theme.S(64.f), r.Centre().y - theme.S(theme.m.fontBody) * 0.6f),
							  r.W() * 0.7f, e.isDirectory ? p.text : p.textSecondary, e.name.c_str());
			if (right[0])
			{
				const ImVec2 ts = kit::TextSize(font, theme.S(theme.m.fontBody), right);
				kit::Text(dl, font, theme.S(theme.m.fontBody), ImVec2(r.x1 - theme.S(28.f) - ts.x, r.Centre().y - theme.S(theme.m.fontBody) * 0.6f),
						  p.textSecondary, right);
			}
		}
	}

	void FoldersUI::DrawPick(Ctx& ctx, Theme& theme, View& view)
	{
		const Palette& p = theme.colours;
		widget::PageTitle(ctx, Icon::Folder, m_pickTitle.c_str());
		const int visible = static_cast<int>((kBottomY - kFirstRow) / kRowH);
		if (view.focus < view.scroll)
			view.scroll = view.focus;
		if (view.focus >= view.scroll + visible)
			view.scroll = view.focus - visible + 1;
		ctx.PointMore(ListRect(ctx, visible), view.scroll > 0, view.scroll + visible < static_cast<int>(m_pickRows.size()));
		for (int i = view.scroll; i < static_cast<int>(m_pickRows.size()) && i < view.scroll + visible; ++i)
		{
			const Rect r = DrawListRow(ctx, theme, i, view.focus, view.scroll);
			RowText(ctx, theme, r, m_pickRows[i].c_str(), "");
		}
		if (static_cast<int>(m_pickRows.size()) > visible)
		{
			char count[32];
			std::snprintf(count, sizeof(count), "%d of %zu", view.focus + 1, m_pickRows.size());
			ImFont* small = ctx.F(Weight::Regular, theme.m.fontSmall);
			const ImVec2 cs = kit::TextSize(small, theme.S(theme.m.fontSmall), count);
			const ImVec2 at = theme.P(kListX + kListW, kTopY + 16.f);
			kit::Text(ctx.dl, small, theme.S(theme.m.fontSmall), ImVec2(at.x - cs.x, at.y), p.textSecondary, count);
		}
	}

	void FoldersUI::Hints(Ctx& ctx, Theme& theme) const
	{
		const Metrics& mt = theme.m;
		const float y = theme.P(0, mt.hintY).y;
		float x = theme.P(64.f, 0).x;
		const float gap = theme.S(40.f);
		if (m_stack.empty())
			return;
		const View& view = m_stack.back();
		if (view.kind == View::Kind::Page && (view.page == Page::DataFolder || view.page == Page::StateFolder))
		{
			HintsData(ctx, theme);
			return;
		}
		if (view.kind == View::Kind::Keyboard)
		{
			m_entry.Hints(ctx, theme, x);
			return;
		}
		if (view.kind == View::Kind::Page && view.page == Page::Account)
		{
			HintsAccount(ctx, theme);
			return;
		}
		auto hint = [&](Glyph g, const char* label) { x += widget::Hint(ctx, x, y, g, label, false) + gap; };
		hint(Glyph::DPad, "Navigate");
		if (view.kind == View::Kind::Page && view.page == Page::ShareForm && m_job >= 0)
			hint(Glyph::Circle, "Cancel"); // "working...": nothing else is taken until it ends
		else
		{
			// what Cross does on the row, and Square where there is something to remove
			const char* cross = "Choose";
			bool removes = false;
			if (view.kind == View::Kind::Browser)
			{
				const int entry = view.focus - BrowseHead();
				const bool folder = m_browsePath.empty() || entry == -1 ||
									(entry >= 0 && entry < static_cast<int>(m_browseEntries.size()) && m_browseEntries[entry].isDirectory);
				cross = folder ? "Open" : "Choose";
			}
			else if (view.kind == View::Kind::Page)
				switch (view.page)
				{
				case Page::GamePaths:
				case Page::GraphicPackFolders:
				{
					const size_t folders = view.page == Page::GamePaths ? m_gamePaths.size() : m_packFolders.size();
					removes = view.focus < static_cast<int>(folders);
					cross = removes ? nullptr : "Add";
					break;
				}
				case Page::Shares:
					removes = view.focus < static_cast<int>(m_shares.size());
					cross = view.focus == static_cast<int>(m_shares.size()) ? "Add" : "Change";
					break;
				case Page::ShareForm: cross = view.focus < kShareFormFields ? "Change" : view.focus == kShareFormFields ? "Test" : "Save"; break;
				case Page::NfcFolder:
				case Page::Mlc: cross = view.focus == 0 ? "Choose" : "Restore"; break;
				default: break;
				}
			if (cross)
				hint(Glyph::Cross, cross);
			hint(Glyph::Circle, "Back");
			if (removes)
				hint(Glyph::Square, "Remove");
			if (view.kind == View::Kind::Page && view.page == Page::SystemFiles && view.focus >= 0 &&
				view.focus < static_cast<int>(m_systemFiles.size()) && m_systemFiles[view.focus].restorable)
				hint(Glyph::Square, "Restore");
			if (view.kind == View::Kind::Page && view.page == Page::ShareForm)
				hint(Glyph::Triangle, view.focus != kShareFormPathRow ? "Find Servers" : m_formNfs ? "List the Exports" : "List the Shares");
		}
	}
}
