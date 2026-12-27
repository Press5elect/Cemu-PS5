// SPDX-License-Identifier: MPL-2.0
// Derived from Cemu's game list (src/gui/wxgui/components/wxGameList.cpp: HandleTitleListCallback,
// OnTimerBulkAddEntriesToGameList, GetNameByTitleId, AsyncWorkerThread's icon read),
// Copyright (C) Cemu project contributors, MPL-2.0; it keeps that licence.
// PS5 changes Copyright (C) 2026 Press5elect (Cemu-PS5 by Press5elect; see ps5/notices/NOTICE).
//
// Cemu-PS5 - the launcher's library on the console (frontend/CemuLibrary.h).

#include "frontend/CemuLibrary.h"
#include "frontend/CoverCache.h"
#include "diag/bootlog.h"
#include "vfs/CemuVfs.h"

#include "Cafe/Filesystem/fsc.h"
#include "Cafe/IOSU/PDM/iosu_pdm.h"
#include "Cafe/Account/Account.h"
#include "Cafe/TitleList/SaveList.h"
#include "Cafe/TitleList/TitleList.h"
#include "config/ActiveSettings.h"
#include "config/CemuConfig.h"
#include "Common/FileStream.h"
#include "util/helpers/helpers.h"

#include <chrono>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <unordered_set>

namespace ps5::frontend
{
	using namespace ps5::ui;

	namespace
	{
		std::string OneLine(std::string text)
		{
			for (char& c : text)
				if (c == '\n' || c == '\r')
					c = ' ';
			return text;
		}

		TitleFormat ToFormat(TitleInfo::TitleDataFormat format)
		{
			switch (format)
			{
			case TitleInfo::TitleDataFormat::HOST_FS: return TitleFormat::Folder;
			case TitleInfo::TitleDataFormat::WUD: return TitleFormat::Wud;
			case TitleInfo::TitleDataFormat::WIIU_ARCHIVE: return TitleFormat::Wua;
			case TitleInfo::TitleDataFormat::NUS: return TitleFormat::Nus;
			case TitleInfo::TitleDataFormat::WUHB: return TitleFormat::Wuhb;
			default: return TitleFormat::Invalid;
			}
		}

		void AddSource(LibraryEntry& entry, const char* what, TitleInfo& title)
		{
			entry.sources.push_back(fmt::format("{}{}: {}", what, FormatName(ToFormat(title.GetFormat())), title.GetPrintPath()));
		}

		// A part as a launch mounts it (CafeSystem's LoadAndMountForegroundTitle).
		void AddPart(LibraryEntry& entry, PartKind kind, TitleInfo& title)
		{
			TitlePart part;
			part.kind = kind;
			part.titleId = title.GetAppTitleId();
			part.version = title.GetAppTitleVersion();
			part.format = ToFormat(title.GetFormat());
			part.path = _pathToUtf8(title.GetPath());
			if (title.GetFormat() == TitleInfo::TitleDataFormat::WIIU_ARCHIVE)
			{
				// the title's folder in the archive, the last [...] of Cemu's print path
				const std::string print = title.GetPrintPath();
				if (const size_t at = print.rfind(" ["); at != std::string::npos)
					part.path += print.substr(at);
			}
			entry.parts.push_back(std::move(part));
		}

		// A save folder's size and its newest file's date.
		void SaveSize(const fs::path& folder, uint64_t& bytes, PlayDate& changed)
		{
			std::error_code ec;
			fs::file_time_type newest{};
			for (fs::recursive_directory_iterator it(folder, ec), end; !ec && it != end; it.increment(ec))
			{
				if (!it->is_regular_file(ec))
					continue;
				bytes += it->file_size(ec);
				newest = std::max(newest, it->last_write_time(ec));
			}
			if (newest == fs::file_time_type{})
				return;
			const auto system = std::chrono::time_point_cast<std::chrono::system_clock::duration>(newest - fs::file_time_type::clock::now() +
																								   std::chrono::system_clock::now());
			const std::time_t t = std::chrono::system_clock::to_time_t(system);
			if (const std::tm* tm = std::gmtime(&t))
				changed = PlayDate{static_cast<uint16_t>(tm->tm_year + 1900), static_cast<uint8_t>(tm->tm_mon + 1), static_cast<uint8_t>(tm->tm_mday)};
		}
	}

	// The library that runs (Start to Stop); both on the main thread, as AccountsChanged is
	static CemuLibrary* s_library = nullptr;

	CemuLibrary::~CemuLibrary()
	{
		Stop();
	}

	void CemuLibrary::Start()
	{
		if (m_thread.joinable())
			return;
		m_stop = false;
		s_library = this;
		m_thread = std::thread([this] { Worker(); });
		m_callback = CafeTitleList::RegisterCallback(&CemuLibrary::OnTitleList, this);
		m_saveCallback = CafeSaveList::RegisterCallback(&CemuLibrary::OnSaveList, this);
	}

	void CemuLibrary::Stop()
	{
		if (s_library == this)
			s_library = nullptr;
		if (m_callback)
		{
			CafeTitleList::UnregisterCallback(m_callback);
			m_callback = 0;
		}
		if (m_saveCallback)
		{
			CafeSaveList::UnregisterCallback(m_saveCallback);
			m_saveCallback = 0;
		}
		{
			std::lock_guard lock(m_mutex);
			m_stop = true;
		}
		m_wake.notify_all();
		if (m_thread.joinable())
			m_thread.join();
	}

	// Called by CafeTitleList with its lock held: only note that something changed.
	void CemuLibrary::OnTitleList(CafeTitleListCallbackEvent* event, void* self)
	{
		auto* library = static_cast<CemuLibrary*>(self);
		(void)event; // discovered, removed or scan finished: every one of them means a rebuild
		{
			std::lock_guard lock(library->m_mutex);
			++library->m_changes;
		}
		library->m_wake.notify_one();
	}

	// Called by CafeSaveList with its lock held: the save's title ID, and a rebuild.
	void CemuLibrary::OnSaveList(CafeSaveListCallbackEvent* event, void* self)
	{
		auto* library = static_cast<CemuLibrary*>(self);
		{
			std::lock_guard lock(library->m_mutex);
			if (event->saveInfo)
			{
				const uint64_t id = event->saveInfo->GetTitleId();
				auto& ids = library->m_saveIds;
				if (event->eventType == CafeSaveListCallbackEvent::TYPE::SAVE_DISCOVERED && std::find(ids.begin(), ids.end(), id) == ids.end())
					ids.push_back(id);
				else if (event->eventType == CafeSaveListCallbackEvent::TYPE::SAVE_REMOVED)
					ids.erase(std::remove(ids.begin(), ids.end(), id), ids.end());
			}
			++library->m_changes;
		}
		library->m_wake.notify_one();
	}

	void CemuLibrary::Worker()
	{
		std::unique_lock lock(m_mutex);
		for (;;)
		{
			m_wake.wait(lock, [this] { return m_stop || m_changes != m_built; });
			if (m_stop)
				return;
			// A scan reports titles one by one: gather them (wxGameList waits 100 ms the same way).
			m_wake.wait_for(lock, std::chrono::milliseconds(150), [this] { return m_stop; });
			if (m_stop)
				return;
			const uint64_t changes = m_changes;
			m_building = true;
			lock.unlock();
			std::vector<LibraryEntry> rows;
			SystemSnapshot system;
			Rebuild(rows, system);
			lock.lock();
			m_rows.swap(rows);
			m_system = std::move(system);
			m_built = changes;
			std::snprintf(m_description, sizeof(m_description), "Cemu's title list: %zu games", m_rows.size());
			m_generation.fetch_add(1);
			m_building = false;
		}
	}

	void CemuLibrary::Rebuild(std::vector<LibraryEntry>& rows, SystemSnapshot& system)
	{
		std::unordered_set<uint64_t> seen;
		const CafeConsoleLanguage language = GetConfig().console_language;
		for (const TitleId titleId : CafeTitleList::GetAllTitleIds())
		{
			TitleId baseId = 0;
			if (!CafeTitleList::FindBaseTitleId(titleId, baseId) || !seen.insert(baseId).second)
				continue;
			GameInfo2 game = CafeTitleList::GetGameInfo(baseId);
			if (!game.IsValid() || game.IsSystemDataTitle())
				continue;

			LibraryEntry entry;
			entry.titleId = game.GetBaseTitleId();
			TitleInfo& base = game.GetBase();
			std::string name;
			entry.customName = GetConfig().GetGameListCustomName(entry.titleId, name);
			entry.name = OneLine(entry.customName ? name : game.GetTitleName());
			if (const ParsedMetaXml* meta = base.GetMetaInfo())
			{
				const auto& publishers = meta->m_publisher;
				std::string publisher = publishers[static_cast<size_t>(language)];
				if (publisher.empty())
					publisher = publishers[static_cast<size_t>(CafeConsoleLanguage::EN)];
				entry.publisher = OneLine(publisher);
				entry.productCode = meta->GetProductCode();
				entry.companyCode = meta->GetCompanyCode();
				entry.gamePad = meta->m_drc_use > 0;
				entry.proController = meta->m_ext_dev_urcc > 0;
			}
			const uint32_t region = static_cast<uint32_t>(game.GetRegion());
			entry.region = region == static_cast<uint32_t>(CafeConsoleRegion::Auto) ? 0x7Fu : region;
			entry.baseVersion = base.GetAppTitleVersion();
			entry.hasUpdate = game.HasUpdate();
			if (entry.hasUpdate)
				entry.updateVersion = game.GetUpdate().GetAppTitleVersion();
			entry.hasDlc = game.HasAOC();
			entry.format = ToFormat(base.GetFormat());
			entry.sdkVersion = game.GetSDKVersion();
			entry.favourite = GetConfig().IsGameListFavorite(entry.titleId);

			iosu::pdm::GameListStat stat{};
			if (iosu::pdm::GetStatForGamelist(entry.titleId, stat))
			{
				entry.minutesPlayed = stat.numMinutesPlayed;
				if (stat.last_played.year != 0) // pdm's month counts from 0
					entry.lastPlayed = PlayDate{static_cast<uint16_t>(stat.last_played.year),
												static_cast<uint8_t>(stat.last_played.month + 1),
												static_cast<uint8_t>(stat.last_played.day)};
			}

			AddSource(entry, "", base);
			AddPart(entry, PartKind::Base, base);
			if (entry.hasUpdate)
			{
				AddSource(entry, "Update, ", game.GetUpdate());
				AddPart(entry, PartKind::Update, game.GetUpdate());
			}
			for (TitleInfo& aoc : game.GetAOC())
			{
				AddSource(entry, "DLC, ", aoc);
				AddPart(entry, PartKind::Dlc, aoc);
			}
			rows.push_back(std::move(entry));
		}
		SortEntries(rows);

		// The saves (usr/save/00050000/<id>: CafeSaveList lists those with meta/meta.xml)
		std::vector<uint64_t> saveIds;
		{
			std::lock_guard lock(m_mutex);
			saveIds = m_saveIds;
		}
		for (const uint64_t id : saveIds)
		{
			SaveInfo info(id);
			if (!info.IsValid())
				continue;
			SaveEntry save;
			save.titleId = id;
			if (info.ParseMetaData() && info.GetMetaInfo())
				save.name = OneLine(info.GetMetaInfo()->GetLongName(language).empty() ? info.GetMetaInfo()->GetLongName(CafeConsoleLanguage::EN)
																					  : info.GetMetaInfo()->GetLongName(language));
			std::error_code ec;
			for (fs::directory_iterator it(info.GetPath() / "user", ec), end; !ec && it != end; it.increment(ec))
			{
				const std::string folder = _pathToUtf8(it->path().filename());
				if (folder == "common")
					save.accounts.push_back(0);
				else if (folder.size() == 8)
					save.accounts.push_back(static_cast<uint32_t>(std::strtoul(folder.c_str(), nullptr, 16)));
			}
			SaveSize(info.GetPath() / "user", save.bytes, save.changed);
			for (LibraryEntry& row : rows)
				if (row.titleId == id)
				{
					save.inLibrary = true;
					if (save.name.empty())
						save.name = row.name;
					row.hasSave = true;
					row.saveBytes = save.bytes;
					row.saveChanged = save.changed;
				}
			system.saves.push_back(std::move(save));
		}
		std::sort(system.saves.begin(), system.saves.end(), [](const SaveEntry& a, const SaveEntry& b) { return a.name < b.name; });
		// The accounts (read at the start, and again when Settings > Folders changes the MLC, under AccountsLock)
		{
			std::lock_guard accountsLock(AccountsLock());
			const uint32_t active = Account::GetCurrentAccount().GetPersistentId();
			for (const Account& account : Account::GetAccounts())
				system.accounts.push_back({account.GetPersistentId(), boost::nowide::narrow(std::wstring(account.GetMiiName())), account.GetPersistentId() == active});
		}
		for (const auto& [path, reason] : CafeTitleList::PS5NotListed())
			system.notListed.push_back(fmt::format("{}: {}", _pathToUtf8(path), reason));
	}

	std::mutex& AccountsLock()
	{
		static std::mutex lock;
		return lock;
	}

	void AccountsChanged()
	{
		if (!s_library)
			return;
		{
			std::lock_guard lock(s_library->m_mutex);
			++s_library->m_changes;
		}
		s_library->m_wake.notify_one();
	}

	void CemuLibrary::System(SystemSnapshot& out) const
	{
		std::lock_guard lock(m_mutex);
		out = m_system;
	}

	void CemuLibrary::Snapshot(std::vector<LibraryEntry>& out) const
	{
		std::lock_guard lock(m_mutex);
		out = m_rows;
	}

	// The title list's scan first: once it has ended, every change it reported is counted in
	// m_changes, so a rebuild still to come (gathering, or not yet started) shows as scanning too.
	// m_mutex is not held while the list's lock is taken (its callback takes them the other way).
	bool CemuLibrary::Scanning() const
	{
		if (CafeTitleList::IsScanning())
			return true;
		std::lock_guard lock(m_mutex);
		return m_building.load() || m_changes != m_built;
	}

	const char* CemuLibrary::Describe() const
	{
		// Copied under the lock the worker writes it under; valid until this thread asks again.
		thread_local char copy[sizeof(m_description)];
		std::lock_guard lock(m_mutex);
		std::memcpy(copy, m_description, sizeof(copy));
		return copy;
	}

	void CemuLibrary::Rescan()
	{
		CafeTitleList::Refresh();
	}

	// On the artwork thread. A cover comes from the covers folder (CoverCache.h); the first time, and any other
	// picture, through a temporary mount of the title, as the game list reads its icons (meta/iconTex.tga, or .tga.gz).
	bool CemuLibrary::LoadArt(uint64_t titleId, ArtKind kind, Image& out)
	{
		TitleInfo title;
		if (!CafeTitleList::GetFirstByTitleId(titleId, title) || !title.IsValid())
		{
			// A save whose game is not listed: its own meta/iconTex.tga in the MLC (the save list's icon)
			if (kind != ArtKind::Icon)
				return false;
			const fs::path icon = ActiveSettings::GetMlcPath("usr/save/{:08x}/{:08x}/meta/iconTex.tga", static_cast<uint32_t>(titleId >> 32),
															 static_cast<uint32_t>(titleId));
			std::unique_ptr<FileStream> file(FileStream::openFile2(icon));
			if (!file)
				return false;
			std::vector<uint8> data;
			file->extract(data);
			return data.size() > 18 && data.size() < 1024 * 1024 && DecodeTga(data.data(), data.size(), out);
		}
		const bool cover = kind == ArtKind::Icon;
		const auto start = std::chrono::steady_clock::now();
		const CoverCache covers(ActiveSettings::GetUserDataPath("covers"));
		const uint64_t of = cover ? CoverCache::Of(title.GetPath(), title.GetAppTitleVersion(), !ps5::vfs::IsVirtual(title.GetPath())) : 0;
		if (std::vector<uint8> kept; cover && covers.Load(titleId, of, kept) && DecodeTga(kept.data(), kept.size(), out))
		{
			CoverRead(true, start);
			return true;
		}
		const std::string mount = TitleInfo::GetUniqueTempMountingPath();
		if (!title.Mount(mount, "", FSC_PRIORITY_BASE))
			return false;
		const char* const file = kind == ArtKind::Icon ? "iconTex.tga" : "bootTvTex.tga";
		std::optional<std::vector<uint8>> data = fsc_extractFile(fmt::format("{}/meta/{}", mount, file).c_str());
		if (!data)
		{
			data = fsc_extractFile(fmt::format("{}/meta/{}.gz", mount, file).c_str());
			if (data)
				data = zlibDecompress(*data, kind == ArtKind::Icon ? 70 * 1024 : 4 * 1024 * 1024);
		}
		title.Unmount(mount);
		if (!data || data->size() <= 18 || !DecodeTga(data->data(), data->size(), out))
			return false;
		if (cover)
		{
			covers.Keep(titleId, of, *data);
			CoverRead(false, start);
		}
		return true;
	}

	// How long the covers took, in the boot log once a screen of them is there (the artwork thread).
	void CemuLibrary::CoverRead(bool kept, std::chrono::steady_clock::time_point start)
	{
		++m_covers[kept];
		m_coverMs[kept] += std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
		size_t games = 0;
		{
			std::lock_guard lock(m_mutex);
			games = m_rows.size();
		}
		if (m_coversTold || m_covers[0] + m_covers[1] < std::min<size_t>(games, 12))
			return;
		m_coversTold = true;
		ps5::bootlog::Line("library: covers: %u from the covers folder in %.0f ms, %u from the games in %.0f ms", m_covers[1], m_coverMs[1], m_covers[0], m_coverMs[0]);
	}
}
