// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the PC preview's library (DirectoryLibrary.h).

#include "DirectoryLibrary.h"

#include <pugixml.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>

namespace fs = std::filesystem;
using namespace ps5::ui;

namespace
{
	std::string Hex16(uint64_t v)
	{
		char text[20];
		std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(v));
		return text;
	}
}

DirectoryLibrary::~DirectoryLibrary()
{
	if (m_thread.joinable())
		m_thread.join();
}

void DirectoryLibrary::Start()
{
	Rescan();
}

void DirectoryLibrary::WaitForScan()
{
	if (m_thread.joinable())
		m_thread.join();
}

void DirectoryLibrary::Rescan()
{
	if (m_scanning.exchange(true))
		return;
	if (m_thread.joinable())
		m_thread.join();
	m_thread = std::thread([this] { Scan(); });
}

void DirectoryLibrary::Scan()
{
	std::vector<LibraryEntry> entries;
	std::vector<std::pair<uint64_t, std::string>> paths;
	std::error_code ec;
	for (const fs::directory_entry& dir : fs::directory_iterator(m_folder, ec))
	{
		if (!dir.is_directory())
			continue;
		const fs::path meta = dir.path() / "meta" / "meta.xml";
		pugi::xml_document doc;
		if (!doc.load_file(meta.c_str()))
			continue;
		// The fields and conversions of Cemu's ParsedMetaXml::Parse (Cafe/TitleList/ParsedMetaXml.h).
		const pugi::xml_node root = doc.child("menu");
		if (!root)
			continue;
		LibraryEntry e;
		e.titleId = std::stoull(root.child("title_id").text().as_string("0"), nullptr, 16);
		if (e.titleId == 0)
			continue;
		e.baseVersion = static_cast<uint16_t>(root.child("title_version").text().as_uint());
		e.productCode = root.child("product_code").text().as_string();
		e.companyCode = root.child("company_code").text().as_string();
		e.region = root.child("region").text().as_uint();
		e.name = root.child("longname_en").text().as_string();
		std::replace_if(e.name.begin(), e.name.end(), [](char c) { return c == '\r' || c == '\n'; }, ' ');
		e.publisher = root.child("publisher_en").text().as_string();
		e.gamePad = root.child("drc_use").text().as_uint() > 0;
		e.proController = root.child("ext_dev_urcc").text().as_uint() > 0;
		e.format = TitleFormat::Folder;
		// preview.ini: what iosu::pdm and GameInfo2 would answer on a console.
		if (FILE* ini = std::fopen((dir.path() / "preview.ini").c_str(), "r"))
		{
			char line[128];
			while (std::fgets(line, sizeof(line), ini))
			{
				unsigned v = 0, y = 0, m = 0, d = 0;
				if (std::sscanf(line, "minutes=%u", &v) == 1)
					e.minutesPlayed = v;
				else if (std::sscanf(line, "last=%u-%u-%u", &y, &m, &d) == 3)
					e.lastPlayed = PlayDate{static_cast<uint16_t>(y), static_cast<uint8_t>(m), static_cast<uint8_t>(d)};
				else if (std::sscanf(line, "update=%u", &v) == 1 && v > 0)
				{
					e.hasUpdate = true;
					e.updateVersion = static_cast<uint16_t>(v);
				}
				else if (std::sscanf(line, "dlc=%u", &v) == 1)
					e.hasDlc = v != 0;
				else if (std::sscanf(line, "format=%u", &v) == 1 && v >= 1 && v <= 5)
					e.format = static_cast<TitleFormat>(v);
			}
			std::fclose(ini);
		}
		// Shown relative to the test titles' folder (the pictures name no machine's paths).
		e.sources.push_back(std::string(FormatName(e.format)) + ": titles/" + dir.path().filename().string());
		// The parts GameInfo2 would hold, at made-up paths in the console's default game folder
		const std::string folder = dir.path().filename().string();
		const char* ext = e.format == TitleFormat::Wud ? ".wux" : e.format == TitleFormat::Wua ? ".wua" : "";
		const std::string file = "/data/cemu/games/" + folder + ext;
		auto partPath = [&](const char* nusFolder, uint64_t id, uint16_t version) {
			if (e.format == TitleFormat::Wua)
				return file + " [" + Hex16(id) + "_v" + std::to_string(version) + "]";
			if (e.format == TitleFormat::Nus)
				return "/data/cemu/games/" + folder + nusFolder + "/title.tmd";
			return file + nusFolder;
		};
		e.parts.push_back({PartKind::Base, e.titleId, e.baseVersion, e.format, partPath("", e.titleId, e.baseVersion)});
		if (e.hasUpdate)
		{
			const uint64_t id = (e.titleId & 0xFFFFFFFFull) | 0x0005000E00000000ull;
			// a disc's update is installed in the MLC (as Cemu installs it)
			if (e.format == TitleFormat::Wud)
				e.parts.push_back({PartKind::Update, id, e.updateVersion, TitleFormat::Folder,
								   "/data/cemu/mlc01/usr/title/0005000e/" + Hex16(id).substr(8)});
			else
				e.parts.push_back({PartKind::Update, id, e.updateVersion, e.format, partPath(e.format == TitleFormat::Folder ? " (update)" : " update", id, e.updateVersion)});
		}
		if (e.hasDlc)
		{
			const uint64_t id = (e.titleId & 0xFFFFFFFFull) | 0x0005000C00000000ull;
			e.parts.push_back({PartKind::Dlc, id, 0, e.format == TitleFormat::Wud ? TitleFormat::Folder : e.format,
							   e.format == TitleFormat::Wud ? "/data/cemu/mlc01/usr/title/0005000c/" + Hex16(id).substr(8)
															: partPath(e.format == TitleFormat::Folder ? " (DLC)" : " dlc", id, 0)});
		}
		// a save once played: the default account's
		if (e.minutesPlayed > 0)
		{
			e.hasSave = true;
			e.saveBytes = 4096 + (e.titleId * 2654435761u % 900) * 1024;
			e.saveChanged = e.lastPlayed;
		}
		paths.emplace_back(e.titleId, dir.path().string());
		entries.push_back(std::move(e));
	}
	SortEntries(entries);
	SystemSnapshot system;
	system.accounts.push_back({0x80000001, "default", true});
	for (const LibraryEntry& e : entries)
		if (e.hasSave)
			system.saves.push_back({e.titleId, e.name, {0x80000001}, e.saveBytes, e.saveChanged, true});
	// a save whose game is not in the list (its meta.xml names it)
	system.saves.push_back({0x00050000FFCE5F00ull, "Test Title Kept Save", {0x80000001, 0}, 2u * 1024 * 1024 + 300 * 1024, {2026, 3, 14}, false});
	std::sort(system.saves.begin(), system.saves.end(), [](const SaveEntry& a, const SaveEntry& b) { return a.name < b.name; });
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		m_entries = std::move(entries);
		m_system = std::move(system);
		m_paths = std::move(paths);
		std::snprintf(m_description, sizeof(m_description), "%zu made-up test titles (PC preview)", m_entries.size());
	}
	m_generation.fetch_add(1);
	m_scanning.store(false);
}

void DirectoryLibrary::System(SystemSnapshot& out) const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	out = m_system;
}

void DirectoryLibrary::Snapshot(std::vector<LibraryEntry>& out) const
{
	std::lock_guard<std::mutex> lock(m_mutex);
	out = m_entries;
}

bool DirectoryLibrary::LoadArt(uint64_t titleId, ArtKind kind, Image& out)
{
	std::string folder;
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		for (const auto& [id, path] : m_paths)
		{
			if (id == titleId)
				folder = path;
		}
	}
	if (folder.empty())
		return false;
	std::vector<uint8_t> file;
	if (!LoadFile(folder + (kind == ArtKind::Icon ? "/meta/iconTex.tga" : "/meta/bootTvTex.tga"), file))
		return false;
	return DecodeTga(file.data(), file.size(), out);
}
