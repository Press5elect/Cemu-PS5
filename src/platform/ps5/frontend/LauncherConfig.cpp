// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher's settings in Cemu's settings.xml. See LauncherConfig.h.

#include "frontend/LauncherConfig.h"

#include "config/CemuConfig.h"
#include "config/XMLConfig.h"
#include "vulkan/ScreenLayout.h"

#include <atomic>
#include <cstring>
#include <string>
#include <vector>

extern std::atomic<uint32> g_ps5ScreenLayout; // LatteRenderTarget.cpp

namespace
{
	using ps5::ui::SettingId;

	// The devices of the Audio rows (ui/Settings.cpp kDeviceChoices) as Cemu keeps them: "" is Cemu's
	// "Disabled", then the PS5 audio API's device ids (src/audio/PS5AudioAPI.cpp).
	const wchar_t* const kDeviceIds[] = {L"", L"default", L"pad_speaker"};

	int DeviceChoice(const std::wstring& id, int fallback)
	{
		for (int i = 0; i < 3; ++i)
			if (id == kDeviceIds[i])
				return i;
		return fallback;
	}

	// CPU > Mode is Cemu's own cpu_mode (CemuConfig): the core reads it from there. Graphics > Upscale
	// filter is Cemu's own upscale_filter, read for every frame, and Async shader compile its own async_compile,
	// read by the renderer when it makes a pipeline.
	// (ActiveSettings::GetCPUMode's PS5: hunk). The Audio rows are Cemu's own audio settings: the next
	// title's audio is made from them (IAudioAPI::CreateDeviceFromConfig), and Cemu's writer keeps them.
	void ApplyToCemu(const ps5::ui::UiSettings& values)
	{
		auto& config = GetConfig();
		const int mode = ps5::ui::StoredValue(ps5::ui::Info(SettingId::CpuMode), values.Get(SettingId::CpuMode));
		config.cpu_mode = static_cast<CPUMode>(mode);
		config.upscale_filter = values.upscaleFilter;
		config.async_compile = values.asyncShaderCompile;
		config.gx2drawdone_sync = values.drawDoneSync;
		config.audio_delay = values.audioLatency;
		config.tv_device = kDeviceIds[values.tvDevice];
		config.tv_channels = static_cast<AudioChannels>(values.tvChannels);
		config.tv_volume = values.tvVolume;
		config.pad_device = kDeviceIds[values.padDevice];
		config.pad_volume = values.padVolume;
		config.input_device = values.microphone ? L"pad_microphone" : L""; // audio/PS5MicrophoneAPI.h; MICInit reads it
		config.play_boot_sound = values.introSound;
		ps5::frontend::ApplyScreenLayout(values);
	}

	// The Audio rows from what Cemu loaded (a device that is not the console's, from a settings.xml
	// copied from a PC, is the row's default).
	void ReadFromCemu(ps5::ui::UiSettings& values)
	{
		const auto& config = GetConfig();
		values.Set(SettingId::UpscaleFilter, config.upscale_filter);
		values.Set(SettingId::AsyncShaderCompile, config.async_compile.GetValue() ? 1 : 0);
		values.Set(SettingId::DrawDoneSync, config.gx2drawdone_sync.GetValue() ? 1 : 0);
		values.Set(SettingId::AudioLatency, config.audio_delay);
		values.Set(SettingId::TvDevice, DeviceChoice(config.tv_device, ps5::ui::Info(SettingId::TvDevice).defaultChoice));
		values.Set(SettingId::TvChannels, static_cast<int>(config.tv_channels));
		values.Set(SettingId::TvVolume, config.tv_volume);
		values.Set(SettingId::PadDevice, DeviceChoice(config.pad_device, ps5::ui::Info(SettingId::PadDevice).defaultChoice));
		values.Set(SettingId::PadVolume, config.pad_volume);
	}

	struct LauncherConfigData
	{
		ps5::ui::UiSettings values;
		// Lists and lines of the launcher's own, in its <Launcher> element: the Graphic Pack Folders
		// (<GraphicPackFolders><Entry>path</Entry>..., as Cemu keeps its GamePaths) and the In-Game
		// Menu's layout (<QuickMenu>: its entries' names in their order, "" for the menu as it comes).
		std::vector<std::string> packFolders;
		std::string quickMenu;
		std::string saveStateFolder, nfcTagFolder; // "" for the folders in Cemu's data
		std::string homeOrder; // <HomeOrder>: ui/HomeOrder.h
		ps5::frontend::PhonePadConfig phonePad;
		bool accountAsked = false;
		std::string seenVersion;

		void Load(XMLConfigParser& parser)
		{
			int count = 0;
			const ps5::ui::SettingInfo* all = ps5::ui::Settings(count);
			for (int i = 0; i < count; ++i)
			{
				if (all[i].cemuConfig)
					continue; // read from Cemu's own (ReadFromCemu)
				const int fallback = ps5::ui::StoredValue(all[i], all[i].defaultChoice);
				// section "": a key of Cemu's own, directly under <content> (cpu_mode)
				const int stored = all[i].section[0] ? parser.get(all[i].section).get<sint32>(all[i].key, fallback)
													 : parser.get<sint32>(all[i].key, fallback);
				values.Set(all[i].id, ps5::ui::ChoiceOfStored(all[i], stored));
			}
			ReadFromCemu(values);
			ApplyToCemu(values);
			auto launcher = parser.get("Launcher");
			// A file last saved by a test build with the header_logo setting (every save writes the file anew):
			// those kept each of Cemu's default-on packs as turned off, whether the user had or not.
			if (launcher.get("header_logo").valid())
				std::erase_if(GetConfig().graphic_pack_entries, [](const auto& entry) { return entry.second.contains("_disabled"); });
			packFolders.clear();
			auto folders = launcher.get("GraphicPackFolders");
			for (auto entry = folders.get("Entry"); entry.valid(); entry = folders.get("Entry", entry))
			{
				const std::string path = entry.value("");
				if (!path.empty())
					packFolders.push_back(path);
			}
			quickMenu = launcher.get("QuickMenu", "");
			homeOrder = launcher.get("HomeOrder", "");
			saveStateFolder = launcher.get("SaveStateFolder", "");
			nfcTagFolder = launcher.get("NfcTagFolder", "");
			phonePad.on = launcher.get<sint32>("PhoneGamePad", 0) == 1;
			phonePad.key = launcher.get("PhoneGamePadKey", "");
			accountAsked = launcher.get<sint32>("AccountAsked", 0) == 1;
			seenVersion = launcher.get("SeenVersion", "");
		}

		void Save(XMLConfigParser& parser)
		{
			// One element a section: Cemu's writer makes a new element at each set().
			int count = 0;
			const ps5::ui::SettingInfo* all = ps5::ui::Settings(count);
			for (int i = 0; i < count; ++i)
			{
				if (all[i].cemuConfig)
					continue; // Cemu's writer keeps it (CemuConfig::Save)
				if (!all[i].section[0])
				{
					parser.set<sint32>(all[i].key, ps5::ui::StoredValue(all[i], values.Get(all[i].id)));
					continue;
				}
				bool first = true;
				for (int j = 0; j < i; ++j)
					if (!all[j].cemuConfig && std::strcmp(all[j].section, all[i].section) == 0)
						first = false;
				if (!first)
					continue;
				auto section = parser.set(all[i].section);
				for (int j = i; j < count; ++j)
					if (!all[j].cemuConfig && std::strcmp(all[j].section, all[i].section) == 0)
						section.set<sint32>(all[j].key, ps5::ui::StoredValue(all[j], values.Get(all[j].id)));
				if (std::strcmp(all[i].section, "Launcher") == 0)
				{
					auto folders = section.set("GraphicPackFolders");
					for (const std::string& path : packFolders)
						folders.set("Entry", path.c_str());
					section.set("QuickMenu", quickMenu.c_str());
					section.set("HomeOrder", homeOrder.c_str());
					section.set("SaveStateFolder", saveStateFolder.c_str());
					section.set("NfcTagFolder", nfcTagFolder.c_str());
					section.set<sint32>("PhoneGamePad", phonePad.on ? 1 : 0);
					section.set("PhoneGamePadKey", phonePad.key.c_str());
					section.set<sint32>("AccountAsked", accountAsked ? 1 : 0);
					section.set("SeenVersion", seenVersion.c_str());
				}
			}
		}
	};

	PS5GlobalValues s_global;

	// What CemuConfig::Save keeps while a game has its own values (under the config's lock)
	void KeepGlobal(const ps5::ui::UiSettings& values)
	{
		s_global.asyncCompile = values.asyncShaderCompile;
		s_global.drawDoneSync = values.drawDoneSync;
		s_global.upscaleFilter = values.upscaleFilter;
		s_global.audioDelay = values.audioLatency;
		s_global.tvChannels = static_cast<AudioChannels>(values.tvChannels);
		s_global.tvVolume = values.tvVolume;
		s_global.padVolume = values.padVolume;
		s_global.tvDevice = kDeviceIds[values.tvDevice];
		s_global.padDevice = kDeviceIds[values.padDevice];
	}

	XMLChildConfig<LauncherConfigData, &LauncherConfigData::Load, &LauncherConfigData::Save> s_config(&GetConfigHandle);
}

namespace ps5::frontend
{
	const ps5::ui::UiSettings& LauncherSettings()
	{
		return s_config.Data().values;
	}

	void ApplyScreenLayout(const ps5::ui::UiSettings& values)
	{
		ps5::screens::Settings s;
		s.layout = static_cast<ps5::screens::Layout>(values.screenLayout);
		s.corner = static_cast<ps5::screens::Corner>(values.secondScreenPosition);
		s.percent = ps5::ui::StoredValue(ps5::ui::Info(SettingId::SecondScreenSize), values.secondScreenSize);
		g_ps5ScreenLayout.store(s.Pack(), std::memory_order_relaxed);
	}

	void BeginGameValues(const ps5::ui::UiSettings& values)
	{
		auto lock = s_config.Lock();
		KeepGlobal(s_config.Data().values);
		g_ps5GlobalValues = &s_global;
		ApplyToCemu(values);
	}

	void EndGameValues()
	{
		auto lock = s_config.Lock();
		ApplyToCemu(s_config.Data().values);
		g_ps5GlobalValues = nullptr;
	}

	bool ApplyRunningValue(const ps5::ui::UiSettings& values, SettingId id)
	{
		auto& config = GetConfig();
		auto lock = s_config.Lock();
		auto device = [](std::wstring& now, const wchar_t* wanted) {
			const bool other = now != wanted;
			now = wanted;
			return other;
		};
		switch (id)
		{
		case SettingId::AsyncShaderCompile: config.async_compile = values.asyncShaderCompile; return false; // read for every new pipeline
		case SettingId::DrawDoneSync: config.gx2drawdone_sync = values.drawDoneSync; return false;			// read at every GX2DrawDone
		case SettingId::AudioLatency: config.audio_delay = values.audioLatency; return false;				// read for every block of sound
		case SettingId::TvDevice: return device(config.tv_device, kDeviceIds[values.tvDevice]);
		case SettingId::PadDevice: return device(config.pad_device, kDeviceIds[values.padDevice]);
		default: return false;
		}
	}

	void SetGlobalValue(ps5::ui::SettingId id, int choice)
	{
		auto lock = s_config.Lock();
		s_config.Data().values.Set(id, choice);
		KeepGlobal(s_config.Data().values);
		if (!g_ps5GlobalValues)
			ApplyToCemu(s_config.Data().values);
	}

	std::vector<std::string> GraphicPackFolders()
	{
		auto lock = s_config.Lock();
		return s_config.Data().packFolders;
	}

	bool SetGraphicPackFolders(const std::vector<std::string>& folders)
	{
		{
			auto lock = s_config.Lock();
			if (s_config.Data().packFolders == folders)
				return true;
			s_config.Data().packFolders = folders;
		}
		return s_config.Save();
	}

	static std::string Folder(std::string LauncherConfigData::* which)
	{
		auto lock = s_config.Lock();
		return s_config.Data().*which;
	}

	static bool SetFolder(std::string LauncherConfigData::* which, const std::string& folder)
	{
		{
			auto lock = s_config.Lock();
			if (s_config.Data().*which == folder)
				return true;
			s_config.Data().*which = folder;
		}
		return s_config.Save();
	}

	std::string SaveStateFolder() { return Folder(&LauncherConfigData::saveStateFolder); }
	bool SetSaveStateFolder(const std::string& folder) { return SetFolder(&LauncherConfigData::saveStateFolder, folder); }
	std::string NfcTagFolder() { return Folder(&LauncherConfigData::nfcTagFolder); }
	bool SetNfcTagFolder(const std::string& folder) { return SetFolder(&LauncherConfigData::nfcTagFolder, folder); }

	std::string QuickMenuLayout()
	{
		auto lock = s_config.Lock();
		return s_config.Data().quickMenu;
	}

	bool SetQuickMenuLayout(const std::string& line)
	{
		{
			auto lock = s_config.Lock();
			if (s_config.Data().quickMenu == line)
				return true;
			s_config.Data().quickMenu = line;
		}
		return s_config.Save();
	}

	ps5::ui::IHomeOrder& HomeOrderStore()
	{
		class Store final : public ps5::ui::IHomeOrder
		{
			std::vector<uint64_t> Load() override
			{
				auto lock = s_config.Lock();
				return ps5::ui::HomeOrderFrom(s_config.Data().homeOrder);
			}
			bool Save(const std::vector<uint64_t>& arranged) override
			{
				{
					auto lock = s_config.Lock();
					s_config.Data().homeOrder = ps5::ui::HomeOrderText(arranged);
				}
				return s_config.Save();
			}
		};
		static Store store;
		return store;
	}

	bool AccountAsked()
	{
		auto lock = s_config.Lock();
		return s_config.Data().accountAsked;
	}

	bool SetAccountAsked()
	{
		{
			auto lock = s_config.Lock();
			if (s_config.Data().accountAsked)
				return true;
			s_config.Data().accountAsked = true;
		}
		return s_config.Save();
	}

	std::string SeenVersion()
	{
		auto lock = s_config.Lock();
		return s_config.Data().seenVersion;
	}

	bool SetSeenVersion(const std::string& version)
	{
		{
			auto lock = s_config.Lock();
			if (s_config.Data().seenVersion == version)
				return true;
			s_config.Data().seenVersion = version;
		}
		return s_config.Save();
	}

	PhonePadConfig PhonePadSetting()
	{
		auto lock = s_config.Lock();
		return s_config.Data().phonePad;
	}

	bool SetPhonePadSetting(const PhonePadConfig& setting)
	{
		{
			auto lock = s_config.Lock();
			if (s_config.Data().phonePad == setting)
				return true;
			s_config.Data().phonePad = setting;
		}
		return s_config.Save();
	}

	bool LauncherConfigStore::Load(ps5::ui::UiSettings& out)
	{
		out = s_config.Data().values;
		return true;
	}

	bool LauncherConfigStore::Save(const ps5::ui::UiSettings& settings)
	{
		{
			auto lock = s_config.Lock();
			if (s_config.Data().values == settings)
				return true;
			s_config.Data().values = settings;
			ApplyToCemu(settings);
		}
		++m_writes;
		return s_config.Save();
	}
}
