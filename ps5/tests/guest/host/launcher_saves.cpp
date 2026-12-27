// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the Saves page's service for cemu-guest-host, and its test.
#undef Always
#include "frontend/SaveServices.cpp"

#include "Cafe/CafeSystem.h"
#include "Common/FileStream.h"
#include "frontend/GuestRun.h"
#include "saves/SaveWatch.h"

#include <unistd.h>

// --saves-test: the Saves page's service on Cemu itself, with the first game of --games that has an icon: an account's save
// copied, exported, deleted, and imported for a game without one, each time with the save list Cemu makes then.
int SavesTest()
{
	using Stage = ps5::ui::SaveWork::Stage;
	int failed = 0;
	const auto check = [&](bool ok, const char* what) {
		std::printf("saves service: %s   %s\n", ok ? "ok" : "FAILED", what);
		failed += !ok;
	};
	auto& saves = ps5::frontend::Saves();
	const auto end = [&] {
		for (;;)
		{
			const ps5::ui::SaveWork work = saves.PollWork();
			if (work.stage != Stage::Working)
			{
				std::printf("saves service:      \"%s\"\n", work.message.c_str());
				return work.stage;
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
	};
	// what the library's list gets: the saves Cemu finds from now on
	static std::mutex mutex;
	static std::vector<uint64> found;
	const auto listed = [](uint64 titleId) {
		for (int i = 0; i < 200; ++i)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
			std::lock_guard lock(mutex);
			if (std::ranges::count(found, titleId))
				return true;
		}
		return false;
	};
	CafeTitleList::JoinRefresh();
	uint64 game = 0;
	std::vector<uint8_t> icon, meta;
	for (const TitleId id : CafeTitleList::GetAllTitleIds())
		if (!game && (id >> 32) == 0x00050000 && ps5::frontend::GameMeta(id, "iconTex.tga", icon) && ps5::frontend::GameMeta(id, "meta.xml", meta))
			game = id;
	check(game != 0, "a game's own icon and description are read");
	const auto accounts = saves.Accounts();
	check(!accounts.empty() && std::ranges::count_if(accounts, [](const auto& a) { return a.active; }) == 1, "Cemu's accounts, one of them active");
	if (!game || accounts.empty())
		_exit(1);
	const uint32 one = accounts[0].persistentId, two = one + 1;
	const fs::path folder = ActiveSettings::GetMlcPath("usr/save/{:08x}/{:08x}", static_cast<uint32>(game >> 32), static_cast<uint32>(game));
	const fs::path source = ActiveSettings::GetUserDataPath("saves-test"), out = source / "out";
	fs::remove_all(folder);
	fs::remove_all(source);
	fs::create_directories(source / "in");
	fs::create_directories(out);
	std::ofstream(source / "in/game.sav", std::ios::binary) << "the save";
	const auto text = [](const fs::path& path) {
		const auto data = FileStream::LoadIntoMemory(path);
		return data ? std::string(data->begin(), data->end()) : std::string();
	};
	CafeSaveList::RegisterCallback([](CafeSaveListCallbackEvent* event, void*) {
		std::lock_guard lock(mutex);
		if (event->eventType == CafeSaveListCallbackEvent::TYPE::SAVE_DISCOVERED)
			found.push_back(event->saveInfo->GetTitleId());
		else if (event->eventType == CafeSaveListCallbackEvent::TYPE::SAVE_REMOVED)
			std::erase(found, event->saveInfo->GetTitleId());
	}, nullptr);
	saves.Import(game, one, _pathToUtf8(source / "in"), false);
	check(end() == Stage::Done && text(folder / fmt::format("user/{:08x}/game.sav", one)) == "the save", "imported for a game without a save");
	check(text(folder / "meta/meta.xml") == std::string(meta.begin(), meta.end()) && text(folder / "meta/iconTex.tga") == std::string(icon.begin(), icon.end()), "with the game's own icon and description");
	check(listed(game), "and Cemu's save list has it");
	saves.Copy(game, one, two);
	check(end() == Stage::Done && saves.List(game).size() == 2, "copied to another account");
	saves.Export(game, two, _pathToUtf8(out), "A Game - Player");
	check(end() == Stage::Done && std::distance(fs::directory_iterator(out), {}) == 1, "exported");
	saves.Delete(game, two);
	check(end() == Stage::Done && saves.List(game).size() == 1, "deleted");
	saves.Import(game, two, _pathToUtf8(fs::directory_iterator(out)->path()), false);
	check(end() == Stage::Done && text(folder / fmt::format("user/{:08x}/game.sav", two)) == "the save" && saves.List(game).at(0).changed.year > 2000, "and the exported file imported again");
	saves.Delete(game, one);
	end();
	saves.Delete(game, two);
	check(end() == Stage::Done && !fs::exists(folder), "both deleted: the save folder is gone");
	std::this_thread::sleep_for(std::chrono::milliseconds(200));
	std::lock_guard lock(mutex);
	check(!std::ranges::count(found, game), "and it is not in Cemu's save list any more");
	std::printf("saves service: %d failed\n", failed);
	std::fflush(stdout);
	_exit(failed ? 1 : 0);
}

// --save-close-test: cemu-save-test.rpx (ps5/tests/guest/save) ended while it saves, as the In-Game Menu does it: paused
// and ended only when the Gate lets it. Then the same ended at once, for what its open file still gets.
int SaveCloseTest(const std::string& program)
{
	int failed = 0;
	const auto check = [&](bool ok, const char* what) {
		std::printf("save and close: %s   %s\n", ok ? "ok" : "FAILED", what);
		failed += !ok;
	};
	const auto text = [](const fs::path& path) {
		const auto data = FileStream::LoadIntoMemory(path);
		return data ? std::string(data->begin(), data->end()) : std::string();
	};
	const auto filled = [](const std::string& s, size_t size) { return s.size() == size && std::ranges::count(s, 's') == static_cast<ptrdiff_t>(size); };
	for (const bool guarded : {true, false})
	{
		fs::path folder;
		std::optional<ps5::savewatch::Gate> gate;
		auto last = std::chrono::steady_clock::now();
		double waited = 0.0;
		bool asked = false;
		ps5::frontend::GuestRunOptions run;
		run.program = program;
		run.timeoutSeconds = 60;
		run.testProgram = true;
		run.afterPrepare = [&] {
			const uint64 id = CafeSystem::GetForegroundTitleId();
			const std::string mlc = _pathToUtf8(ActiveSettings::GetMlcPath());
			folder = _utf8ToPath(ps5::savewatch::HostPath("/vol/save/common/x", mlc, id)).parent_path();
			fs::remove_all(folder);
			gate.emplace(mlc, id, [](const std::string& line) { std::printf("save and close:      %s\n", line.c_str()); });
			return true;
		};
		run.poll = [&] {
			const auto now = std::chrono::steady_clock::now();
			const double seconds = std::chrono::duration<double>(now - last).count();
			last = now;
			gate->Look(seconds, true);
			// asked for in the middle of the first file
			std::error_code ec;
			asked = asked || (fs::exists(folder / "one.sav", ec) && fs::file_size(folder / "one.sav", ec) >= 4096);
			if (!asked)
				return false;
			waited += seconds;
			return !guarded || !gate->Saving();
		};
		const auto result = ps5::frontend::RunGuestProgram(run);
		std::printf("save and close:      %s: ended %.1f s after it was asked for\n", guarded ? "waiting for the save" : "at once", waited);
		check(asked && result.stopped, "ended by the frontend");
		const std::string one = text(folder / "one.sav"), two = text(folder / "two.sav");
		if (guarded)
		{
			check(filled(one, 16384) && filled(two, 16384), "both files of the save are whole");
			check(!fs::exists(folder / "two.tmp"), "the second under its own name");
			check(filled(text(folder / "open.sav"), 100), "and the file the game never closes has what was written");
		}
		else
			check(!one.empty() && one.size() < 16384 && two.empty(), "without it the save is cut (the test catches the fault)");
	}
	std::printf("save and close: %d failed\n", failed);
	std::fflush(stdout);
	_exit(failed ? 1 : 0);
}
