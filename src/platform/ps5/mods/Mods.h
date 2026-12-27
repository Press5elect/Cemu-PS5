// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - mods: files that take the place of a game's own, each mod in a folder of its own, turned on or
// off and put in order by the player (ui/ModsPage.cpp). The layout is the one mods made for a real Wii U
// have (SDCafiine's): content/ for the game's files, aoc/ for its add-on content's; code/ as in Cemu's
// graphic packs.
//
//   <data folder>/mods/<title id>/<mod>/content/...
//   <data folder>/mods/<title id>/mods.txt          the order and what is on: "on Name" or "off Name", a line each
//   <data folder>/sdcard/wiiu/sdcafiine/<title id>/<mod>/content/...   an SD card's, used where it is
//
// A mod higher in the list wins where two replace the same file. One put into mods/ by hand is on; one that
// lies on the SD card is off until it is turned on (a card can hold many). A mod is added from a folder or a
// ZIP file, wherever its content folder is in it, and copied whole before it appears. A mod with a rules.txt
// is a graphic pack: it goes into graphicPacks/.
//
// A mod that is a program (a .cemod package) is one file beside them, <mod>.cemod. It replaces no files; it is off
// until the player turned it on, and is run only with their answer to what it asks for, which is kept in cemods.txt
// (Cemu/CemuExtend/CemodAccess.h).
//
// No Cemu headers: the PC test (ps5/tests/mods_test.cpp) runs it on a temporary folder.
#pragma once

#include "mods/Files.h"

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

namespace ps5::mods
{
	struct Mod
	{
		std::string name; // its folder's
		std::string path;
		bool enabled = false;
		bool card = false; // on the SD card
		bool package = false; // a .cemod file, `path` is it
	};

	struct ModFile
	{
		enum class Part : uint8_t { Content, Aoc, Code } part = Part::Content;
		std::string name; // below the part: "Model/Player.bin"
		std::string path; // where it is
		uint64_t size = 0;
	};

	struct AddResult
	{
		bool ok = false;
		std::string message; // a sentence for the screen
		bool packs = false;	 // graphic packs were added: they are loaded again
		size_t files = 0;
		uint64_t bytes = 0;
	};

	class Store
	{
	public:
		Store(std::string dataFolder, Files files) : m_root(std::move(dataFolder)), m_files(std::move(files)) {}

		// A game's mods, the first wins.
		std::vector<Mod> List(uint64_t titleId) const;
		// False with `error`: mods.txt could not be written.
		bool SetEnabled(uint64_t titleId, const std::string& name, bool on, std::string& error);
		// Up (-1) or down (1) by one place.
		bool Move(uint64_t titleId, const std::string& name, int by, std::string& error);
		bool Delete(uint64_t titleId, const std::string& name, std::string& error);

		// The files a mod replaces.
		std::vector<ModFile> Contents(const Mod& mod) const;
		// For each of List's mods, in its order, what the page says about it; nothing about a package.
		std::vector<std::string> Describe(uint64_t titleId, const std::atomic<bool>& cancel) const;

		// The answers about packages (cemods.txt), as they are written.
		std::string Answers(uint64_t titleId) const;
		bool SaveAnswers(uint64_t titleId, const std::string& text, std::string& error);

		// The mods in a folder or a ZIP file, or a .cemod file, for this game. `progress`: 0 to 1. One at a time.
		AddResult Add(uint64_t titleId, const std::string& source, std::atomic<float>& progress, const std::atomic<bool>& cancel);

		const std::string& Root() const { return m_root; }

	private:
		struct Work;
		std::string TitleFolder(const std::string& folder, uint64_t titleId) const; // the one that is there, or the name for a new one
		bool Save(uint64_t titleId, const std::vector<Mod>& mods, std::string& error);
		bool WriteText(uint64_t titleId, const char* name, const std::string& text, std::string& error);
		std::string ReadText(uint64_t titleId, const char* name) const;
		AddResult AddPackage(uint64_t titleId, const std::string& source, std::atomic<float>& progress, const std::atomic<bool>& cancel);
		void Collect(const std::string& folder, const std::string& below, ModFile::Part part, std::vector<ModFile>& out, int depth) const;
		std::string ModRoot(const std::string& folder, int depth) const;

		std::string m_root;
		Files m_files;
	};
}
