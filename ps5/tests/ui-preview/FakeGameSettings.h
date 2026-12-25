// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a stand-in for a game's own settings (ui/GameSettings.h) in the UI preview: the values of
// Settings through the real GameOwnSettings, and three of the rows Cemu's profile has.
#pragma once

#include "ui/GameSettings.h"

#include <string>
#include <vector>

namespace ps5::preview
{
	class FakeGameSettings final : public ps5::ui::IGameSettings
	{
	public:
		using Row = ps5::ui::GameSettingRow;
		using Id = ps5::ui::SettingId;

		void Open(uint64_t id) override { titleId = id; }
		void Rows(std::vector<Row>& rows) override
		{
			auto heading = [&](const char* label) { rows.push_back({.kind = Row::Kind::Heading, .label = label}); };
			heading("General");
			rows.push_back({.kind = Row::Kind::Toggle, .key = 100, .label = "Load shared libraries", .value = "Enabled",
							.help = "EXPERT OPTION. This option will load libraries from the cafeLibs directory"});
			rows.push_back({.kind = Row::Kind::Toggle, .key = 101, .label = "Launch with gamepad view", .value = "Disabled",
							.help = "Games will be launched with gamepad view toggled as default."});
			rows.push_back({.kind = Row::Kind::Toggle, .from = own.useUpdate < 0 ? Row::From::Default : Row::From::Own, .key = 107, .label = "Use Update",
							.value = own.useUpdate == 0 ? "Disabled" : "Enabled",
							.help = "When disabled, the game starts without its installed update. The update stays installed."});
			heading("CPU");
			rows.push_back({.kind = Row::Kind::Choice, .from = mode < 0 ? Row::From::Global : Row::From::Own, .key = 102, .label = "Mode",
							.value = kModes[mode < 0 ? 3 : mode], .help = "Set the CPU emulation mode"});
			rows.push_back({.kind = Row::Kind::Choice, .key = 103, .label = "Thread quantum", .value = "45000 cycles",
							.help = "EXPERT OPTION. Set the maximum thread slice runtime (in virtual cycles)"});
			heading("Graphic");
			ps5::ui::AddGameRows(rows, {Id::ScreenLayout, Id::SecondScreenPosition, Id::SecondScreenSize, Id::UpscaleFilter, Id::AsyncShaderCompile, Id::DrawDoneSync}, own, global);
			rows.push_back({.kind = Row::Kind::Toggle, .key = 104, .label = "Shader multiplication accuracy", .value = "true",
							.help = "EXPERT OPTION. Controls the accuracy of floating point multiplication in shaders. Recommended: true"});
			heading("Audio");
			ps5::ui::AddGameRows(rows, {Id::AudioLatency, Id::TvDevice, Id::TvChannels, Id::TvVolume, Id::PadDevice, Id::PadVolume}, own, global);
			heading("Controls");
			rows.push_back({.kind = Row::Kind::Toggle, .from = own.ownControllers ? Row::From::Own : Row::From::Default, .key = 105, .label = "Own Controllers",
							.value = own.ownControllers ? "Enabled" : "Disabled",
							.help = "When enabled, this game uses controller settings of its own instead of those in Settings. They start as a copy of them."});
			if (!running && own.ownControllers)
				rows.push_back({.kind = Row::Kind::Open, .key = 106, .label = "Input settings", .value = "This game's",
								.help = "Changes this game's own controllers: which one each player has, its buttons, rumble and motion."});
		}
		void Change(int key, int dir) override
		{
			++changes;
			if (key == 102)
				mode = ((mode < 0 ? 3 : mode) + (dir < 0 ? 3 : 1)) % 4;
			else if (key == 105)
				own.ownControllers = !own.ownControllers;
			else if (key == 107)
				own.useUpdate = own.useUpdate == 0;
			else if (key < 100)
				own.Set(static_cast<Id>(key), ps5::ui::NextChoice(static_cast<Id>(key), own.Over(global).Get(static_cast<Id>(key)), dir));
		}
		void PutBack(int key) override
		{
			if (key == 102)
				mode = -1;
			else if (key == 105)
				own.ownControllers = false;
			else if (key == 107)
				own.useUpdate = -1;
			else if (key < 100)
				own.Clear(static_cast<Id>(key));
		}
		bool HasGlobal(int key) override { return key <= 102 || key == 105; }
		bool AnyOwn() override { return mode >= 0 || own.Any(); }
		void ResetAll() override
		{
			mode = -1;
			own.ClearAll();
		}
		bool Save() override
		{
			++saves;
			return true;
		}
		void EditControllers(bool on) override { editing = on; }

		ps5::ui::GameOwnSettings own;
		ps5::ui::UiSettings global;
		uint64_t titleId = 0;
		int mode = -1, changes = 0, saves = 0;
		bool running = false, editing = false;

	private:
		static constexpr const char* kModes[] = {"Single-core interpreter", "Single-core recompiler", "Multi-core recompiler", "Auto (recommended)"};
	};
}
