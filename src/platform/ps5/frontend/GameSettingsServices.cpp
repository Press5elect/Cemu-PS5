// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a game's own settings on the console. See GameSettingsServices.h.
//
// Cemu's profile rows (the words and choices of its game profile window, GameProfileWindow.cpp at the pin)
// are the game's own when they differ from the profile Cemu ships for it (gameProfiles/default); without
// any such difference there is no gameProfiles/<title id>.ini, so a newer shipped profile is used.

#include "frontend/GameSettingsServices.h"

#include "diag/bootlog.h"
#include "frontend/GameSettingsFile.h"
#include "frontend/InputSetup.h"
#include "frontend/LauncherConfig.h"

#include "Cafe/GameProfile/GameProfile.h"
#include "Cafe/HW/Espresso/PPCState.h"
#include "Cafe/OS/libs/snd_core/ax.h"
#include "Cafe/TitleList/TitleList.h"
#include "audio/IAudioAPI.h"
#include "config/ActiveSettings.h"
#include "config/CemuConfig.h"

#include <algorithm>
#include <mutex>
#include <shared_mutex>

// The PS5 friend of Cemu's GameProfile (GameProfile.h): the fields Cemu's game profile window edits.
class GameProfilePS5
{
public:
	static std::optional<bool>& LoadSharedLibraries(GameProfile& p) { return p.m_loadSharedLibraries; }
	static bool& StartWithPadView(GameProfile& p) { return p.m_startWithPadView; }
	static std::optional<CPUMode>& Mode(GameProfile& p) { return p.m_cpuMode; }
	static uint32& ThreadQuantum(GameProfile& p) { return p.m_threadQuantum; }
	static AccurateShaderMulOption& ShaderMul(GameProfile& p) { return p.m_accurateShaderMul; }
	// The rest of what the file keeps (a profile brought from a PC may have more than these pages show)
	static bool SameRest(const GameProfile& a, const GameProfile& b)
	{
		return a.m_controllerProfile == b.m_controllerProfile && a.m_graphics_api == b.m_graphics_api &&
			   a.m_precompiledShaders.value_or(PrecompiledShaderOption::Auto) == b.m_precompiledShaders.value_or(PrecompiledShaderOption::Auto);
	}
};

namespace ps5::frontend
{
	namespace
	{
		using ps5::ui::GameSettingRow;
		using ps5::ui::SettingId;
		using Kind = GameSettingRow::Kind;
		using From = GameSettingRow::From;
		using Fields = GameProfilePS5;

		// The rows that are not a value of Settings; those have their SettingId.
		enum Key : int
		{
			kLoadLibs = 100,
			kPadView,
			kCpuMode,
			kQuantum,
			kShaderMul,
			kOwnControllers,
			kInputSettings,
			kUseUpdate,
		};

		constexpr CPUMode kCpuModeValues[] = {CPUMode::SinglecoreInterpreter, CPUMode::SinglecoreRecompiler, CPUMode::MulticoreRecompiler, CPUMode::Auto};
		constexpr uint32 kQuantums[] = {20000, 45000, 60000, 80000, 100000};

		std::string OnOff(bool on) { return on ? "Enabled" : "Disabled"; }

		int CpuModeChoice(CPUMode mode)
		{
			for (int i = 0; i < 4; ++i)
				if (kCpuModeValues[i] == mode)
					return i;
			return 3;
		}

		bool OfScreenLayout(int key)
		{
			return key == static_cast<int>(SettingId::ScreenLayout) || key == static_cast<int>(SettingId::SecondScreenPosition) ||
				   key == static_cast<int>(SettingId::SecondScreenSize);
		}

		void SetPlayingVolume(bool pad, int percent)
		{
			// as Cemu's GeneralSettings2::OnVolumeChanged
			std::shared_lock lock(g_audioMutex);
			if (pad)
			{
				if (g_padAudio)
					g_padAudio->SetVolume(percent);
				g_padVolume = percent;
			}
			else if (g_tvAudio)
				g_tvAudio->SetVolume(percent);
		}
	}

	GameSettingsServices::GameSettingsServices() = default;
	GameSettingsServices::~GameSettingsServices() = default;

	void GameSettingsServices::Open(uint64_t titleId)
	{
		m_titleId = titleId;
		m_changed = false;
		m_own.Load(GameSettingsPath(titleId));
		m_profile = std::make_unique<GameProfile>();
		m_profile->Load(titleId);
		m_shipped = std::make_unique<GameProfile>();
		m_shipped->Load(titleId, true);
		m_hasUpdate = CafeTitleList::GetGameInfo(titleId).HasUpdate();
		m_started = Signature();
	}

	bool GameSettingsServices::AtOnce(int key)
	{
		// Measured with every setting changed in a running title (ps5/tests/guest/run-settings-live.py). The rest is
		// read once: at the game's start (shared libraries, the first screen, the update, the CPU mode, the channels
		// the game asks for), or when a shader is made (the multiplication: a change would mix both kinds).
		switch (key)
		{
		case static_cast<int>(SettingId::ScreenLayout):
		case static_cast<int>(SettingId::SecondScreenPosition):
		case static_cast<int>(SettingId::SecondScreenSize):
		case static_cast<int>(SettingId::UpscaleFilter):
		case static_cast<int>(SettingId::AsyncShaderCompile):
		case static_cast<int>(SettingId::DrawDoneSync):
		case static_cast<int>(SettingId::AudioLatency):
		case static_cast<int>(SettingId::TvDevice):
		case static_cast<int>(SettingId::TvVolume):
		case static_cast<int>(SettingId::PadDevice):
		case static_cast<int>(SettingId::PadVolume):
		case kQuantum:
		case kOwnControllers: return true;
		default: return false;
		}
	}

	std::string GameSettingsServices::Signature()
	{
		std::string text;
		std::vector<GameSettingRow> rows;
		Rows(rows);
		for (const GameSettingRow& row : rows)
			if (row.kind != Kind::Heading && row.kind != Kind::Open && !AtOnce(row.key))
				text += row.value + "\n";
		return text;
	}

	bool GameSettingsServices::RestartPending()
	{
		return m_profile && Signature() != m_started;
	}

	void GameSettingsServices::Rows(std::vector<GameSettingRow>& rows)
	{
		if (!m_profile)
			return;
		GameProfile &p = *m_profile, &shipped = *m_shipped;
		const ps5::ui::UiSettings& global = LauncherSettings();
		auto heading = [&](const char* label) { rows.push_back({.kind = Kind::Heading, .label = label}); };
		auto profile = [&](int key, Kind kind, const char* label, const std::string& value, bool own, const char* help) {
			rows.push_back({.kind = kind, .from = own ? From::Own : From::Default, .key = key, .label = label, .value = value, .help = help});
		};

		heading("General");
		profile(kLoadLibs, Kind::Toggle, "Load shared libraries", OnOff(Fields::LoadSharedLibraries(p).value_or(true)),
				Fields::LoadSharedLibraries(p).value_or(true) != Fields::LoadSharedLibraries(shipped).value_or(true),
				"EXPERT OPTION. This option will load libraries from the cafeLibs directory");
		profile(kPadView, Kind::Toggle, "Launch with gamepad view", OnOff(Fields::StartWithPadView(p)),
				Fields::StartWithPadView(p) != Fields::StartWithPadView(shipped),
				"Games will be launched with gamepad view toggled as default. The in-game menu's screen tile toggles the view.");
		if (m_hasUpdate)
			profile(kUseUpdate, Kind::Toggle, "Use Update", OnOff(ps5::ui::UsesUpdate(m_own, m_titleId)), m_own.useUpdate >= 0,
					ps5::ui::UpdateWorks(m_titleId) ? "When disabled, the game starts without its installed update. The update stays installed."
													: "This game's update stops it at a black screen in Cemu, so the game starts without it. The update stays installed.");
		heading("CPU");
		{
			const auto mode = Fields::Mode(p);
			profile(kCpuMode, Kind::Choice, "Mode",
					mode ? ps5::ui::Info(SettingId::CpuMode).choices[CpuModeChoice(*mode)] : ps5::ui::ValueName(global, SettingId::CpuMode),
					mode != Fields::Mode(shipped), "Set the CPU emulation mode");
			if (!mode)
				rows.back().from = From::Global;
		}
		profile(kQuantum, Kind::Choice, "Thread quantum", std::to_string(Fields::ThreadQuantum(p)) + " cycles",
				Fields::ThreadQuantum(p) != Fields::ThreadQuantum(shipped), "EXPERT OPTION. Set the maximum thread slice runtime (in virtual cycles)");
		heading("Graphic");
		ps5::ui::AddGameRows(rows, {SettingId::ScreenLayout, SettingId::SecondScreenPosition, SettingId::SecondScreenSize, SettingId::UpscaleFilter,
									SettingId::AsyncShaderCompile, SettingId::DrawDoneSync}, m_own, global);
		profile(kShaderMul, Kind::Toggle, "Shader multiplication accuracy", Fields::ShaderMul(p) == AccurateShaderMulOption::True ? "true" : "false",
				Fields::ShaderMul(p) != Fields::ShaderMul(shipped),
				"EXPERT OPTION. Controls the accuracy of floating point multiplication in shaders. Recommended: true");
		heading("Audio");
		ps5::ui::AddGameRows(rows, {SettingId::AudioLatency, SettingId::TvDevice, SettingId::TvChannels, SettingId::TvVolume, SettingId::PadDevice,
									SettingId::PadVolume}, m_own, global);
		heading("Controls");
		rows.push_back({.kind = Kind::Toggle, .from = m_own.ownControllers ? From::Own : From::Default, .key = kOwnControllers, .label = "Own Controllers",
						.value = OnOff(m_own.ownControllers),
						.help = "When enabled, this game uses controller settings of its own instead of those in Settings. They start as a copy of them."});
		if (!m_running && m_own.ownControllers)
			rows.push_back({.kind = Kind::Open, .key = kInputSettings, .label = "Input settings", .value = "This game's",
							.help = "Changes this game's own controllers: which one each player has, its buttons, rumble and motion."});
	}

	void GameSettingsServices::Change(int key, int dir)
	{
		if (!m_profile)
			return;
		GameProfile& p = *m_profile;
		const int step = dir < 0 ? -1 : 1;
		switch (key)
		{
		case kLoadLibs: Fields::LoadSharedLibraries(p) = !Fields::LoadSharedLibraries(p).value_or(true); break;
		case kPadView: Fields::StartWithPadView(p) = !Fields::StartWithPadView(p); break;
		case kCpuMode:
		{
			const int now = Fields::Mode(p) ? CpuModeChoice(*Fields::Mode(p)) : LauncherSettings().Get(SettingId::CpuMode);
			Fields::Mode(p) = kCpuModeValues[(now + step + 4) % 4];
			break;
		}
		case kQuantum:
		{
			int index = 1;
			for (int i = 0; i < 5; ++i)
				if (kQuantums[i] == Fields::ThreadQuantum(p))
					index = i;
			Fields::ThreadQuantum(p) = kQuantums[(index + step + 5) % 5];
			break;
		}
		case kShaderMul:
			Fields::ShaderMul(p) = Fields::ShaderMul(p) == AccurateShaderMulOption::True ? AccurateShaderMulOption::False : AccurateShaderMulOption::True;
			break;
		case kOwnControllers:
			if (!m_own.ownControllers && !MakeGameControllers(m_titleId))
				return;
			m_own.ownControllers = !m_own.ownControllers;
			if (m_own.ownControllers && !m_running)
				UseGlobalControllers("everyone's, for the launcher"); // Make gave them the game's profile name
			break;
		case kUseUpdate: m_own.useUpdate = !ps5::ui::UsesUpdate(m_own, m_titleId); break;
		case kInputSettings: return;
		default:
		{
			const SettingId id = static_cast<SettingId>(key);
			m_own.Set(id, ps5::ui::NextChoice(id, m_own.Over(LauncherSettings()).Get(id), dir));
			break;
		}
		}
		m_changed = true;
		ApplyAtOnce(key);
	}

	void GameSettingsServices::PutBack(int key)
	{
		if (!m_profile)
			return;
		GameProfile &p = *m_profile, &shipped = *m_shipped;
		switch (key)
		{
		case kLoadLibs: Fields::LoadSharedLibraries(p) = Fields::LoadSharedLibraries(shipped); break;
		case kPadView: Fields::StartWithPadView(p) = Fields::StartWithPadView(shipped); break;
		case kCpuMode: Fields::Mode(p) = Fields::Mode(shipped); break;
		case kQuantum: Fields::ThreadQuantum(p) = Fields::ThreadQuantum(shipped); break;
		case kShaderMul: Fields::ShaderMul(p) = Fields::ShaderMul(shipped); break;
		case kOwnControllers: m_own.ownControllers = false; break;
		case kUseUpdate: m_own.useUpdate = -1; break;
		case kInputSettings: return;
		default: m_own.Clear(static_cast<SettingId>(key)); break;
		}
		m_changed = true;
		ApplyAtOnce(key);
	}

	bool GameSettingsServices::HasGlobal(int key)
	{
		return key == kOwnControllers || key < kLoadLibs || (key == kCpuMode && m_shipped && !Fields::Mode(*m_shipped));
	}

	void GameSettingsServices::ApplyAtOnce(int key)
	{
		if (!m_running || !AtOnce(key))
			return;
		if (key == kOwnControllers)
		{
			if (m_own.ownControllers != GameControllersInUse())
				m_own.ownControllers ? UseGameControllers(m_titleId, "the game's own") : UseGlobalControllers("everyone's again");
			return;
		}
		const ps5::ui::UiSettings values = m_own.Over(LauncherSettings());
		if (OfScreenLayout(key))
		{
			ApplyScreenLayout(values);
			return;
		}
		if (key == static_cast<int>(SettingId::UpscaleFilter))
		{
			GetConfig().upscale_filter = values.upscaleFilter; // read for every picture (LatteRenderTarget.cpp)
			ps5::bootlog::Line("menu: Upscale filter: %s", ps5::ui::ValueName(values, SettingId::UpscaleFilter));
			return;
		}
		if (key == kQuantum)
		{
			ppcThreadQuantum = m_profile->GetThreadQuantum(); // read at every thread's turn (coreinit_Thread.cpp)
			ps5::bootlog::Line("menu: Thread quantum: %u cycles", static_cast<unsigned>(ppcThreadQuantum));
			return;
		}
		if (key != static_cast<int>(SettingId::PadVolume) && key != static_cast<int>(SettingId::TvVolume))
		{
			const SettingId id = static_cast<SettingId>(key);
			if (ApplyRunningValue(values, id))
				snd_core::AXOut_ps5RemakeDevice(id == SettingId::PadDevice);
			ps5::bootlog::Line("menu: %s%s%s: %s", ps5::ui::Info(id).group ? ps5::ui::Info(id).group : "", ps5::ui::Info(id).group ? ": " : "", ps5::ui::Info(id).label,
							   ps5::ui::ValueName(values, id));
			return;
		}
		const bool pad = key == static_cast<int>(SettingId::PadVolume);
		(pad ? GetConfig().pad_volume : GetConfig().tv_volume) = pad ? values.padVolume : values.tvVolume;
		SetPlayingVolume(pad, pad ? values.padVolume : values.tvVolume);
	}

	void GameSettingsServices::SetOwn(SettingId id, int choice)
	{
		m_own.Set(id, choice);
		m_changed = true;
		ApplyAtOnce(static_cast<int>(id));
	}

	bool GameSettingsServices::AnyOwn()
	{
		if (m_own.Any())
			return true;
		std::vector<GameSettingRow> rows;
		Rows(rows);
		return std::any_of(rows.begin(), rows.end(), [](const GameSettingRow& row) { return row.kind != Kind::Heading && row.kind != Kind::Open && row.from == From::Own; }) ||
			   (m_profile && !Fields::SameRest(*m_profile, *m_shipped));
	}

	void GameSettingsServices::ResetAll()
	{
		if (!m_profile)
			return;
		m_own.ClearAll();
		*m_profile = *m_shipped;
		m_changed = true;
		for (const SettingId id : {SettingId::ScreenLayout, SettingId::UpscaleFilter, SettingId::AsyncShaderCompile, SettingId::DrawDoneSync, SettingId::AudioLatency, SettingId::TvDevice,
								   SettingId::PadDevice, SettingId::TvVolume, SettingId::PadVolume})
			ApplyAtOnce(static_cast<int>(id));
		ApplyAtOnce(kQuantum);
		ApplyAtOnce(kOwnControllers);
		RemoveGameControllers(m_titleId);
	}

	bool GameSettingsServices::Save()
	{
		if (!m_changed || !m_profile)
			return true;
		bool saved = m_own.Save(GameSettingsPath(m_titleId));
		// Cemu's profile: only while something in it is the game's own
		const fs::path path = ActiveSettings::GetConfigPath("gameProfiles/{:016x}.ini", m_titleId);
		GameProfile &p = *m_profile, &shipped = *m_shipped;
		const bool own = Fields::LoadSharedLibraries(p).value_or(true) != Fields::LoadSharedLibraries(shipped).value_or(true) ||
						 Fields::StartWithPadView(p) != Fields::StartWithPadView(shipped) || Fields::Mode(p) != Fields::Mode(shipped) ||
						 Fields::ThreadQuantum(p) != Fields::ThreadQuantum(shipped) || Fields::ShaderMul(p) != Fields::ShaderMul(shipped) ||
						 !Fields::SameRest(p, shipped);
		std::error_code ec;
		if (own)
		{
			p.Save(m_titleId);
			saved = fs::exists(path, ec) && saved;
		}
		else
		{
			fs::remove(path, ec);
			saved = !ec && saved;
		}
		m_changed = !saved;
		const std::string what = Describe();
		ps5::bootlog::Line("game settings: %016llx: %s; %s", static_cast<unsigned long long>(m_titleId), what.empty() ? "nothing of its own" : what.c_str(),
						   saved ? "saved" : "NOT saved");
		return saved;
	}

	std::string GameSettingsServices::Describe()
	{
		std::string text, group;
		std::vector<GameSettingRow> rows;
		Rows(rows);
		for (const GameSettingRow& row : rows)
		{
			if (row.kind == Kind::Heading)
				group = row.label;
			else if (row.kind != Kind::Open && row.from == From::Own)
				text += (text.empty() ? "" : "; ") + group + " > " + row.label + ": " + row.value;
		}
		return text;
	}

	void GameSettingsServices::EditControllers(bool on)
	{
		if (on)
			UseGameControllers(m_titleId, "the game's own, for Input settings");
		else
			UseGlobalControllers("everyone's again");
	}
}
