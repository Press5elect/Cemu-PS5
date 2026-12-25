// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher's view of the game library (research/07 3.4).
//
// The interface reads snapshots: a source (Cemu's CafeTitleList through backend/CemuLibrary on the
// console; a folder of made-up test titles in the PC preview) builds LibraryEntry rows off the UI thread
// and bumps Generation() when they change; the UI copies a snapshot only then. Only what Cemu really has
// is here: names and publisher (meta.xml), product and company code, region, base/update versions, DLC,
// format, play time and last played (iosu::pdm), favourite and custom name (CemuConfig). Cemu has no
// genre, description, rating or player count, so the interface shows none. Beside the games: the saves
// in the MLC (CafeSaveList), the accounts (Account) and the folders the scan left out, as a
// SystemSnapshot.
#pragma once

#include "ui/Image.h"

#include <cstdint>
#include <string>
#include <vector>

namespace ps5::ui
{
	// CafeConsoleRegion's bits (config/CemuConfig.h).
	enum RegionBits : uint32_t
	{
		kRegionJpn = 0x1,
		kRegionUsa = 0x2,
		kRegionEur = 0x4,
		kRegionAus = 0x8,
		kRegionChn = 0x10,
		kRegionKor = 0x20,
		kRegionTwn = 0x40,
	};

	// TitleInfo::TitleDataFormat (Cafe/TitleList/TitleInfo.h).
	enum class TitleFormat : uint8_t
	{
		Invalid = 0,
		Folder = 1,
		Wud = 2, // WUD or WUX
		Wua = 3,
		Nus = 4,
		Wuhb = 5,
	};

	struct PlayDate
	{
		uint16_t year = 0; // 0: never played
		uint8_t month = 0;
		uint8_t day = 0;
	};

	// A part of a title as GameInfo2 holds it, and where a launch mounts it.
	enum class PartKind : uint8_t
	{
		Base,	// /vol/content and the code folder
		Update, // over the base's (a higher priority)
		Dlc,	// /vol/aoc<DLC title ID>
	};

	struct TitlePart
	{
		PartKind kind = PartKind::Base;
		uint64_t titleId = 0;
		uint16_t version = 0;
		TitleFormat format = TitleFormat::Invalid;
		std::string path; // the file or folder (a WUA's: the archive, then the title's folder in it)
	};

	struct LibraryEntry
	{
		uint64_t titleId = 0;		 // the base title
		std::string name;			 // custom name if set, else the long name (one line)
		bool customName = false;
		std::string publisher;
		std::string productCode;	 // e.g. WUP-P-XXXX
		std::string companyCode;
		uint32_t region = 0;		 // RegionBits
		uint16_t baseVersion = 0;
		bool hasUpdate = false;
		uint16_t updateVersion = 0;
		bool hasDlc = false;
		TitleFormat format = TitleFormat::Invalid;
		uint32_t minutesPlayed = 0;
		PlayDate lastPlayed;
		bool favourite = false;
		uint32_t sdkVersion = 0;
		bool gamePad = false, proController = false; // its meta.xml says it supports the one, the other
		std::vector<std::string> sources; // every copy of this title found (format and path)
		std::vector<TitlePart> parts;	  // what a launch mounts: the base, its update, its DLC
		bool hasSave = false;			  // a save in the MLC (usr/save/<title ID>)
		uint64_t saveBytes = 0;
		PlayDate saveChanged;
	};

	// A save in the MLC (CafeSaveList: usr/save/00050000/<id>, its meta/meta.xml).
	struct SaveEntry
	{
		uint64_t titleId = 0;
		std::string name;				// from the save's meta.xml
		std::vector<uint32_t> accounts; // the persistent ids with a folder in it (user/<id>); 0 for common
		uint64_t bytes = 0;
		PlayDate changed;
		bool inLibrary = false; // the game is in the game list
	};

	struct AccountEntry
	{
		uint32_t persistentId = 0;
		std::string miiName;
		bool active = false;
	};

	struct SystemSnapshot
	{
		std::vector<SaveEntry> saves; // by name
		std::vector<AccountEntry> accounts;
		std::vector<std::string> notListed;	   // "<path>: <reason>", the folders the scan left out
	};

	enum class ArtKind : uint8_t
	{
		Icon,	// meta/iconTex.tga (128x128): the tiles
		BootTv, // meta/bootTvTex.tga (1280x720): the info panel
	};

	class ILibrary
	{
	public:
		virtual ~ILibrary() = default;
		// Bumped whenever the rows change (a title found or removed, a scan finished).
		virtual uint64_t Generation() const = 0;
		// The rows, sorted by name (favourites first is the UI's choice). Copies; called when the
		// generation changes, not every frame.
		virtual void Snapshot(std::vector<LibraryEntry>& out) const = 0;
		virtual bool Scanning() const = 0;
		virtual void Rescan() = 0;
		// Called on the artwork worker thread: the picture's file bytes, decoded into `out`. False if the
		// title has none (the UI draws a placeholder).
		virtual bool LoadArt(uint64_t titleId, ArtKind kind, Image& out) = 0;
		// For the boot log and the About page.
		virtual const char* Describe() const = 0;
		// The saves, accounts and left-out folders; taken with Snapshot (when the generation changes).
		virtual void System(SystemSnapshot& out) const { out = SystemSnapshot{}; }
	};

	// The order every source hands rows over in: by name, without regard to case, then by title ID.
	void SortEntries(std::vector<LibraryEntry>& entries);

	// Helpers for display.
	const char* RegionShort(uint32_t region); // "EUR", "USA", "JPN", "All", …
	const char* FormatName(TitleFormat format);
	const char* PartName(PartKind kind); // "Base", "Update", "DLC"
	// "12.3 MB", "640 KB".
	void FormatBytes(uint64_t bytes, char* out, size_t size);
	// "12 h 05 min", "45 min", "Not played yet".
	void FormatPlayTime(uint32_t minutes, char* out, size_t size);
	// "2026-12-20" or "Never".
	void FormatDate(const PlayDate& date, char* out, size_t size);
}
