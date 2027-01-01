// SPDX-License-Identifier: MPL-2.0
// Derived from Cemu's start-up (src/main.cpp CemuCommonInit, src/gui/wxgui/CemuApp.cpp OnInit,
// DeterminePaths, CreateDefaultCemuFiles, CreateDefaultMLCFiles), Copyright (C) Cemu project
// contributors, MPL-2.0; it keeps that licence.
// PS5 changes Copyright (C) 2026 Press5elect (Cemu-PS5 by Press5elect; see ps5/notices/NOTICE).
//
// Cemu-PS5 - the headless init (ARCHITECTURE.md 4.1).
//
// The PC's start-up is CemuApp::OnInit and CemuCommonInit; neither is built for the console. This is
// their sequence without the wxWidgets parts, in the same order, marked "OnInit:" and
// "CemuCommonInit:" step by step, so ps5/tools/check-init-drift.py compares the two at every upstream
// merge (a step upstream adds, removes or moves fails it until this file or its allowlist says why).
//
// The PS5 differences:
//   - the paths are the home folder, /data/cemu (config/ for settings.xml and controller profiles;
//     games/, the default game folder; the title list's cache; network.cfg), the data folder the player
//     chose (storage/DataFolder.h: user data and caches, with mlc01/ and keys.txt, supplied by the user,
//     never shipped; the home folder until one is chosen), and the title folder for Cemu's data path
//     (resources/);
//   - folders the title makes are 0777 (umask 0 in App.cpp), so they stay usable over FTP;
//   - no dialogs: what the PC asks in a message box goes to the boot log, and a step that cannot go
//     on returns false;
//   - the write policy (ARCHITECTURE.md 4.11): the MLC's write test file ("writetestdummy") is made
//     at the first start only (the PC makes and removes it at every start); settings.xml is saved at
//     the first start and when a setting changes;
//   - before InitializeGlobalVulkan, the graphics driver's environment (vulkan/RadvEnv.h: the ids
//     Mesa's disk cache needs, its folder under cache/, TMPDIR); Vulkan is RADV, linked into the
//     title (VulkanAPI.cpp's PS5 branch: no loader).

#include "frontend/Init.h"

#include "Cafe/Account/Account.h"
#include "Cafe/CafeSystem.h"
#include "Cafe/Filesystem/FST/KeyCache.h"
#include "Cafe/GraphicPack/GraphicPack2.h"
#include "frontend/DataFolderServices.h"
#include "frontend/GraphicPackServices.h"
#include "frontend/LauncherConfig.h"
#include "Cafe/HW/Espresso/PPCState.h"
#include "Cafe/TitleList/SaveList.h"
#include "Cafe/TitleList/TitleList.h"
#include "Cemu/ncrypto/ncrypto.h"
#include "Common/ExceptionHandler/ExceptionHandler.h"
#include "audio/IAudioAPI.h"
#include "audio/IAudioInputAPI.h"
#include "config/ActiveSettings.h"
#include "config/CemuConfig.h"
#include "config/LaunchSettings.h"
#include "config/NetworkSettings.h"
#include "input/InputManager.h"
#include "util/crypto/aes128.h"

#include "Cafe/HW/Latte/Core/LatteOverlay.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanAPI.h"

#include "diag/bootlog.h"
#include "frontend/KeysText.h"
#include "frontend/LauncherConfig.h"
#include "vulkan/RadvEnv.h"
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
#include "sys/Sandbox.h"       // the USB drives found after elevation
#include "vfs/CemuVfs.h"
#include "vfs/ps5_vfs.h"       // network shares mounted as paths
#include "vfs/ps5_shares.h"
#endif

#include <boost/algorithm/string.hpp>
#include <chrono>
#include <fstream>

namespace
{
	constexpr const char* kDataFolder = "/data/cemu";

	bool s_firstStart = false;

	// CemuApp::DeterminePaths (PS5): the config in the home folder, user data and caches in the data folder
	// (the same one until the player chooses another); the package's folder for Cemu's data.
	bool DeterminePaths(const char* titleFolder)
	{
		std::error_code ec;
		const fs::path home = kDataFolder;
		if (!fs::exists(home, ec))
			fs::create_directories(home, ec);
		const fs::path data = _utf8ToPath(ps5::frontend::DataFolderAtStart(kDataFolder));
		std::set<fs::path> failedWriteAccess;
		ActiveSettings::SetPaths(true, fs::path(titleFolder) / "eboot.bin", data, home / "config", data / "cache",
								 fs::path(titleFolder), failedWriteAccess);
		for (auto&& path : failedWriteAccess)
			ps5::bootlog::Line("init: Cemu can't write to %s", _pathToUtf8(path).c_str());
		ps5::bootlog::Line("init: paths: user data %s, config %s, cache %s, data %s",
						   _pathToUtf8(ActiveSettings::GetUserDataPath()).c_str(), _pathToUtf8(ActiveSettings::GetConfigPath()).c_str(),
						   _pathToUtf8(ActiveSettings::GetCachePath()).c_str(), _pathToUtf8(ActiveSettings::GetDataPath()).c_str());
		return failedWriteAccess.empty();
	}

	// CemuApp::CreateDefaultCemuFiles, and the home folder's games/.
	bool CreateDefaultCemuFiles()
	{
		std::error_code ec;
		for (const fs::path& folder : {ActiveSettings::GetConfigPath("controllerProfiles"), ActiveSettings::GetUserDataPath("memorySearcher"),
									   fs::path(kDataFolder) / "games"})
		{
			if (!fs::exists(folder, ec) && !fs::create_directories(folder, ec))
			{
				ps5::bootlog::Line("init: Couldn't create a required cemu directory or file! (%s: %s)", _pathToUtf8(folder).c_str(),
								   ec.message().c_str());
				return false;
			}
		}
		return true;
	}

	// CemuApp::CreateDefaultMLCFiles; the write test file only at the first start.
	bool CreateDefaultMLCFiles(const fs::path& mlc, bool writeTest)
	{
		auto CreateDirectoriesIfNotExist = [](const fs::path& path) {
			std::error_code ec;
			if (!fs::exists(path, ec))
				return fs::create_directories(path, ec);
			return true;
		};
		const fs::path directories[] = {
			mlc,
			mlc / "sys",
			mlc / "usr",
			mlc / "usr/title/00050000", // base
			mlc / "usr/title/0005000c", // dlc
			mlc / "usr/title/0005000e", // update
			mlc / "usr/save/00050010/1004a000/user/common/db", // Mii Maker save folders
			mlc / "usr/save/00050010/1004a100/user/common/db",
			mlc / "usr/save/00050010/1004a200/user/common/db",
			mlc / "sys/title/0005001b/1005c000/content" // lang files
		};
		for (auto& path : directories)
		{
			if (!CreateDirectoriesIfNotExist(path))
				return false;
		}
		try
		{
			const auto langDir = fs::path(mlc).append("sys/title/0005001b/1005c000/content");
			auto langFile = fs::path(langDir).append("language.txt");
			if (!fs::exists(langFile))
			{
				std::ofstream file(langFile);
				if (file.is_open())
				{
					const char* langStrings[] = {"ja", "en", "fr", "de", "it", "es", "zh", "ko", "nl", "pt", "ru", "zh"};
					for (const char* lang : langStrings)
						file << fmt::format(R"("{}",)", lang) << std::endl;
					file.flush();
					file.close();
				}
			}
			auto countryFile = fs::path(langDir).append("country.txt");
			if (!fs::exists(countryFile))
			{
				std::ofstream file(countryFile);
				for (sint32 i = 0; i < NCrypto::GetCountryCount(); i++)
				{
					const char* countryCode = NCrypto::GetCountryAsString(i);
					if (boost::iequals(countryCode, "NN"))
						file << "NULL," << std::endl;
					else
						file << fmt::format(R"("{}",)", countryCode) << std::endl;
				}
				file.flush();
				file.close();
			}
			if (writeTest)
			{
				const auto dummyFile = fs::path(mlc).append("writetestdummy");
				std::ofstream file(dummyFile);
				if (!file.is_open())
					return false;
				file.close();
				fs::remove(dummyFile);
			}
		}
		catch (const std::exception& ex)
		{
			ps5::bootlog::Line("init: Couldn't create a required mlc01 subdirectory or file! (%s)", ex.what());
			return false;
		}
		return true;
	}

	// The default account's file (Account::GetFileName for 80000001), before the config's first load
	// (Account::RefreshAccounts makes it when there is none).
	fs::path DefaultAccountFile()
	{
		return ActiveSettings::GetMlcPath("usr/save/system/act/{:08x}/account.dat", Account::kMinPersistendId);
	}

	// The emulated system, once the core is up: the "system:" lines of the boot log.
	void LogSystem(bool accountExisted, bool mlcExisted)
	{
		// CafeSystem::Initialize's IOSU modules, in its order
		ps5::bootlog::Line("system: IOSU started: kernel, ACP, FPD, PDM, CCR NFC, BOSS, crypto, FSA, ACT, MCP, NIM, ODM");
		ps5::bootlog::Line("system: mlc01 %s: %s", mlcExisted ? "found" : "created", _pathToUtf8(ActiveSettings::GetMlcPath()).c_str());
		const auto& accounts = Account::GetAccounts();
		const Account& current = Account::GetCurrentAccount();
		ps5::bootlog::Line("system: accounts: %zu; active %08x%s", accounts.size(), current.GetPersistentId(),
						   accountExisted ? "" : " (the default account, created at this start)");
		// The shared fonts as CafeSystem's LoadSharedData finds them: the MLC's system title, else the
		// package's resources/sharedFonts (Cemu's own substitutes, not Nintendo's fonts).
		static const char* const kFonts[] = {"CafeCn.ttf", "CafeKr.ttf", "CafeStd.ttf", "CafeTw.ttf"};
		std::string fonts;
		std::error_code ec;
		for (const char* font : kFonts)
		{
			const char* from = fs::exists(ActiveSettings::GetMlcPath("sys/title/0005001b/10042400/content/{}", font), ec) ? "mlc01"
							   : fs::exists(ActiveSettings::GetDataPath("resources/sharedFonts/{}", font), ec)	   ? "resources"
																														   : "MISSING";
			fonts += fmt::format("{}{} {}", fonts.empty() ? "" : ", ", font, from);
		}
		ps5::bootlog::Line("system: shared fonts: %s", fonts.c_str());
		// keys.txt (the user's; never written while it exists: KeyCache.cpp's PS5 hunk). Whether it was there
		// is taken before KeyCache makes the commented one; Cemu's example key on that one is not counted.
		const fs::path keys = ActiveSettings::GetUserDataPath("keys.txt");
		const bool keysThere = fs::exists(keys, ec);
		KeyCache_Prepare();
		int keyCount = 0;
		for (int i = 0; const uint8* key = KeyCache_GetAES128(i); ++i)
		{
			char hex[33];
			for (int b = 0; b < 16; ++b)
				std::snprintf(hex + b * 2, 3, "%02x", key[b]);
			if (!ps5::frontend::IsCemuExampleKey(hex))
				++keyCount;
		}
		ps5::bootlog::Line("system: keys.txt %s: %d disc keys", keysThere ? "found" : "not there (a commented one was made)", keyCount);
		const NetworkService service = ActiveSettings::GetNetworkService();
		ps5::bootlog::Line("system: online: %s", ActiveSettings::IsOnlineEnabled() ? service == NetworkService::Pretendo ? "on (Pretendo)" : "on (Custom)"
													  : service == NetworkService::Offline ? "off (the active account's Network Service is Offline)"
																							: "off (a service is chosen, but a file or the account it needs is missing)");
	}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	// A Custom MLC path this start cannot use - on a network share (it cannot hold the MLC: the shares are
	// read-only and mounted after the MLC is needed), or a folder that is not there (a USB drive not
	// connected) - is not made: the default MLC is used for this start and the
	// setting is kept for the next (LaunchSettings' PS5 hunk). False when the default is used instead.
	bool CustomMlcUsable()
	{
		const std::string custom = GetConfig().mlc_path.GetValue();
		if (custom.empty())
			return true;
		const fs::path path = _utf8ToPath(custom);
		std::error_code ec;
		const char* why = nullptr;
		if (ps5::vfs::IsVirtual(path) || custom == "/smb" || custom.rfind("/smb/", 0) == 0)
			why = "it is on a network share, which cannot hold the MLC";
		else if (!fs::is_directory(path, ec))
			why = "the folder is not there (a USB drive that is not connected, or the title is in its sandbox)";
		if (!why)
			return true;
		LaunchSettings::PS5SetMLCPathForThisStart(ActiveSettings::GetDefaultMLCPath());
		ps5::bootlog::Line("init: the Custom MLC path %s cannot be used: %s; the default MLC %s is used for this start (the setting is kept)",
						   custom.c_str(), why, _pathToUtf8(ActiveSettings::GetDefaultMLCPath()).c_str());
		return false;
	}
#endif

	// The home folder's games/ is the default game folder: added to Cemu's game paths (GamePaths in
	// settings.xml) when there are none, as the PC's Getting Started dialog asks for one.
	bool AddDefaultGamePath()
	{
		auto& paths = GetConfig().game_paths;
		if (!paths.empty())
			return false;
		paths.emplace_back(_pathToUtf8(fs::path(kDataFolder) / "games"));
		return true;
	}
}

namespace ps5::frontend
{
	bool HeadlessInit(const char* titleFolder)
	{
		const auto t0 = std::chrono::steady_clock::now();
		// OnInit: DeterminePaths
		if (!DeterminePaths(titleFolder))
			return false;
		// OnInit: CreateDefaultCemuFiles
		if (!CreateDefaultCemuFiles())
			return false;
		// OnInit: GetConfigHandle().SetFilename
		GetConfigHandle().SetFilename(ActiveSettings::GetConfigPath("settings.xml").generic_wstring());
		std::error_code ec;
		// settings.xml.bak alone (a save stopped between its two renames: storage/SaveFile.h) is a later start too
		s_firstStart = !fs::exists(ActiveSettings::GetConfigPath("settings.xml"), ec) && !fs::exists(ActiveSettings::GetConfigPath("settings.xml.bak"), ec);
		// OnInit: NetworkConfig::LoadOnce
		NetworkConfig::LoadOnce();
		// OnInit: GetConfigHandle().Load
		if (!s_firstStart)
			GetConfigHandle().Load();
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		CustomMlcUsable();
#endif
		// After the load (the MLC is the config's), before the accounts are first read (that makes the default one)
		const bool accountExisted = fs::exists(DefaultAccountFile(), ec);
		const bool mlcExisted = fs::exists(ActiveSettings::GetMlcPath(), ec);
		fs::path mlc = ActiveSettings::GetMlcPath();
		if (s_firstStart)
		{
			AddDefaultGamePath();
			// OnInit: GetConfigHandle().Save
			GetConfigHandle().Save();
			// OnInit: InitializeNewMLCOrFail
			if (!CreateDefaultMLCFiles(mlc, true))
			{
				ps5::bootlog::Line("init: Cemu failed to write to the mlc directory. The path is: %s", _pathToUtf8(mlc).c_str());
				return false;
			}
		}
		else
		{
			if (AddDefaultGamePath())
				GetConfigHandle().Save();
			// OnInit: InitializeExistingMLCOrFail
			if (!CreateDefaultMLCFiles(mlc, false))
			{
				ps5::bootlog::Line("init: Cemu failed to write to the mlc directory. The path is: %s", _pathToUtf8(mlc).c_str());
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
				// PS5: a Custom MLC path that cannot be written (a drive full or read-only): the default for this start
				if (GetConfig().mlc_path.GetValue().empty() || LaunchSettings::GetMLCPath().has_value())
					return false;
				LaunchSettings::PS5SetMLCPathForThisStart(ActiveSettings::GetDefaultMLCPath());
				mlc = ActiveSettings::GetMlcPath();
				ps5::bootlog::Line("init: the default MLC %s is used for this start (the Custom MLC path is kept)", _pathToUtf8(mlc).c_str());
				if (!CreateDefaultMLCFiles(mlc, false))
				{
					ps5::bootlog::Line("init: Cemu failed to write to the mlc directory. The path is: %s", _pathToUtf8(mlc).c_str());
					return false;
				}
#else
				return false;
#endif
			}
		}
		ps5::bootlog::Line("init: %s start; settings %s; mlc01 %s; game folders: %zu (first: %s)",
						   s_firstStart ? "first" : "a later", _pathToUtf8(ActiveSettings::GetConfigPath("settings.xml")).c_str(),
						   _pathToUtf8(mlc).c_str(), GetConfig().game_paths.size(),
						   GetConfig().game_paths.empty() ? "none" : GetConfig().game_paths.front().c_str());
		// OnInit: ActiveSettings::Init
		ActiveSettings::Init();
		// OnInit: LatteOverlay_init
		LatteOverlay_init();

		// CemuCommonInit (main.cpp), in its order; the GL/Vulkan driver environment and the working
		// directory are the PC's. Audio and graphic packs load one after the other (the PC loads them
		// at once on two threads; neither has a console backend or files to read before M5).
		// CemuCommonInit: AES128_init
		AES128_init();
		// CemuCommonInit: PPCTimer_init
		PPCTimer_init();
		// CemuCommonInit: ExceptionHandler_Init
		ExceptionHandler_Init();
		// CemuCommonInit: GetConfigHandle().Load
		GetConfigHandle().Load();
		// CemuCommonInit: n_config.Load
		if (NetworkConfig::XMLExists())
			n_config.Load();
		// CemuCommonInit: IAudioAPI::InitializeStatic
		IAudioAPI::InitializeStatic();
#if defined(__PROSPERO__)
		// PS5: the console's one audio API (audio/PS5AudioAPI.h), whatever a settings.xml from a PC says;
		// a device of a PC's is the console's default output for the TV and none for the GamePad, as
		// Cemu's defaults
		{
			auto& config = GetConfig();
			config.audio_api = IAudioAPI::PS5AudioOut;
			auto known = [](const std::wstring& id) { return id.empty() || id == L"default" || id == L"pad_speaker"; };
			if (!known(config.tv_device))
				config.tv_device = L"default";
			if (!known(config.pad_device))
				config.pad_device.clear();
			auto name = [](const std::wstring& id) { return id.empty() ? "Disabled" : id == L"default" ? "Default Device" : "DualSense Speaker"; };
			ps5::bootlog::Line("audio: Cemu's audio settings: TV %s, %s, %d%%; Gamepad %s, %d%%; latency %dms", name(config.tv_device),
							   config.tv_channels == kMono ? "Mono" : config.tv_channels == kSurround ? "Surround" : "Stereo", (int)config.tv_volume,
							   name(config.pad_device), (int)config.pad_volume, (int)config.audio_delay * 12);
		}
#endif
		// CemuCommonInit: IAudioInputAPI::InitializeStatic
		IAudioInputAPI::InitializeStatic();
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		// PS5: Settings > Folders > Graphic Pack Folders are looked through too (Cemu's graphicPacks first)
		ps5::frontend::ApplyGraphicPackFolders();
#endif
		// CemuCommonInit: GraphicPack2::LoadAll
		GraphicPack2::LoadAll();
		// CemuCommonInit: InputManager::instance().load
		InputManager::instance().load();
		// CemuCommonInit: CafeSystem::Initialize
		CafeSystem::Initialize();
		// CemuCommonInit: CafeTitleList::Initialize
		CafeTitleList::Initialize(fs::path(kDataFolder) / "title_list_cache.xml");
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		// PS5: the network shares (network.cfg), mounted at /smb/<name> before the scan, so a game on
		// a share that a game folder points into is found. Nothing is written when there is no file.
		ps5vfs_set_log([](const char* line) { ps5::bootlog::Line("shares: %s", line); });
		{
			const std::string networkCfg = _pathToUtf8(fs::path(kDataFolder) / "network.cfg");
			const int mounted = ps5vfs_load_network_config(networkCfg.c_str());
			if (mounted >= 0)
				ps5::bootlog::Line("shares: %d from %s; %s", mounted, networkCfg.c_str(), ps5vfs_report().c_str());
			else if (const int why = errno; why == ENOENT)
				ps5::bootlog::Line("shares: none (no %s yet)", networkCfg.c_str());
			else
				ps5::bootlog::Line("shares: NONE: %s is there but cannot be read: %s", networkCfg.c_str(), std::strerror(why));
			// a little read of each share at the start, so a spun-down NAS is awake by the first game
			ps5vfs_wake_mounts({});
		}
		// PS5: a Graphic Pack Folder on a share was not there yet when the packs were loaded above
		{
			bool onShare = false;
			for (const std::string& folder : ps5::frontend::GraphicPackFolders())
				onShare |= folder.rfind("/smb/", 0) == 0;
			if (onShare)
				ps5::frontend::ReloadGraphicPacks("a Graphic Pack Folder is on a network share");
		}
#endif
		// CemuCommonInit: CafeTitleList::AddScanPath
		for (auto& it : GetConfig().game_paths)
			CafeTitleList::AddScanPath(_utf8ToPath(it));
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		// PS5: with Search USB Drives on, the game folders at the top of each USB drive are scanned too (the
		// elevation made the drives reachable; ps5::sys::LeaveSandbox found them). Not the whole drive, and
		// not ext0/ext1 (the console's own storage): those are reached through Game Paths.
		{
			std::vector<std::string> lines;
			for (const std::string& folder : ps5::sys::UsbGameFolders(&lines))
				CafeTitleList::AddScanPath(_utf8ToPath(folder));
			for (const std::string& line : lines)
				ps5::bootlog::Line("init: %s", line.c_str());
		}
#endif
		fs::path mlcPath = ActiveSettings::GetMlcPath();
		// CemuCommonInit: CafeTitleList::SetMLCPath
		if (!mlcPath.empty())
			CafeTitleList::SetMLCPath(mlcPath);
		// CemuCommonInit: CafeTitleList::Refresh
		CafeTitleList::Refresh();
		// CemuCommonInit: CafeSaveList::Initialize
		CafeSaveList::Initialize();
		if (!mlcPath.empty())
		{
			// CemuCommonInit: CafeSaveList::SetMLCPath
			CafeSaveList::SetMLCPath(mlcPath);
			// CemuCommonInit: CafeSaveList::Refresh
			CafeSaveList::Refresh();
		}
		LogSystem(accountExisted, mlcExisted);
		// The graphics driver's environment, before Vulkan starts.
		// Debug > Graphics Driver Test comes from settings.xml, loaded above (CemuCommonInit's Load)
		ps5::vulkan::PrepareDriver(kDataFolder, _pathToUtf8(ActiveSettings::GetUserDataPath()).c_str(), static_cast<int>(ps5::frontend::LauncherSettings().graphicsDriverTest));
		// OnInit: InitializeGlobalVulkan
		const bool vulkan = InitializeGlobalVulkan();
		ps5::bootlog::Line("init: Vulkan: %s", vulkan ? "RADV's global commands resolved (vk_icdGetInstanceProcAddr)" : "NOT available");
		ps5::bootlog::Line("init: headless init done in %.1f ms (the title list scans in the background)",
						   std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
		return true;
	}

	bool PrepareMlc()
	{
		return CreateDefaultMLCFiles(ActiveSettings::GetMlcPath(), false);
	}

	bool FirstStart()
	{
		return s_firstStart;
	}

	void HeadlessShutdown()
	{
		// The title list's refresh stores its cache when the list changed: it ends before the title
		// does, so no half-written title_list_cache.xml__tmp is left.
		CafeTitleList::JoinRefresh();
		CafeSystem::ShutdownTitle();
		CafeSystem::Shutdown();
	}
}
