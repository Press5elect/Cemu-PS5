// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - cemu-guest-host --play SECONDS: the first base title of --games, played as the console's game session
// plays it (the renderer after the preparation, the compiled CPU mode), with Phone GamePad when --phone gives a key.
// --pause-at MS --pause-for MS pauses it as the In-Game Menu does, counted from the measurement's start ("play: paused", "play: resumed").
// The first 4 s are not measured. Printed at the end (ps5/tests/phone/run-phone-performance.py reads them):
//   play: MEASURE seconds S cpu C      the measured time and the process's CPU time in it, in seconds
//   play: perf: ...                    the boot log's own frame rate and frame times (diag/PerfStats.h)
// --loading-out PREFIX: the loading screen and the title's first pictures, as the TV was given them: PREFIX-1.png and on.
// --script FILE: what the player does (play_script.h); the title then runs until its "end".
//   phone: ...                         the boot log's own line on the phone (phone/PhoneGamePad.cpp)

#include "play.h"
#include "play_script.h"

#include "audio/IAudioAPI.h"
#include "diag/PerfStats.h"
#include "frontend/GuestRun.h"
#include "frontend/InputSetup.h"
#include "frontend/LoadingScreen.h"
#include "phone/PhoneGamePad.h"
#include "ui/Image.h"
#include "vfs/ps5_vfs.h"
#include "vulkan/RendererAccess.h"

#include "Cafe/CafeSystem.h"
#include "Cafe/HW/Latte/Core/Latte.h"
#include "Cafe/HW/Latte/Core/LatteOverlay.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanAPI.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanRenderer.h"
#include "Cemu/Logging/CemuLogging.h"
#include "WindowSystem.h"
#include "config/CemuConfig.h"

#undef Always // X11's macro, as in launcher_settings.cpp
#include "frontend/GraphicPackServices.h"
#include "frontend/StateSlots.h"

#include <sstream>
#include <sys/resource.h>
#include <unistd.h>

extern bool (*g_ps5GpuPausedHook)(); // LatteTiming.cpp
extern void (*g_ps5TvPresentHook)(bool drawn); // VulkanRenderer.cpp
extern int g_hostOutputWidth, g_hostOutputHeight; // HostWindowSystem.cpp

namespace ps5::play
{
	bool Mount(const std::string& url)
	{
		return (url.starts_with("nfs://") ? ps5vfs_mount_nfs("net", url.c_str()) : ps5vfs_mount_smb("net", url.c_str())) == 0;
	}

	namespace
	{
		double CpuSeconds()
		{
			rusage use{};
			getrusage(RUSAGE_SELF, &use);
			return use.ru_utime.tv_sec + use.ru_stime.tv_sec + (use.ru_utime.tv_usec + use.ru_stime.tv_usec) / 1e6;
		}
	}

	namespace
	{
		std::string s_loadingOut;
		unsigned s_loadingShown = 0;
		bool s_loadingPending = false; // copied at one present, read at the next

		void OnLoadingPresent(bool)
		{
			VulkanRenderer* vk = VulkanRenderer::GetInstance();
			if (!vk)
				return;
			if (s_loadingPending)
			{
				ui::Image image;
				const std::string path = fmt::format("{}-{}.png", s_loadingOut, ++s_loadingShown);
				const bool ok = CemuPS5RendererAccess::ReadCapture(*vk, image) && ui::WritePngFile(path, image);
				CemuPS5RendererAccess::ReleaseCapture(*vk);
				std::printf("play: loading screen %u %s\n", s_loadingShown, ok ? "written" : "NOT written");
				std::fflush(stdout);
			}
			static bool s_every = false; // every other one: writing them takes longer than showing them
			s_every = !s_every;
			s_loadingPending = s_every && LatteGPUState.frameCounter < 40 && s_loadingShown < 80 && CemuPS5RendererAccess::CaptureFrame(*vk);
		}
	}

	int Run(uint64_t titleId, unsigned seconds, const std::string& phoneKey, unsigned pauseAt, unsigned pauseFor, const std::string& loadingOut, const std::string& scriptFile, int state, const std::string& patch)
	{
		using Clock = std::chrono::steady_clock;
		GetConfig().notification.shader_compiling = false;
		GetConfig().play_boot_sound = true; // as the launcher sets it; the title in --games may have none
		GetConfig().audio_api = IAudioAPI::PS5AudioOut; // the devices as the launcher sets them; the output is live_settings.cpp's
		GetConfig().tv_device = L"default";
		LatteOverlay_init();
		WindowSystem::Create();
		if (!InitializeGlobalVulkan())
			return 2;
		if (!phoneKey.empty())
		{
			phone::Use(true, phoneKey);
			if (!phone::On())
				return 2;
		}
		perf::Reporter report([](const std::string& line) { std::printf("play: %s\n", line.c_str()); });
		frontend::GuestRunOptions options;
		options.titleId = titleId;
		options.testProgram = false;
		options.headlessIfNone = false;
		options.timeoutSeconds = seconds + 60;
		options.afterPrepare = [] {
			g_renderer = std::make_unique<VulkanRenderer>();
			VulkanRenderer::GetInstance()->InitializeSurface({g_hostOutputWidth, g_hostOutputHeight}, true);
			return true;
		};
		// as the launcher and frontend/GameSession.cpp do it
		const auto patchIs = [titleId] {
			for (const ui::PackInfo& pack : frontend::GraphicPacks().PacksFor(titleId))
			{
				std::string presets;
				for (const auto& box : pack.presets)
					if (box.active >= 0)
						presets += " " + box.presets[static_cast<size_t>(box.active)];
				std::printf("play: patch %s %s%s\n", pack.name.c_str(), pack.enabled ? "on" : "off", presets.c_str());
			}
		};
		// NAME=on, NAME=off or NAME=CATEGORY/PRESET, more of them after a semicolon
		std::istringstream changes(patch);
		for (std::string change; std::getline(changes, change, ';');)
		{
			const size_t is = change.find('=');
			const std::string name = change.substr(0, is), to = change.substr(is + 1);
			for (const ui::PackInfo& pack : frontend::GraphicPacks().PacksFor(titleId))
				if (pack.name != name)
					continue;
				else if (const size_t slash = to.find('/'); slash != std::string::npos)
					frontend::GraphicPacks().SetPreset(pack.id, to.substr(0, slash), to.substr(slash + 1));
				else
					frontend::GraphicPacks().SetEnabled(pack.id, to == "on");
		}
		if (!patch.empty())
			frontend::GraphicPacks().Save();
		auto fromState = std::make_unique<frontend::StateStart>();
		if (state > 0)
			if (const std::string why = fromState->Begin(titleId, state - 1); !why.empty())
			{
				std::printf("play: not started from slot %d: %s\n", state, why.c_str());
				return 1;
			}
		patchIs();
		const auto start = Clock::now();
		Clock::time_point from{};
		double cpu = 0;
		std::unique_ptr<Script> script;
		if (!scriptFile.empty())
			script = std::make_unique<Script>(scriptFile, titleId);
		options.poll = [&] {
			const auto now = Clock::now();
			if (fromState->Waits())
				return false;
			if (script)
				return script->Poll();
			if (from == Clock::time_point{})
			{
				if (now - start < std::chrono::seconds(4))
					return false;
				from = now;
				cpu = CpuSeconds();
				report.Restart();
				phone::Report(); // the start's own
				return false;
			}
			report.Look(59.94, 1);
			const double passed = std::chrono::duration<double>(now - from).count();
			if (pauseFor && (passed >= pauseAt / 1e3 && passed < (pauseAt + pauseFor) / 1e3) != CafeSystem::IsTitlePaused())
			{
				if (CafeSystem::IsTitlePaused())
					CafeSystem::ResumeTitle();
				else
					CafeSystem::PauseTitle();
				std::printf("play: %s\n", CafeSystem::IsTitlePaused() ? "paused" : "resumed");
				std::fflush(stdout);
			}
			if (passed < seconds)
				return false;
			std::fflush(stdout);
			std::printf("play: MEASURE seconds %.3f cpu %.3f\n", passed, CpuSeconds() - cpu);
			report.Report();
			phone::Report();
			return true;
		};
		g_ps5GpuPausedHook = [] { return CafeSystem::IsTitlePaused(); };
		frontend::EnsureDefaultControllers("the game starts");
		phone::GameStarts();
		if (!loadingOut.empty())
		{
			s_loadingOut = loadingOut;
			g_ps5TvPresentHook = OnLoadingPresent;
			frontend::UseLoadingScreen("Loading Screen Test", false);
		}
		const frontend::GuestRunResult result = frontend::RunGuestProgram(options);
		frontend::EndLoadingScreen();
		phone::GameEnds();
		const std::string stateWhy = fromState->Why();
		fromState.reset();
		if (state > 0)
		{
			std::printf("play: the state %s%s; after it:\n", stateWhy.empty() ? "was loaded" : "was NOT loaded: ", stateWhy.c_str());
			patchIs();
		}
		phone::Use(false, {});
		const bool right = result.launched && result.stopped && (!script || script->Right()) && stateWhy.empty();
		script.reset();
		std::printf("play: %s\n", right ? "ended" : "FAILED");
		std::fflush(stdout);
		cemuLog_waitForFlush();
		_exit(right ? 0 : 1);
	}
}
