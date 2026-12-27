// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the games' saves in the MLC: listed, copied from one account to another, written to a ZIP file, read
// from a ZIP file or a folder, and deleted. A game's save is
//   usr/save/<title id's high half>/<its low half>/user/<account's persistent id>   the files of one account
//   usr/save/.../user/common                                                        those all accounts share
//   usr/save/.../meta/                      meta.xml, iconTex.tga and saveinfo.xml (which accounts have one)
// The ZIP file is PC Cemu's (Title Manager, Export): the account's files at its top, and "cemu_meta" with the title
// ID. What is read may also be a folder of files, or one with accounts' folders in it, as console backups have them.
//
// What is written is made whole in ".cemu-ps5" beside `user` and moved into place then; the save that was there is
// put back when that fails, also at the next List when the app ended in between.
#pragma once

#include "mods/Files.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ps5::saves
{
	constexpr uint32_t kCommon = 0; // in an account's place: the files all accounts share
	constexpr uint32_t kFirstAccount = 0x80000001;

	struct Save
	{
		uint32_t account = kCommon;
		uint64_t bytes = 0;
		size_t files = 0;
		int64_t changed = 0; // the newest file's time, 0 for none
	};

	struct Result
	{
		bool ok = false;
		bool otherGame = false; // Import: nothing was done, the save is another game's; `message` says so
		std::string message;	// for the player, one or two sentences
		size_t files = 0;
		uint64_t bytes = 0;
	};

	// The game's own meta/meta.xml or meta/iconTex.tga, for a save made before the game ever ran; false when there is none.
	using MetaFile = std::function<bool(uint64_t titleId, const std::string& name, std::vector<uint8_t>& out)>;

	class Store
	{
	public:
		// `mlc`: the folder with usr/ in it.
		Store(std::string mlc, ps5::mods::Files files, MetaFile meta) : m_mlc(std::move(mlc)), m_files(std::move(files)), m_meta(std::move(meta)) {}

		// The accounts' in the order of their ids, then the shared one when it has files. Not while the game runs.
		std::vector<Save> List(uint64_t titleId) const;
		// Replaces what `to` has.
		Result Copy(uint64_t titleId, uint32_t from, uint32_t to, std::atomic<float>& progress, const std::atomic<bool>& cancel) const;
		// `<folder>/<name>.zip`, or with a number when there is one already.
		Result Export(uint64_t titleId, uint32_t account, const std::string& folder, const std::string& name, int64_t now, std::atomic<float>& progress,
					  const std::atomic<bool>& cancel) const;
		// Replaces what `account` has. `anyGame`: also when it says it is another game's.
		Result Import(uint64_t titleId, uint32_t account, const std::string& source, bool anyGame, int64_t now, std::atomic<float>& progress,
					  const std::atomic<bool>& cancel) const;
		// With the last files gone the game's whole save folder goes too: the game makes it again.
		Result Delete(uint64_t titleId, uint32_t account) const;

	private:
		struct Item
		{
			std::string name; // from the save's top; a folder ends with '/'
			std::string path; // of a file on a drive
			uint64_t size = 0;
			size_t entry = 0; // in a ZIP file
		};
		struct Source;
		std::string Folder(uint64_t titleId) const;
		bool Walk(const std::string& folder, const std::string& below, std::vector<Item>& out, int depth) const;
		void Recover(const std::string& folder) const;
		std::string FindSave(uint64_t titleId, uint32_t account, bool anyGame, Source& source, std::vector<Item>& items, Result& result) const;
		Result Place(uint64_t titleId, uint32_t account, const Source& source, const std::vector<Item>& items, int64_t now, std::atomic<float>& progress,
					 const std::atomic<bool>& cancel) const;
		void Meta(uint64_t titleId) const;
		void SaveInfo(uint64_t titleId, uint32_t account, bool there, int64_t now) const;

		std::string m_mlc;
		ps5::mods::Files m_files;
		MetaFile m_meta;
	};
}
