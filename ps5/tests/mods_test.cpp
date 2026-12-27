// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the mods of a game (src/platform/ps5/mods) on a temporary folder: the list and its order, the SD
// card's, what a mod replaces, and adding one from a folder or a ZIP file however it is packed. The ZIP files
// are made by Python's zipfile (ps5/tests/mods-zips.py) before this runs.
#include "mods/Mods.h"
#include "mods/ZipFile.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;
using namespace ps5::mods;

static int s_failed = 0, s_checks = 0;
static void Check(bool ok, const char* what)
{
	++s_checks;
	if (!ok)
		++s_failed;
	std::printf("mods: %s   %s\n", ok ? "ok" : "FAILED", what);
}

static void Put(const fs::path& path, const std::string& text)
{
	fs::create_directories(path.parent_path());
	std::ofstream(path, std::ios::binary) << text;
}

static std::string Get(const fs::path& path)
{
	std::ostringstream text;
	text << std::ifstream(path, std::ios::binary).rdbuf();
	return text.str();
}

int main(int argc, char** argv)
{
	const fs::path work = fs::path(argc > 1 ? argv[1] : ".") / "mods";
	const fs::path zips = work / "zips";
	const fs::path data = work / "data";
	fs::remove_all(data);
	constexpr uint64_t kGame = 0x0005000010aabb00, kOther = 0x0005000010aabc00;
	const std::string game = "0005000010aabb00";
	Files files = HostFiles();
	bool full = false;
	uint64_t space = ~0ull;
	const auto write = files.write;
	files.write = [&](const char* path, int fd, uint64_t at, const void* bytes, size_t size) { return !full && write(path, fd, at, bytes, size); };
	files.free = [&](const std::string&, uint64_t& bytes) { bytes = space; return true; };
	Store store(data.string(), files);
	std::atomic<float> progress{0.f};
	std::atomic<bool> cancel{false};
	std::string error;
	const auto add = [&](const fs::path& source, uint64_t title = kGame) {
		AddResult r = store.Add(title, source.string(), progress, cancel);
		std::printf("mods:      \"%s\"\n", r.message.c_str());
		return r;
	};
	const auto names = [&](uint64_t title = kGame) {
		std::string all;
		for (const Mod& m : store.List(title))
			all += (all.empty() ? "" : ", ") + m.name + (m.enabled ? "+" : "-");
		return all;
	};

	// by hand, and on the SD card
	Check(store.List(kGame).empty(), "no folder: no mods");
	Put(data / "mods/0005000010AABB00/Zebra/content/Model/A.bin", "zebra a");
	Put(data / "mods/0005000010AABB00/apple/Apple v2/Content/model/a.BIN", "apple a");
	Put(data / "mods/0005000010AABB00/apple/Apple v2/aoc/0010/x.bin", "x");
	Put(data / "mods/0005000010AABB00/apple/readme.txt", "read me");
	Put(data / "mods/0005000010AABB00/empty/readme.txt", "read me");
	Put(data / "sdcard/wiiu/sdcafiine/0005000010aabb00/Card/content/c.bin", "card");
	Check(names() == "apple+, empty+, Zebra+, Card-", "folders put there are on, the SD card's are off, by name");
	Check(!fs::exists(data / "mods/0005000010AABB00/mods.txt"), "looking writes nothing");
	auto lines = store.Describe(kGame, cancel);
	Check(lines.size() == 4 && lines[0] == "2 files, 1 KB." && lines[1].find("changes nothing") != std::string::npos &&
			  lines[2] == "1 file, 1 KB. 1 is replaced by apple, which is higher in the list." && lines[3] == "1 file, 1 KB, on the SD card.",
		  "what each has, and who wins a file two replace (without regard to case)");
	const auto contents = store.Contents(store.List(kGame)[0]);
	Check(contents.size() == 2 && contents[0].path.find("Apple v2") != std::string::npos, "a folder too many is looked through");
	Check(store.Move(kGame, "Zebra", -1, error) && store.Move(kGame, "Zebra", -1, error) && store.Move(kGame, "Zebra", -1, error) &&
			  store.SetEnabled(kGame, "Card", true, error) && store.SetEnabled(kGame, "empty", false, error) && names() == "Zebra+, apple+, empty-, Card+",
		  "the order and what is on are kept; the first cannot go higher");
	Check(store.Describe(kGame, cancel)[0] == "1 file, 1 KB.", "the higher one has its file now");
	Check(!fs::exists(data / "mods/0005000010aabb00"), "the folder that is there is used, in whatever case");
	Put(data / "mods/0005000010AABB00/New/content/n.bin", "n");
	Check(names() == "Zebra+, apple+, empty-, Card+, New+", "a new one comes last");
	Check(store.Delete(kGame, "apple", error) && names() == "Zebra+, empty-, Card+, New+" && !fs::exists(data / "mods/0005000010AABB00/apple"), "deleted");
	full = true;
	Check(!store.SetEnabled(kGame, "Zebra", false, error) && !error.empty() && names() == "Zebra+, empty-, Card+, New+", "a full drive: the list stays as it was");
	full = false;
	fs::remove_all(data);

	// from a folder
	const fs::path from = work / "from";
	fs::remove_all(from);
	Put(from / "Nice Mod/content/a.bin", std::string(5'000'000, 'a'));
	Put(from / "Nice Mod/readme.txt", "read me");
	Put(from / "Nice Mod/content/Thumbs.db", "litter");
	AddResult r = add(from / "Nice Mod");
	const fs::path mods = data / "mods" / game;
	Check(r.ok && r.files == 1 && names() == "Nice Mod+" && Get(mods / "Nice Mod/content/a.bin").size() == 5'000'000 && progress.load() == 1.f &&
			  !fs::exists(mods / "Nice Mod/readme.txt") && !fs::exists(data / "mods/.adding"),
		  "a mod's folder: its files alone are copied");
	Check(!add(from / "Nice Mod").ok && names() == "Nice Mod+", "not twice");
	store.Delete(kGame, "Nice Mod", error);
	Check(add(from / "Nice Mod/content").ok && names() == "Nice Mod+", "its content folder chosen: the same mod");
	fs::remove_all(data);

	Put(from / "sdcafiine/0005000010aabb00/One/content/1.bin", "1");
	Put(from / "sdcafiine/0005000010aabb00/Two/aoc/2.bin", "2");
	Put(from / "sdcafiine/0005000010aabc00/Three/content/3.bin", "3");
	Put(from / "sdcafiine/0005000010aabd00/Four/content/4.bin", "4");
	r = add(from / "sdcafiine");
	Check(r.ok && names() == "One+, Two+" && names(kOther).empty(), "an SD card's folder with several games: this game's mods");
	r = add(from / "sdcafiine", 0x0005000010ffff00);
	Check(!r.ok && r.message == "These mods are for other games.", "none for the game: nothing");
	r = add(from / "sdcafiine/0005000010aabc00");
	Check(r.ok && names() == "One+, Three+, Two+" && r.message.find("another version") != std::string::npos, "another region's mod is taken, and said");
	fs::remove_all(data);

	Put(from / "Pack/rules.txt", "[Definition]");
	Put(from / "Pack/content/p.bin", "p");
	Put(from / "Pack/shader.txt", "s");
	r = add(from / "Pack");
	Check(r.ok && r.packs && names().empty() && Get(data / "graphicPacks/Pack/shader.txt") == "s" && Get(data / "graphicPacks/Pack/content/p.bin") == "p",
		  "a mod with a rules.txt goes to the community patches, whole");
	Put(from / "Dump/content/g.bin", "g");
	Put(from / "Dump/code/app.xml", "g");
	Put(from / "Dump/meta/meta.xml", "g");
	Check(!add(from / "Dump").ok && names().empty(), "a whole game is not a mod");
	fs::create_directories(from / "Nothing");
	Check(!add(from / "Nothing").ok && !add(from / "not there").ok, "an empty folder, and one that is not there");
	space = 1000;
	r = add(from / "Nice Mod");
	Check(!r.ok && r.message.find("not enough space") != std::string::npos && names().empty(), "no space: said before anything is copied");
	space = ~0ull;
	full = true;
	Check(!add(from / "Nice Mod").ok && names().empty() && !fs::exists(data / "mods/.adding"), "a drive that fills up: nothing is left");
	full = false;
	cancel = true;
	Check(!add(from / "Nice Mod").ok && names().empty(), "cancelled: nothing is left");
	cancel = false;

	// from ZIP files
	fs::remove_all(data);
	r = add(zips / "Flat Mod.zip");
	Check(r.ok && names() == "Flat Mod+" && Get(mods / "Flat Mod/content/Text/hello.txt") == std::string(3000, 'h') && Get(mods / "Flat Mod/content/raw.bin") == "raw", "content at the top of the ZIP file: named after it");
	r = add(zips / "card.zip");
	Check(r.ok && names() == "Deep+, Flat Mod+, Other One+", "an SD card's folders in a ZIP file, two mods");
	r = add(zips / "backslash.ZIP");
	Check(r.ok && Get(mods / "Back/content/b/s.bin") == "bs", "packed with backslashes");
	r = add(zips / "macos.zip");
	Check(r.ok && r.files == 1, "what a Mac adds is left out");
	r = add(zips / "large.zip");
	Check(r.ok && fs::file_size(mods / "large/content/zeros.bin") == 40'000'000, "a file larger than the blocks it is read in");
	r = add(zips / "zip64.zip");
	Check(r.ok && Get(mods / "zip64/content/six.bin") == "sixty-four", "ZIP64");
	r = add(zips / "escape.zip");
	Check(r.ok && r.files == 1 && !fs::exists(work / "evil.bin") && !fs::exists(data / "evil.bin") && !fs::exists(data / "mods/evil.bin"), "a name that leads out of the folder is left out");
	r = add(zips / "password.zip");
	Check(!r.ok && r.message.find("password") != std::string::npos, "one with a password: said");
	store.Delete(kGame, "escape", error);
	const std::string before = names();
	for (const char* bad : {"broken.zip", "cut.zip", "text.zip", "seven.7z", "lzma.zip"})
		Check(!add(zips / bad).ok && names() == before && !fs::exists(data / "mods/.adding"), bad);
	Check(add(zips / "twins.zip").ok && names().find("Mod+") != std::string::npos && names().find("Mod (2)+") != std::string::npos, "two mods of one name");

	// .cemod packages: one file each, off until the player turns it on, and not a mod of files
	fs::remove_all(data);
	std::string wrong;
	store = Store(data.string(), [&] {
		Files f = files;
		f.checkPackage = [&](const std::string& path, uint64_t title) { return Get(path) == "package" && title == kGame ? wrong : "another game's"; };
		return f;
	}());
	Put(from / "Camera.cemod", "package");
	Put(from / "Loud.CEMOD", "package");
	Put(from / "Empty.cemod", "");
	r = add(from / "Camera.cemod");
	Check(r.ok && names() == "Camera.cemod-" && Get(mods / "Camera.cemod") == "package" && !fs::exists(data / "mods/.adding"), "a .cemod file is added, and off");
	Check(add(from / "Loud.CEMOD").ok && names() == "Camera.cemod-, Loud.cemod-", "whatever the case of its name");
	Check(!add(from / "Camera.cemod").ok && !add(from / "Empty.cemod").ok && !add(from / "Camera.cemod", kOther).ok, "not twice, not an empty one, not for another game");
	wrong = "its signature is wrong";
	Put(from / "Bad.cemod", "package");
	r = add(from / "Bad.cemod");
	Check(!r.ok && r.message.find(wrong) != std::string::npos && !fs::exists(mods / "Bad.cemod") && !fs::exists(data / "mods/.adding"), "one that cannot be used: said, nothing is left");
	wrong.clear();
	full = true;
	Check(!add(from / "Bad.cemod").ok && !fs::exists(mods / "Bad.cemod") && !fs::exists(data / "mods/.adding"), "a drive that fills up: nothing is left of it");
	full = false;
	Put(mods / "Files/content/a.bin", "a");
	Put(data / "sdcard/wiiu/sdcafiine/0005000010aabb00/Card.cemod", "package");
	Check(names() == "Camera.cemod-, Files+, Loud.cemod-", "in the list with the others; none from the SD card's folder");
	Check(store.SetEnabled(kGame, "Loud.cemod", true, error) && store.Move(kGame, "Loud.cemod", -1, error) && names() == "Camera.cemod-, Loud.cemod+, Files+", "turned on and moved as the others");
	const std::vector<Mod> list = store.List(kGame);
	Check(list[1].package && !list[2].package && store.Contents(list[1]).empty() && store.Describe(kGame, cancel)[1].empty(), "it replaces no files");
	Check(store.Answers(kGame).empty() && store.SaveAnswers(kGame, "allow it\n", error) && store.Answers(kGame) == "allow it\n" && store.Answers(kOther).empty() && names() == "Camera.cemod-, Loud.cemod+, Files+",
		  "the player's answers are kept beside them, for this game");
	Check(store.Delete(kGame, "Loud.cemod", error) && names() == "Camera.cemod-, Files+" && !fs::exists(mods / "Loud.cemod"), "deleted");

	std::printf("mods: %d checks, %d failed\n", s_checks, s_failed);
	return s_failed ? 1 : 0;
}
