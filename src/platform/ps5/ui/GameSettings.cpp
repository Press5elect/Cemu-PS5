// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the values a game keeps for itself, and its rows. See GameSettings.h.
#include "ui/GameSettings.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>

namespace ps5::ui
{
	namespace
	{
		constexpr const char* kGeneralSection = "General";
		constexpr const char* kUseUpdate = "UseUpdate";
		constexpr const char* kInputSection = "Input";
		constexpr const char* kOwnControllers = "OwnControllers";

		std::string Trim(const std::string& text)
		{
			const size_t from = text.find_first_not_of(" \t\r");
			return from == std::string::npos ? std::string() : text.substr(from, text.find_last_not_of(" \t\r") - from + 1);
		}

		std::string Flat(std::string text)
		{
			for (char& c : text)
				if (c == '\n')
					c = ' ';
			return text;
		}
	}

	const std::vector<SettingId>& GameOwnSettings::Allowed()
	{
		static const std::vector<SettingId> ids = {SettingId::ScreenLayout, SettingId::SecondScreenPosition, SettingId::SecondScreenSize, SettingId::UpscaleFilter, SettingId::AsyncShaderCompile, SettingId::DrawDoneSync, SettingId::AudioLatency, SettingId::TvDevice, SettingId::TvChannels,
												   SettingId::TvVolume,			  SettingId::PadDevice,	   SettingId::PadVolume};
		return ids;
	}

	bool GameOwnSettings::IsAllowed(SettingId id)
	{
		const auto& ids = Allowed();
		return std::find(ids.begin(), ids.end(), id) != ids.end();
	}

	void GameOwnSettings::Set(SettingId id, int choice)
	{
		if (IsAllowed(id) && choice >= 0 && choice < Info(id).choiceCount)
			m_choice[static_cast<int>(id)] = choice;
	}

	void GameOwnSettings::ClearAll()
	{
		m_choice = {};
		ownControllers = false;
		useUpdate = -1;
	}

	bool GameOwnSettings::Any() const
	{
		return !Text().empty();
	}

	UiSettings GameOwnSettings::Over(const UiSettings& global) const
	{
		UiSettings values = global;
		for (const SettingId id : Allowed())
			if (Has(id))
				values.Set(id, Get(id));
		return values;
	}

	void GameOwnSettings::Parse(const std::string& text)
	{
		ClearAll();
		std::string section;
		for (size_t at = 0; at < text.size();)
		{
			const size_t end = std::min(text.find('\n', at), text.size());
			const std::string line = Trim(text.substr(at, end - at));
			at = end + 1;
			if (line.empty() || line[0] == '#' || line[0] == ';')
				continue;
			if (line.front() == '[' && line.back() == ']')
			{
				section = line.substr(1, line.size() - 2);
				continue;
			}
			const size_t equals = line.find('=');
			if (equals == std::string::npos)
				continue;
			const std::string key = Trim(line.substr(0, equals)), value = Trim(line.substr(equals + 1));
			char* rest = nullptr;
			const long number = std::strtol(value.c_str(), &rest, 10);
			if (value.empty() || *rest || number < 0 || number > 100000)
				continue; // not a value of ours: the row follows Settings
			if (section == kInputSection && key == kOwnControllers)
				ownControllers = number != 0;
			if (section == kGeneralSection && key == kUseUpdate)
				useUpdate = number != 0;
			for (const SettingId id : Allowed())
			{
				const SettingInfo& info = Info(id);
				if (section != info.section || key != info.key)
					continue;
				for (int choice = 0; choice < info.choiceCount; ++choice)
					if (StoredValue(info, choice) == number)
						Set(id, choice);
			}
		}
	}

	std::string GameOwnSettings::Text() const
	{
		std::string text;
		const char* section = "";
		for (const SettingId id : Allowed())
		{
			if (!Has(id))
				continue;
			const SettingInfo& info = Info(id);
			if (std::strcmp(section, info.section) != 0)
				text += std::string(text.empty() ? "" : "\n") + "[" + info.section + "]\n";
			section = info.section;
			text += std::string(info.key) + " = " + std::to_string(StoredValue(info, Get(id))) + "\n";
		}
		if (ownControllers)
			text += std::string(text.empty() ? "" : "\n") + "[" + kInputSection + "]\n" + kOwnControllers + " = 1\n";
		if (useUpdate >= 0)
			text += std::string(text.empty() ? "" : "\n") + "[" + kGeneralSection + "]\n" + kUseUpdate + " = " + std::to_string(useUpdate) + "\n";
		return text;
	}

	void GameOwnSettings::Load(const std::string& path)
	{
		std::ifstream file(path, std::ios::binary);
		Parse(std::string(std::istreambuf_iterator<char>(file), {}));
	}

	bool GameOwnSettings::Save(const std::string& path) const
	{
		namespace fs = std::filesystem;
		std::error_code ec;
		const std::string text = Text();
		if (text.empty())
		{
			fs::remove(path, ec);
			return !ec;
		}
		fs::create_directories(fs::path(path).parent_path(), ec);
		// a new file in the old one's place, so a cut-off write leaves the old one
		const std::string fresh = path + ".new";
		{
			std::ofstream file(fresh, std::ios::binary | std::ios::trunc);
			file << text;
			file.close();
			if (!file)
			{
				fs::remove(fresh, ec);
				return false;
			}
		}
		fs::rename(fresh, path, ec);
		return !ec;
	}

	bool UpdateWorks(uint64_t titleId)
	{
		switch (titleId)
		{
		// ZombiU: with its update (v32) a black screen after the first logo, also in Cemu on the PC
		// (Cemu's compatibility wiki; its issue 1823); it plays through without it
		case 0x0005000010112300: // JP
		case 0x000500001010DD00: // US
		case 0x000500001010EF00: // EU
			return false;
		default: return true;
		}
	}

	std::string GameRowValue(const GameSettingRow& row)
	{
		if (row.kind == GameSettingRow::Kind::Open || row.from == GameSettingRow::From::Own)
			return row.value;
		std::string value = row.value;
		if (const size_t at = value.find(" (recommended)"); at != std::string::npos)
			value.erase(at);
		return std::string(row.from == GameSettingRow::From::Global ? "Use Global Setting" : "Default") + " (" + value + ")";
	}

	const char* GameRowPutBack(const GameSettingRow&, bool hasGlobal)
	{
		return hasGlobal ? "Use Global Setting" : "Use Default";
	}

	GameSettingRow GameRowOf(SettingId id, const GameOwnSettings& own, const UiSettings& global)
	{
		const SettingInfo& info = Info(id);
		GameSettingRow row;
		row.kind = info.choiceCount == 2 ? GameSettingRow::Kind::Toggle : GameSettingRow::Kind::Choice;
		row.from = own.Has(id) ? GameSettingRow::From::Own : GameSettingRow::From::Global;
		row.key = static_cast<int>(id);
		row.label = info.group ? std::string(info.group) + ": " + info.label : info.label;
		row.value = ValueName(own.Over(global), id);
		row.help = Flat(info.description);
		return row;
	}

	void AddGameRows(std::vector<GameSettingRow>& rows, std::initializer_list<SettingId> ids, const GameOwnSettings& own, const UiSettings& global)
	{
		const UiSettings values = own.Over(global);
		for (const SettingId id : ids)
			if (SettingApplies(values, id) || own.Has(id))
				rows.push_back(GameRowOf(id, own, global));
	}

	int NextChoice(SettingId id, int now, int dir)
	{
		const int step = dir < 0 ? -1 : 1, count = Info(id).choiceCount;
		if (id == SettingId::TvVolume || id == SettingId::PadVolume)
			return std::clamp(now + step * 5, 0, count - 1);
		return (now + step + count) % count;
	}
}
