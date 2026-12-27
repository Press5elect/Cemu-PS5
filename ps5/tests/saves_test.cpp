// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the games' saves (src/platform/ps5/saves) on a temporary folder: copied, exported, imported however
// they are packed, deleted, and what is left of the save that was there when any of it fails or is cut short.
#include "mods/ZipFile.h"
#include "saves/Saves.h"
#include "saves/ZipWriter.h"

#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

#include <fcntl.h>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace ps5::saves;
using ps5::mods::Files;

static int s_failed = 0, s_checks = 0;
static void Check(bool ok, const char* what)
{
	++s_checks;
	if (!ok)
		++s_failed;
	std::printf("saves: %s   %s\n", ok ? "ok" : "FAILED", what);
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

// Every file below, with its contents; folders with a '/'.
static std::map<std::string, std::string> Tree(const fs::path& folder)
{
	std::map<std::string, std::string> tree;
	if (fs::exists(folder))
		for (const auto& e : fs::recursive_directory_iterator(folder))
			tree[fs::relative(e.path(), folder).generic_string() + (e.is_directory() ? "/" : "")] = e.is_directory() ? "" : Get(e.path());
	return tree;
}

int main(int argc, char** argv)
{
	const fs::path work = fs::path(argc > 1 ? argv[1] : ".") / "saves";
	fs::remove_all(work);
	constexpr uint64_t kGame = 0x0005000010aabb00, kOther = 0x0005000010aabc00;
	constexpr uint32_t kOne = 0x80000001, kTwo = 0x80000002, kThree = 0x80000003;
	const fs::path mlc = work / "mlc01", save = mlc / "usr/save/00050000/10aabb00", user = save / "user", usb = work / "usb";
	fs::create_directories(usb);
	Files files = ps5::mods::HostFiles();
	uint64_t space = ~0ull;
	int writes = -1; // how many more succeed; negative: all
	const auto write = files.write;
	files.write = [&](const char* path, int fd, uint64_t at, const void* bytes, size_t size) { return (writes < 0 || writes-- > 0) && write(path, fd, at, bytes, size); };
	files.free = [&](const std::string&, uint64_t& bytes) { bytes = space; return true; };
	int metas = 0;
	const Store store(mlc.string(), files, [&](uint64_t title, const std::string& name, std::vector<uint8_t>& out) {
		++metas;
		const std::string text = name + " of the game";
		out.assign(text.begin(), text.end());
		return title == kGame;
	});
	std::atomic<float> progress{0.f};
	std::atomic<bool> cancel{false};
	const std::time_t now = std::time(nullptr);
	const auto import = [&](const fs::path& source, uint32_t account, bool any = false) {
		const Result r = store.Import(kGame, account, source.string(), any, now, progress, cancel);
		std::printf("saves:      \"%s\"\n", r.message.c_str());
		return r;
	};
	const auto pack = [&](const char* name, const std::map<std::string, std::string>& what) {
		const fs::path path = usb / name;
		fs::remove(path);
		const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0666);
		const Files host = ps5::mods::HostFiles();
		ZipWriter zip(host, path.string(), fd, now);
		for (const auto& [file, text] : what)
			if (file.back() == '/')
				zip.Folder(file);
			else
				zip.Begin(file) && zip.Write(reinterpret_cast<const uint8_t*>(text.data()), text.size()) && zip.End();
		zip.Finish();
		close(fd);
		return path;
	};

	Check(store.List(kGame).empty() && !fs::exists(mlc), "no save: nothing listed, nothing made");

	// a save, with a console's saveinfo.xml
	std::string large(3'000'000, 'x');
	for (size_t i = 0; i < large.size(); ++i)
		large[i] = static_cast<char>(i * 7919 >> 5);
	Put(user / "80000001/0/game.sav", large);
	Put(user / "80000001/\xC3\xBC.sav", "umlaut");
	Put(user / "80000001/zero.bin", "");
	fs::create_directories(user / "80000001/empty");
	fs::create_directories(user / "common");
	fs::create_directories(user / "80000002");
	Put(save / "meta/meta.xml", "mine");
	Put(save / "meta/saveinfo.xml", "<?xml version=\"1.0\" encoding=\"utf-8\"?><info><account persistentId=\"80000001\"><timestamp>0000000025c0c8d1</timestamp></account></info>");
	const auto one = Tree(user / "80000001");
	auto list = store.List(kGame);
	Check(list.size() == 2 && list[0].account == kOne && list[0].files == 3 && list[0].bytes == large.size() + 6 && list[0].changed > 0 && list[1].files == 0,
		  "the accounts' saves with their sizes, an empty shared folder is not one");

	// copy
	Result r = store.Copy(kGame, kOne, kTwo, progress, cancel);
	Check(r.ok && Tree(user / "80000002") == one && Tree(user / "80000001") == one && progress.load() == 1.f, "copied, empty files and folders too; the first stays");
	Check(Get(save / "meta/saveinfo.xml").find("80000002") != std::string::npos && Get(save / "meta/saveinfo.xml").find("25c0c8d1") != std::string::npos, "saveinfo.xml has both accounts");
	Check(Get(save / "meta/meta.xml") == "mine" && Get(save / "meta/iconTex.tga") == "iconTex.tga of the game", "meta.xml is kept, the missing icon made");
	Check(!fs::exists(save / ".cemu-ps5"), "nothing is left beside it");
	Put(user / "80000002/only-two.sav", "two");
	const auto two = Tree(user / "80000002");
	const auto everything = Tree(mlc);
	writes = 2;
	r = store.Copy(kGame, kOne, kTwo, progress, cancel);
	writes = -1;
	Check(!r.ok && Tree(mlc) == everything, "a full drive: the save that was there is untouched");
	space = 1000;
	r = store.Copy(kGame, kOne, kTwo, progress, cancel);
	space = ~0ull;
	Check(!r.ok && r.message.find("not enough space") != std::string::npos && Tree(mlc) == everything, "no space: it says so before writing");
	cancel = true;
	r = store.Copy(kGame, kOne, kTwo, progress, cancel);
	cancel = false;
	Check(!r.ok && Tree(mlc) == everything, "cancelled: nothing changed");
	r = store.Copy(kGame, kOne, kTwo, progress, cancel);
	Check(r.ok && Tree(user / "80000002") == one, "replaced as a whole: the old save's other files are gone");

	// the app ended between the two moves, and before them
	fs::create_directories(save / ".cemu-ps5/old");
	fs::rename(user / "80000002", save / ".cemu-ps5/old/80000002");
	Put(save / ".cemu-ps5/new/half.sav", "half");
	list = store.List(kGame);
	Check(list.size() == 2 && Tree(user / "80000002") == one && !fs::exists(save / ".cemu-ps5"), "a save moved aside when the app ended comes back");
	Put(save / ".cemu-ps5/old/80000002/old.sav", "old");
	store.List(kGame);
	Check(Tree(user / "80000002") == one && !fs::exists(save / ".cemu-ps5"), "one that was replaced already does not");

	// export
	r = store.Export(kGame, kOne, usb.string(), "A Game: Two - Player", now, progress, cancel);
	std::printf("saves:      \"%s\"\n", r.message.c_str());
	const fs::path exported = usb / "A Game_ Two - Player.zip";
	Check(r.ok && fs::exists(exported) && r.files == 3, "exported, the name made one every drive takes");
	{
		ps5::mods::ZipFile zip;
		std::string error, mark;
		zip.Open(ps5::mods::HostFiles().open(exported.string()), error);
		for (const auto& item : zip.Items())
			if (item.name == "cemu_meta")
				zip.Extract(item, [&](const uint8_t* data, size_t size) { mark.append(reinterpret_cast<const char*>(data), size); return true; }, error);
		Check(mark == "titleId = 0x05000010aabb00", "with PC Cemu's mark");
	}
	r = store.Export(kGame, kOne, usb.string(), "A Game: Two - Player", now, progress, cancel);
	Check(r.ok && fs::exists(usb / "A Game_ Two - Player (2).zip"), "a second one does not replace the first");
	const auto drive = Tree(usb);
	writes = 3;
	r = store.Export(kGame, kOne, usb.string(), "Full", now, progress, cancel);
	writes = -1;
	Check(!r.ok && Tree(usb) == drive, "a full drive: no half file stays");
	r = store.Export(kGame, kOne, (work / "missing").string(), "x", now, progress, cancel);
	Check(!r.ok && r.message.find("cannot be written to") != std::string::npos, "a folder that cannot be written to");

	// import
	r = import(exported, kThree);
	Check(r.ok && Tree(user / "80000003") == one, "what was exported comes back the same, for another account");
	const auto before = Tree(mlc);
	r = import(pack("Other.zip", {{"a.sav", "a"}, {"cemu_meta", "titleId = 0x05000010aabc00"}}), kThree);
	Check(!r.ok && r.otherGame && Tree(mlc) == before, "another game's: asked first");
	r = import(usb / "Other.zip", kThree, true);
	Check(r.ok && Tree(user / "80000003") == std::map<std::string, std::string>{{"a.sav", "a"}}, "and imported when wanted, without the mark");
	r = import(pack("Bad.zip", {{"../../escaped.sav", "x"}, {"a.sav", "a"}}), kThree);
	Check(!r.ok && !fs::exists(user / "../escaped.sav") && !fs::exists(save / "escaped.sav"), "a name that leads out: refused");
	{
		std::string bytes = Get(exported);
		bytes[bytes.size() / 2] = static_cast<char>(bytes[bytes.size() / 2] ^ 0x55);
		Put(usb / "Damaged.zip", bytes);
		const auto kept = Tree(mlc);
		r = import(usb / "Damaged.zip", kOne);
		Check(!r.ok && Tree(mlc) == kept, "a damaged ZIP file: the save that was there is untouched");
		Put(usb / "Text.zip", "no zip");
		Check(!import(usb / "Text.zip", kOne).ok && Tree(mlc) == kept, "no ZIP file at all");
	}
	r = import(pack("Wrapped.zip", {{"My Save/", ""}, {"My Save/0/game.sav", "wrapped"}, {"__MACOSX/My Save/._0", "x"}}), kThree);
	Check(r.ok && Get(user / "80000003/0/game.sav") == "wrapped", "a folder around it, when this game's save has what is in it");
	r = import(pack("One Folder.zip", {{"0/game.sav", "plain"}}), kThree);
	Check(r.ok && Get(user / "80000003/0/game.sav") == "plain", "the save's own only folder is kept");
	r = import(pack("Account.zip", {{"80000007/0/game.sav", "seven"}}), kThree);
	Check(r.ok && Tree(user / "80000003") == std::map<std::string, std::string>{{"0/", ""}, {"0/game.sav", "seven"}}, "an account's folder in a ZIP file, whichever account's");

	// a console's backup: <title ID>/<slot>/<account>, common
	const fs::path backups = usb / "wiiu/backups";
	Put(backups / "0005000010AABB00/0/80000001/a.sav", "slot 0 one");
	Put(backups / "0005000010AABB00/0/common/c.sav", "slot 0 common");
	Put(backups / "0005000010AABB00/0/saveMiiMeta.json", "{}");
	Put(backups / "0005000010AABC00/0/80000001/b.sav", "other");
	r = import(backups, kThree);
	Check(r.ok && Tree(user / "80000003") == std::map<std::string, std::string>{{"a.sav", "slot 0 one"}} && r.message.find("Shared by All Accounts") != std::string::npos,
		  "this game's among several games' backups; it says that there are shared files too");
	r = import(backups / "0005000010AABB00/0", kCommon);
	Check(r.ok && Tree(user / "common") == std::map<std::string, std::string>{{"c.sav", "slot 0 common"}}, "the shared files");
	list = store.List(kGame);
	Check(list.size() == 4 && list.back().account == kCommon && list.back().files == 1, "and they are listed last");
	Check(import(backups / "0005000010AABC00/0", kThree).otherGame, "another game's backup is known by its folder");
	Put(backups / "0005000010AABB00/1/80000001/a.sav", "slot 1");
	r = import(backups / "0005000010AABB00", kThree);
	Check(!r.ok && r.message.find("more than one save") != std::string::npos, "two slots: it asks for one of them");
	Put(usb / "mlc/usr/save/00050000/10aabb00/user/80000004/x.sav", "four");
	Put(usb / "mlc/usr/save/00050000/10aabb00/user/80000005/x.sav", "five");
	Put(usb / "mlc/usr/save/00050000/10aabb00/meta/meta.xml", "x");
	r = import(usb / "mlc", kThree);
	Check(!r.ok && r.message.find("several accounts") != std::string::npos, "several accounts, none of them this one");
	Put(usb / "mlc/usr/save/00050000/10aabb00/user/80000003/x.sav", "three");
	Check(import(usb / "mlc", kThree).ok && Get(user / "80000003/x.sav") == "three", "this account's own among them");
	Check(import(usb / "mlc/usr/save/00050000/10aabb00/user/80000005", kThree).ok && Get(user / "80000003/x.sav") == "five", "an account's folder itself");

	// what is no save
	const auto whole = Tree(mlc);
	fs::create_directories(usb / "nothing/in/it");
	Check(!import(usb / "nothing", kThree).ok, "an empty folder");
	Put(usb / "game/code/a.rpx", "x");
	Put(usb / "game/content/a", "x");
	Put(usb / "game/meta/meta.xml", "x");
	Check(!import(usb / "game", kThree).ok, "a game");
	fs::create_directories(usb / "zips");
	fs::copy(exported, usb / "zips/a.zip");
	Check(!import(usb / "zips", kThree).ok, "a folder of ZIP files");
	Check(!import(usb / "not there", kThree).ok && Tree(mlc) == whole, "nothing of these changed anything");

	// before the game ever ran
	fs::rename(save, work / "away");
	metas = 0;
	Check(import(exported, kOne).ok && Tree(user / "80000001") == one && Get(save / "meta/meta.xml") == "meta.xml of the game" && metas == 2 && fs::is_directory(user / "common"),
		  "imported before the game ever ran, with what the lists need");
	fs::remove_all(save);
	Check(!import(usb / "Damaged.zip", kOne).ok && !fs::exists(save), "one that fails leaves no folder");
	fs::rename(work / "away", save);

	// delete
	r = store.Delete(kGame, kTwo);
	Check(r.ok && !fs::exists(user / "80000002") && Get(save / "meta/saveinfo.xml").find("80000002") == std::string::npos && Tree(user / "80000001") == one, "one account's save deleted, in saveinfo.xml too");
	store.Delete(kGame, kThree);
	Check(store.Delete(kGame, kCommon).ok && fs::exists(save), "the shared files deleted");
	Put(mlc / "usr/save/00050000/10aabc00/user/80000001/b.sav", "other");
	Check(store.Delete(kGame, kOne).ok && !fs::exists(save) && store.List(kOther).size() == 1, "the last one: the game's save folder goes, the other game's stays");
	Check(!store.Delete(kGame, kOne).ok, "one that is not there");

	std::printf("saves: %d checks, %d failed\n", s_checks, s_failed);
	return s_failed == 0 ? 0 : 1;
}
