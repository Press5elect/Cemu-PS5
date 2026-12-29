// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - where the save states are kept and the NFC tags' page, for cemu-guest-host, and their test.
#undef Always
#include "frontend/StateFolder.cpp"
#include "frontend/NfcTags.cpp"
#include "storage/StateMove.cpp"
#include "vfs/ps5_vfs.h"

#include "Common/FileStream.h"

#include <cstdlib>
#include <fstream>
#include <unistd.h>

bool nnNfp_writeCurrentAmiibo(); // nn_nfp.cpp

// (DataFolderServices.cpp is the console's)
namespace ps5::frontend
{
	ps5::ui::DataFolderNow GetDataFolder() { return {_pathToUtf8(ActiveSettings::GetUserDataPath()), "1 GB free", true, ""}; }
	std::vector<ps5::ui::DataPlace> DataPlaces() { return {{"Console Storage", GetDataFolder().path, "", true, ps5::ui::FolderPlace::Console}}; }
}

// --states-folder-test OTHER: OTHER is a folder on another drive than --work. CEMU_TEST_SHARE: a share's address
// (smb:// or nfs://), CEMU_TEST_TAG: the player's own figure, both optional.
int StatesFolderTest(const std::string& other)
{
	using namespace ps5::frontend;
	using Stage = ps5::ui::DataFolderStage;
	int failed = 0;
	const auto check = [&](bool ok, const std::string& what) {
		std::printf("states folder: %s   %s\n", ok ? "ok" : "FAILED", what.c_str());
		failed += !ok;
	};
	const auto wait = [] {
		for (;;)
		{
			const auto status = PollStateFolder();
			if (status.stage == Stage::Done || status.stage == Stage::Failed)
			{
				std::printf("states folder:      \"%s\"\n", status.message.c_str());
				return status.stage;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	};
	const auto text = [](const std::string& path) {
		const auto data = FileStream::LoadIntoMemory(_utf8ToPath(path));
		return data ? std::string(data->begin(), data->end()) : std::string("(not there)");
	};
	const auto put = [](const std::string& path, const std::string& what) {
		fs::create_directories(_utf8ToPath(path).parent_path());
		std::ofstream(path, std::ios::binary) << what;
	};
	const std::string data = GetDataFolder().path, withData = data + "/saveStates";
	const std::string pack(20'000'000, 'p');
	fs::remove_all(withData);
	fs::remove_all(other);
	SetSaveStateFolder("");
	put(withData + "/0005000010100000/slot1.state", "one");
	put(withData + "/0005000010100000/shared1.pack", pack);
	put(withData + "/0005000010200000/slot3.state", "three");
	std::string error;
	check(StateRoot() == withData && MissingStateFolder().empty(), "as it comes they are with Cemu's data");
	check(!ChooseStateFolder("", error) && !error.empty(), "the folder in use is not moved to");

	const auto both = [&](const std::string& root) {
		return text(root + "/0005000010100000/slot1.state") == "one" && text(root + "/0005000010100000/shared1.pack") == pack && text(root + "/0005000010200000/slot3.state") == "three";
	};
	const auto move = [&](const std::string& to, const std::string& name) {
		const std::string before = StateRoot();
		check(ChooseStateFolder(to, error) && wait() == Stage::Done, "moved to " + name);
		check(StateRoot() == (to.empty() ? withData : to + "/saveStates") && both(StateRoot()), "all of them are there");
		std::vector<SaveState::files::Entry> left;
		SaveState::files::List(_utf8ToPath(before), left);
		check(left.empty(), "and none of them where they were");
	};
	move(other, "another drive");
	check(StatePlaces().back().current && StatePlaces().back().path == other, "a folder of the player's own is among the places, in use");
	move(data + "/elsewhere", "another folder on one drive");
	move("", "Cemu's data again");
	if (const char* share = std::getenv("CEMU_TEST_SHARE"))
	{
		const std::string url = share;
		check((url.starts_with("nfs") ? ps5vfs_mount_nfs("test", share) : ps5vfs_mount_smb("test", share)) == 0, "the share is mounted");
		move("/smb/test/Cemu", "a network share");
		check(StatesSlow(), "a share is read on a thread");
		move("", "Cemu's data from the share");
	}

	put(other + "/saveStates/0005000010200000/slot1.state", "theirs");
	check(ChooseStateFolder(other, error) && wait() == Stage::Done && text(other + "/saveStates/0005000010200000/slot1.state") == "theirs" &&
			  text(withData + "/0005000010200000/slot3.state") == "three" && text(other + "/saveStates/0005000010100000/slot1.state") == "one",
		  "a game that has states there already: they are not touched, and its own stay where they were");
	fs::remove_all(other + "/saveStates/0005000010200000");
	ChooseStateFolder("", error);
	wait();
	check(both(withData), "and back");

	put(data + "/file", "x");
	check(ChooseStateFolder(data + "/file", error) && wait() == Stage::Failed && StateRoot() == withData && both(withData), "a folder that cannot be written to is not used");
	ChooseStateFolder(other, error);
	CancelStateFolder();
	const auto cancelled = wait();
	check(cancelled == Stage::Failed ? StateRoot() == withData && both(withData) && !fs::exists(other + "/saveStates/0005000010100000") : both(StateRoot()), "a cancelled move leaves them as they were");
	SetSaveStateFolder("/mnt/ext1/not-there");
	check(MissingStateFolder() == "/mnt/ext1/not-there" && StateRoot() == "/mnt/ext1/not-there/saveStates", "a drive that is gone is said, and nothing else is used for it");
	check(ChooseStateFolder("", error) && wait() == Stage::Done && MissingStateFolder().empty(), "another place can be chosen then");

	// the NFC tags' page
	const std::string tags = data + "/nfc";
	fs::remove_all(tags);
	std::string figure(540, '\0'); // what makes it a figure's to Cemu, and nothing else
	const auto at = [&](size_t offset, std::initializer_list<int> bytes) {
		for (const int byte : bytes)
			figure[offset++] = static_cast<char>(byte);
	};
	at(0x0A, {0x0F, 0xE0, 0xF1, 0x10, 0xFF, 0xEE});
	at(0x208, {0x01, 0x00, 0x0F, 0xBD, 0x00, 0x00, 0x00, 0x04, 0x5F});
	put(tags + "/Set/b.bin", figure + "tail");
	put(tags + "/Set/a.NFC", figure);
	put(tags + "/Set/keys.bin", std::string(160, 'k'));
	put(tags + "/Set/readme.txt", figure);
	put(tags + "/z.dat", std::string(540, 'x'));
	NfcTags page;
	std::vector<MenuRow> rows;
	const auto read = [&] {
		for (int i = 0; i < 2000; ++i)
		{
			rows.clear();
			page.Rows(rows);
			if (rows[0].kind != MenuRow::Kind::Info)
				break;
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	};
	read();
	check(rows.size() == 2 && std::string(rows[0].label) == "Set" && std::string(rows[1].label) == "z" && page.TakeFocus() == 0, "NFC: folders first, then the files without their ending");
	page.Choose(0);
	read();
	check(rows.size() == 2 && std::string(rows[0].label) == "a" && std::string(rows[1].label) == "b", "NFC: only files that can be a tag");
	page.Choose(1);
	check(page.TakeTouch() && !page.TakeTouch(), "NFC: Cross on a file holds it to the GamePad once");
	check(page.Touch().starts_with("The game is not asking"), "NFC: a game that takes no figures is said");
	check(page.Up(), "NFC: up again");
	read();
	check(page.TakeFocus() == 0 && rows.size() == 2 && !page.Up(), "NFC: to the folder it came from, and no further");
	check(SaveState::files::WriteStart(_utf8ToPath(tags + "/Set/b.bin"), std::vector<uint8>(540, 'w')) && text(tags + "/Set/b.bin") == std::string(540, 'w') + "tail", "NFC: a game's write keeps what is after the tag");
	if (const char* tag = std::getenv("CEMU_TEST_TAG"))
	{
		uint32 why = 0;
		const std::string copy = tags + "/figure.bin", before = text(tag); // the player's own is only read
		put(copy, before);
		check(nnNfp_touchNfcTagFromFile(copy, &why), "NFC: the player's figure is taken");
		check(nnNfp_writeCurrentAmiibo() && text(copy) != before && text(copy).size() == before.size(), "NFC: a game's write is in the file");
		check(nnNfp_touchNfcTagFromFile(copy, &why), "NFC: and the figure is taken again (log.txt has no \"invalid\")");
	}
	std::printf("states folder: %d failed\n", failed);
	std::fflush(stdout);
	_exit(failed != 0);
}
