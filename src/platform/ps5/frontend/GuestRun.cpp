// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - runs a Wii U program headless. See GuestRun.h.

#include "frontend/GuestRun.h"

#include "frontend/HeadlessRenderer.h"
#include "frontend/RendererLifetime.h"

#include "Cafe/CafeSystem.h"
#include "Cafe/HW/Latte/Renderer/Renderer.h"
#include "config/ActiveSettings.h"
#include "config/LaunchSettings.h"

#include <chrono>
#include <condition_variable>
#include <mutex>

// src/Cafe/CafeSystem.cpp's PS5 hunks: a test program's run (no play time recorded, no shader cache
// opened), and the implementation swapped under the title shutdown's lock.
void CemuPS5_SetTestProgramRun(bool on);
CafeSystem::SystemImplementation* CemuPS5_ExchangeImplementation(CafeSystem::SystemImplementation* impl);
bool CemuPS5_UnprepareForegroundTitle();
std::string CemuPS5_LaunchError();

namespace ps5::frontend
{
	namespace
	{
		// CafeSystem's link to the frontend: the wx GUI's MainWindow on the PC. The process's exit
		// is noted here (OSShutdownThread has shut the title down by then); at the time limit the
		// run's thread shuts it down, one shutdown at a time (CafeSystem's PS5 hunk).
		class ExitWatch final : public CafeSystem::SystemImplementation
		{
		public:
			void CafeRecreateCanvas() override {}
			void CafeUSBInputChanged() override {} // the PC's mouse capture; no USB mouse or keyboard here yet
			void CafePPCProcessExit() override
			{
				std::lock_guard lock(m_mutex);
				m_exited = true;
				m_changed.notify_all();
			}
			void Reset()
			{
				std::lock_guard lock(m_mutex);
				m_exited = false;
				m_startsTitle = 0;
				m_running = true;
			}
			// After the title's shutdown: an ask that comes later is not taken
			void End()
			{
				std::lock_guard lock(m_mutex);
				m_running = false;
			}
			void StartsTitle(uint64_t titleId)
			{
				std::lock_guard lock(m_mutex);
				if (!m_running)
					return;
				m_startsTitle = titleId;
				m_changed.notify_all();
			}
			uint64_t TitleToStart()
			{
				std::lock_guard lock(m_mutex);
				return m_startsTitle;
			}
			// The title exited, or asked for another one to be started
			bool WaitFor(std::chrono::milliseconds limit)
			{
				std::unique_lock lock(m_mutex);
				return m_changed.wait_for(lock, limit, [this] { return m_exited || m_startsTitle != 0; });
			}

		private:
			std::mutex m_mutex;
			std::condition_variable m_changed;
			bool m_exited = false;
			bool m_running = false;
			uint64_t m_startsTitle = 0;
		};
		ExitWatch s_exitWatch;

		std::string FileName(const std::string& path)
		{
			const size_t slash = path.find_last_of("/\\");
			return slash == std::string::npos ? path : path.substr(slash + 1);
		}
	}

}

// coreinit_Misc.cpp's PS5 hunks: on a thread of its own, the guest thread that asked waits for its end. Cemu's
// own way starts the other title in place, with the canvas made again by its window and no new renderer here.
void CemuPS5_TitleStartsTitle(uint64 titleId)
{
	ps5::frontend::s_exitWatch.StartsTitle(titleId);
}

namespace ps5::frontend
{
	const char* CpuModeName()
	{
		switch (ActiveSettings::GetCPUMode())
		{
		case CPUMode::SinglecoreInterpreter: return "Single-core interpreter";
		case CPUMode::SinglecoreRecompiler: return "Single-core recompiler";
		case CPUMode::DualcoreRecompiler:
		case CPUMode::MulticoreRecompiler: return "Multi-core recompiler";
		default: return "Auto (recommended)";
		}
	}

	GuestRunResult RunGuestProgram(const GuestRunOptions& options)
	{
		GuestRunResult result;
		result.cpuMode = CpuModeName();
		// The program's arguments: Cemu's --cos-argstr ("<name>.rpx <arguments>"), cleared by
		// ShutdownTitle. A title has its own (cos.xml).
		if (!options.titleId)
		{
			std::string argstr = FileName(options.program);
			if (!options.arguments.empty())
				argstr += " " + options.arguments;
			char program[] = "Cemu";
			char option[] = "--cos-argstr";
			char* argv[] = {program, option, argstr.data(), nullptr};
			if (LaunchSettings::HandleCommandline(3, argv).has_value())
				cemuLog_log(LogType::Force, "guest run: the arguments \"{}\" were not taken", argstr);
		}
		const bool ownRenderer = !g_renderer && options.headlessIfNone;
		if (ownRenderer)
			g_renderer.reset(NewHeadlessRenderer());
		s_exitWatch.Reset();
		CafeSystem::SystemImplementation* const previous = CemuPS5_ExchangeImplementation(&s_exitWatch);
		// Nothing written for the run: no play time (PDM's PlayStats.dat, PlayDiary.dat) and no shader
		// cache (cache/shaderCache) for the program's placeholder title.
		CemuPS5_SetTestProgramRun(options.testProgram);
		const auto restore = [&] {
			s_exitWatch.End();
			CemuPS5_SetTestProgramRun(false);
			CemuPS5_ExchangeImplementation(previous); // a late exit report is dropped when there was none
		};

		const std::string limit = options.timeoutSeconds ? fmt::format("time limit {} s", options.timeoutSeconds) : std::string("no time limit");
		if (options.titleId)
			cemuLog_log(LogType::Force, "guest run: title {:016x}, CPU mode {}, {}", options.titleId, result.cpuMode, limit);
		else
			cemuLog_log(LogType::Force, "guest run: {} ({}), CPU mode {}, {}", options.program, options.arguments, result.cpuMode, limit);
		const auto status = options.titleId ? CafeSystem::PrepareForegroundTitle(options.titleId)
											: CafeSystem::PrepareForegroundTitleFromStandaloneRPX(_utf8ToPath(options.program));
		const bool launch = status == CafeSystem::PREPARE_STATUS_CODE::SUCCESS && (!options.afterPrepare || options.afterPrepare());
		if (!launch)
		{
			result.prepareStatus = static_cast<int>(status);
			result.prepared = status == CafeSystem::PREPARE_STATUS_CODE::SUCCESS;
			if (!result.prepared)
				cemuLog_log(LogType::Force, "guest run: the {} did not load (status {})", options.titleId ? "title" : "program", result.prepareStatus);
			CemuPS5_UnprepareForegroundTitle(); // what preparing mounted and mapped, a failed preparation's too (a program's as well)
			LaunchSettings::ClearCosArgstr();
			if (ownRenderer || !options.headlessIfNone)
				ps5::frontend::DeleteRenderer(); // the GPU thread never started: nobody else deletes it (afterPrepare's own too)
			restore();
			return result;
		}
		result.prepared = true;
		result.launched = true;
		const auto start = std::chrono::steady_clock::now();
		CafeSystem::LaunchForegroundTitle();
		for (;;)
		{
			if (s_exitWatch.WaitFor(std::chrono::milliseconds(16)))
			{
				result.startsTitle = s_exitWatch.TitleToStart();
				result.exited = result.startsTitle == 0;
				break;
			}
			if (options.poll && options.poll())
			{
				result.stopped = true;
				break;
			}
			if (std::string error = CemuPS5_LaunchError(); !error.empty())
			{
				result.launchError = std::move(error);
				break;
			}
			if (options.timeoutSeconds && std::chrono::steady_clock::now() - start >= std::chrono::seconds(options.timeoutSeconds))
			{
				result.timedOut = true;
				break;
			}
		}
		result.seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
		// The status is the program's only once it exited (the exit watch's lock orders it after the write).
		if (result.exited)
			result.exitStatus = CafeSystem::GetForegroundTitleReturnStatus();
		cemuLog_log(LogType::Force, "guest run: {} after {:.1f} s{}",
					result.exited			   ? std::string("exited")
					: result.startsTitle	   ? fmt::format("asked for the title {:016x} to be started", result.startsTitle)
					: result.stopped		   ? "stopped by the frontend"
					: !result.launchError.empty() ? fmt::format("not launched ({})", result.launchError)
												  : std::string("TIME LIMIT REACHED"),
					result.seconds, result.exitStatus ? fmt::format(" (status {})", *result.exitStatus) : std::string());
		// The GPU thread deletes the renderer as it ends (LatteThread_Exit). After an exit the title is
		// shut down already and this returns at once; at the time limit it shuts it down, and an exit
		// that comes meanwhile waits for it. The GPU thread is joined: a GPU that never finishes its work
		// keeps it there (RISKS R08), and the lines before and at each step of its exit say where.
		if (CafeSystem::IsTitleRunning())
			cemuLog_log(LogType::Force, "guest run: the title is shut down (waiting for its threads and the GPU thread)");
		CafeSystem::ShutdownTitle();
		if (ownRenderer && g_renderer)
			ps5::frontend::DeleteRenderer();
		restore();
		return result;
	}
}
