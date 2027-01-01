// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Settings > Folders, the way Crux2's Settings > Folders works: game paths, the MLC folder,
// network shares and the system files, each chosen from any folder with a folder/file browser, an
// on-screen keyboard and a number pad. The launcher (CemuPS5Ui) has no Cemu headers, so it reaches
// Cemu's game paths, the shares and the file system through IFolderServices; the console implements it
// (frontend/FolderServices.cpp) and the PC preview with a fake. Network work is asked for as a job and
// polled each frame, so the launcher never blocks.
#pragma once

#include "ui/DrawKit.h"
#include "ui/Fonts.h"
#include "ui/Input.h"
#include "ui/TextEntry.h"
#include "ui/Theme.h"
#include "ui/Widgets.h" // Ctx

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ps5::ui
{
	// One entry of a folder.
	struct FsEntry
	{
		std::string name;
		bool isDirectory = false;
		uint64_t size = 0;
	};

	// A place the browser starts from (the console's storage, a USB drive, a share).
	struct FolderPlace
	{
		std::string label; // "Console Storage", "USB Drive 1", "Internal Storage", "M.2 Storage", "nas (share)"
		std::string path;  // "/data", "/mnt/usb0", "/mnt/ext0", "/mnt/ext1", "/smb/nas"
		enum Kind : uint8_t { Console, Usb, Share } kind = Console;
	};

	// A network share as the settings show it.
	struct ShareRow
	{
		std::string name;
		std::string host;
		std::string path;
		std::string user;     // "" means the file's default account
		std::string password;
		bool nfs = false;
		std::string mount;    // "/smb/<name>" when mounted, else ""
		std::string status;   // a short word for the list ("mounted", "not mounted", or a problem)
	};

	// The file-sharing account used for shares that have none of their own.
	struct ShareAccount
	{
		std::string user = "guest";
		std::string password;
		std::string uid = "1000";
		std::string gid = "1000";
	};

	// A system file Cemu can use (keys.txt, the shared fonts, otp.bin, seeprom.bin).
	struct SystemFileRow
	{
		std::string id;    // "keys", "CafeStd", "otp", "seeprom", ...
		std::string label; // "keys.txt", "Shared Font (Standard)", "otp.bin", "seeprom.bin"
		std::string note;  // "supplied", "default (commented)", "not set", ...
		bool present = false;
		bool restorable = false; // Settings > Folders copied it in: Restore deletes that copy (after a confirmation)
	};

	// The data folder (where Cemu keeps the MLC, the caches, the graphic packs...): a place it can be.
	struct DataPlace
	{
		std::string label; // "Console Storage", "USB Drive 1", ...
		std::string path;  // "/data/cemu", "/mnt/usb0/Cemu", ...
		std::string free;  // "312 GB free", "" when not known
		bool current = false;
		FolderPlace::Kind kind = FolderPlace::Console;
	};

	struct DataFolderNow
	{
		std::string path, free;
		bool chosen = false;  // false: the first start's question is asked
		std::string missing;  // the one chosen, when its drive is not there (another is used for now)
	};

	enum class DataFolderStage : uint8_t
	{
		Idle,
		Checking, // how much is here and there
		Question, // move it, or use the folder as it is
		Moving,	  // copied (or renamed on one drive)
		Removing, // everything is there: the old copy is deleted
		Using,	  // the folder is taken as it is
		Returned, // the missing drive is back
		Done,	  // `message`
		Failed,	  // `message`; nothing changed
	};

	struct DataFolderStatus
	{
		DataFolderStage stage = DataFolderStage::Idle;
		std::string target;
		uint64_t have = 0, there = 0;	// Question: the data in use, and what the folder holds already
		uint64_t bytes = 0, total = 0;	// Moving, Removing
		std::string file, message;
	};

	// "1.4 GB", "312 MB"
	std::string SizeText(uint64_t bytes);

	// An account of the MLC (Cemu's Account settings; frontend/AccountServices.cpp).
	struct AccountRow
	{
		uint32_t persistentId = 0;
		std::string miiName;	  // UTF-8, at most 10 characters
		std::string birthday;	  // "2001-05-12", "" when not set
		int gender = 0;			  // Cemu's: 0 Female, 1 Male
		std::string email;
		int country = 0;
		std::string countryCode;  // "NN" when not set
		bool active = false;
		bool ownMii = false;	  // its Mii is not the one Cemu makes for a new account
	};
	// What the active account's online play needs, and its Network Service (frontend/OnlineFiles.cpp).
	struct OnlineRow
	{
		int service = 0;			// Cemu's NetworkService: 0 Offline, 2 Pretendo, 3 Custom
		bool customService = false; // there is a network_services.xml
		bool ready = false;			// the files are there and the account is linked: a service can be chosen
		bool files = false;			// the files of the Wii U alone are complete: the account can sign in
		bool started = false;		// some of it is there
		std::string problem;		// a sentence: what is missing ("" when ready)
		std::string accountId;		// the PNID the account is linked to, "" for none
	};
	struct CountryRow
	{
		int index = 0;
		std::string code; // "US"
	};

	// A background job's kind and, when done, its result.
	enum class FolderJobKind : uint8_t
	{
		TestShare,
		DiscoverServers,
		ListShares,
		CopySystemFile,
		ReadMii,	// a Mii file read, checked and given to an account
		FindOnlineFiles, // a folder searched for the files online play needs, and those put in place
		SignIn,		// the active account signed in with a PNID and its password
		ListFolder, // a folder on a network share, for the browser (a share can take seconds to answer)
	};

	// A file server found on the local network (DiscoverServers).
	struct ServerRow
	{
		std::string ip;
		std::string name; // its NetBIOS name, "" when it gave none
		bool smb = false; // answered on port 445
		bool nfs = false; // answered on port 2049
	};

	struct FolderJobResult
	{
		bool ok = false;
		std::string message;          // a sentence for the screen
		std::vector<std::string> list; // discovered servers (a line each), or a server's shares/exports
		std::vector<FsEntry> entries;  // ListFolder: the folder's entries
		std::vector<ServerRow> servers; // DiscoverServers: the servers, picked from a list
	};

	// What the launcher asks of Cemu for Settings > Folders. Every call is on the launcher's thread; the
	// jobs run elsewhere and are polled. A path is the console's, a USB drive's (/mnt) or a share's (/smb).
	class IFolderServices
	{
	public:
		virtual ~IFolderServices() = default;

		// The places the browser offers at its top.
		virtual std::vector<FolderPlace> Places() = 0;
		// A folder's entries (foldersOnly for the folder browser; files too for a file picker). False and
		// `error` when it cannot be read (a share that does not answer, a drive pulled).
		virtual bool List(const std::string& path, bool foldersOnly, std::vector<FsEntry>& out, std::string& error) = 0;
		// Whether listing the path can take seconds (a network share): the browser lists it as a job instead.
		virtual bool ListsSlowly(const std::string& path) = 0;

		// Cemu's game paths (GamePaths). Add/Remove take effect at the next scan; the launcher asks for one.
		virtual std::vector<std::string> GamePaths() = 0;
		virtual void AddGamePath(const std::string& path) = 0;
		virtual void RemoveGamePath(const std::string& path) = 0;
		virtual void RescanGames() = 0;

		// The Graphic Pack Folders (Cemu-PS5's own: the folders Cemu loads graphic packs from besides its
		// graphicPacks folder). Add/Remove save the list and load the packs again.
		virtual std::vector<std::string> GraphicPackFolders() = 0;
		virtual void AddGraphicPackFolder(const std::string& path) = 0;
		virtual void RemoveGraphicPackFolder(const std::string& path) = 0;

		// Cemu's MLC folder (mlc_path). The default is /data/cemu/mlc01.
		virtual std::string MlcPath() = 0;
		virtual std::string DefaultMlcPath() = 0;
		// "" restores the default. False and `error` for a folder that cannot hold the MLC (a network share, a
		// folder that cannot be written); the setting is not changed then.
		virtual bool SetMlcPath(const std::string& path, std::string& error) = 0;

		// The data folder. CheckDataFolder starts a choice (false and `error` for a folder that cannot be used);
		// PollDataFolder, each frame while the page is open, carries it on: a question only when there is data
		// worth one, answered by MoveDataFolder or UseDataFolder. RetryDataFolder looks for a missing one again.
		virtual DataFolderNow DataFolder() = 0;
		virtual std::vector<DataPlace> DataPlaces() = 0;
		virtual bool CheckDataFolder(const std::string& path, std::string& error) = 0;
		virtual void MoveDataFolder() = 0;
		virtual void UseDataFolder() = 0;
		virtual void CancelDataFolder() = 0;
		virtual bool RetryDataFolder() = 0;
		virtual void DataFolderForNow() = 0;
		virtual DataFolderStatus PollDataFolder() = 0;

		// The Save State Folder. StatePlaces: where it can be, the first (path "") with Cemu's data. ChooseStateFolder begins to
		// move the save states there (false and `error`: it cannot); PollStateFolder, each frame, says how far that is.
		virtual std::vector<DataPlace> StatePlaces() = 0;
		virtual std::string StateFolder() = 0; // the folder in use
		virtual std::string MissingStateFolder() = 0; // or, when its drive or share is not there now, else ""
		virtual bool ChooseStateFolder(const std::string& path, std::string& error) = 0;
		virtual DataFolderStatus PollStateFolder() = 0;
		virtual void CancelStateFolder() = 0;

		// The folder with the player's NFC tag files; "" restores the default.
		virtual std::string NfcFolder() = 0;
		virtual std::string DefaultNfcFolder() = 0;
		virtual void SetNfcFolder(const std::string& path) = 0;

		// The network shares (network.cfg) and the default account.
		virtual std::vector<ShareRow> Shares() = 0;
		virtual ShareAccount DefaultAccount() = 0;
		virtual void SetDefaultAccount(const ShareAccount& account) = 0;
		// Add (index < 0) or replace share `index`; the mount is made and saved. False and `error` on a bad value.
		virtual bool SaveShare(int index, const ShareRow& share, std::string& error) = 0;
		virtual void RemoveShare(int index) = 0;

		// The system files, and restoring one Settings > Folders copied in (its copy deleted). False and `error`
		// when it was not copied in here, or could not be deleted.
		virtual std::vector<SystemFileRow> SystemFiles() = 0;
		virtual bool RestoreSystemFile(const std::string& id, std::string& error) = 0;

		// The accounts (Settings > General > Active account). SaveAccount writes `account`'s name, birthday, gender, email and
		// country; DefaultMii gives it back the Mii Cemu makes. False and `error` when nothing was changed.
		virtual std::vector<AccountRow> Accounts() = 0;
		virtual std::vector<CountryRow> Countries() = 0;
		// The active account's online play. SetNetworkService: false and `error` when something it needs is missing.
		virtual OnlineRow Online() = 0;
		virtual bool SetNetworkService(int service, std::string& error) = 0;
		virtual bool SignOut(uint32_t persistentId, std::string& error) = 0; // the PNID and its password leave the account
		virtual bool ChooseAccount(uint32_t persistentId, std::string& error) = 0;
		virtual bool CreateAccount(const std::string& miiName, std::string& error) = 0;
		virtual bool DeleteAccount(uint32_t persistentId, std::string& error) = 0;
		virtual bool SaveAccount(const AccountRow& account, std::string& error) = 0;
		virtual bool DefaultMii(uint32_t persistentId, std::string& error) = 0;
		// Whether the start asks for an account: the only one is still as Cemu made it, and it was not asked before.
		virtual bool AccountQuestion() = 0;
		virtual void AccountAnswered() = 0;

		// Background jobs. StartJob returns a token (>=0) or -1; PollJob gives the result once, when done.
		//   TestShare / ListShares: the share is job.share.
		//   DiscoverServers: no parameters; the result's servers.
		//   ListShares: the result's list (a server's SMB shares, or its NFS exports), from job.share's host and
		//   type and its account (or job.account's).
		//   CopySystemFile: job.systemFileId and job.path (the file picked, copied into the data folder).
		//   ReadMii: job.path (a Mii file) and job.persistentId.
		//   SignIn: job.signInId, job.password and job.persistentId.
		//   ListFolder: job.path and job.foldersOnly; the result's entries.
		struct JobRequest
		{
			FolderJobKind kind = FolderJobKind::TestShare;
			ShareRow share;
			ShareAccount account;
			std::string systemFileId;
			std::string path;
			bool foldersOnly = true;
			uint32_t persistentId = 0;
			std::string signInId, password;
		};
		virtual int StartJob(const JobRequest& job) = 0;
		virtual bool PollJob(int token, FolderJobResult& out) = 0;
		virtual void CancelJob(int token) = 0;
	};

	// The Settings > Folders controller: its own pages (game paths, MLC, shares, system files), the
	// folder/file browser, and the on-screen keyboard and number pad. Drawn full-screen over the
	// Settings screen while open. Self-contained navigation; the launcher routes input and drawing to it
	// while Active().
	class FoldersUI
	{
	public:
		enum class Page : uint8_t
		{
			GamePaths,
			Mlc,
			Shares,
			ShareForm,
			SystemFiles,
			GraphicPackFolders,
			DataFolder, // ui/DataFolderPage.cpp
			StateFolder, // the same file: it looks and moves like the data folder
			NfcFolder,
			Account,	// Settings > General > Active account, ui/AccountPage.cpp
		};

		void Bind(IFolderServices* services) { m_services = services; }
		bool Active() const { return !m_stack.empty(); }
		// Open a page (from a Settings > Folders row). Does nothing without a service.
		void Open(Page page);
		// The data folder's page as the start asks it: the first start's question, or the folder that is not there.
		// False when there is nothing to ask.
		bool OpenDataQuestion();
		// The account's page as the first start asks it: the name, the Mii, the birthday, the gender and the country.
		// False when there is nothing to ask.
		bool OpenAccountQuestion();
		// The browser alone, for another page: a folder, or a file whose name ends in `fileType` (".zip", or ".zip;.cemod"). `picked`
		// gets the path; nothing is called when it is left. "": a folder to write to, so no network share.
		void OpenPicker(const std::string& fileType, std::function<void(const std::string&)> picked);
		void Close();
		// Returns false when it has closed itself (the launcher returns to the Settings screen).
		bool Input(const NavFrame& in, float dt);
		void Draw(Ctx& ctx, Theme& theme, Fonts& fonts, float dt);
		// A hint line for the bottom bar (what the buttons do now).
		void Hints(Ctx& ctx, Theme& theme) const;

		// What the screens hold now, for the preview's checks.
		const ShareRow& Form() const { return m_form; }
		const std::string& Message() const { return m_message; }
		const std::string& JobText() const { return m_jobText; }
		bool JobRunning() const { return m_job >= 0; }
		const DataFolderStatus& Data() const { return m_data; }
		const std::vector<AccountRow>& AccountList() const { return m_accounts; }
		const std::string& AccountError() const { return m_accountError; }
		bool AskingDelete() const { return m_deleteAccount != 0; }
		bool AskedData() const { return m_dataAsked; }
		bool Picking() const { return !m_stack.empty() && m_stack.back().kind == View::Kind::Pick; }

	private:
		// One screen on the stack: a page, the folder/file browser, a text field (the keyboard), or a list to
		// pick one from (the servers found, a server's shares or exports).
		struct View
		{
			enum class Kind : uint8_t { Page, Browser, Keyboard, Pick } kind = Kind::Page;
			Page page = Page::GamePaths;
			int focus = 0;
			int scroll = 0;
		};
		IFolderServices* m_services = nullptr;
		std::vector<View> m_stack;

		// loaded data for the open pages
		std::vector<std::string> m_gamePaths;
		std::vector<std::string> m_packFolders;
		std::string m_mlc, m_mlcDefault;
		std::vector<ShareRow> m_shares;
		ShareAccount m_account;
		std::vector<SystemFileRow> m_systemFiles;
		std::vector<FolderPlace> m_places;

		// the folder/file browser
		std::vector<FsEntry> m_browseEntries;
		std::string m_browsePath;   // "" at the places list
		std::string m_browseError;
		bool m_browseFoldersOnly = true;
		std::function<void(const std::string&)> m_picked; // OpenPicker's
		std::string m_pickType;
		int m_listJob = -1;         // a folder on a share being listed (a job): "Reading the folder..." meanwhile

		// the share form being edited
		ShareRow m_form;
		int m_formIndex = -1; // -1: a new share
		bool m_formNfs = false;

		// a running job
		int m_job = -1;
		FolderJobKind m_jobKind = FolderJobKind::TestShare;
		std::string m_jobText;   // a line shown while it runs / its result
		std::vector<std::string> m_jobList;
		bool m_jobNfs = false; // ListShares: asked for an NFS server's exports
		float m_jobSpin = 0.f;

		// the pick list: what it picks, its title and rows, and what a row stands for
		enum class PickFor : uint8_t { Server, Share, Account, Country };
		PickFor m_pickFor = PickFor::Server;
		std::string m_pickTitle;
		std::vector<std::string> m_pickRows;
		std::vector<ServerRow> m_pickServers; // PickFor::Server: a row's server
		bool m_pickNfs = false;               // PickFor::Share: the rows are NFS exports

		// the on-screen keyboard / number pad
		enum class EditCommit : uint8_t // what is saved when the text is done
		{
			None,
			Account, // the default share account
			NewAccount, MiiName, Birthday, Email, SignInId, SignInPassword, // Settings > General > Active account
		};
		TextEntry m_entry;
		std::string* m_editTarget = nullptr; // the string being typed
		EditCommit m_editCommit = EditCommit::None;

		// a toast/message inside the pages
		std::string m_message;
		float m_messageTime = 0.f;

		// Restore and Remove ask first: Square once names what goes, Square again within a few seconds does it
		std::string m_confirmRestore;
		bool SquareAgain(const std::string& what, const std::string& question); // true the second time
		int BrowseHead() const { return m_browseFoldersOnly || m_picked ? 2 : 1; } // the browser's rows above a folder's entries
		float m_confirmTime = 0.f;

		// the data folder's page
		bool m_dataStates = false; // the page is the Save State Folder's
		bool m_dataAsked = false; // opened by the start: it is answered, not left
		DataFolderNow m_dataNow;
		std::vector<DataPlace> m_dataPlaces;
		DataFolderStatus m_data;
		std::string m_dataError;
		int m_dataFocus = 0; // the question's rows
		int DataRows() const;
		void ReloadData();
		DataFolderStatus PollData();
		void ChooseData(const std::string& path);
		void InputData(const NavFrame& in, View& view);
		void DrawData(Ctx& ctx, Theme& theme, View& view);
		void HintsData(Ctx& ctx, Theme& theme) const;

		// Settings > General > Active account's page
		std::vector<AccountRow> m_accounts;
		std::vector<CountryRow> m_countries;
		OnlineRow m_online;
		std::string m_accountNote; // what the last search for online files brought
		void ChooseOnlineFolder(const std::string& path);
		void NextNetworkService(int step);
		std::string m_signInId; // typed, while its password is asked for
		void StartSignIn();
		bool AccountJob() const { return m_job >= 0 && (m_jobKind == FolderJobKind::ReadMii || m_jobKind == FolderJobKind::FindOnlineFiles || m_jobKind == FolderJobKind::SignIn); }
		std::string m_accountText;	// the text being typed for it
		std::string m_accountError; // why the last change was not made
		uint32_t m_deleteAccount = 0; // the account the question asks about
		bool m_accountAsked = false;  // opened by the start: fewer rows, and the last one ends it
		std::vector<int> AccountRowIds() const; // the page's rows, from top to bottom
		const AccountRow* ActiveAccount() const;
		int AccountRows() const;
		void ReloadAccounts();
		void AccountChanged(bool ok, const std::string& error, const char* message);
		void AccountTyped(EditCommit what);
		void AccountPicked(PickFor what, size_t row);
		void ChooseMiiFile(const std::string& path);
		void InputAccount(const NavFrame& in, View& view);
		void DrawAccount(Ctx& ctx, Theme& theme, View& view);
		void HintsAccount(Ctx& ctx, Theme& theme) const;

		void ReloadFor(Page page);
		void PushBrowser(const std::string& startPath, bool foldersOnly, const char* title);
		void OpenBrowseFolder(const std::string& path);
		void SortBrowseEntries();
		void PushKeyboard(const std::string& title, std::string& target, bool numberPad, EditCommit commit = EditCommit::None,
						  size_t maxLength = TextEntry::kMaxText, bool secret = false);
		void StartJob(FolderJobKind kind);
		void PollJob();
		void SetMessage(const std::string& text);
		void PushPick(PickFor what, const char* title, std::vector<std::string> rows);
		void ShareFormTriangle(const View& view);

		// page input/draw
		void DrawPage(Ctx& ctx, Theme& theme, Fonts& fonts, float dt, View& view);
		void DrawShareForm(Ctx& ctx, Theme& theme, View& view);
		void DrawBrowser(Ctx& ctx, Theme& theme, Fonts& fonts, View& view);
		void DrawPick(Ctx& ctx, Theme& theme, View& view);
		void InputPage(const NavFrame& in, View& view);
		void InputBrowser(const NavFrame& in, View& view);
		void InputKeyboard(const NavFrame& in);
		void InputPick(const NavFrame& in, View& view);
		int RowCount(const View& view) const;
		bool IsPlaceRoot() const;

	public:
		// The keyboard's limit (a path or a password longer than this is not typed).
		static constexpr size_t kMaxText = TextEntry::kMaxText;
		// The share form's rows: Type, Server, Share/Export, Name, then User and Password (SMB) or User ID and
		// Group ID (NFS), then Test Share and Save; the first action's row.
		static constexpr int kShareFormFields = 6;
		static constexpr int kShareFormRows = kShareFormFields + 2;
		// The share form's Share/Export row: Triangle there lists the server's shares or exports (Find Servers
		// on every other row).
		static constexpr int kShareFormPathRow = 2;
	};
}
