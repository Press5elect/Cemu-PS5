// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the data folder's choice and move (src/platform/ps5/storage/DataFolder.cpp) on the PC.
//
//   data_folder_test WORK_FOLDER [OTHER_DRIVE]
// OTHER_DRIVE is a folder on another file system (/dev/shm): the moves there are copied, not renamed.
#include "storage/DataFolder.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <unistd.h>

namespace fs = std::filesystem;
using ps5::storage::DataFolder;

namespace
{
	int g_failed = 0, g_count = 0;
	std::string g_log;

	void Check(bool ok, const std::string& what)
	{
		++g_count;
		std::printf("data folder: %s: %s\n", what.c_str(), ok ? "ok" : "FAILED");
		if (!ok)
			g_failed = 1;
	}

	void Put(const fs::path& path, const std::string& text)
	{
		fs::create_directories(path.parent_path());
		std::ofstream(path, std::ios::binary) << text;
	}
	std::string Get(const fs::path& path)
	{
		std::ifstream f(path, std::ios::binary);
		return {std::istreambuf_iterator<char>(f), {}};
	}
	bool There(const fs::path& path) { return fs::exists(fs::symlink_status(path)); }

	// A tree as relative path -> content.
	std::map<std::string, std::string> Snapshot(const fs::path& folder)
	{
		std::map<std::string, std::string> files;
		if (!There(folder))
			return files;
		for (const auto& e : fs::recursive_directory_iterator(folder))
			if (e.is_regular_file() && !e.is_symlink())
				files[fs::relative(e.path(), folder).string()] = Get(e.path());
		return files;
	}

	// The data of a player, and what stays in the home folder.
	void MakeData(const fs::path& home)
	{
		std::string big(9u << 20, 'x');
		for (size_t i = 0; i < big.size(); i += 997)
			big[i] = static_cast<char>(i);
		Put(home / "mlc01/usr/save/00050000/aaaa/user/common/save.dat", "a save");
		Put(home / "mlc01/usr/title/big.bin", big);
		fs::create_directories(home / "mlc01/usr/boss");
		Put(home / "cache/radv/part0/mesa_cache.db", "shaders");
		Put(home / "graphicPacks/downloadedGraphicPacks/version.txt", "v1\n");
		Put(home / "keys.txt", "# keys\n");
		Put(home / "config/settings.xml", "<settings/>");
		Put(home / "network.cfg", "path=x");
		Put(home / "games/game.wua", "a game");
	}
	bool HomeKept(const fs::path& home)
	{
		return Get(home / "config/settings.xml") == "<settings/>" && Get(home / "network.cfg") == "path=x" && Get(home / "games/game.wua") == "a game";
	}
	std::map<std::string, std::string> Data(const fs::path& folder)
	{
		std::map<std::string, std::string> files;
		for (const char* part : DataFolder::Parts())
		{
			if (fs::is_regular_file(folder / part))
				files[part] = Get(folder / part);
			for (auto& [name, text] : Snapshot(fs::is_directory(folder / part) ? folder / part : fs::path("/nowhere")))
				files[std::string(part) + "/" + name] = text;
		}
		return files;
	}

	DataFolder::Progress Move(DataFolder& data, const fs::path& to)
	{
		data.StartMove(to.string());
		data.Join();
		return data.GetProgress();
	}

	void Log(const std::string& line) { g_log += line + "\n"; }
	void Clear(const fs::path& folder)
	{
		fs::remove_all(folder);
		fs::create_directories(folder);
	}
}

int main(int argc, char** argv)
{
	const fs::path work = fs::path(argc > 1 ? argv[1] : ".") / "data-folder";
	const fs::path other = argc > 2 ? fs::path(argv[2]) / ("cemu-data-folder-" + std::to_string(getpid())) : fs::path();
	const fs::path home = work / "home";
	auto fresh = [&] {
		Clear(work);
		if (!other.empty())
			Clear(other);
		MakeData(home);
		g_log.clear();
	};

	// the first start, and a choice without a move
	{
		fresh();
		DataFolder data(home.string(), Log, (work / "mnt").string());
		const auto start = data.Begin();
		Check(!start.chosen && start.missing.empty() && start.folder == home.string() && !There(home / "data-folder.txt"), "first start: the home folder, nothing chosen, nothing written");
		std::string why;
		Check(data.Choose(home.string(), why) && data.Current() == home.string(), "the console's storage chosen");
		Check(DataFolder(home.string(), Log).Begin().chosen, "the choice is there at the next start");
		Check(!data.Choose("relative/path", why) && !data.Choose((work / "ends with a space ").string(), why), "a path that is none, or could not be read back, is refused");
		Check(!data.Choose((work / "mnt/usb0/Cemu").string(), why) && why == "no drive is connected there" && !There(work / "mnt/usb0"), "a drive that is not connected is refused, and no folder made");
		Check(DataFolder(home.string(), Log).Begin().folder == home.string(), "a refused choice changes nothing");
	}
	// a move on one drive
	{
		fresh();
		DataFolder data(home.string(), Log);
		data.Begin();
		const auto before = Data(home);
		const auto p = Move(data, work / "new/Cemu");
		Check(p.ok && p.note.empty(), "one drive: moved " + p.error + p.note);
		Check(Data(work / "new/Cemu") == before && Data(home).empty() && HomeKept(home), "one drive: every file moved, the settings, shares and games kept");
		Check(fs::is_directory(work / "new/Cemu/mlc01/usr/boss"), "one drive: an empty folder too");
		Check(data.Current() == (work / "new/Cemu").string() && !There(home / "data-folder.txt.moving"), "one drive: the new folder is in use");
		Check(p.bytes == p.total && p.total > 9u << 20, "one drive: the progress ends full");
		const auto back = Move(data, home);
		Check(back.ok && Data(home) == before && HomeKept(home), "one drive: and back");
	}
	// refused
	{
		fresh();
		DataFolder data(home.string(), Log);
		data.Begin();
		const auto before = Data(home);
		Check(!Move(data, home).ok, "refused: the data folder itself");
		Check(!Move(data, home / "mlc01/inside").ok, "refused: inside one of its parts");
		Check(Data(home) == before && data.Current() == home.string(), "refused: nothing changed");
	}
	// the new folder has data already
	{
		fresh();
		Put(work / "new/mlc01/old-save", "older");
		DataFolder data(home.string(), Log);
		data.Begin();
		const auto before = Data(home);
		Check(Move(data, work / "new").ok && Data(work / "new") == before, "data there already: the moved data is used");
		bool kept = false;
		for (const auto& e : fs::directory_iterator(work / "new"))
			kept |= e.path().filename().string().rfind("mlc01.old-", 0) == 0 && Get(e.path() / "old-save") == "older";
		Check(kept, "data there already: kept beside it");
	}
	// the choice cannot be written: put back
	{
		fresh();
		Put(work / "new/mlc01/old-save", "older");
		DataFolder data(home.string(), Log);
		data.Begin();
		const auto before = Data(home);
		fs::create_directories(home / "data-folder.txt.new"); // in the way of the note
		Check(!Move(data, work / "new").ok, "the choice cannot be written: the move fails");
		Check(Data(home) == before && Get(work / "new/mlc01/old-save") == "older" && !There(home / "data-folder.txt"), "the choice cannot be written: everything is back");
	}
	// a power cut after two renames
	{
		fresh();
		Put(work / "new/mlc01.old-77/old-save", "older");
		const auto before = Data(home);
		fs::rename(home / "mlc01", work / "new/mlc01");
		fs::rename(home / "cache", work / "new/cache");
		Put(home / "data-folder.txt.moving", home.string() + "\n" + (work / "new").string() + "\naside mlc01 " + (work / "new/mlc01.old-77").string() + "\nrename mlc01\nrename cache\nrename graphicPacks\n");
		DataFolder data(home.string(), Log);
		Check(data.Begin().folder == home.string() && Data(home) == before, "power cut: what was renamed is back");
		Check(Get(work / "new/mlc01/old-save") == "older" && !There(home / "data-folder.txt.moving"), "power cut: what was put aside too");
	}
	// a USB drive that is not there, or in another port
	{
		fresh();
		Put(home / "data-folder.txt", (work / "mnt/usb0/Cemu").string() + "\n");
		DataFolder data(home.string(), Log, (work / "mnt").string());
		auto start = data.Begin();
		Check(start.chosen && start.missing == (work / "mnt/usb0/Cemu").string() && start.folder == home.string(), "drive not there: the home folder for now");
		fs::create_directories(work / "mnt/usb3/Cemu/mlc01");
		start = data.Begin();
		Check(start.missing.empty() && start.folder == (work / "mnt/usb3/Cemu").string() && data.Chosen() == (work / "mnt/usb0/Cemu").string(), "drive in another port: found");
		fs::create_directories(work / "mnt/usb5/Cemu/mlc01");
		Check(!data.Begin().missing.empty(), "two drives with the folder: not guessed");
	}
	if (!other.empty())
	{
		// a move to another drive
		fresh();
		{
			fs::create_symlink("/etc", home / "mlc01/a-link");
			DataFolder data(home.string(), Log);
			data.Begin();
			const auto before = Data(home);
			const auto p = Move(data, other / "Cemu");
			Check(p.ok && p.removing, "another drive: moved " + p.error);
			Check(Data(other / "Cemu") == before && HomeKept(home), "another drive: every file is there, byte for byte");
			Check(Data(home).empty() && There(home / "mlc01/a-link") && !p.note.empty(), "another drive: the old copy deleted, a link kept and told");
			Check(!There(other / "Cemu/mlc01.copying") && !There(other / "Cemu/keys.txt.copying"), "another drive: no marks left");
			Check(fs::last_write_time(other / "Cemu/keys.txt") <= fs::file_time_type::clock::now(), "another drive: dates kept");
			fs::remove(home / "mlc01/a-link");
			const auto back = Move(data, home);
			Check(back.ok && Data(home) == before && Data(other / "Cemu").empty(), "another drive: and back");
		}
		// stopped part-way, then begun again
		fresh();
		{
			DataFolder data(home.string(), Log);
			data.Begin();
			auto before = Data(home);
			fs::create_directories(home / "data-folder.txt.new"); // the copy ends, the choice fails
			Check(!Move(data, other / "Cemu").ok && Data(home) == before, "stopped: the data stays where it was");
			Check(data.Current() == home.string() && There(other / "Cemu/mlc01.copying"), "stopped: the copy is marked");
			fs::remove(home / "data-folder.txt.new");
			fs::remove(home / "mlc01/usr/save/00050000/aaaa/user/common/save.dat"); // deleted since
			Put(home / "mlc01/usr/save/00050000/aaaa/user/common/new.dat", "newer");
			before = Data(home);
			g_log.clear();
			Check(Move(data, other / "Cemu").ok && Data(other / "Cemu") == before, "begun again: it goes on, a deleted save does not come back");
			Check(g_log.find(" in 1 files copied") != std::string::npos, "begun again: only what is new was copied");
		}
		// cancelled
		fresh();
		{
			DataFolder data(home.string(), Log);
			data.Begin();
			const auto before = Data(home);
			{
				std::ofstream f(home / "mlc01/zz.bin", std::ios::binary);
				const std::string block(1u << 20, 'z');
				for (int i = 0; i < 300; ++i)
					f << block;
			}
			data.StartMove((other / "Cemu").string());
			while (data.GetProgress().bytes < (12u << 20) && data.GetProgress().running)
				usleep(200);
			data.Cancel();
			data.Join();
			const auto p = data.GetProgress();
			fs::remove(home / "mlc01/zz.bin");
			Check(p.done && !p.ok && p.error == "cancelled" && Data(home) == before && data.Current() == home.string(), "cancelled: the data stays where it was");
		}
		fs::remove_all(other);
	}
	fs::remove_all(work);
	std::printf("data folder: %d checks, %s\n", g_count, g_failed ? "FAILED" : "all passed");
	return g_failed;
}
