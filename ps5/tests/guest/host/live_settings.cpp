// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - cemu-guest-host --live: which settings of a game apply while it runs, by trying them.
//
// The settings title (settings/settings_main.c) is started as the console's game session starts a game (the
// game's own settings over those of Settings, its community patches, the renderer), then:
//   before  what the run shows as it was started;
//   menu    the title paused, the setting changed with the In-Game Menu's own code (GameSettingsServices,
//           GraphicPackServices) and saved, the title resumed;
//   reread  paused again, and every setting read anew into the running emulator (Cemu's game profile, the
//           launcher's values, the audio devices made again): what could apply without a restart, if the menu did it;
//   next    the title ended and started again in the same process: Restart Game;
// A value of the launcher's own Settings pages ("Settings > ...") is changed between the two games instead.
// And "none" in a new process with the same work folder is what a restart of Cemu gives. In each phase the picture
// on the TV is written, and what was measured goes to standard output as "live: PHASE name=value ...":
//   the TV picture's size as rendered, pictures a second, the scheduler threads, and for each of the console's audio
//   ports its rms on both sides and its tone. The console's own audio output (audio/PS5AudioAPI.cpp) runs on the
//   sceAudioOut functions below, which take the sound at the console's pace and measure it.
// ps5/tests/guest/run-settings-live.py judges it.

#undef Always // X11's macro, as in launcher_settings.cpp
#include "live_settings.h"

#include "diag/bootlog.h"
#include "frontend/GameSettingsServices.h"
#include "frontend/GraphicPackServices.h"
#include "frontend/GuestRun.h"
#include "frontend/InputSetup.h"
#include "frontend/LauncherConfig.h"
#include "ui/Settings.h"
#include "vulkan/RendererAccess.h"

#include "Cafe/CafeSystem.h"
#include "Cafe/Filesystem/fsc.h"
#include "Cafe/GameProfile/GameProfile.h"
#include "Cafe/GraphicPack/GraphicPack2.h"
#include "Cafe/HW/Latte/Core/Latte.h"
#include "Cafe/HW/Latte/Core/LatteOverlay.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanAPI.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanRenderer.h"
#include "Cafe/OS/libs/snd_core/ax.h"
#include "Cemu/Logging/CemuLogging.h"
#include "WindowSystem.h"
#include "audio/IAudioAPI.h"
#include "audio/PS5AudioAPI.h"
#include "config/ActiveSettings.h"
#include "config/CemuConfig.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <optional>
#include <thread>

extern int g_hostOutputWidth, g_hostOutputHeight; // HostWindowSystem.cpp
extern bool g_ps5UseTitleUpdate;
extern void (*g_ps5BackbufferHook)(LatteTextureView* textureView, bool isPadView);
extern void (*g_ps5TvPresentHook)(bool drawn);
extern bool (*g_ps5GpuPausedHook)();
void PS5_SkippedDrawsSummary(const char* when);
void gameProfile_load();

// ---------------------------------------------------------------- the console's audio ports

namespace
{
	using Clock = std::chrono::steady_clock;

	struct Port
	{
		bool open = false;
		int type = 0;
		int channels = 2;
		Clock::time_point due{};
		uint64_t frames = 0, rises = 0;
		double square[2] = {};
		bool high = false;
	};
	std::mutex s_portLock;
	Port s_ports[8];
	int s_tvOpened = 0; // main outputs opened since the title started: its own, and its start-up sound's
}

extern "C"
{
	int sceAudioOutInit(void) { return 0; }
	int sceAudioOutOpen(int, int type, int, uint32_t, uint32_t, uint32_t format)
	{
		std::lock_guard lock(s_portLock);
		for (int i = 0; i < 8; ++i)
			if (!s_ports[i].open)
			{
				s_ports[i] = {};
				s_ports[i].open = true;
				s_ports[i].type = type;
				s_tvOpened += type == 0;
				s_ports[i].channels = format == 0 ? 1 : 2;
				s_ports[i].due = Clock::now();
				return i + 1;
			}
		return -1;
	}
	int sceAudioOutClose(int handle)
	{
		std::lock_guard lock(s_portLock);
		const Port& p = s_ports[handle - 1];
		std::printf("host: audio port %d closed: %llu frames, %llu waves\n", handle, (unsigned long long)p.frames, (unsigned long long)p.rises);
		std::fflush(stdout);
		s_ports[handle - 1].open = false;
		return 0;
	}
	int sceAudioOutSetVolume(int, int, const int*) { return 0; }
	int sceAudioOutOutput(int handle, const void* samples)
	{
		if (!samples)
			return 0;
		constexpr int kFrames = 256;
		Clock::time_point due;
		{
			std::lock_guard lock(s_portLock);
			Port& p = s_ports[handle - 1];
			const auto* s = static_cast<const int16_t*>(samples);
			for (int i = 0; i < kFrames; ++i)
			{
				const double l = s[i * p.channels], r = s[i * p.channels + p.channels - 1];
				p.square[0] += l * l;
				p.square[1] += r * r;
				if (l > 0 && !p.high)
					++p.rises;
				p.high = l > 0;
			}
			p.frames += kFrames;
			p.due = std::max(p.due + std::chrono::microseconds(kFrames * 1000000ll / 48000), Clock::now() - std::chrono::milliseconds(20));
			due = p.due;
		}
		std::this_thread::sleep_until(due);
		return 0;
	}
}

int CemuPS5_PadUserId(int) { return 1; }

// The console's microphone: a 500 Hz tone, 256 samples of 16 kHz at a time
std::atomic<int> g_hostMicrophones{0};
extern "C"
{
	int sceAudioInOpen(int, uint32_t kind, uint32_t, uint32_t samples, uint32_t rate, uint32_t format)
	{
		return kind == 0 && samples == 256 && rate == 16000 && format == 0 ? ++g_hostMicrophones : -1;
	}
	int sceAudioInInput(int, void* samples)
	{
		static int s_at = 0;
		for (int i = 0; i < 256; ++i)
			static_cast<int16_t*>(samples)[i] = static_cast<int16_t>(std::lround(10000.0 * std::sin(2.0 * M_PI * 500.0 * s_at++ / 16000.0)));
		std::this_thread::sleep_for(std::chrono::milliseconds(16));
		return 0;
	}
	int sceAudioInClose(int)
	{
		--g_hostMicrophones;
		return 0;
	}
}

namespace ps5::live
{
	namespace
	{
		using namespace ps5::frontend;
		using ps5::ui::GameSettingRow;

		// ---------------------------------------------------------------- the picture

		std::atomic<unsigned> s_pictures{0};
		std::atomic<uint32> s_renderSize{0};
		std::mutex s_shotLock;
		std::string s_shotWanted, s_shotPending; // the GPU thread copies one image and writes it at its next
		std::atomic<bool> s_shotDone{false};

		void OnBackbuffer(LatteTextureView* view, bool isPadView)
		{
			if (isPadView || CafeSystem::IsTitlePaused())
				return;
			if (view && view->baseTexture)
			{
				sint32 w = 0, h = 0;
				view->baseTexture->GetEffectiveSize(w, h, 0);
				s_renderSize.store(static_cast<uint32>(w) << 16 | static_cast<uint32>(h & 0xFFFF));
			}
			s_pictures.fetch_add(1);
		}

		void OnPresent(bool drawn)
		{
			VulkanRenderer* vk = VulkanRenderer::GetInstance();
			std::lock_guard lock(s_shotLock);
			if (vk && !s_shotPending.empty())
			{
				ps5::ui::Image image;
				bool ok = CemuPS5RendererAccess::ReadCapture(*vk, image);
				CemuPS5RendererAccess::ReleaseCapture(*vk);
				if (FILE* f = ok ? std::fopen(s_shotPending.c_str(), "wb") : nullptr)
				{
					std::fprintf(f, "P6\n%d %d\n255\n", image.width, image.height);
					for (size_t i = 0; i + 3 < image.rgba.size(); i += 4)
						std::fwrite(&image.rgba[i], 1, 3, f);
					std::fclose(f);
				}
				s_shotPending.clear();
				s_shotDone = true;
			}
			if (vk && drawn && !s_shotWanted.empty() && !CafeSystem::IsTitlePaused() && CemuPS5RendererAccess::CaptureFrame(*vk))
				s_shotPending = std::exchange(s_shotWanted, {});
		}

		// ---------------------------------------------------------------- a phase

		int SchedulerThreads()
		{
			int n = 0;
			std::error_code ec;
			for (const auto& task : fs::directory_iterator("/proc/self/task", ec))
			{
				char name[32] = {};
				if (FILE* f = std::fopen((task.path() / "comm").c_str(), "r"))
				{
					n += std::fgets(name, sizeof(name), f) && std::string_view(name).starts_with("OSSched") ? 1 : 0;
					std::fclose(f);
				}
			}
			return n;
		}

		struct Phase
		{
			std::string name;
			Clock::time_point from;
			unsigned pictures = 0;
			double queued = 0; // frames of sound waiting to be played, summed over `samples`
			unsigned samples = 0;
		};

		void Sample(Phase& phase)
		{
			std::shared_lock lock(g_audioMutex);
			if (const auto* tv = dynamic_cast<const PS5AudioAPI*>(g_tvAudio.get()))
			{
				phase.queued += static_cast<double>(tv->QueuedFrames());
				++phase.samples;
			}
		}

		void Begin(Phase& phase, const std::string& name, const std::string& pictures)
		{
			phase = {name, Clock::now(), s_pictures.load()};
			PS5_SkippedDrawsSummary(("live phase " + name + " begins").c_str());
			{
				std::lock_guard lock(s_portLock);
				for (Port& p : s_ports)
				{
					p.frames = p.rises = 0;
					p.square[0] = p.square[1] = 0;
				}
			}
			{
				std::lock_guard lock(s_shotLock);
				s_shotDone = false;
				s_shotWanted = pictures + "-" + name + ".ppm";
			}
			std::printf("live: %s begins\n", name.c_str());
			std::fflush(stdout);
		}

		void End(const Phase& phase)
		{
			const double seconds = std::chrono::duration<double>(Clock::now() - phase.from).count();
			std::string sound;
			{
				std::lock_guard lock(s_portLock);
				sound = fmt::format(" opened={}", s_tvOpened);
				for (const Port& p : s_ports)
					if (p.open && p.frames)
						sound += fmt::format(" port{}={:.0f}/{:.0f}@{:.0f}Hz", p.type, std::sqrt(p.square[0] / p.frames), std::sqrt(p.square[1] / p.frames),
											 p.rises * 48000.0 / p.frames);
			}
			int channels = -1, latency = -1;
			const int queued = phase.samples ? static_cast<int>(phase.queued * 1000 / 48000 / phase.samples) : -1; // milliseconds
			{
				std::shared_lock lock(g_audioMutex);
				if (g_tvAudio)
					channels = g_tvAudio->GetChannels();
				if (const auto* tv = dynamic_cast<const PS5AudioAPI*>(g_tvAudio.get()))
					latency = static_cast<int>(tv->DelayBlocks());
			}
			const uint32 size = s_renderSize.load();
			std::printf("live: %s rendered=%ux%u rate=%.1f threads=%d latency=%d queued=%d channels=%d gamepad=%d packfile=%d controllers=%s update=%d picture=%d%s\n", phase.name.c_str(),
						size >> 16, size & 0xFFFF, (s_pictures.load() - phase.pictures) / seconds, SchedulerThreads(), latency, queued, channels, LatteGPUState.isDRCPrimary ? 1 : 0,
						fsc_doesFileExist("/vol/content/live-pack.txt") ? 1 : 0, GameControllersInUse() ? "own" : "all",
						fsc_doesFileExist("/vol/content/update-only.txt") ? 1 : 0, s_shotDone.load() ? 1 : 0, sound.c_str());
			std::fflush(stdout);
			PS5_SkippedDrawsSummary(("live phase " + phase.name + " ends").c_str());
		}

		// ---------------------------------------------------------------- the settings

		struct Setting
		{
			std::string name;
			bool toldRestart = false; // what the In-Game Menu says of it
			std::function<void(int)> change;
		};

		// The rows of the In-Game Menu's pages for the title, named "Section > Label"
		std::vector<Setting> AllSettings(uint64_t titleId, GameSettingsServices& game)
		{
			std::vector<Setting> all;
			std::vector<GameSettingRow> rows;
			game.Rows(rows);
			std::string heading;
			for (const GameSettingRow& row : rows)
			{
				if (row.kind == GameSettingRow::Kind::Heading)
					heading = row.label;
				else if (row.kind != GameSettingRow::Kind::Open)
					all.push_back({heading + " > " + row.label, !GameSettingsServices::AtOnce(row.key), [&game, key = row.key](int dir) { game.Change(key, dir); }});
			}
			auto overlay = [&](const char* label, std::function<void(int)> change) { all.push_back({std::string("Overlay > ") + label, false, std::move(change)}); };
			overlay("Position", [](int dir) { GetConfig().overlay.position = static_cast<ScreenPosition>((static_cast<int>(GetConfig().overlay.position) + dir + 7) % 7); });
			overlay("Scale", [](int dir) { GetConfig().overlay.text_scale = GetConfig().overlay.text_scale + dir * 25; });
			for (const auto& pack : GraphicPacks().PacksFor(titleId))
			{
				all.push_back({"Community Patches > " + pack.name, pack.needsRestart, [id = pack.id, on = pack.enabled](int) { GraphicPacks().SetEnabled(id, !on); }});
				for (const auto& box : pack.presets)
					all.push_back({"Community Patches > " + pack.name + " > preset", pack.needsRestart, [id = pack.id, box](int dir) {
									   const int n = static_cast<int>(box.presets.size());
									   GraphicPacks().SetPreset(id, box.category, box.presets[static_cast<size_t>((box.active + dir + n) % n)]);
								   }});
			}
			return all;
		}

		// The values of the launcher's Settings pages a game uses, "Settings > Label", changed between two games
		std::vector<Setting> LauncherValues()
		{
			std::vector<Setting> all;
			int count = 0;
			const ps5::ui::SettingInfo* info = ps5::ui::Settings(count);
			for (int i = 0; i < count; ++i)
			{
				const std::string category = info[i].category;
				if (info[i].nextStart || (category != "Graphics" && info[i].id != ps5::ui::SettingId::CpuMode && category != "Audio"))
					continue;
				all.push_back({"Settings > " + (info[i].id == ps5::ui::SettingId::CpuMode ? "CPU " : info[i].group ? std::string(info[i].group) + ": " : "") + info[i].label, true,
							   [id = info[i].id, n = info[i].choiceCount](int dir) { SetGlobalValue(id, ps5::ui::NextChoice(id, LauncherSettings().Get(id), dir)); }});
			}
			return all;
		}

		// As the game session starts a game (frontend/GameSession.cpp)
		ps5::ui::UiSettings GameValues(uint64_t titleId, GameSettingsServices& own)
		{
			own.Open(titleId);
			g_ps5UseTitleUpdate = ps5::ui::UsesUpdate(own.Own(), titleId);
			return own.Own().Over(LauncherSettings());
		}

		// Every setting into the running emulator, as far as it can be told without starting the title again
		void Reread(uint64_t titleId)
		{
			GameSettingsServices own;
			const ps5::ui::UiSettings values = GameValues(titleId, own);
			BeginGameValues(values);
			gameProfile_load();
			std::unique_lock lock(g_audioMutex);
			g_tvAudio.reset();
			g_padAudio.reset();
			constexpr int kBlock = snd_core::AX_SAMPLES_PER_3MS_48KHZ * 4; // ax_out.cpp's AX_FRAMES_PER_GROUP
			try
			{
				g_tvAudio = IAudioAPI::CreateDeviceFromConfig(IAudioAPI::AudioType::TV, 48000, kBlock, 16);
				g_padAudio = IAudioAPI::CreateDeviceFromConfig(IAudioAPI::AudioType::Gamepad, 48000, kBlock, 16);
			}
			catch (const std::exception& ex)
			{
				std::printf("live: the audio could not be made again: %s\n", ex.what());
			}
		}
	}

	int Run(uint64_t titleId, const std::string& what, const std::string& pictures)
	{
		auto& config = GetConfig();
		config.audio_api = IAudioAPI::PS5AudioOut;
		config.notification.shader_compiling = false; // no timed notice in the pictures
		config.notification.controller_profiles = false;
		LatteOverlay_init();
		WindowSystem::Create();
		if (!InitializeGlobalVulkan())
			return 2;
		g_ps5BackbufferHook = OnBackbuffer;
		g_ps5TvPresentHook = OnPresent;
		g_ps5GpuPausedHook = [] { return CafeSystem::IsTitlePaused(); };
		if (what == "list")
		{
			GameSettingsServices game;
			game.Open(titleId);
			for (const Setting& s : AllSettings(titleId, game))
				std::printf("live: setting %d %s\n", s.toldRestart ? 1 : 0, s.name.c_str());
			for (const Setting& s : LauncherValues())
				std::printf("live: setting %d %s\n", s.toldRestart ? 1 : 0, s.name.c_str());
			std::fflush(stdout);
			_exit(0);
		}
		if (what == "dump")
		{
			std::error_code ec;
			fs::create_directories(ActiveSettings::GetUserDataPath("dump/shaders"), ec);
			ActiveSettings::EnableDumpShaders(true);
		}
		const size_t equals = what.rfind('=');
		const std::string name = what.substr(0, equals);
		const int steps = equals == std::string::npos ? 0 : std::stoi(what.substr(equals + 1));
		const bool launcher = name.starts_with("Settings > ");
		bool ok = true;
		for (int run = 1; run <= (steps ? 2 : 1) && ok; ++run)
		{
			GameSettingsServices start, menu;
			const ps5::ui::UiSettings values = GameValues(titleId, start);
			BeginGameValues(values);
			if (start.Own().ownControllers)
				UseGameControllers(titleId, "the game starts, its own");
			else
				EnsureDefaultControllers("the game starts");
			menu.SetRunning(true);
			menu.Open(titleId);

			{
				std::lock_guard lock(s_portLock);
				s_tvOpened = 0;
			}
			GuestRunOptions options;
			options.titleId = titleId;
			options.testProgram = false;
			options.headlessIfNone = false;
			options.timeoutSeconds = 60;
			options.afterPrepare = [&] {
				try
				{
					g_renderer = std::make_unique<VulkanRenderer>();
					VulkanRenderer::GetInstance()->InitializeSurface({g_hostOutputWidth, g_hostOutputHeight}, true);
				}
				catch (const std::exception& ex)
				{
					std::printf("live: the renderer could not be made: %s\n", ex.what());
					g_renderer.reset();
					return false;
				}
				LogGraphicPacksAtStart(titleId);
				return true;
			};
			Phase phase;
			int stage = 0;
			unsigned launched = s_pictures.load();
			Clock::time_point next{};
			using namespace std::chrono_literals;
			constexpr auto kPhase = 2200ms, kSettle = 700ms;
			options.poll = [&]() -> bool {
				const auto now = Clock::now();
				if (stage == 0)
				{
					if (s_pictures.load() < launched + 60)
						return false;
					next = now + 1500ms; // the recompiler and the sound are under way
					stage = 1;
					return false;
				}
				if (stage == 2 || stage == 4 || stage == 6)
					Sample(phase);
				if (now < next)
					return false;
				switch (stage)
				{
				case 1:
					Begin(phase, run == 2 ? "next" : steps ? "before" : "alone", pictures);
					next = now + kPhase;
					stage = 2;
					return false;
				case 2:
					End(phase);
					if (run == 2 || !steps || launcher)
						return true;
					CafeSystem::PauseTitle();
					{
						const auto all = AllSettings(titleId, menu);
						const auto it = std::find_if(all.begin(), all.end(), [&](const Setting& s) { return s.name == name; });
						if (it == all.end())
						{
							std::printf("live: no setting is called %s\n", name.c_str());
							ok = false;
							return true;
						}
						const bool told = it->toldRestart;
						for (int i = 0; i < std::abs(steps); ++i)
							it->change(steps < 0 ? -1 : 1);
						GraphicPacks().Save();
						menu.Save();
						GetConfigHandle().Save();
						std::printf("live: told restart=%d pending=%d\n", told ? 1 : 0, menu.RestartPending() || GraphicPacks().RestartPending() ? 1 : 0);
					}
					CafeSystem::ResumeTitle();
					next = now + kSettle;
					stage = 3;
					return false;
				case 3:
				case 5:
					Begin(phase, stage == 3 ? "menu" : "reread", pictures);
					next = now + kPhase;
					++stage;
					return false;
				case 4:
					End(phase);
					CafeSystem::PauseTitle();
					Reread(titleId);
					CafeSystem::ResumeTitle();
					next = now + kSettle;
					stage = 5;
					return false;
				default:
					End(phase);
					return true;
				}
			};
			const GuestRunResult result = RunGuestProgram(options);
			EndGameValues();
			if (GameControllersInUse())
				UseGlobalControllers("after the game");
			ok = ok && result.launched && result.stopped;
			if (launcher && run == 1)
			{
				const auto all = LauncherValues();
				const auto it = std::find_if(all.begin(), all.end(), [&](const Setting& s) { return s.name == name; });
				ok = ok && it != all.end();
				for (int i = 0; ok && i < std::abs(steps); ++i)
					it->change(steps < 0 ? -1 : 1);
				GetConfigHandle().Save();
			}
			std::printf("live: run %d %s\n", run, ok ? "ended" : "FAILED");
			std::fflush(stdout);
		}
		cemuLog_waitForFlush();
		_exit(ok ? 0 : 1);
	}
}
