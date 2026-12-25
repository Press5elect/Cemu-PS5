// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a game's own settings (src/platform/ps5/ui/GameSettings.cpp) on the PC: the file, what follows
// Settings, and the values a game starts with.
//
//   game_settings_test WORK_FOLDER
#include "ui/GameSettings.h"

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>

namespace fs = std::filesystem;
using ps5::ui::GameOwnSettings;
using ps5::ui::UsesUpdate;
using ps5::ui::SettingId;
using ps5::ui::UiSettings;

namespace
{
	int g_failed = 0;
	void Check(bool ok, const char* what)
	{
		std::printf("game settings: %s: %s\n", what, ok ? "ok" : "FAILED");
		if (!ok)
			g_failed = 1;
	}
	std::string Read(const std::string& path)
	{
		std::ifstream file(path, std::ios::binary);
		return {std::istreambuf_iterator<char>(file), {}};
	}
}

int main(int argc, char** argv)
{
	const std::string work = std::string(argc > 1 ? argv[1] : ".") + "/game-settings";
	fs::remove_all(work);
	const std::string path = work + "/gameSettings/1.ini";

	UiSettings global;
	global.tvVolume = 80;
	GameOwnSettings own;
	own.Load(path);
	Check(!own.Any() && own.Over(global) == global, "no file: everything follows Settings");
	Check(own.Save(path) && !fs::exists(path), "nothing of its own: no file is made");

	own.Set(SettingId::TvVolume, 0);
	own.Set(SettingId::AsyncShaderCompile, 0);
	own.ownControllers = true;
	Check(own.Save(path) && !fs::exists(path + ".new"), "saved");
	Check(Read(path) == "[Graphic]\nAsyncCompile = 0\n\n[Audio]\nTVVolume = 0\n\n[Input]\nOwnControllers = 1\n", "the file has only the game's own, under settings.xml's names");
	GameOwnSettings again;
	again.Load(path);
	Check(again == own && again.ownControllers, "read back the same");
	UiSettings values = again.Over(global);
	Check(values.tvVolume == 0 && !values.asyncShaderCompile && values.tvChannels == global.tvChannels, "a value of 0 is the game's own too");
	global.tvVolume = 30;
	global.tvChannels = 2;
	values = again.Over(global);
	Check(values.tvVolume == 0 && values.tvChannels == 2, "Settings changed later: only what is not set follows");
	Check(global.tvVolume == 30 && global.asyncShaderCompile, "Settings itself is not changed");

	own.Set(SettingId::Theme, 1);
	own.Set(SettingId::RefreshRate, 1);
	own.Set(SettingId::TvVolume, 101);
	Check(!own.Has(SettingId::Theme) && !own.Has(SettingId::RefreshRate) && own.Get(SettingId::TvVolume) == 0, "a row a game cannot have, or a value out of range, is ignored");

	again.Parse("# hand-made\r\n[Audio]\r\n TVVolume = 45 \r\nTVChannels = 9\nPadVolume = loud\nPadDevice\ndelay = -3\n[Graphic]\nTVVolume = 3\nUnknown = 1\n[Audio]\ndelay = 4");
	Check(again.Get(SettingId::TvVolume) == 45 && again.Get(SettingId::AudioLatency) == 4 && !again.Has(SettingId::TvChannels) && !again.Has(SettingId::PadVolume) &&
			  !again.Has(SettingId::PadDevice) && !again.ownControllers,
		  "a damaged file: what can be read is used, the rest follows Settings");

	{
		constexpr uint64_t broken = 0x000500001010DD00, other = 0x0005000010101D00;
		GameOwnSettings update;
		Check(!UsesUpdate(update, broken) && UsesUpdate(update, other) && !update.Any(), "a game whose update stops it starts without it; any other with it");
		update.useUpdate = 1;
		Check(UsesUpdate(update, broken) && update.Text() == "[General]\nUseUpdate = 1\n", "the game's own choice wins");
		GameOwnSettings read;
		read.Parse("[General]\nUseUpdate = 0\n");
		Check(read.useUpdate == 0 && !UsesUpdate(read, other), "and is read back");
		read.ClearAll();
		Check(read.useUpdate == -1 && !read.Any(), "and put back with the rest");
	}
	own.Clear(SettingId::TvVolume);
	Check(!own.Has(SettingId::TvVolume) && own.Any(), "one put back, the others kept");
	own.ClearAll();
	Check(!own.Any() && own.Save(path) && !fs::exists(path), "all put back: the file goes");
	Check(own.Save(path), "and saving again without one is no error");

	std::ofstream(work + "/file") << "x";
	own.Set(SettingId::TvVolume, 10);
	Check(!own.Save(work + "/file/1.ini"), "a folder that cannot be made is said");

	Check(ps5::ui::NextChoice(SettingId::TvVolume, 98, 1) == 100 && ps5::ui::NextChoice(SettingId::TvVolume, 3, -1) == 0 &&
			  ps5::ui::NextChoice(SettingId::TvChannels, 2, 1) == 0 && ps5::ui::NextChoice(SettingId::AsyncShaderCompile, 1, 0) == 0,
		  "the volume stops at its ends, a list goes around");
	const auto row = ps5::ui::GameRowOf(SettingId::TvChannels, own, global);
	Check(row.label == "TV: Channels", "the row names its group");
	Check(ps5::ui::GameRowValue(row) == "Use Global Setting (Surround)", "a row that follows says so, with the value it follows");
	Check(ps5::ui::GameRowValue(ps5::ui::GameRowOf(SettingId::TvVolume, own, global)) == "10%", "the game's own value stands alone");
	return g_failed;
}
