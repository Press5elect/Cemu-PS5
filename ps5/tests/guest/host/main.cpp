// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the PC's headless driver for the CPU test program (ps5/tests/guest).
//
//   cemu-guest-host --rpx FILE [--mode interpreter|singlecore|multicore] [--args "clock=10"]
//                   [--work FOLDER] [--out RESULTS] [--timeout SECONDS]
//   cemu-guest-host --title-test --games FOLDER [--work FOLDER] [--timeout SECONDS]
//   cemu-guest-host --rpx FILE --capture N --capture-out PICTURE.ppm [--cycles C] [--fault-at F | --first-run KIND]
//                   [--args "scene=3d"] [...]
//   cemu-guest-host --rpx FILE --pause-at MS --pause-for MS [...]
//   cemu-guest-host --rpx FILE --capture N --capture-out PICTURE.ppm --show-gamepad --shown N --shown-out SHOWN.ppm
//                   [--shown-paused-out PAUSED.ppm --pause-at MS --pause-for MS] [--args "scene=2d drc=1"]
//   cemu-guest-host --input-test [--work FOLDER]   (the PS5 pad controller and controller0.xml, with a stand-in pad)
//   cemu-guest-host --rpx FILE --args "crash=1" --crash-report REPORT [--mode M] [...]
//
// Cemu's core without wxWidgets, started as src/main.cpp's CemuCommonInit and the wx GUI's OnInit
// start it (the same order as the console's frontend/Init.cpp, without the title list), then the
// program run by frontend/GuestRun.cpp, the console's own code. The CPU mode is set the PC's way, by
// a game profile ([CPU] cpuMode in gameProfiles/<id>.ini under the work folder's config). The guest's
// console comes back through Cemu's --forward-console-logging on standard output: this driver reads
// its own standard output through a pipe, stamps each line with the time it arrived, echoes it, and
// feeds it to frontend/GuestTestReport. RESULTS gets the lines to compare (compare.py); the exit
// status is 0 when the program passed. Everything is written under the work folder (default: a new
// folder in the system's temporary folder).
//
// --title-test runs the console's Debug > Title Mount Test (frontend/TitleTest.cpp) on the games in
// FOLDER (Cemu's game path) and the work folder's mlc01, with the work folder's keys.txt: every title
// mounted as a launch mounts it, the test titles of ps5/tests/titles run to their exit. Its lines
// ("title test: ...", "mount: ...") go to standard output; the exit status is 0 when it passed.
//
// --capture N runs the program on Cemu's own VulkanRenderer (the PC's Vulkan driver, presenting to a
// headless surface: VK_EXT_headless_surface, a PS5 hunk for this test host) instead of the headless
// renderer, and writes the Nth picture the program sends to the TV (counted from 1) to PICTURE as Cemu's
// screenshot takes it (the TV image at the game's own size, before scaling), as a binary PPM. The graphics
// test (ps5/tests/guest/gfx, ps5/tests/guest/run-gfx-test.py) compares it with its reference picture.
// Shaders are compiled before the draws that need them (Cemu's async_compile off): a picture never misses
// a draw because the PC was busy. --cycles C runs the program C times in this one process, each run on a
// renderer of its own (the GPU thread deletes it at the title's end, as the console's game session has
// it: a game, back to the library, the next game), and checks that every run's picture is the first's;
// each run's resident memory is printed (RISKS R14). Runs after the first write PICTURE with ".<run>"
// before its extension.
//
// --fault-at F makes the first run's GPU thread throw at its Fth TV picture, as the renderer throws on
// an error it cannot recover from (VulkanRenderer::UnrecoverableError, a lost device): the GPU thread's
// PS5 hunk stops it, the frontend's hook is called, the run's poll stops the title (as the console's
// game session goes back to the library), and the renderer is deleted. The runs after it must then
// give the same picture as each other (C runs in all, the first being the fault's).
//
// --first-run KIND makes the first run end another way, and the runs after it must still give the same
// picture as each other:
//   copy-fault     the program also copies a surface each frame on Cemu's CPU-copy path ("copy=1": a
//                  guest core waits while the GPU thread does it), and the GPU thread throws inside the
//                  first copy; the run must be stopped (the waiting core let go) and its renderer deleted
//   stop-after:MS  the run is stopped MS milliseconds after its launch (0: at the first poll), while
//                  the title may still be starting (its launch thread, its GPU thread's start)
//   renderer-fault the renderer is made after the program is prepared and an error is thrown before its
//                  surface is made (as InitializeSurface throws); the renderer is deleted unused and the
//                  run is taken down unlaunched
//   starts-title  the first run asks for itself to be started again (SYSRelaunchTitle), as the Wii U Menu starts a
//                 game: it must be shut down, its renderer deleted, and the title to start handed over
//   damaged-rpx:F  the first run is of F, an executable Cemu cannot load; the launch must end with a
//                  reason, not with exit()
//
// --crash-report REPORT puts a handler on SIGSEGV and SIGBUS (in place of upstream's
// ExceptionHandler_posix.cpp's) that writes the console's crash report's guest lines
// (src/platform/ps5/diag/GuestCrash.cpp, the same code the title's diag/crash.cpp calls) to REPORT and to
// standard error, then lets the signal end the process as it would have. The CPU test program's
// "crash=1" makes a guest thread read a null pointer's field (ps5/tests/guest/src/crash_tests.c);
// ps5/tests/run-host-tests.sh checks the lines. The program waits for this driver before that read: it
// prints "compile wait function F flag A", and the driver sets the word at A once the recompiler has
// compiled F (at once in interpreter mode), however long the recompiler's thread takes.
// --keep-shaders keeps the program's shaders and pipelines in Cemu's cache, as a game's, and logs what each
// run took from it (the "[cache]" lines).
// --show-gamepad shows the GamePad's screen on the TV from the run's first poll (Cemu's toggle screen,
// LatteGPUState.isDRCPrimary, as the console's In-Game Menu sets it). --shown N writes what the TV was
// given at the program's Nth swap (its frame N-1): the TV's swapchain image itself, read back just before
// it is presented (VulkanRenderer's PS5 present hook, vulkan/FrameCapture.cpp), at the surface's size, as
// a binary PPM; --shown-paused-out writes the fifth image presented while the title is paused
// (--pause-at). --draw-capture N (with --capture) records the first run's Nth TV picture's frame as the In-Game
// Menu's Capture Frame does (vulkan/DrawCapture.cpp), in the work folder's dump/captures/<n>; the run fails
// when it is not whole. Each run prints how many TV images went out black because nothing was drawn into them.
//
// --graphic-pack-folder DIR loads the graphic packs in DIR besides graphicPacks/ (the console's Graphic
// Pack Folders, GraphicPack2.cpp's PS5 hunk) and prints how many were loaded and are on; --next-preset NAME
// chooses that preset in every pack once the first run is over. --settings FILE
// starts with a copy of FILE as settings.xml (Cemu's settings and the launcher's) in place of the defaults.
// --games FOLDER --live WHAT --shown-out PREFIX changes a setting while the title in FOLDER runs (live_settings.cpp).
// --games FOLDER --play SECONDS runs the title in FOLDER for that long and prints what it cost (play.cpp). With
// --net URL (smb://... or nfs://..., ps5vfs_mount_smb's and _nfs's) the share is mounted at /smb/net first, for
// --games /smb/net: the title is then played from the network by the console's own share layer. --phone KEY runs
// Phone GamePad (phone/PhoneGamePad.h) with that key. --loading-out PREFIX writes the loading screen.
// --touch U,V draws the touch cursor for a finger at (U, V) of the touch pad, 0 to 1 each, as the console's
// game session does.

#if defined(CEMU_PS5_ABI_ON_HOST)
#include "cpu/AbiThunks.h"
#endif
#include "frontend/GuestRun.h"
#include "frontend/GuestTestReport.h"
#include "frontend/TitleTest.h"
#include "live_settings.h"
#include "phone/PhoneGamePad.h"
#include "play.h"
#include "diag/GuestCrash.h"
#include "diag/PerfStats.h"
#include "diag/StuckCore.h"

#include "Cafe/SaveState/SaveState.h"
#include "Cafe/CafeSystem.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanAPI.h"
#include "Cafe/HW/Latte/Core/LatteOverlay.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanRenderer.h"
#include "WindowSystem.h"
#include "Cafe/GameProfile/GameProfile.h"
#include "Cafe/Filesystem/fsc.h"
#include "Cafe/GraphicPack/GraphicPack2.h"
#include "Cafe/HW/Espresso/PPCState.h"
#include "Cafe/HW/Espresso/Recompiler/PPCRecompiler.h"
#include "Cafe/HW/MMU/MMU.h"
#include "Cafe/HW/Latte/Core/Latte.h"
#include "Cafe/OS/libs/coreinit/coreinit_Thread.h"
#include "Cafe/TitleList/SaveList.h"
#include "Cafe/TitleList/TitleList.h"
#include "Cemu/Logging/CemuLogging.h"
#include "Common/ExceptionHandler/ExceptionHandler.h"
#include "audio/IAudioAPI.h"
#include "audio/IAudioInputAPI.h"
#include "config/ActiveSettings.h"
#include "config/CemuConfig.h"
#include "config/LaunchSettings.h"
#include "input/ControllerFactory.h"
#include "input/InputManager.h"
#include "input/PadSource.h"
#include "input/api/PS5Pad/PS5PadController.h"
#include "input/api/Wiimote/NativeWiimoteController.h"
#include "input/emulated/ClassicController.h"
#include "input/emulated/ProController.h"
#include "input/emulated/VPADController.h"
#include "input/emulated/WiimoteController.h"
#include "util/crypto/aes128.h"
#include "vulkan/DrawCapture.h"
#include "vulkan/RendererAccess.h"
#include "ui/TouchCursor.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <signal.h>
#include <ucontext.h>
#include <unistd.h>

extern int g_hostOutputWidth, g_hostOutputHeight; // HostWindowSystem.cpp

// src/Cafe/HW/Latte/Core/LatteRenderTarget.cpp's PS5 hook: each picture as it goes to the screen
extern void (*g_ps5OverlayHook)(bool isPadView);
extern std::atomic<uint64> g_ps5PadPictureRect;
extern bool g_ps5UseTitleUpdate; // src/Cafe/CafeSystem.cpp
static float s_touch[2] = {}; // --touch
static bool s_usesStates = false; // --state-save, --state-load
extern void (*g_ps5BackbufferHook)(LatteTextureView* textureView, bool isPadView);
// src/Cafe/HW/Latte/Core/LatteThread.cpp's PS5 hook: the GPU thread stopped on an error
extern void (*g_ps5GpuStopHook)(const char* what);
// src/Cafe/HW/Latte/Core/LatteAsyncCommands.cpp's test-host hook: before each texture copy on the GPU thread
extern void (*g_ps5AsyncCopyHook)();
// src/Cafe/HW/Latte/Core/LatteTiming.cpp's PS5 hook: the title is paused (the GPU shows the last picture again)
extern bool (*g_ps5GpuPausedHook)();
extern std::atomic<uint64> g_ps5ScanPictures[2]; // LatteRenderTarget.cpp
// src/Cafe/HW/Latte/Renderer/Vulkan/VulkanRenderer.cpp's PS5 hook: a TV image about to be presented
extern void (*g_ps5TvPresentHook)(bool drawn);
extern std::vector<fs::path> g_ps5GraphicPackFolders; // GraphicPack2.cpp's PS5 hunk

void PS5_ShaderCacheSummary(const char* what); // the renderer's (VulkanRendererCore.cpp)

// Cafe/OS/libs/mic/mic.cpp, for the microphone's test; and how many of the console's are open (live_settings.cpp)
void micExport_MICInit(PPCInterpreter_t* hCPU);
void micExport_MICOpen(PPCInterpreter_t* hCPU);
void micExport_MICClose(PPCInterpreter_t* hCPU);
void micExport_MICGetStatus(PPCInterpreter_t* hCPU);
void micExport_MICSetDataConsumed(PPCInterpreter_t* hCPU);
void mic_updateOnAXFrame();
extern std::atomic<int> g_hostMicrophones;

namespace coreinit
{
	std::vector<std::thread::native_handle_type>& OSGetSchedulerThreads();
}

namespace
{
	struct Options
	{
		std::string rpx;
		std::string mode = "interpreter";
		std::string args = "clock=10";
		std::string work;
		std::string out;
		std::string games;
		bool titleTest = false;
		unsigned timeout = 300;
		unsigned capture = 0; // the TV picture to capture (from 1); 0: no picture, the headless renderer
		std::string captureOut;
		unsigned cycles = 1;  // --capture: runs one after the other in this process, each on a new renderer
		unsigned faultAt = 0; // --capture: the first run's GPU thread throws at this TV picture (0: never)
		std::string firstRun; // --capture: how the first run ends (--first-run; "" for a normal run)
		unsigned waitingAt = 0; // --capture: the boot log's report on a title that waits, this long after each launch, in ms
		bool noUpdate = false; // --title-test: the titles start without their updates (Game Settings, Use Update)
		unsigned pauseAt = 0;  // the quick menu's pause (CafeSystem::PauseTitle) this long after the launch, in ms (0: none)
		unsigned pauseFor = 0; // and for this long
		std::string stateSave; // --state-save: a save state every --state-every ms, to <this>.1, .2 ...
		unsigned stateEvery = 200;
		unsigned stateCount = 1;
		std::string stateLoad; // --state-load: the program goes on from this state instead of starting
		bool stateBack = false;	   // --state-back: after the last --state-save, the running program goes back to the first
		bool stateRefused = false; // --state-refused: that must not work, and the program then starts
		bool UsesStates() const { return !stateSave.empty() || !stateLoad.empty(); }
		bool dumpCode = false; // --dump-code: each translated function in the work folder's dump/recompiler/ppc_<address>.bin
		bool stuckWatch = false; // --stuck-watch: a core that stays in one time slice is reported and helped (diag/StuckCore.h)
		unsigned holdCoreAt = 0; // --hold-core-at: the first core stays in host code from this long after its start on, in ms
		bool inputTest = false; // --input-test: the PS5 pad controller and its profile, with a stand-in pad
		std::string crashReport; // --crash-report: the guest's crash lines go to this file
		bool keepShaders = false;	// --keep-shaders: Cemu's shader cache as for a game, kept in --work
		bool showGamePad = false;	// --show-gamepad: the GamePad's screen on the TV (Cemu's toggle screen)
		unsigned shown = 0;			// --shown: the swap whose TV image is written (from 1; 0: none)
		std::string shownOut;		// --shown-out
		bool touch = false;			// --touch
		bool overlay = false;		// --overlay: Cemu's overlay at the top left (FPS, draw calls)
		std::string shownPausedOut; // --shown-paused-out: the fifth TV image while paused
		std::string packFolder;		// --graphic-pack-folder: a folder of graphic packs besides graphicPacks/
		std::string readFile;		// --read: a file of the game (/vol/content/...), read while it runs and said
		std::string nextPreset;		// --next-preset: chosen in every pack after the first run
		std::string settings;		// --settings: the settings.xml to start with
		std::string live;			// --live: a setting changed while the title of --games runs (live_settings.cpp)
		std::string update;			// --update: Game Update for a title of --games (launcher_updates.cpp)
		bool saveCloseTest = false; // --save-close-test, with --rpx
		bool coversTest = false; // --covers-test, with --games
		std::string statesFolderTest; // --states-folder-test
		bool savesTest = false; // --saves-test, with --games
		std::string onlineFrom; // --online-from: the files of a Wii U are taken from this folder first (launcher_online.cpp)
		unsigned play = 0;			// --play: the title of --games for this many seconds (play.cpp)
		std::string net;			// --net: a network share mounted for --games
		std::string phone;			// --phone: Phone GamePad with this key
		std::string loadingOut;		// --loading-out: --play's loading screen, as PNG files that begin so
		std::string playState;		// --play-state: --play starts from this slot's save state
		std::string playPatch;		// --play-patch: community patches changed before --play starts, as in the launcher (play.cpp)
		std::string script; // --script: what the player does in --play (play_script.h)
		unsigned drawCapture = 0;	// --draw-capture: Capture Frame on this TV picture's frame (from 2; 0: none)
	};

	// --crash-report: the console's guest lines (diag/GuestCrash.cpp) from a PC signal handler
	int s_crashReportFd = -1;

	void CrashReportWrite(const char* text, size_t length)
	{
		if (s_crashReportFd >= 0)
			(void)!write(s_crashReportFd, text, length);
		(void)!write(STDERR_FILENO, text, length);
	}

	void CrashReportHandler(int signal, siginfo_t* info, void* ctx)
	{
		char text[160];
		const int n = std::snprintf(text, sizeof(text), "==== Cemu stopped: %s ====\n  signal %d, code %d, fault address 0x%016llx\n",
									signal == SIGSEGV ? "SIGSEGV (invalid memory access)" : "SIGBUS (bus error)", signal, info ? info->si_code : 0,
									static_cast<unsigned long long>(info ? reinterpret_cast<uintptr_t>(info->si_addr) : 0));
		if (n > 0)
			CrashReportWrite(text, static_cast<size_t>(std::min<int>(n, sizeof(text) - 1)));
		ps5::crash::HostFault fault;
		fault.hasFaultAddress = info != nullptr;
		fault.faultAddress = info ? reinterpret_cast<uintptr_t>(info->si_addr) : 0;
#if defined(__x86_64__)
		fault.rip = static_cast<uintptr_t>(static_cast<const ucontext_t*>(ctx)->uc_mcontext.gregs[REG_RIP]);
#endif
		ps5::crash::ReportGuest(fault, &CrashReportWrite);
		static const char end[] = "==== end of the report ====\n";
		CrashReportWrite(end, sizeof(end) - 1);
		if (s_crashReportFd >= 0)
			fsync(s_crashReportFd);
		// the default action: the faulting instruction runs again and the process ends on the signal
		struct sigaction sa;
		std::memset(&sa, 0, sizeof(sa));
		sigemptyset(&sa.sa_mask);
		sa.sa_handler = SIG_DFL;
		sigaction(signal, &sa, nullptr);
	}

	bool InstallCrashReport(const std::string& path)
	{
		s_crashReportFd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
		if (s_crashReportFd < 0)
			return false;
		for (const int signal : {SIGSEGV, SIGBUS})
		{
			struct sigaction sa;
			std::memset(&sa, 0, sizeof(sa));
			sigemptyset(&sa.sa_mask);
			sa.sa_flags = SA_SIGINFO;
			sa.sa_sigaction = &CrashReportHandler;
			sigaction(signal, &sa, nullptr);
		}
		return true;
	}

	// The program's gt_wait_compiled (ps5/tests/guest/src/report.h): sets its flag once the function is compiled
	// and no other waits or is in work (several threads compile, so the last one queued need not be done last).
	void AnswerCompileWait(const std::string& line)
	{
		const size_t at = line.find("compile wait function ");
		unsigned function = 0, flag = 0;
		if (at == std::string::npos || std::sscanf(line.c_str() + at, "compile wait function %x flag %x", &function, &flag) != 2)
			return;
		std::thread([function, flag] {
			while (ppcRecompilerInstanceData)
			{
				const auto code = ppcRecompilerInstanceData->ppcRecompilerDirectJumpTable[function / 4];
				if (code != PPCRecompiler_leaveRecompilerCode_unvisited && code != PPCRecompiler_leaveRecompilerCode_visited && !PPCRecompiler_ps5IsBusy())
					break;
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
			memory_writeU32(flag, 1);
		}).detach();
	}

	uint64_t NowNs()
	{
		return static_cast<uint64_t>(
			std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
	}

	// Standard output into a pipe; a thread reads it line by line.
	class OutputTap
	{
	public:
		bool Start()
		{
			int fds[2];
			if (pipe(fds) != 0)
				return false;
			std::fflush(stdout);
			m_realOut = dup(STDOUT_FILENO);
			dup2(fds[1], STDOUT_FILENO);
			close(fds[1]);
			m_readEnd = fds[0];
			m_thread = std::thread([this] { Run(); });
			return true;
		}
		void Stop()
		{
			std::fflush(stdout);
			dup2(m_realOut, STDOUT_FILENO); // the last writer closes: the reader sees the end
			m_thread.join();
			close(m_readEnd);
		}
		ps5::frontend::GuestTestReport& Report() { return m_report; }
		// The report the guest's lines go to (the tap's own by default; none with nullptr).
		void SetTarget(ps5::frontend::GuestTestReport* report) { m_target.store(report); }
		int RealOut() const { return m_realOut; }

	private:
		void Run()
		{
			std::string line;
			char buffer[4096];
			for (;;)
			{
				const ssize_t got = read(m_readEnd, buffer, sizeof(buffer));
				if (got <= 0)
					break;
				const uint64_t now = NowNs();
				for (ssize_t i = 0; i < got; ++i)
				{
					if (buffer[i] != '\n')
					{
						line.push_back(buffer[i]);
						continue;
					}
					Line(line, now);
					line.clear();
				}
			}
			if (!line.empty())
				Line(line, NowNs());
		}
		void Line(const std::string& line, uint64_t now)
		{
			if (ps5::frontend::GuestTestReport* report = m_target.load())
				report->Feed(line, now);
			AnswerCompileWait(line);
			const std::string echo = line + "\n";
			(void)!write(m_realOut, echo.data(), echo.size());
		}

		int m_realOut = -1;
		int m_readEnd = -1;
		std::thread m_thread;
		ps5::frontend::GuestTestReport m_report;
		std::atomic<ps5::frontend::GuestTestReport*> m_target{&m_report};
	};

	bool ParseOptions(int argc, char** argv, Options& o)
	{
		for (int i = 1; i < argc; ++i)
		{
			const std::string a = argv[i];
			auto next = [&](std::string& into) {
				if (i + 1 >= argc)
					return false;
				into = argv[++i];
				return true;
			};
			std::string value;
			if (a == "--rpx" && next(o.rpx))
				continue;
			if (a == "--mode" && next(o.mode))
				continue;
			if (a == "--args" && next(o.args))
				continue;
			if (a == "--work" && next(o.work))
				continue;
			if (a == "--out" && next(o.out))
				continue;
			if (a == "--games" && next(o.games))
				continue;
			if (a == "--input-test")
			{
				o.inputTest = true;
				continue;
			}
			if (a == "--title-test")
			{
				o.titleTest = true;
				continue;
			}
			if (a == "--capture" && next(value))
			{
				o.capture = static_cast<unsigned>(std::stoul(value));
				continue;
			}
			if (a == "--capture-out" && next(o.captureOut))
				continue;
			if (a == "--cycles" && next(value))
			{
				o.cycles = std::max(1u, static_cast<unsigned>(std::stoul(value)));
				continue;
			}
			if (a == "--fault-at" && next(value))
			{
				o.faultAt = static_cast<unsigned>(std::stoul(value));
				continue;
			}
			if (a == "--first-run" && next(o.firstRun))
				continue;
			if (a == "--crash-report" && next(o.crashReport))
				continue;
			if (a == "--no-update")
			{
				o.noUpdate = true;
				continue;
			}
			if (a == "--waiting-at" && next(value))
			{
				o.waitingAt = static_cast<unsigned>(std::stoul(value));
				continue;
			}
			if (a == "--state-save" && next(o.stateSave))
				continue;
			if (a == "--state-load" && next(o.stateLoad))
				continue;
			if (a == "--state-back")
			{
				o.stateBack = true;
				continue;
			}
			if (a == "--state-refused")
			{
				o.stateRefused = true;
				continue;
			}
			if (a == "--state-every" && next(value))
			{
				o.stateEvery = static_cast<unsigned>(std::stoul(value));
				continue;
			}
			if (a == "--state-count" && next(value))
			{
				o.stateCount = static_cast<unsigned>(std::stoul(value));
				continue;
			}
			if (a == "--pause-at" && next(value))
			{
				o.pauseAt = static_cast<unsigned>(std::stoul(value));
				continue;
			}
			if (a == "--dump-code")
			{
				o.dumpCode = true;
				continue;
			}
			if (a == "--stuck-watch")
			{
				o.stuckWatch = true;
				continue;
			}
			if (a == "--hold-title-end" && next(value)) // stays in this part of the title's end; its limit is one second then
			{
				static std::string s_part;
				s_part = value;
				ps5::stuck::g_titleEndLimitMs = 1000;
				ps5::stuck::g_titleEndStepHook = [](const char* what) {
					while (s_part == what)
						::pause();
				};
				continue;
			}
			if (a == "--hold-core-at" && next(value))
			{
				o.holdCoreAt = static_cast<unsigned>(std::stoul(value));
				continue;
			}
			if (a == "--pause-for" && next(value))
			{
				o.pauseFor = static_cast<unsigned>(std::stoul(value));
				continue;
			}
			if (a == "--graphic-pack-folder" && next(value))
			{
				o.packFolder = value;
				continue;
			}
			if (a == "--read" && next(value))
			{
				o.readFile = value;
				continue;
			}
			if (a == "--next-preset" && next(value))
			{
				o.nextPreset = value;
				continue;
			}
			if (a == "--settings" && next(value))
			{
				o.settings = value;
				continue;
			}
			if (a == "--save-close-test") // with --rpx cemu-save-test.rpx (launcher_saves.cpp)
			{
				o.saveCloseTest = true;
				continue;
			}
			if (a == "--covers-test")
			{
				o.coversTest = true;
				continue;
			}
			if (a == "--saves-test")
			{
				o.savesTest = true;
				continue;
			}
			if (a == "--states-folder-test" && next(o.statesFolderTest))
				continue;
			if (a == "--online-from" && next(o.onlineFrom))
				continue;
			if (a == "--update" && next(o.update))
				continue;
			if (a == "--live" && next(o.live))
				continue;
			if (a == "--keep-shaders")
			{
				o.keepShaders = true;
				continue;
			}
			if (a == "--show-gamepad")
			{
				o.showGamePad = true;
				continue;
			}
			if (a == "--shown" && next(value))
			{
				o.shown = static_cast<unsigned>(std::stoul(value));
				continue;
			}
			if (a == "--draw-capture" && next(value))
			{
				o.drawCapture = static_cast<unsigned>(std::stoul(value));
				continue;
			}
			if (a == "--overlay")
			{
				o.overlay = true;
				continue;
			}
			if (a == "--play" && next(value))
			{
				o.play = static_cast<unsigned>(std::stoul(value));
				continue;
			}
			if ((a == "--net" && next(o.net)) || (a == "--phone" && next(o.phone)) || (a == "--loading-out" && next(o.loadingOut)) || (a == "--script" && next(o.script)) || (a == "--play-state" && next(o.playState)) || (a == "--play-patch" && next(o.playPatch)))
				continue;
			if (a == "--touch" && next(value))
			{
				if (std::sscanf(value.c_str(), "%f,%f", &s_touch[0], &s_touch[1]) != 2)
					return false;
				o.touch = true;
				continue;
			}
			if (a == "--output" && next(value)) // the size of the TV's picture, as 3840x2160
			{
				if (std::sscanf(value.c_str(), "%dx%d", &g_hostOutputWidth, &g_hostOutputHeight) != 2 || g_hostOutputWidth < 1 || g_hostOutputHeight < 1)
					return false;
				continue;
			}
			if (a == "--shown-out" && next(o.shownOut))
				continue;
			if (a == "--shown-paused-out" && next(o.shownPausedOut))
				continue;
			if (a == "--timeout" && next(value))
			{
				o.timeout = static_cast<unsigned>(std::stoul(value));
				continue;
			}
			std::fprintf(stderr, "unknown option %s\n", a.c_str());
			return false;
		}
		if (o.capture && o.captureOut.empty())
			return false;
		if (o.shown && o.shownOut.empty())
			return false;
		if (o.drawCapture == 1 || (o.drawCapture && !o.capture))
			return false;
		if (!o.firstRun.empty() && o.firstRun != "copy-fault" && o.firstRun != "renderer-fault" && o.firstRun != "starts-title" && o.firstRun.rfind("stop-after:", 0) != 0 &&
			o.firstRun.rfind("damaged-rpx:", 0) != 0)
			return false;
		if (o.inputTest || !o.statesFolderTest.empty())
			return true;
		return o.titleTest || o.savesTest || o.coversTest ? !o.games.empty() : !o.rpx.empty();
	}

	const char* ProfileMode(const std::string& mode)
	{
		// CPUMode's values (config/CemuConfig.h); GameProfile reads a number or the mode's display name
		if (mode == "interpreter")
			return "0"; // SinglecoreInterpreter
		if (mode == "singlecore")
			return "1"; // SinglecoreRecompiler
		if (mode == "multicore")
			return "3"; // MulticoreRecompiler
		return nullptr;
	}

	// --capture: the Nth TV picture, from LatteRenderTarget_copyToBackbuffer's PS5 hook (the GPU thread)
	// through Cemu's screenshot (RGB, written by Renderer::SaveScreenshot's thread).
	struct Capture
	{
		unsigned want = 0;
		std::string path;
		std::atomic<unsigned> pictures{0};
		std::mutex mutex;
		std::condition_variable written;
		bool done = false;
		bool ok = false;
		int width = 0, height = 0;
		unsigned faultAt = 0; // this run's GPU thread throws at this picture
	};
	Capture s_capture;
	// The GPU thread's PS5 hook (LatteThread.cpp): the error that stopped it.
	std::atomic<bool> s_gpuStopped{false};
	std::string s_gpuStopWhat;
	void OnGpuStop(const char* what)
	{
		s_gpuStopWhat = what;
		s_gpuStopped.store(true);
	}
	// --first-run copy-fault: the GPU thread throws inside the next texture copy (once)
	std::atomic<bool> s_copyFault{false};
	void OnAsyncCopy()
	{
		if (s_copyFault.exchange(false))
			throw std::runtime_error("a test fault in a surface copy (--first-run copy-fault)");
	}

	// --pause-at with --capture: the pictures the GPU thread showed again while the title was paused
	std::atomic<unsigned> s_pausedRedraws{0};

	// --shown, --shown-paused-out: what the TV was given, read back on the GPU thread from the present hook.
	// A copy is recorded into the image's command buffer at one present and read at the next (the command
	// buffer has then been submitted).
	struct Shown
	{
		unsigned want = 0;		  // the swap (LatteGPUState.frameCounter) to write; 0: none
		std::string path, pausedPath;
		unsigned presents = 0, black = 0, pausedPresents = 0;
		bool frameTaken = false, pausedTaken = false;
		std::string pending; // the file the recorded copy goes to ("": none recorded)
		std::atomic<bool> frameDone{false}, pausedDone{false};
		int width = 0, height = 0;
	};
	Shown s_shown;

	bool WritePpm(const std::string& path, const ps5::ui::Image& image)
	{
		FILE* f = std::fopen(path.c_str(), "wb");
		if (!f)
			return false;
		std::fprintf(f, "P6\n%d %d\n255\n", image.width, image.height);
		bool ok = true;
		for (size_t i = 0; i + 3 < image.rgba.size() && ok; i += 4)
			ok = std::fwrite(&image.rgba[i], 1, 3, f) == 3;
		return std::fclose(f) == 0 && ok;
	}

	void FinishShown(VulkanRenderer& vk)
	{
		if (s_shown.pending.empty())
			return;
		ps5::ui::Image image;
		const bool ok = CemuPS5RendererAccess::ReadCapture(vk, image) && WritePpm(s_shown.pending, image);
		CemuPS5RendererAccess::ReleaseCapture(vk);
		std::fflush(stdout);
		std::printf("cemu-guest-host: shown: %s %s (%dx%d)\n", ok ? "written to" : "NOT written to", s_shown.pending.c_str(), image.width, image.height);
		if (ok && s_shown.pending == s_shown.path)
		{
			s_shown.width = image.width;
			s_shown.height = image.height;
			s_shown.frameDone = true;
		}
		if (ok && s_shown.pending == s_shown.pausedPath)
			s_shown.pausedDone = true;
		s_shown.pending.clear();
	}

	void OnTvPresent(bool drawn)
	{
		VulkanRenderer* vk = VulkanRenderer::GetInstance();
		if (!vk)
			return;
		FinishShown(*vk);
		const bool paused = CafeSystem::IsTitlePaused();
		if (paused)
			++s_shown.pausedPresents;
		else if (LatteGPUState.frameCounter > 0)
		{
			++s_shown.presents;
			if (!drawn)
				++s_shown.black;
		}
		if (!paused && s_shown.want && !s_shown.frameTaken && LatteGPUState.frameCounter == s_shown.want)
		{
			s_shown.frameTaken = true;
			if (CemuPS5RendererAccess::CaptureFrame(*vk))
				s_shown.pending = s_shown.path;
		}
		else if (paused && !s_shown.pausedPath.empty() && !s_shown.pausedTaken && s_shown.pausedPresents == 5)
		{
			s_shown.pausedTaken = true;
			if (CemuPS5RendererAccess::CaptureFrame(*vk))
				s_shown.pending = s_shown.pausedPath;
		}
	}

	// The last TV picture's size, as the game made it and as it was rendered (a graphic pack's
	// TextureRedefine renders it at another size): width << 16 | height
	std::atomic<uint32> s_tvNativeSize{0}, s_tvRenderSize{0};

	std::atomic<unsigned> s_drawCaptureAt{0}; // --draw-capture

	void DrawTouch(bool)
	{
		if (const uint64 rect = g_ps5PadPictureRect.load())
			ps5::ui::DrawTouchCursor(ImGui::GetForegroundDrawList(), rect, s_touch[0], s_touch[1], ImGui::GetIO().DisplaySize.y);
	}

	void OnBackbuffer(LatteTextureView* view, bool isPadView)
	{
		if (isPadView)
			return;
		// The last picture again while the title is paused: not one of the program's. While a state is made the title is
		// paused, too, but the GPU still finishes the pictures it was given.
		static uint64_t s_sent = 0;
		const uint64_t sent = g_ps5ScanPictures[LatteGPUState.isDRCPrimary ? 1 : 0];
		const bool isLast = std::exchange(s_sent, sent) == sent;
		if (isLast || (!s_usesStates && CafeSystem::IsTitlePaused())) // (isLast: the pause can end while the picture is drawn)
		{
			s_pausedRedraws.fetch_add(1);
			return;
		}
		if (view && view->baseTexture)
		{
			sint32 w = 0, h = 0;
			view->baseTexture->GetEffectiveSize(w, h, 0);
			s_tvNativeSize.store(static_cast<uint32>(view->baseTexture->width) << 16 | static_cast<uint32>(view->baseTexture->height & 0xFFFF));
			s_tvRenderSize.store(static_cast<uint32>(w) << 16 | static_cast<uint32>(h & 0xFFFF));
		}
		const unsigned n = s_capture.pictures.fetch_add(1) + 1;
		if (s_drawCaptureAt.load() == n + 1)
		{
			// asked for in the frame before, as the In-Game Menu's Capture Frame is
			std::string error;
			const std::string folder = ps5::vulkan::drawcapture::Request(error);
			std::printf("cemu-guest-host: frame capture: %s\n", folder.empty() ? error.c_str() : folder.c_str());
			std::fflush(stdout);
		}
		if (n == s_capture.faultAt)
			throw std::runtime_error(fmt::format("a test fault at TV picture {} (--fault-at)", n));
		if (n != s_capture.want)
			return;
		g_renderer->RequestScreenshot([](const std::vector<uint8>& rgb, int width, int height, bool) -> std::optional<std::string> {
			bool ok = false;
			if (FILE* f = std::fopen(s_capture.path.c_str(), "wb"))
			{
				std::fprintf(f, "P6\n%d %d\n255\n", width, height);
				ok = std::fwrite(rgb.data(), 1, rgb.size(), f) == rgb.size();
				ok = std::fclose(f) == 0 && ok;
			}
			std::lock_guard lock(s_capture.mutex);
			s_capture.done = true;
			s_capture.ok = ok;
			s_capture.width = width;
			s_capture.height = height;
			s_capture.written.notify_all();
			return std::nullopt;
		});
	}

	// Cemu's VulkanRenderer on the PC's driver, made as the console's launcher makes it (frontend/
	// LauncherDisplay.cpp); the GPU thread initializes it and deletes it at the title's end.
	bool MakeVulkanRenderer()
	{
		try
		{
			g_renderer = std::make_unique<VulkanRenderer>();
			VulkanRenderer::GetInstance()->InitializeSurface({g_hostOutputWidth, g_hostOutputHeight}, true);
		}
		catch (const std::exception& ex)
		{
			std::fprintf(stderr, "cemu-guest-host: the renderer could not be made: %s\n", ex.what());
			g_renderer.reset();
			return false;
		}
		std::fflush(stdout);
		std::printf("cemu-guest-host: Vulkan renderer on %s\n", VulkanRenderer::GetInstance()->GetDeviceName().c_str());
		return true;
	}

	uint64_t ResidentKiB()
	{
		long pages = 0, resident = 0;
		if (FILE* f = std::fopen("/proc/self/statm", "r"))
		{
			if (std::fscanf(f, "%ld %ld", &pages, &resident) != 2)
				resident = 0;
			std::fclose(f);
		}
		return static_cast<uint64_t>(resident) * static_cast<uint64_t>(sysconf(_SC_PAGESIZE)) / 1024;
	}

	std::vector<uint8> ReadFileBytes(const std::string& path)
	{
		std::ifstream in(path, std::ios::binary);
		return std::vector<uint8>((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
	}

	// The PC's start-up (CemuApp::OnInit, CemuCommonInit) without the window, the title list and
	// the network settings, as the console's frontend/Init.cpp keeps it.
	bool HeadlessInit(const fs::path& work, const std::string& games, const std::string& packFolder = {}, const std::string& settings = {})
	{
		std::set<fs::path> failed;
		ActiveSettings::SetPaths(true, work / "cemu-guest-host", work, work / "config", work / "cache", work, failed);
		if (!failed.empty())
			return false;
		std::error_code ec;
		for (const fs::path& folder : {work / "config" / "gameProfiles", work / "cache", work / "mlc01" / "sys", work / "mlc01" / "usr" / "title",
									   work / "graphicPacks"})
			fs::create_directories(folder, ec);
		GetConfigHandle().SetFilename(ActiveSettings::GetConfigPath("settings.xml").generic_wstring());
		if (settings.empty())
			GetConfigHandle().Save();
		else
			fs::copy_file(_utf8ToPath(settings), work / "config" / "settings.xml", fs::copy_options::overwrite_existing);
		ActiveSettings::Init();
		cemuLog_createLogFile(false);
		AES128_init();
		PPCTimer_init();
		ExceptionHandler_Init();
		GetConfigHandle().Load();
		IAudioAPI::InitializeStatic();
		IAudioInputAPI::InitializeStatic();
		// the console's Graphic Pack Folders (GraphicPack2.cpp's PS5 hunk), then LoadAll
		if (!packFolder.empty())
			g_ps5GraphicPackFolders.push_back(fs::absolute(_utf8ToPath(packFolder)));
		GraphicPack2::LoadAll();
		size_t packsOn = 0;
		for (const auto& pack : GraphicPack2::GetGraphicPacks())
		{
			packsOn += pack->IsEnabled() ? 1 : 0;
		}
		if (!packFolder.empty())
			std::printf("cemu-guest-host: graphic packs: %zu loaded, %zu on\n", GraphicPack2::GetGraphicPacks().size(), packsOn);
		InputManager::instance().load();
		CafeSystem::Initialize();
		if (!games.empty())
		{
			// CemuCommonInit's title and save lists (frontend/Init.cpp's order)
			CafeTitleList::Initialize(ActiveSettings::GetUserDataPath("title_list_cache.xml"));
			CafeTitleList::AddScanPath(_utf8ToPath(games));
			CafeTitleList::SetMLCPath(ActiveSettings::GetMlcPath());
			CafeTitleList::Refresh();
			CafeSaveList::Initialize();
			CafeSaveList::SetMLCPath(ActiveSettings::GetMlcPath());
			CafeSaveList::Refresh();
		}
		return true;
	}

	// --title-test: Debug > Title Mount Test on the PC.
	int TitleTest(OutputTap& tap, unsigned timeout)
	{
		ps5::frontend::TitleTestOptions options;
		options.timeoutSeconds = timeout;
		options.line = [](const std::string& line) { std::printf("%s\n", line.c_str()); std::fflush(stdout); };
		options.attachReport = [&tap](ps5::frontend::GuestTestReport* report) { tap.SetTarget(report); };
		tap.SetTarget(nullptr);
		const ps5::frontend::TitleTestResult result = ps5::frontend::RunTitleMountTest(options);
		tap.Stop();
		CafeTitleList::JoinRefresh();
		CafeSystem::Shutdown();
		std::fflush(stdout);
		_exit(result.Passed() ? 0 : 1);
	}
}

namespace
{
	// --state-save, --state-every, --state-count, --state-load, --state-back, --state-refused
	class StateRun
	{
	  public:
		explicit StateRun(const Options& options, std::function<void(uint64_t)> wentBack = {}) : o(options), m_wentBack(std::move(wentBack))
		{
			if (!m_loaded)
				SaveState::HoldNextTitle();
			s_usesStates = o.UsesStates();
			if (s_usesStates)
				g_ps5GpuPausedHook = [] { return CafeSystem::IsTitlePaused(); }; // as the frontend's game session sets it
		}

		bool Right() const { return m_ok && m_loaded && (o.stateSave.empty() || m_made == o.stateCount); }

		// from the host's main thread, over and over; true ends the run
		bool Poll()
		{
			if (!m_loaded)
			{
				if (!SaveState::TitleWaits())
					return false;
				const std::string why = SaveState::Load(_utf8ToPath(o.stateLoad));
				std::printf("cemu-guest-host: state: %s%s\n", why.empty() ? "loaded" : "not loaded: ", why.c_str());
				std::fflush(stdout);
				m_loaded = true;
				if (why.empty() == o.stateRefused)
				{
					m_ok = false;
					return true;
				}
				if (!o.stateSave.empty() && o.stateEvery == 0) // before any of its threads has run
				{
					const std::string again = SaveState::Save(_utf8ToPath(o.stateSave + ".1"));
					m_ok = again.empty();
					m_made = o.stateCount;
					std::printf("cemu-guest-host: state: saved again%s%s\n", again.empty() ? "" : ": FAILED: ", again.c_str());
				}
				CafeSystem::ResumeTitle();
				return false;
			}
			if (o.stateSave.empty() || m_made >= o.stateCount || coreinit::OSGetSchedulerThreads().empty() || (o.capture && !g_ps5ScanPictures[0]))
				return false; // (a graphics program: from its first picture on)
			const uint64_t now = NowNs();
			if (m_next == 0)
				m_next = now + uint64_t(o.stateEvery) * 1000000ull;
			if (now < m_next)
				return false;
			m_next += uint64_t(o.stateEvery) * 1000000ull;
			if (o.capture)
				CafeSystem::PauseTitle(); // until the pictures are counted: a state leaves a paused title paused
			const std::string why = SaveState::Save(_utf8ToPath(fmt::format("{}.{}", o.stateSave, ++m_made)));
			const uint64_t pictures = g_ps5ScanPictures[0]; // the game sent these to the TV: the GPU had done all it was given
			if (o.capture)
				CafeSystem::ResumeTitle();
			if (m_made == 1)
				m_firstAt = pictures;
			if (!why.empty())
			{
				std::printf("cemu-guest-host: state %u: FAILED: %s\n", m_made, why.c_str());
				m_ok = false;
			}
			else if (o.capture)
				std::printf("cemu-guest-host: state %u: made after %llu pictures\n", m_made, (unsigned long long)pictures);
			if (o.stateBack && m_made == o.stateCount)
			{
				CafeSystem::PauseTitle();
				const std::string back = SaveState::Load(_utf8ToPath(o.stateSave + ".1"));
				if (m_wentBack) // (the GPU has done everything here, too)
					m_wentBack(g_ps5ScanPictures[0] - m_firstAt);
				CafeSystem::ResumeTitle();
				std::printf("cemu-guest-host: state: back to the first%s%s\n", back.empty() ? "" : ": FAILED: ", back.c_str());
				m_ok = m_ok && back.empty();
			}
			return false;
		}

	  private:
		const Options& o;
		std::function<void(uint64_t)> m_wentBack; // with how many pictures there are more than when the first was made
		bool m_ok = true, m_loaded = o.stateLoad.empty();
		unsigned m_made = 0;
		uint64_t m_next = 0, m_firstAt = 0;
	};

	// --capture: the program on Cemu's VulkanRenderer, C runs, each picture written and compared with the first.
	int CaptureRuns(const Options& o, const fs::path& rpx)
	{
		GetConfig().async_compile = false;
		if (o.shown || !o.shownPausedOut.empty())
			GetConfig().notification.shader_compiling = false; // what the TV shows is compared whole: no timed notice on it
		if (o.overlay)
		{
			LatteOverlay_init(); // as Init.cpp
			GetConfig().overlay.position = ScreenPosition::kTopLeft;
			GetConfig().overlay.fps = GetConfig().overlay.drawcalls = true;
			GetConfig().overlay.ram_usage = false;
		}
		g_ps5BackbufferHook = OnBackbuffer;
		if (o.touch)
			g_ps5OverlayHook = DrawTouch;
		g_ps5GpuStopHook = OnGpuStop;
		g_ps5AsyncCopyHook = OnAsyncCopy;
		g_ps5TvPresentHook = OnTvPresent;
		WindowSystem::Create();
		if (!InitializeGlobalVulkan())
		{
			std::fprintf(stderr, "cemu-guest-host: Vulkan did not start\n");
			return 2;
		}
		OutputTap tap;
		if (!tap.Start())
			return 2;
		tap.SetTarget(nullptr); // the graphics program's lines are not the CPU test's
		bool passed = true;
		std::vector<uint8> first;
		const uint64_t residentStart = ResidentKiB();
		uint64_t residentFirst = 0;
		for (unsigned cycle = 1; cycle <= o.cycles && passed; ++cycle)
		{
			const bool faultRun = cycle == 1 && o.faultAt > 0;
			const std::string firstRun = cycle == 1 ? o.firstRun : std::string();
			const unsigned firstCompared = o.faultAt > 0 || !o.firstRun.empty() ? 2 : 1;
			std::string path = o.captureOut;
			if (cycle > 1)
			{
				const size_t dot = path.find_last_of('.');
				path = dot == std::string::npos ? fmt::format("{}.{}", path, cycle) : fmt::format("{}.{}{}", path.substr(0, dot), cycle, path.substr(dot));
			}
			{
				std::lock_guard lock(s_capture.mutex);
				s_capture.want = o.capture;
				s_capture.path = path;
				s_capture.pictures = 0;
				s_capture.done = s_capture.ok = false;
				s_capture.width = s_capture.height = 0;
				s_capture.faultAt = faultRun ? o.faultAt : 0;
			}
			s_drawCaptureAt.store(cycle == 1 ? o.drawCapture : 0);
			s_gpuStopped.store(false);
			s_copyFault.store(firstRun == "copy-fault");
			s_shown.want = cycle == 1 ? o.shown : 0;
			s_shown.path = o.shownOut;
			s_shown.pausedPath = cycle == 1 ? o.shownPausedOut : std::string();
			s_shown.presents = s_shown.black = s_shown.pausedPresents = 0;
			s_shown.frameTaken = s_shown.pausedTaken = false;
			s_shown.frameDone = s_shown.pausedDone = false;
			s_shown.pending.clear();
			ps5::frontend::GuestRunOptions run;
			run.program = firstRun.rfind("damaged-rpx:", 0) == 0 ? firstRun.substr(12) : _pathToUtf8(rpx);
			run.arguments = firstRun == "copy-fault" ? o.args + " copy=1" : firstRun == "starts-title" ? o.args + " relaunch=1" : o.args;
			run.timeoutSeconds = o.timeout;
			if (firstRun == "renderer-fault")
			{
				// as the console's game session makes it: after the preparation (GameSession.cpp's afterPrepare)
				run.headlessIfNone = false;
				run.afterPrepare = [] {
					try
					{
						g_renderer = std::make_unique<VulkanRenderer>();
						throw std::runtime_error("a test fault before the renderer's surface (--first-run renderer-fault)");
					}
					catch (const std::exception& ex)
					{
						std::fflush(stdout);
						std::printf("cemu-guest-host: run 1: the renderer could not be made: %s\n", ex.what());
						g_renderer.reset(); // never initialized: deleted unused
						return false;
					}
				};
			}
			else if (!MakeVulkanRenderer())
				return 2;
			if (firstRun.rfind("stop-after:", 0) == 0)
			{
				const auto after = std::chrono::milliseconds(std::stoul(firstRun.substr(11)));
				run.poll = [after, start = std::optional<std::chrono::steady_clock::time_point>()]() mutable {
					if (!start)
						start = std::chrono::steady_clock::now() - std::chrono::milliseconds(16); // the first poll comes 16 ms after the launch
					return std::chrono::steady_clock::now() - *start >= after || s_gpuStopped.load();
				};
			}
			else if (o.pauseAt && cycle == 1)
			{
				// the quick menu's pause in the middle of the scene: the last picture is shown again while
				// paused, and after the resume the program's picture N is the reference's
				g_ps5GpuPausedHook = [] { return CafeSystem::IsTitlePaused(); };
				s_pausedRedraws = 0;
				const bool gamePad = std::getenv("CEMU_TEST_PAD_OUT") != nullptr; // what a real GamePad shows meanwhile (phone/PhoneGamePad.cpp)
				if (gamePad)
					ps5::phone::GameStarts();
				run.poll = [&o, gamePad, start = std::optional<std::chrono::steady_clock::time_point>(), paused = false]() mutable {
					const auto now = std::chrono::steady_clock::now();
					if (!start && s_capture.pictures.load()) // from the first picture on: a busy PC may take longer to it than pauseAt
						start = now;
					if (!start)
						return s_gpuStopped.load();
					const auto at = std::chrono::milliseconds(o.pauseAt), until = at + std::chrono::milliseconds(o.pauseFor);
					if (!paused && now - *start >= at && now - *start < until)
					{
						if (gamePad)
							ps5::phone::MirrorMenu(true);
						paused = CafeSystem::PauseTitle();
					}
					else if (paused && now - *start >= until)
					{
						if (gamePad)
							ps5::phone::MirrorMenu(false);
						CafeSystem::ResumeTitle();
						paused = false;
						std::fflush(stdout);
						std::printf("cemu-guest-host: pause: %u ms paused, the last picture shown %u times\n", o.pauseFor, s_pausedRedraws.load());
					}
					return s_gpuStopped.load();
				};
			}
			else if (o.waitingAt)
				run.poll = [&o, start = std::optional<std::chrono::steady_clock::time_point>(), told = false]() mutable {
					const auto now = std::chrono::steady_clock::now();
					if (!start)
						start = now;
					if (!told && now - *start >= std::chrono::milliseconds(o.waitingAt))
					{
						told = true;
						ps5::crash::ReportWaiting([](const char* text, size_t length) { std::printf("cemu-guest-host: waiting: %.*s", static_cast<int>(length), text); });
						std::fflush(stdout);
					}
					return s_gpuStopped.load();
				};
			else
				run.poll = [] { return s_gpuStopped.load(); };
			// picture --capture is one after the way back, too
			StateRun states(o, [&o](uint64_t more) {
				std::lock_guard lock(s_capture.mutex);
				s_capture.want = o.capture + static_cast<unsigned>(more);
			});
			if (o.stateBack)
				s_capture.want = ~0u;
			if (o.UsesStates())
				run.poll = [&states, inner = run.poll] { return states.Poll() || inner(); };
			run.testProgram = !o.keepShaders;
			bool packFileSeen = false;
			constexpr const char* kPackFile = "/vol/content/pack-file.txt"; // gfx-pack-games
			if (!o.packFolder.empty())
				run.poll = [inner = run.poll, &packFileSeen] {
					packFileSeen = packFileSeen || fsc_doesFileExist(kPackFile);
					return inner();
				};
			std::string readText = "not there";
			if (!o.readFile.empty())
				run.poll = [inner = run.poll, &readText, &o] {
					if (const auto data = fsc_extractFile(o.readFile.c_str()))
						readText.assign(data->begin(), data->end());
					return inner();
				};
			if (o.showGamePad)
			{
				// the In-Game Menu's screen switch, from the first poll on (Cemu's toggle screen)
				run.poll = [inner = run.poll] {
					LatteGPUState.isDRCPrimary = true;
					return inner();
				};
			}
			// the boot log's "perf:" lines of the whole run (run-gfx-test.py reads them)
			ps5::perf::Reporter perf([](const std::string& line) { std::printf("cemu-guest-host: %s\n", line.c_str()); });
			perf.Restart();
			const ps5::frontend::GuestRunResult result = ps5::frontend::RunGuestProgram(run);
			perf.Report();
			PS5_ShaderCacheSummary("new since then, to the title's end");
			g_ps5GpuPausedHook = nullptr;
			// A renderer the GPU thread never ran (the launch ended before it) is released here, as the
			// console's game session releases it (GameSession.cpp): deleted without having been initialized.
			const bool releasedHere = g_renderer != nullptr && !result.launchError.empty();
			if (releasedHere)
				g_renderer.reset();
			if (!firstRun.empty())
			{
				const bool rendererGone = !g_renderer;
				const bool running = CafeSystem::IsTitleRunning();
				bool ok = rendererGone && !running;
				std::string what;
				if (firstRun == "copy-fault")
				{
					ok = ok && s_gpuStopped.load() && result.stopped;
					what = fmt::format("the GPU thread {} ({}); the title {}", s_gpuStopped.load() ? "stopped on the copy fault" : "did NOT stop",
									   s_gpuStopWhat, result.stopped ? "was stopped" : result.exited ? "EXITED by itself" : "was NOT stopped");
				}
				else if (firstRun == "starts-title")
				{
					ok = ok && !result.exited && result.startsTitle != 0;
					what = fmt::format("the title asked for {:016x} to be started{}", result.startsTitle, result.exited ? " and EXITED" : "");
				}
				else if (firstRun == "renderer-fault")
				{
					ok = ok && result.prepared && !result.launched;
					what = fmt::format("{}", result.prepared && !result.launched ? "prepared, not launched, taken down" : "NOT as expected");
				}
				else if (firstRun.rfind("damaged-rpx:", 0) == 0)
				{
					ok = ok && !result.exited && !result.launchError.empty();
					what = fmt::format("the launch ended: {}", result.launchError.empty() ? "NO REASON GIVEN" : result.launchError);
				}
				else
				{
					ok = ok && (result.stopped || result.exited);
					what = fmt::format("the title {} after {:.3f} s{}", result.stopped ? "was stopped" : result.exited ? "EXITED by itself" : "was NOT stopped",
									   result.seconds, s_gpuStopped.load() ? " (the GPU thread stopped on an error)" : "");
				}
				std::fflush(stdout);
				std::printf("cemu-guest-host: run 1 (%s): %s; title %s; renderer %s: %s\n", firstRun.c_str(), what.c_str(), running ? "STILL RUNNING" : "shut down",
							rendererGone ? (releasedHere ? "never initialized, deleted" : "deleted") : "NOT deleted", ok ? "as expected" : "NOT AS EXPECTED");
				passed = ok;
				continue;
			}
			if (faultRun)
			{
				const bool rendererGone = !g_renderer;
				std::fflush(stdout);
				std::printf("cemu-guest-host: run 1: the GPU thread %s (%s); the title %s after %.1f s; renderer %s\n",
							s_gpuStopped.load() ? "stopped on the fault" : "did NOT stop", s_gpuStopWhat.c_str(),
							result.stopped ? "was stopped" : result.exited ? "EXITED by itself" : "was NOT stopped", result.seconds,
							rendererGone ? "deleted" : "NOT deleted");
				passed = s_gpuStopped.load() && result.stopped && rendererGone;
				continue;
			}
			bool captured = true; // --shown alone: no picture of Cemu's screenshot asked for
			if (o.capture)
			{
				std::unique_lock lock(s_capture.mutex);
				s_capture.written.wait_for(lock, std::chrono::seconds(10), [] { return s_capture.done; });
				captured = s_capture.done && s_capture.ok;
			}
			const bool rendererGone = !g_renderer; // the GPU thread deleted it at the title's end
			std::fflush(stdout);
			{
				constexpr auto kData = static_cast<size_t>(ps5::perf::Work::TextureData);
				const double ms = ps5::perf::g_workNs[kData].exchange(0) / 1e6;
				const auto times = ps5::perf::g_workTimes[kData].exchange(0);
				std::printf("cemu-guest-host: textures: %.1f ms for the data of %llu slices\n", ms, static_cast<unsigned long long>(times));
			}
			if (o.capture)
				std::printf("cemu-guest-host: run %u: %s, mode %s (%s), %s, %.1f s; TV picture %u of %u %s %s (%dx%d); renderer %s\n", cycle,
							run.program.c_str(), o.mode.c_str(), result.cpuMode, !result.prepared ? "did not load" : result.exited ? "exited" : "TIME LIMIT",
							result.seconds, o.capture, s_capture.pictures.load(), captured ? "written to" : "NOT written to", path.c_str(), s_capture.width,
							s_capture.height, rendererGone ? "deleted" : "NOT deleted");
			else
				std::printf("cemu-guest-host: run %u: %s, mode %s (%s), %s, %.1f s; %u TV pictures; renderer %s\n", cycle, run.program.c_str(),
							o.mode.c_str(), result.cpuMode, !result.prepared ? "did not load" : result.exited ? "exited" : "TIME LIMIT", result.seconds,
							s_capture.pictures.load(), rendererGone ? "deleted" : "NOT deleted");
			passed = result.exited && captured && rendererGone && states.Right();
			if (o.drawCapture && cycle == 1)
			{
				std::string message = "it did NOT end";
				bool whole = false;
				ps5::vulkan::drawcapture::TakeResult(message, whole);
				ps5::vulkan::drawcapture::Cancel();
				std::printf("cemu-guest-host: frame capture %s: %s\n", whole ? "done" : "NOT whole", message.c_str());
				passed = passed && whole;
			}
			if (cycle == 1 && (o.shown || !o.shownPausedOut.empty()))
			{
				std::printf("cemu-guest-host: shown: %s screen on the TV; %u TV images after the first swap, %u of them black (nothing drawn into them); "
							"%u while paused; swap %u's image %s, the paused image %s\n",
							o.showGamePad ? "the GamePad's" : "the TV's", s_shown.presents, s_shown.black, s_shown.pausedPresents, o.shown,
							s_shown.frameDone ? "written" : "NOT written", o.shownPausedOut.empty() ? "not asked for" : s_shown.pausedDone ? "written" : "NOT written");
				passed = passed && (!o.shown || s_shown.frameDone) && (o.shownPausedOut.empty() || s_shown.pausedDone);
			}
			if (!o.packFolder.empty())
			{
				const uint32 native = s_tvNativeSize.load(), rendered = s_tvRenderSize.load();
				std::printf("cemu-guest-host: graphic packs: the TV picture is %ux%u, rendered at %ux%u; a pack's file %s before the title's end, %s after it\n",
							native >> 16, native & 0xFFFF, rendered >> 16, rendered & 0xFFFF, packFileSeen ? "there" : "not there",
							fsc_doesFileExist(kPackFile) ? "there" : "not there");
			}
			if (!o.readFile.empty())
				std::printf("cemu-guest-host: title %016llx read %s: %s; %s after the title's end\n", static_cast<unsigned long long>(CafeSystem::GetForegroundTitleId()),
							o.readFile.c_str(), readText.c_str(), fsc_doesFileExist(o.readFile.c_str()) ? "there" : "not there");
			if (!o.nextPreset.empty() && cycle == 1)
				for (const auto& pack : GraphicPack2::GetGraphicPacks())
					pack->SetActivePreset(o.nextPreset);
			if (o.pauseAt && cycle == 1 && s_pausedRedraws.load() < 10)
			{
				std::printf("cemu-guest-host: pause: the last picture was shown only %u times while paused\n", s_pausedRedraws.load());
				passed = false;
			}
			if (passed && o.cycles > 1)
			{
				const std::vector<uint8> picture = ReadFileBytes(path);
				if (cycle == firstCompared)
					first = picture;
				const bool same = picture == first;
				passed = same;
				const uint64_t resident = ResidentKiB();
				if (cycle == firstCompared)
					residentFirst = resident;
				std::printf("cemu-guest-host: run %u: picture %s run %u's; resident memory %llu MiB (%+lld MiB since run %u, %+lld MiB since the start)\n",
							cycle, same ? "is" : "is NOT", firstCompared, static_cast<unsigned long long>(resident >> 10),
							(static_cast<long long>(resident) - static_cast<long long>(residentFirst)) / 1024, firstCompared,
							(static_cast<long long>(resident) - static_cast<long long>(residentStart)) / 1024);
			}
		}
		tap.Stop();
#if defined(CEMU_PS5_ABI_ON_HOST)
		const ps5::cpu::AbiThunkStats thunks = ps5::cpu::GetAbiThunkStats();
		std::printf("cemu-guest-host: PS5 ABI path: %u host-call thunks in %u chunks, %llu lookups\n", thunks.thunks, thunks.chunks,
					static_cast<unsigned long long>(thunks.lookups));
#endif
		g_ps5BackbufferHook = nullptr;
		g_ps5TvPresentHook = nullptr;
		CafeSystem::Shutdown();
		std::fflush(stdout);
		_exit(passed ? 0 : 1);
	}
}

#undef Always // X11's macro
#include "frontend/AccountServices.h"
#include "frontend/GameSettingsFile.h"
#include "frontend/InputSetup.h"
#include "frontend/RealGamePad.h"
#include "frontend/RemotePads.h"
#include "gamepad/Session.h"
#include "input/WiiRemotes.h"
#include "ui/DrawKit.h"
#include "ui/GameSettings.h"
#include "Cafe/Account/Account.h"
#include "../../FakeBluetooth.h"

namespace ps5::frontend
{
	extern std::shared_ptr<ps5::gamepad::Session> g_testGamePad; // RealGamePad.cpp
}

namespace
{
	// --input-test: Cemu's input system with the PS5 pad controller on a stand-in pad (the console's
	// pad hub on the console): the default mapping, a press, the sticks, the touch screen, the motors,
	// and the profile written and read back as Cemu writes controllerN.xml.
	class FakePad final : public ps5::input::IPadSource
	{
	public:
		ps5::input::PadFrame frame, second; // DualSense 1 and 2
		std::vector<ps5::input::MotionSample> motion;
		uint8_t large = 0, small = 0;
		bool Frame(int slot, ps5::input::PadFrame& out) override
		{
			if (slot > 1)
				return false;
			out = slot ? second : frame;
			return true;
		}
		int TakeMotion(int slot, ps5::input::MotionSample* out, int capacity) override
		{
			if (slot != 0)
				return 0;
			const int n = std::min<int>(capacity, static_cast<int>(motion.size()));
			for (int i = 0; i < n; ++i)
				out[i] = motion[i];
			motion.clear();
			return n;
		}
		void SetRumble(int slot, uint8_t l, uint8_t s) override
		{
			if (slot != 0)
				return;
			large = l;
			small = s;
		}
		ps5::input::TouchConfig Touch(int) const override { return {}; }
	};

	// Input settings as the launcher has them (frontend/InputSetup.cpp): a player's second controller and the
	// named profiles. The accounts (frontend/AccountServices.cpp): a rename games see, a Mii file, a save.
	// A real GamePad while a game runs: the game's GamePad is that one alone, and the DualSense that was it plays beside it.
	struct TestGamePad final : ps5::gamepad::Session
	{
		std::atomic<bool> there{true};
		std::atomic<bool> vibrates{false};
		std::mutex mutex;
		ps5::gamepad::Input input;
		void Connected(bool) override {}
		void Datagram(uint16_t, uint16_t, std::span<const uint8_t>) override {}
		bool Ready() const override { return there; }
		bool Latest(ps5::gamepad::Input& out) const override
		{
			std::lock_guard lock(const_cast<std::mutex&>(mutex));
			out = input;
			return there;
		}
		bool WantPicture() const override { return false; }
		void Give(const uint8_t*, int, int, std::atomic<bool>* inUse) override { inUse->store(false); }
		void Withdraw() override {}
		void Sound(std::span<const int16_t>) override {}
		void Vibrate(bool on) override { vibrates = on; }
		Stats TakeStats() override { return {}; }
	};

	template<typename Check>
	void RealGamePadTest(FakePad& pad, Check&& check)
	{
		using namespace ps5::frontend;
		constexpr uint32 kA = 0x8000, kB = 0x4000, kPlus = 0x0008, kHomeBit = 0x0002;
		auto& manager = InputManager::instance();
		for (int player = 0; player < 8; ++player)
			manager.delete_controller(player);
		pad.frame = {};
		pad.frame.connected = true;
		EnsureDefaultControllers("the GamePad's test");
		const auto real = std::make_shared<TestGamePad>();
		g_testGamePad = real;
		ps5::phone::GameStarts();
		RealGamePadGame(true);
		const auto vpad = manager.get_vpad_controller(0);
		check(vpad != nullptr, "GamePad: player 1 has it");
		if (!vpad)
			return;
		const auto press = [&](uint32 buttons) { std::lock_guard lock(real->mutex); real->input.buttons = buttons; };
		const auto read = [&] {
			std::this_thread::sleep_for(std::chrono::milliseconds(30)); // Cemu's input thread looks at the DualSense
			VPADStatus_t status{};
			vpad->VPADRead(status, {});
			return status;
		};
		const auto menu = [&] { ps5::ui::PadState state; AddRemotes(state, 0.f, false); return state.buttons; };
		// whose buttons the pages show
		const auto shown = [&](bool first) { ps5::ui::PadState state; state.first = first; AddRemotes(state, 0.f, false); return ps5::ui::kit::WiiUButtons(); };
		check(shown(false), "GamePad: connected, the pages show its buttons");
		check(!shown(true) && !shown(false), "GamePad: the DualSense used, they show that one's from then on");
		press(kA);
		check(shown(false) && shown(true), "GamePad: used again, its own");
		press(0);
		real->there = false;
		check(!shown(false), "GamePad: gone, the DualSense's");
		real->there = true;
		(void)read(); // nothing held: what started the game is let go
		pad.frame.buttons = 1u << ps5::input::kCross;
		pad.frame.lx = 1.f;
		auto status = read();
		check((status.hold & 0xFFFC) == 0 && std::fabs((float)status.leftStick.x) < 0.01f, "GamePad: the DualSense's buttons and stick are not the GamePad's");
		press(kA);
		{
			std::lock_guard lock(real->mutex);
			real->input.leftX = -1.f;
			real->input.touched = true;
			real->input.touchX = real->input.touchY = 0.5f;
		}
		pad.frame.buttons = 0;
		status = read();
		check((status.hold & kA) != 0 && (float)status.leftStick.x < -0.9f, "GamePad: its own are");
		check(status.tpData.touch == kTpTouchOn, "GamePad: its touch screen is");
		{
			ps5::ui::PadState pages;
			AddRemotes(pages, 0.f, false);
			check(pages.touch.down && !pages.touch.pad && pages.touch.x == 0.5f && pages.touch.y == 0.5f, "GamePad: the pages see the finger on its screen");
		}
		{
			std::lock_guard lock(real->mutex);
			real->input.leftX = 0.f;
			real->input.touched = false;
		}
		pad.frame.lx = 0.f;
		press(kPlus);
		status = read();
		check((status.hold & kPlus) != 0 && menu() == 0, "GamePad: + is the game's and opens no menu");
		press(kHomeBit);
		check(menu() == ps5::ui::kHome && (read().hold & 0xFFFC) == 0, "GamePad: HOME opens the menu and is not the game's");
		// the menu over the game
		BlockRealGamePad(true);
		press(kB);
		status = read();
		check((status.hold & 0xFFFC) == 0 && menu() == ps5::ui::kCircle, "GamePad: with the menu open B is the menu's");
		BlockRealGamePad(false);
		check((read().hold & 0xFFFC) == 0, "GamePad: the B that closed it is not the game's");
		press(0);
		(void)read();
		press(kB);
		check((read().hold & kB) != 0, "GamePad: pressed again it is");
		press(kPlus);
		BlockRealGamePad(true, true);
		check(menu() == ps5::ui::kOptions, "GamePad: on the software keyboard + is Done");
		BlockRealGamePad(false);
		press(0);
		(void)read();

		// the DualSense beside it
		const auto tick = [&](int times) { for (int i = 0; i < times; ++i) { std::this_thread::sleep_for(std::chrono::milliseconds(255)); RemotesTick(); } };
		pad.frame.buttons = 1u << ps5::input::kCross;
		tick(1);
		check(!manager.get_controller(3), "GamePad: not while a button of the DualSense is held, which would be dead then");
		pad.frame.buttons = 0;
		tick(1);
		const auto beside = manager.get_controller(3);
		check(beside && beside->type() == EmulatedController::Pro, "GamePad: the DualSense is a Pro Controller of player 4");
		pad.frame.buttons = 1u << ps5::input::kCross;
		(void)read();
		if (beside)
			beside->controllers_update_states(); // as a game's reading of it does
		check(beside && (beside->is_mapping_down(ProController::kButtonId_A) || beside->is_mapping_down(ProController::kButtonId_B)), "GamePad: its Cross is one of that one's");
		pad.frame.buttons = 0;
		real->there = false;
		tick(3);
		check(manager.get_controller(3) == beside, "GamePad: gone for a moment, nothing changes");
		real->there = true;
		tick(1);
		real->there = false;
		tick(20);
		check(!manager.get_controller(3), "GamePad: gone for five seconds, it is the GamePad again");
		pad.frame.buttons = 1u << ps5::input::kCross;
		check((read().hold & 0xC000) != 0, "GamePad: and the game has its buttons");
		pad.frame.buttons = 0;
		real->there = true;
		tick(1);
		check(manager.get_controller(3) != nullptr, "GamePad: back, beside it again");
		RealGamePadGame(false);
		EndBesideGamePad();
		check(!manager.get_controller(3), "GamePad: no longer after the game");
		press(kPlus);
		check(menu() == ps5::ui::kOptions, "GamePad: in the menus + is Options");
		ps5::phone::GameEnds();
		g_testGamePad = nullptr;
	}

	// The GamePad's microphone as a game uses it (the mic library), on the stand-in for the console's (live_settings.cpp)
	template<typename Check>
	void MicrophoneTest(FakePad& pad, Check&& check)
	{
		pad.frame = {};
		pad.frame.connected = true;
		InputManager::instance().delete_controller(0);
		ps5::frontend::EnsureDefaultControllers("the microphone's test");
		constexpr uint32 kRing = 0x1000, kInfo = 0x100, kResult = 0x110, kStatus = 0x120, kSamples = 32000;
		std::vector<uint8> memory(kRing + kSamples * 2);
		uint8* const before = std::exchange(memory_base, memory.data());
		memory_writeU32(kInfo, kSamples);
		memory_writeU32(kInfo + 4, kRing);
		auto cpu = std::make_unique<PPCInterpreter_t>();
		auto call = [&](void (*function)(PPCInterpreter_t*), uint32 a, uint32 b = 0, uint32 c = 0, uint32 d = 0) {
			cpu->gpr[3] = a, cpu->gpr[4] = b, cpu->gpr[5] = c, cpu->gpr[6] = d;
			function(cpu.get());
			return static_cast<sint32>(cpu->gpr[3]);
		};
		uint32 at = 0;
		struct Heard
		{
			int loudest = 0, rises = 0;
		};
		auto listen = [&](int ms) { // 3 ms of sound every 3 ms, as AX does
			for (int i = 0; i < ms / 3; ++i)
			{
				mic_updateOnAXFrame();
				std::this_thread::sleep_for(std::chrono::milliseconds(3));
			}
			Heard h;
			call(micExport_MICGetStatus, 0, kStatus);
			const uint32 count = memory_readU32(kStatus + 4);
			sint16 last = 0;
			for (uint32 i = 0; i < count; ++i, at = (at + 1) % kSamples)
			{
				const auto v = static_cast<sint16>(memory_readU16(kRing + at * 2));
				h.loudest = std::max(h.loudest, std::abs(static_cast<int>(v)));
				h.rises += last <= 0 && v > 0;
				last = v;
			}
			call(micExport_MICSetDataConsumed, 0, count);
			return h;
		};
		GetConfig().input_device = L"pad_microphone";
		check(call(micExport_MICInit, 0, 0, kInfo, kResult) == 0 && memory_readU32(kResult) == 0, "a game has the GamePad's microphone");
		std::this_thread::sleep_for(std::chrono::milliseconds(60));
		check(g_hostMicrophones == 0, "the DualSense's stays closed until the game opens it");
		check(call(micExport_MICOpen, 0) == 0, "opened");
		listen(150);
		const Heard tone = listen(600);
		check(g_hostMicrophones == 1 && tone.loudest > 9500 && tone.loudest < 10500 && tone.rises > 200,
			  fmt::format("the game hears the DualSense: loudest {}, {} waves", tone.loudest, tone.rises).c_str());
		auto vpad = InputManager::instance().get_vpad_controller(0);
		vpad->controllers_update_states(); // at rest first: Cemu takes what the first state has for that
		pad.frame.buttons = 1u << ps5::input::kL3;
		vpad->set_mapping(VPADController::kButtonId_Mic, vpad->get_controllers().front(), ps5::input::kL3);
		VPADStatus_t vpadStatus{};
		BtnRepeat repeat{};
		vpad->VPADRead(vpadStatus, repeat);
		check(listen(150).loudest > 25000, "\"blow mic\" is louder than the microphone");
		pad.frame.buttons = 0;
		vpad->VPADRead(vpadStatus, repeat);
		check(listen(150).loudest < 10500, "let go, the microphone again");
		check(call(micExport_MICClose, 0) == 0, "closed");
		mic_updateOnAXFrame();
		std::this_thread::sleep_for(std::chrono::milliseconds(80));
		check(g_hostMicrophones == 0, "and the DualSense's with it");
		g_inputAudio.reset();
		memory_base = before;
	}

	template<typename Check>
	void LauncherServicesTest(FakePad& pad, Check&& check)
	{
		using namespace ps5::frontend;
		auto& manager = InputManager::instance();
		std::error_code ec;
		fs::remove_all(ActiveSettings::GetConfigPath("controllerProfiles"), ec);
		for (size_t i = 0; i < InputManager::kMaxController; ++i)
			manager.delete_controller(i);
		pad.frame = pad.second = {};
		pad.frame.connected = pad.second.connected = true;
		EnsureDefaultControllers("test");
		ControllerSettings s;
		std::string error;
		check(s.Type(0) == 1 && s.Pad(0, 0) == 0 && s.Type(1) == 2 && s.Pad(1, 0) == 1, "the defaults: two players on two DualSense controllers");
		auto value = [&](const char* label) {
			for (const auto& row : s.Rows(0))
				if (row.group.empty() && row.label == label)
					return row;
			return ps5::ui::MappingRow{};
		};
		{
			// Remap Buttons' Invert: what the game reads of the stick
			const auto stick = [&](bool right, float x, float y) {
				(right ? pad.frame.rx : pad.frame.lx) = x;
				(right ? pad.frame.ry : pad.frame.ly) = y;
				auto e = manager.get_controller(0);
				e->controllers_update_states();
				const glm::vec2 got = right ? e->get_rotation() : e->get_axis();
				pad.frame.lx = pad.frame.ly = pad.frame.rx = pad.frame.ry = 0.f;
				return got;
			};
			manager.get_controller(0)->controllers_update_states(); // at rest first, as at a game's start
			const auto plain = stick(true, 0.f, -1.f), plainLeft = stick(false, 1.f, 0.f);
			check(s.Inverted(0, 0, 0) == 0 && s.Inverted(0, 0, 1) == 0 && s.Inverted(0, 1, 0) == 0 && s.Inverted(0, 1, 1) == 0, "no stick is inverted at first");
			s.Invert(0, 1, 0);
			check(s.Inverted(0, 1, 0) == 1 && s.Inverted(0, 1, 1) == 0 && s.Inverted(0, 0, 0) == 0, "the right stick's up and down inverted, nothing else");
			check(plain.y > 0.5f && stick(true, 0.f, -1.f).y == -plain.y && stick(true, 0.f, 1.f).y == plain.y, "the right stick up is down in the game, and down is up");
			s.Invert(0, 0, 1);
			check(plainLeft.x > 0.5f && s.Inverted(0, 0, 1) == 1 && stick(false, 1.f, 0.f).x == -plainLeft.x, "the left stick right is left");
			check(s.Save(0, error), "saved");
			manager.delete_controller(0);
			check(manager.load(0) && s.Inverted(0, 1, 0) == 1 && s.Inverted(0, 0, 1) == 1 && s.Inverted(0, 0, 0) == 0, "and still so after a restart");
			manager.get_controller(0)->controllers_update_states(); // at rest again: it is a new controller
			s.Invert(0, 1, 0);
			s.Invert(0, 0, 1);
			check(s.Inverted(0, 1, 0) == 0 && stick(true, 0.f, -1.f) == plain, "turned back, it is as before");
			s.Clear(0, VPADController::kButtonId_StickR_Up);
			s.Clear(0, VPADController::kButtonId_StickR_Down);
			check(s.Inverted(0, 1, 0) == -1, "a stick with nothing mapped cannot be inverted");
			s.DefaultMapping(0);
		}
		// a second controller: nothing is taken from the first; a button of it mapped as Input settings does
		s.SetPad(0, 1, 1);
		check(s.Pad(0, 0) == 0 && s.Pad(0, 1) == 1, "player 1 has a second controller");
		check(value("A").value == "Circle" && value("A").controller == 0, "the first controller keeps its mappings");
		auto capture = [&](const char* label, uint32_t button, bool second) {
			s.BeginCapture(0, value(label).id);
			s.PollCapture(0.01f); // both let go
			(second ? pad.second : pad.frame).buttons = 1u << button;
			const auto state = s.PollCapture(0.01f);
			pad.frame.buttons = pad.second.buttons = 0;
			return state;
		};
		check(capture("A", ps5::input::kUp, true) == ps5::ui::CaptureState::Mapped && value("A").value == "Up" && value("A").controller == 1,
			  "A takes the second controller's Up");
		auto down = [&](bool second, uint32_t button, uint64 mapping) {
			auto e = manager.get_controller(0);
			(second ? pad.second : pad.frame).buttons = 1u << button;
			e->controllers_update_states();
			const bool pressed = e->is_mapping_down(mapping);
			pad.frame.buttons = pad.second.buttons = 0;
			e->controllers_update_states();
			return pressed;
		};
		check(down(true, ps5::input::kUp, VPADController::kButtonId_A) && !down(false, ps5::input::kUp, VPADController::kButtonId_A) &&
				  !down(false, ps5::input::kCircle, VPADController::kButtonId_A),
			  "A is pressed by the second controller only");
		check(down(false, ps5::input::kCross, VPADController::kButtonId_B) && !down(true, ps5::input::kCross, VPADController::kButtonId_B), "B by the first only");
		s.SetRumble(0, 1, 40);
		check(s.Rumble(0, 0) == 100 && s.Rumble(0, 1) == 40, "each controller has its own rumble, 100% until it is set");
		check(s.Save(0, error) && s.Type(1) == 0, "saved; player 2, only a default on that DualSense, is Disabled");
		manager.delete_controller(0);
		check(manager.load(0) && s.Pad(0, 0) == 0 && s.Pad(0, 1) == 1 && value("A").controller == 1 && value("B").controller == 0 && s.Rumble(0, 1) == 40,
			  "controller0.xml brings both back, with their mappings");
		EnsureDefaultControllers("test");
		check(s.Type(1) == 0, "and player 2 gets no default on it at the next start");
		s.SetPad(0, 0, 2);
		check(s.Pad(0, 0) == 2 && s.Pad(0, 1) == 1 && value("B").value == "Cross" && value("B").controller == 0 && value("A").controller == 1,
			  "another DualSense in the first one's place keeps the order and the mappings");
		s.SetPad(0, 0, 0);

		// the named profiles
		check(s.Profiles().empty() && s.Profile(0).empty(), "no named profile at first");
		for (const char* bad : {"", "controller0", "a.b", "a/b", "game-0005000010100000-controller0"})
			check(!s.SaveProfile(0, bad, error), "a name Cemu would not find again is refused");
		check(s.SaveProfile(0, "Two pads", error) && s.Profile(0) == "Two pads" && s.Profiles() == std::vector<std::string>{"Two pads"}, "saved as a named profile");
		check(MakeGameControllers(0x0005000010100000ull) && s.Profiles().size() == 1 && s.Profile(0) == "Two pads", "a game's own controllers are not listed, nor take its name");
		{
			// the launcher's icon: the type in a game's own controllers, only while Own Controllers is on
			const uint64_t game = 0x0005000010100000ull;
			const bool off = s.GameType(game) == -1 && s.GameType(0) == -1;
			ps5::ui::GameOwnSettings own;
			own.ownControllers = true;
			check(own.Save(GameSettingsPath(game)) && off && s.GameType(game) == 1, "a game's own controllers name the GamePad, once they are on");
			std::ofstream(ActiveSettings::GetConfigPath("controllerProfiles/game-0005000010100000-controller0.xml"))
				<< "<?xml version=\"1.0\"?><emulated_controller><type>Wii U Pro Controller</type></emulated_controller>";
			check(s.GameType(game) == 2, "and the Pro Controller when that is set");
			std::ofstream(ActiveSettings::GetConfigPath("controllerProfiles/game-0005000010100000-controller0.xml"))
				<< "<?xml version=\"1.0\"?><emulated_controller><type>None such</type></emulated_controller>";
			check(s.GameType(game) == -1, "a file Cemu would not load says nothing");
			fs::remove(GameSettingsPath(game), ec);
		}
		s.SetPad(0, 1, -1);
		check(s.Pad(0, 1) == -1 && value("A").value == "Circle" && value("A").controller == 0, "the second taken away: A is the first one's again");
		check(s.Save(0, error) && s.LoadProfile(0, "Two pads", error) && s.Pad(0, 1) == 1 && value("A").controller == 1, "the profile loaded brings the second back");
		check(!s.LoadProfile(0, "None", error) && s.Type(0) == 1, "one that is not there changes nothing");
		s.SetType(1, 1);
		check(!s.LoadProfile(2, "Two pads", error) && s.Type(2) == 0 && !error.empty(), "a third Wii U GamePad is refused, and nothing is lost");
		{
			std::ofstream pc(ActiveSettings::GetConfigPath("controllerProfiles/From a PC.xml"));
			pc << "<?xml version=\"1.0\"?><emulated_controller><type>Wii U Pro Controller</type><controller><api>XInput</api><uuid>0</uuid>"
				  "<display_name>Controller 1</display_name></controller></emulated_controller>";
		}
		check(s.LoadProfile(2, "From a PC", error) && s.Type(2) == 2 && s.Pad(2, 0) == 2 && s.Rows(2).front().value == "Circle",
			  "a PC's profile plays on the player's DualSense with the default mapping");
		check(s.DeleteProfile("From a PC", error) && s.Profiles().size() == 1, "a profile deleted");
		for (size_t i = 0; i < InputManager::kMaxController; ++i)
			manager.delete_controller(i, true);

		// the accounts
		auto list = Accounts();
		check(list.size() == 1 && list[0].active && list[0].miiName == "default" && !list[0].ownMii && list[0].birthday.empty(), "Cemu's default account");
		check(AccountQuestion(), "the first start asks for it");
		auto nameInMii = [] {
			const auto& mii = Account::GetCurrentAccount().GetMiiData();
			std::string name;
			for (size_t i = 0x1A; i < 0x2E && mii[i]; i += 2)
				name.push_back(static_cast<char>(mii[i]));
			return name;
		};
		auto edited = list[0];
		edited.miiName = "Player One";
		edited.birthday = "2001/5/12";
		edited.gender = 1;
		edited.email = "someone@example.org";
		edited.country = 49;
		check(SaveAccount(edited, error), "the account saved");
		list = Accounts();
		check(list[0].miiName == "Player One" && list[0].birthday == "2001-05-12" && list[0].gender == 1 && list[0].email == "someone@example.org" && list[0].country == 49,
			  "every setting is read back from account.dat");
		check(!AccountQuestion(), "an account someone has set up is not asked for");
		check(nameInMii() == "Player One" && !list[0].ownMii, "the name is in the Mii data too, where games read it");
		const auto renamed = Account::GetCurrentAccount().GetMiiData();
		edited.birthday = "2001/2/30";
		check(!SaveAccount(edited, error) && Accounts()[0].birthday == "2001-05-12", "a day that does not exist is refused");
		check(SetMii(list[0].persistentId, renamed, error), "its checksum is right: it is taken as a Mii file");
		auto broken = renamed;
		broken[0x1A] ^= 1;
		check(!SetMii(list[0].persistentId, broken, error) && !SetMii(list[0].persistentId, std::array<uint8, 96>{}, error) &&
				  !SetMii(list[0].persistentId, std::span(renamed).first(92), error) && nameInMii() == "Player One",
			  "a wrong checksum, an empty file and a short one are refused");
		// another Mii: another name and face, made with a second account's rename
		const uint32_t firstId = list[0].persistentId;
		check(!CreateAccount("", error) && CreateAccount("Second", error), "an account made");
		list = Accounts();
		check(list.size() == 2 && list[1].active && list[1].miiName == "Second" && list[1].persistentId == firstId + 1, "it is the active one, with the next id");
		auto mii = Account::GetCurrentAccount().GetMiiData();
		mii[0x30] ^= 0x15; // a face of its own; the checksum by hand, as a Mii tool writes it
		mii[94] = mii[95] = 0;
		uint16 crc = 0;
		for (const uint8 byte : mii)
		{
			for (int bit = 0; bit < 8; ++bit)
				crc = static_cast<uint16>(crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1);
			crc ^= byte;
		}
		mii[94] = static_cast<uint8>(crc >> 8);
		mii[95] = static_cast<uint8>(crc);
		check(ChooseAccount(firstId, error) && SetMii(firstId, mii, error) && Accounts()[0].ownMii && Accounts()[0].miiName == "Second" && nameInMii() == "Second",
			  "a Mii file gives the account its face and its name");
		edited = Accounts()[0];
		edited.miiName = "Renamed";
		check(SaveAccount(edited, error) && Accounts()[0].ownMii && nameInMii() == "Renamed" && Account::GetCurrentAccount().GetMiiData()[0x30] == mii[0x30],
			  "a rename keeps the face");
		check(DefaultMii(firstId, error) && !Accounts()[0].ownMii && nameInMii() == "Renamed", "the default Mii again, with the name kept");
		check(DeleteAccount(firstId, error) && Accounts().size() == 1 && Accounts()[0].miiName == "Second" && Accounts()[0].active, "deleted: the other one is active");
		check(!DeleteAccount(firstId + 1, error), "the only account cannot be deleted");
		// a save cut between its two renames, then an account.dat that cannot be read
		const fs::path file = Account::GetFileName(firstId + 1);
		fs::rename(file, fs::path(file) += ".bak", ec);
		Account::RefreshAccounts();
		check(Accounts().size() == 1 && Accounts()[0].miiName == "Second" && fs::exists(file), "a save cut short: the file before it is put back");
		{
			std::ofstream(file) << "not an account";
		}
		Account::RefreshAccounts();
		edited = Accounts()[0];
		edited.persistentId = firstId + 1;
		check(!SaveAccount(edited, error), "an account.dat that cannot be read is not written over");
		check(CreateAccount("Third", error) && Accounts()[0].persistentId != firstId + 1 && FileStream::LoadIntoMemory(file)->size() == 14, "nor by a new account");
		// one as Cemu makes it again: asked until it was answered, which settings.xml keeps
		for (const auto& account : Accounts())
			fs::remove_all(Account::GetFileName(account.persistentId).parent_path(), ec);
		fs::remove_all(file.parent_path(), ec);
		Account::RefreshAccounts();
		check(AccountQuestion(), "a default account again: asked");
		AccountAnswered();
		check(!AccountQuestion(), "answered: not asked again");
		GetConfigHandle().Load();
		check(!AccountQuestion(), "nor after the settings are read again");
	}

	// What a game's VPADRead gets from a DualSense that is moved: every way a hand can turn or lift it, in SDL's frame
	// (x right, y up out of the pad, z to the player). The signs are those of the values Cemu captured from a real GamePad
	// (MotionSample.h).
	template<typename Check>
	void GamePadMotionTest(FakePad& pad, const std::shared_ptr<VPADController>& gamepad, Check&& check)
	{
		uint64_t clock = 50000000;
		glm::vec3 up(0.f, 1.f, 0.f); // against gravity, in the pad's frame
		float turned[3]{};			 // gyroChange added up, in degrees
		const auto read = [&](int samples, glm::vec3 turn, glm::vec3 push = {}) {
			VPADStatus_t status{};
			for (int i = 0; i < samples; ++i)
			{
				const float angle = glm::length(turn) * 0.004f;
				if (angle > 0.f)
				{
					// the world turns the other way in the pad's frame
					const glm::vec3 k = -glm::normalize(turn);
					up = glm::normalize(up * std::cos(angle) + glm::cross(k, up) * std::sin(angle) + k * glm::dot(k, up) * (1.f - std::cos(angle)));
				}
				ps5::input::MotionSample m;
				m.timestampUs = clock += 4000;
				for (int a = 0; a < 3; ++a)
				{
					m.motion.accel[a] = (up[a] + push[a]) * ps5::input::kSdlGravity;
					m.motion.gyro[a] = turn[a];
				}
				pad.motion.push_back(m);
				status = {};
				gamepad->VPADRead(status, {});
				turned[0] += status.gyroChange.x * 360.f * 0.004f;
				turned[1] += status.gyroChange.y * 360.f * 0.004f;
				turned[2] += status.gyroChange.z * 360.f * 0.004f;
			}
			return status;
		};
		const auto near = [](float a, float b, float by) { return std::fabs(a - b) < by; };
		const float quick = glm::radians(90.f), slow = glm::radians(10.f);
		pad.frame = {};
		pad.frame.connected = true;

		VPADStatus_t flat = read(125, {});
		check(near(flat.accXY.x, 1.f, 0.01f) && near(flat.accXY.y, 0.f, 0.01f) && near(flat.acc.y, -1.f, 0.01f) && near(flat.accMagnitude, 1.f, 0.01f), "GamePad: lying flat it is level");

		// up and down: 45 degrees in half a second, held, and back
		read(125, {quick, 0.f, 0.f});
		VPADStatus_t s = read(125, {});
		check(near(s.acc.z, -0.707f, 0.02f) && near(s.dir.z.y, 0.707f, 0.05f) && near((s.gyroOrientation.x - flat.gyroOrientation.x) * 360.f, -45.f, 3.f),
			  "GamePad: front edge up 45 degrees: gravity, the attitude and the angle say so");
		check(s.accXY.x == 1.f && s.accXY.y == 0.f, "accXY stays as Cemu has it");
		read(250, {-quick, 0.f, 0.f});
		s = read(125, {});
		check(near(s.acc.z, 0.707f, 0.02f) && near(s.dir.z.y, -0.707f, 0.05f), "GamePad: front edge down 45 degrees");
		read(125, {quick, 0.f, 0.f});
		read(250, {});

		// a slow aim is not the gyro's drift: 30 degrees at 10 degrees a second, up and to the left
		for (const int axis : {0, 1})
		{
			std::fill_n(turned, 3, 0.f);
			glm::vec3 turn(0.f);
			turn[axis] = slow;
			read(750, turn);
			check(near(std::fabs(turned[axis]), 30.f, 1.f), fmt::format("GamePad: 30 degrees {} slowly are 30 for the game ({:.1f})", axis ? "to the left" : "up", std::fabs(turned[axis])).c_str());
			turn[axis] = -quick; // and quickly back: nothing is left over
			read(83, turn);
			std::fill_n(turned, 3, 0.f);
			read(100, {});
			check(near(turned[axis], 0.f, 0.1f), "and it stands still after the way back");
		}
		// a real drift is learnt from a pad that lies still
		read(750, {0.f, 0.03f, 0.f});
		std::fill_n(turned, 3, 0.f);
		read(250, {0.f, 0.03f, 0.f});
		check(near(turned[1], 0.f, 0.1f), "GamePad: the gyro's drift is gone after it has lain still");

		// and from one a hand holds, which trembles: ten seconds of that with a drift, and then no more than the tremble is left
		{
			float phase = 0.f;
			const auto hold = [&](int samples, float drift) {
				for (int i = 0; i < samples; ++i)
				{
					phase += 0.004f * 12.f;
					read(1, {0.02f * std::sin(phase) + drift, 0.02f * std::sin(phase * 0.83f + 1.f) + drift, 0.012f * std::sin(phase * 1.2f)});
					up = {0.f, 1.f, 0.f}; // the drift is the sensor's: the pad stays where it is
				}
			};
			read(1000, {});
			hold(2500, -0.03f);
			std::fill_n(turned, 3, 0.f);
			hold(2500, -0.03f);
			check(near(turned[0], 0.f, 1.5f) && near(turned[1], 0.f, 1.5f), fmt::format("GamePad: held in a hand the drift is gone too ({:.1f} and {:.1f} degrees in 10 seconds)", turned[0], turned[1]).c_str());
			read(1000, {});
		}
		// samples that come newest first are put in order
		{
			std::fill_n(turned, 3, 0.f);
			VPADStatus_t before = read(1, {}), after{};
			for (int i = 5; i-- > 0;)
			{
				ps5::input::MotionSample m;
				m.timestampUs = clock + 4000 * (i + 1);
				m.motion.accel[1] = ps5::input::kSdlGravity;
				m.motion.gyro[1] = quick;
				pad.motion.push_back(m);
			}
			clock += 20000;
			gamepad->VPADRead(after, {});
			check(near(std::fabs(after.gyroOrientation.z - before.gyroOrientation.z) * 360.f, 1.8f, 0.1f), "GamePad: a batch of samples counts whole, whatever its order");
		}

		// rolled to the side
		up = {0.f, 1.f, 0.f};
		read(500, {});
		read(125, {0.f, 0.f, quick});
		s = read(125, {});
		check(near(std::fabs(s.acc.x), 0.707f, 0.02f) && near(s.acc.z, 0.f, 0.02f), "GamePad: rolled to the side");
		read(125, {0.f, 0.f, -quick});

		// lifted straight up, without a turn: the acceleration has it, the tilt does not
		read(125, {});
		s = read(1, {}, {0.f, 0.6f, 0.f});
		check(near(s.acc.y, -1.6f, 0.02f) && near(s.accMagnitude, 1.6f, 0.02f) && near(s.accAcceleration, 0.6f, 0.02f), "GamePad: lifted straight up");
		s = read(1, {}, {0.f, -0.6f, 0.f});
		check(near(s.acc.y, -0.4f, 0.02f) && near(s.accAcceleration, 1.2f, 0.02f), "GamePad: and brought down");
	}

	// What a game's KPADRead gets from a DualSense that is a Wii Remote.
	template<typename Check>
	void WiiRemoteTest(FakePad& pad, const std::shared_ptr<WiimoteController>& wiimote, Check&& check)
	{
		uint64_t clock = 100000000;
		// `reads` KPADReads, each with 4 ms of motion at 250 Hz: `accel` in G and `gyro` in rad/s, in SDL's frame
		const auto read = [&](int reads, glm::vec3 accel, glm::vec3 gyro) {
			KPADStatus_t status{};
			for (int i = 0; i < reads; ++i)
			{
				ps5::input::MotionSample m;
				m.timestampUs = clock += 4000;
				for (int k = 0; k < 3; ++k)
				{
					m.motion.accel[k] = accel[k] * ps5::input::kSdlGravity;
					m.motion.gyro[k] = gyro[k];
				}
				pad.motion.push_back(m);
				status = {};
				wiimote->KPADRead(status, {});
			}
			return status;
		};
		const auto near = [](float a, float b) { return std::fabs(a - b) < 0.12f; };
		const auto acc = [&](const KPADStatus_t& s, float x, float y, float z) { return near(s.acc.x, x) && near(s.acc.y, y) && near(s.acc.z, z); };
		const glm::vec3 flat(0.f, 1.f, 0.f), still(0.f);
		pad.frame = {};
		pad.frame.connected = true;
		wiimote->get_controllers()[0]->set_use_motion(true);

		wiimote->ps5_set_sideways(false);
		KPADStatus_t s = read(4, flat, still);
		check(acc(s, 0.f, -1.f, 0.f) && near(s.acc_value, 1.f), "Wii Remote: lying flat, gravity is where a real one has it (0, -1, 0)");
		// the DualSense lying on its right side: SDL's x is up
		s = read(4, {-1.f, 0.f, 0.f}, still);
		const float side = s.acc.x;
		check(near(std::fabs(side), 1.f) && near(s.acc.y, 0.f), "Wii Remote: on its side, gravity is along x");
		wiimote->ps5_set_sideways(true);
		s = read(4, {-1.f, 0.f, 0.f}, still);
		check(acc(s, 0.f, 0.f, side), "Wii Remote Sideways: the same turn is along its length (z)");
		s = read(4, flat, still);
		check(acc(s, 0.f, -1.f, 0.f), "Wii Remote Sideways: lying flat is the same");

		// the tilt: the front edge up is +y, rolled to the side it stays level, and it follows within half a second
		const auto tilt = [&](const KPADStatus_t& k, float x, float y) { return near(k.accVertical.x, x) && near(k.accVertical.y, y); };
		wiimote->ps5_set_sideways(false);
		check(tilt(read(250, {0.f, 0.7071f, -0.7071f}, still), 0.7071f, 0.7071f), "Wii Remote: raised 45 degrees, the tilt says so");
		check(tilt(read(250, {-0.7071f, 0.7071f, 0.f}, still), 1.f, 0.f), "Wii Remote: rolled to the side it is level");
		wiimote->ps5_set_sideways(true);
		check(tilt(read(250, {-0.7071f, 0.7071f, 0.f}, still), 0.7071f, 0.7071f), "Wii Remote Sideways: the left side up is its front up");
		check(tilt(read(250, flat, still), 1.f, 0.f), "Wii Remote Sideways: flat is level");

		// the DualSense shaken along each of its axes, six times a second, to 3 G
		for (const bool sideways : {false, true})
		{
			wiimote->ps5_set_sideways(sideways);
			for (int axis = 0; axis < 3; ++axis)
			{
				float most = 0.f, speed = 0.f;
				for (int i = 0; i < 42; ++i)
				{
					glm::vec3 a = flat;
					a[axis] += 3.f * std::sin(static_cast<float>(i) * 0.004f * 6.f * 6.2832f);
					const KPADStatus_t shaken = read(1, a, still);
					most = std::max(most, static_cast<float>(shaken.acc_value));
					speed = std::max(speed, static_cast<float>(shaken.acc_speed));
				}
				check(most > 2.5f && speed > 0.2f, fmt::format("shaking the DualSense shakes the Wii Remote{} (axis {}: {:.2f} G, speed {:.2f})", sideways ? " Sideways" : "", axis, most, speed).c_str());
			}
		}
		read(25, flat, still);

		wiimote->ps5_set_sideways(false);
		s = read(1, flat, still);
		const glm::vec2 start = wiimote->get_position();
		check(wiimote->GetPositionVisibility() == PositionVisibility::FULL && s.dpd_valid_fg != 0, "the pointer is on the TV without a finger");
		read(25, flat, {0.f, -1.f, 0.f}); // a tenth of a second to the right
		const glm::vec2 right = wiimote->get_position();
		check(right.x > start.x + 0.1f && near(right.y, start.y), "a turn to the right moves it right");
		read(25, flat, {1.f, 0.f, 0.f});
		check(wiimote->get_position().y < right.y - 0.1f, "a turn up moves it up");
		pad.frame.buttons = 1u << ps5::input::kR3;
		read(1, flat, still);
		check(near(wiimote->get_position().x, 0.5f) && near(wiimote->get_position().y, 0.5f), "R3 centers it");
		pad.frame.buttons = 0;
		pad.frame.rx = -1.f;
		for (int i = 0; i < 5; ++i)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(30));
			read(1, flat, still);
		}
		check(wiimote->get_position().x < 0.45f, "the right stick moves it");
		pad.frame.rx = 0.f;

		wiimote->get_controllers()[0]->set_use_motion(false);
		s = read(2, flat, still);
		check(acc(s, 0.f, -1.f, 0.f), "with Use motion off it lies still");
	}

	// Real Wii Remotes: the port's Bluetooth host with a made-up adapter and Remote (ps5/tests/FakeBluetooth.h), Cemu's
	// Wiimote code on it, the launcher's part (frontend/InputSetup.cpp), and what a game's KPADRead gets.
	template<typename Check>
	void RealWiiRemoteTest(FakePad& pad, Check&& check)
	{
		using namespace ps5::frontend;
		using ps5::test::FakeRemote;
		auto& manager = InputManager::instance();
		std::error_code ec;
		fs::remove_all(ActiveSettings::GetConfigPath("controllerProfiles"), ec);
		for (size_t i = 0; i < InputManager::kMaxController; ++i)
			manager.delete_controller(i);
		pad.frame = pad.second = {};
		pad.frame.connected = pad.second.connected = true;
		EnsureDefaultControllers("test");
		ControllerSettings s;
		std::string error;
		s.SetType(1, 4);
		check(s.Save(1, error), "player 2 has a Wii Remote on DualSense 2, saved");
		const auto text = [] {
			std::ifstream in(ActiveSettings::GetConfigPath("controllerProfiles/controller1.xml"));
			return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		};
		const std::string saved = text();

		ps5::test::FakeBus bus;
		ps5::test::FakeController adapter;
		FakeRemote& remote = adapter.Add(0x21);
		remote.takes = 90; // each command: a real one was seen to need 30 to 100 ms
		remote.deafAt = 0xA60020; // and took none any more after this one
		bus.Plug("/dev/ugen0.2", 0x0E8D, 0x3603, nullptr); // the console's own, which is left alone
		bus.Plug("/dev/ugen1.2", 0x0A12, 0x0001, &adapter);
		auto& remotes = ps5::input::WiiRemotes::Instance();
		ps5::input::WiiRemotes::Options options;
		options.look = 50;
		remotes.Start(&bus, options);
		const auto wait = [&](const std::function<bool()>& done, int ms = 5000) {
			for (int i = 0; i < ms / 5 && !done(); ++i)
			{
				RemotesTick();
				std::this_thread::sleep_for(std::chrono::milliseconds(5));
			}
			return done();
		};
		const auto with = [&](const std::function<void()>& what) {
			std::scoped_lock lock(bus.mutex);
			what();
		};
		ps5::ui::RealRemotes view;
		const auto look = [&]() -> ps5::ui::RealRemotes& {
			view = {};
			(void)s.Remotes(view);
			return view;
		};
		check(wait([&] { return look().radio == ps5::ui::RealRemotes::Radio::Ready; }), "the adapter is ready");
		check(!s.PadOffered(1, 4) && s.PadCount() == 8, "a real Wii Remote that is not there is not offered");
		with([&] { remote.mode = FakeRemote::Mode::Sync; });
		s.PairRemote(true);
		check(wait([&] { return s.Pad(1, 0) == 4; }), "SYNC: the Remote is paired and player 2's, who had a Wii Remote");
		check(s.Pad(0, 0) == 0 && s.Type(0) == 1, "player 1 keeps the GamePad");
		check(look().places[0].connected && view.places[0].player == 1 && view.result == ps5::ui::RealRemotes::Result::Connected, "the page shows it");
		check(wait([&] { return remote.leds == 2; }), "its light is the player's");
		check(text() == saved, "nothing of it is saved");
		s.PairRemote(false);

		const auto kpad = [&] {
			KPADStatus_t status{};
			if (const auto wiimote = std::dynamic_pointer_cast<WiimoteController>(manager.get_controller(1)))
				wiimote->KPADRead(status, {});
			return status;
		};
		const auto near = [](float a, float b) { return std::fabs(a - b) < 0.12f; };
		check(wait([&] { return near(kpad().acc.y, -1.f); }), "lying flat, gravity is where KPAD has it");
		with([&] { remote.accel[0] = 0x9A, remote.accel[2] = 0x80; });
		check(wait([&] { return near(std::fabs(kpad().acc.x), 1.f); }), "on its side, it is along x");
		if (const auto wiimote = std::dynamic_pointer_cast<WiimoteController>(manager.get_controller(1)))
			wiimote->ps5_set_sideways(true);
		std::this_thread::sleep_for(std::chrono::milliseconds(50));
		check(near(std::fabs(kpad().acc.x), 1.f), "Held Sideways turns only a DualSense, not a real one");
		with([&] { remote.accel[0] = 0x80, remote.accel[2] = 0x9A; });
		with([&] { remote.buttons = 0x0800; });
		check(wait([&] { return manager.get_controller(1)->is_mapping_down(WiimoteController::kButtonId_A) || (kpad(), false); }), "A presses A");
		with([&] { remote.buttons = 0; });
		check(wait([&] { kpad(); return !manager.get_controller(1)->is_mapping_down(WiimoteController::kButtonId_A); }), "and lets go");
		with([&] { remote.dots = {{412, 384}, {612, 384}}; });
		check(wait([&] { return kpad().dpd_valid_fg != 0; }), "a sensor bar in sight: the pointer is there");
		const auto middle = manager.get_controller(1)->get_position();
		with([&] { remote.dots = {{212, 384}, {412, 384}}; });
		check(wait([&] { kpad(); return std::fabs(manager.get_controller(1)->get_position().x - middle.x) > 0.1f; }), "and moves");
		check(near(middle.x, 0.5f), "in the middle when the bar is");
		// rolled to the right on its side, pointing to the right of the bar: its camera has the bar below, upright
		with([&] { remote.accel[0] = 0x9A, remote.accel[2] = 0x80, remote.dots = {{512, 84}, {512, 284}}; });
		check(wait([&] { kpad(); const auto at = manager.get_controller(1)->get_position(); return std::fabs(at.x - 0.76f) < 0.05f && std::fabs(at.y - 0.5f) < 0.05f; }), "rolled on its side it still points to the right");
		with([&] { remote.accel[0] = 0x80, remote.accel[2] = 0x9A, remote.dots = {{412, 384}, {612, 384}}; });

		{
			// the frontend's cursor (RemotePads.cpp) and buttons
			ps5::ui::PadState pad;
			const auto look = [&] {
				pad = {};
				AddRemotes(pad, 1.f / 60.f);
				return pad;
			};
			check(wait([&] { const auto p = look().pointer; return p.shown && near(p.x, 0.5f) && near(p.y, 0.5f); }), "the frontend's cursor is where it points");
			with([&] { remote.buttons = 0x0800; });
			check(wait([&] { return (look().buttons & ps5::ui::kCross) && pad.pointer.a; }), "A is Cross there");
			const auto a = [&] { kpad(); return manager.get_controller(1)->is_mapping_down(WiimoteController::kButtonId_A); };
			NativeWiimoteController::ps5_game(true, false);
			check(wait([&] { return a(); }), "with no menu open the game has A");
			NativeWiimoteController::ps5_game(true, true);
			check(wait([&] { return !a(); }), "with the In-Game Menu open it has not");
			NativeWiimoteController::ps5_game(true, false);
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
			check(!a(), "nor while A is still held after it");
			with([&] { remote.buttons = 0; });
			check(wait([&] { return !(look().buttons & ps5::ui::kCross); }), "let go");
			(void)a();
			std::this_thread::sleep_for(std::chrono::milliseconds(50));
			(void)a();
			with([&] { remote.buttons = 0x0800; });
			check(wait([&] { return a(); }), "pressed again the game has it");
			with([&] { remote.buttons = 0x8000; });
			check(wait([&] { return (look().buttons & ps5::ui::kHome) != 0; }), "HOME is the menu's");
			with([&] { remote.buttons = 0; });
			NativeWiimoteController::ps5_game(false, false);

			// the sensor bar out of sight: the MotionPlus is turned on for the cursor, and off when no page is there
			with([&] { remote.dots.clear(); });
			check(wait([&] { return !look().pointer.shown; }) && !remote.motionPlusOn, "no sensor bar, no MotionPlus: no cursor, as on the Wii U");
			with([&] { remote.buttons = 0, remote.hasMotionPlus = true; });
			check(wait([&] { look(); return remote.motionPlusOn && pad.pointer.shown; }, 15000), "no sensor bar: the MotionPlus is turned on and has the cursor");
			with([&] { remote.gyro[0] += 1500, remote.gyro[1] += 1500, remote.gyro[2] += 1500; });
			check(wait([&] { const auto p = look().pointer; return std::fabs(p.x - 0.5f) + std::fabs(p.y - 0.5f) > 0.2f; }), "and moves it");
			with([&] { remote.gyro[0] -= 1500, remote.gyro[1] -= 1500, remote.gyro[2] -= 1500; remote.buttons = 0x0100; });
			check(wait([&] { const auto p = look().pointer; return near(p.x, 0.5f) && near(p.y, 0.5f); }), "2 puts it in the middle");
			with([&] { remote.buttons = 0; });
			AddRemotes(pad, 0.f, false);
			check(wait([&] { return !remote.motionPlusOn; }, 4000), "off again in the game");
			with([&] { remote.hasMotionPlus = false, remote.dots = {{412, 384}, {612, 384}}; });
			std::this_thread::sleep_for(std::chrono::milliseconds(200));
		}

		manager.get_controller(1)->start_rumble();
		check(wait([&] { return remote.rumble; }, 1000), "it rumbles");
		manager.get_controller(1)->stop_rumble();
		check(wait([&] { return !remote.rumble; }, 1000), "and stops");

		with([&] { remote.nunchuck = true, remote.nunchuckData[0] = 0xE0, remote.nunchuckData[5] = 0x02; adapter.Plugged(remote); });
		check(wait([&] { return s.Extension(1, 1); }), "a Nunchuck plugged in is the player's");
		check(wait([&] { kpad(); return manager.get_controller(1)->is_mapping_down(WiimoteController::kButtonId_Nunchuck_Z); }), "its Z");
		check(manager.get_controller(1)->get_axis().x > 0.7f, "its stick");
		check(s.Pad(1, 0) == 4 && text() == saved, "still the same Remote, still not saved");

		s.SetExtension(1, 0, true); // the player's MotionPlus
		with([&] { remote.hasMotionPlus = true; });
		const auto native = [&] { return std::dynamic_pointer_cast<NativeWiimoteController>(manager.get_controller(1)->get_controllers()[0]); };
		check(wait([&] { return remote.motionPlusOn && native()->is_mpls_attached(); }, 15000), "its MotionPlus is turned on");
		with([&] { remote.gyro[1] += 1000; });
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		manager.get_controller(1)->start_rumble();
		check(wait([&] { return remote.rumble; }, 1000), "it rumbles with its MotionPlus on");
		manager.get_controller(1)->stop_rumble();
		check(wait([&] { return !remote.rumble; }, 1000) && !remote.deaf && !remote.meanwhile, "and stops; nothing was asked of it while that was turned on");
		check(s.Extension(1, 1) && (kpad(), manager.get_controller(1)->get_axis().x > 0.7f), "with the Nunchuck behind it");
		check(near(kpad().acc.y, -1.f), "and gravity where it was");
		s.SetExtension(1, 0, false);
		check(wait([&] { return !remote.motionPlusOn; }, 4000), "and off when no game wants it");
		with([&] { remote.hasMotionPlus = false, remote.nunchuck = false; adapter.Plugged(remote); });
		check(wait([&] { return !s.Extension(1, 1); }), "the Nunchuck pulled out");
		with([&] { remote.classic = true; adapter.Plugged(remote); });
		check(wait([&] { return s.Type(1) == 3; }, 8000), "a Classic Controller plugged in: the player has one");
		with([&] { remote.classicData[5] = 0xEF; }); // its A
		check(wait([&] { manager.get_controller(1)->controllers_update_states(); return manager.get_controller(1)->is_mapping_down(ClassicController::kButtonId_A); }), "its A");
		with([&] { remote.classic = false; adapter.Plugged(remote); });
		check(wait([&] { return s.Type(1) == 4; }), "unplugged: a Wii Remote again");

		with([&] { remote.mode = FakeRemote::Mode::Off; adapter.SwitchOff(remote); });
		check(wait([&] { return !look().places[0].connected; }), "switched off");
		check(s.Pad(1, 0) == 4, "the player keeps it for a moment");
		check(wait([&] { return s.Pad(1, 0) == 1; }, 8000), "then DualSense 2 plays");
		check(s.Type(1) == 4 && view.places[0].paired, "as a Wii Remote; the real one stays paired");
		with([&] { adapter.PressAny(remote, 0); });
		check(wait([&] { return s.Pad(1, 0) == 4; }), "a button of it: the player has it back");
		check(text() == saved, "and nothing was saved");
		s.SetPad(1, 0, 1);
		std::this_thread::sleep_for(std::chrono::milliseconds(300));
		RemotesTick();
		check(s.Pad(1, 0) == 1, "a DualSense chosen by hand stays");
		s.SetPad(1, 0, 4);
		check(s.Pad(1, 0) == 4 && s.PadOffered(1, 4) && !s.PadOffered(0, 4), "and the Remote can be chosen by hand, not for a GamePad");

		// One that takes no command any more once its MotionPlus is turned on: with it left alone it vibrates again when it is back.
		s.SetExtension(1, 0, true);
		with([&] { remote.hasMotionPlus = true, remote.deafAt = 0xA600FE; });
		check(wait([&] { return remote.deaf; }, 8000), "a Remote that its MotionPlus stops from listening");
		wait([] { return false; }, 4000); // four commands without an answer
		with([&] { remote.mode = FakeRemote::Mode::Off; adapter.SwitchOff(remote); });
		check(wait([&] { return !look().places[0].connected; }), "switched off");
		with([&] { adapter.PressAny(remote, 0); });
		check(wait([&] { return look().places[0].connected; }), "and on");
		check(!wait([&] { return remote.deaf; }, 5000), "its MotionPlus is left alone");
		manager.get_controller(1)->start_rumble();
		check(wait([&] { return remote.rumble; }, 1000), "it vibrates again");
		manager.get_controller(1)->stop_rumble();
		check(wait([&] { return !remote.rumble; }, 1000), "and stops");
		s.ForgetRemote(0);
		check(wait([&] { return !look().places[0].connected && !view.places[0].paired; }), "forgotten: it is off and has no place");
		check(remotes.Stop(1500), "the end is in time");
		with([&] { for (const auto& v : adapter.violations) check(false, v.c_str()); });
		for (size_t i = 0; i < InputManager::kMaxController; ++i)
			manager.delete_controller(i);
	}

	int InputTest()
	{
		unsigned checks = 0, failed = 0;
		auto check = [&](bool ok, const char* what) {
			++checks;
			if (!ok)
				++failed;
			std::printf("input: %s %s\n", ok ? "ok  " : "FAIL", what);
		};
		FakePad pad;
		pad.frame.connected = true;
		ps5::input::SetPadSource(&pad);
		auto& manager = InputManager::instance();
		manager.delete_controller(0);
		auto emulated = manager.set_controller(0, EmulatedController::VPAD);
		auto controller = ControllerFactory::CreateController(InputAPI::PS5Pad, PS5PadController::make_uuid(0), "DualSense 1");
		emulated->add_controller(controller);
		check(emulated->set_default_mapping(controller), "the PS5 pad has Cemu's default mapping for the GamePad");
		check(emulated->get_mapping_name(VPADController::kButtonId_A) == "Circle" && emulated->get_mapping_name(VPADController::kButtonId_B) == "Cross" &&
				  emulated->get_mapping_name(VPADController::kButtonId_Plus) == "Touch Pad Right",
			  "A is Circle, B is Cross, + the touch pad's right half (Cemu's SDL layout)");
		emulated->controllers_update_states(); // Cemu calibrates on the first state: an idle pad, as at a game's start
		pad.frame.buttons = 1u << ps5::input::kCircle;
		pad.frame.lx = 1.f;
		pad.frame.ry = -1.f;
		emulated->controllers_update_states();
		check(emulated->is_mapping_down(VPADController::kButtonId_A) && !emulated->is_mapping_down(VPADController::kButtonId_B), "Circle presses A");
		check(emulated->get_axis().x > 0.9f, "the left stick to the right");
		check(emulated->get_rotation().y > 0.9f, "the right stick up is the GamePad's up");
		pad.frame = {};
		pad.frame.connected = true;
		pad.frame.touching = true;
		pad.frame.touchX = 0.25f;
		pad.frame.touchY = 0.75f;
		emulated->controllers_update_states();
		const glm::vec2 position = emulated->get_position();
		check(emulated->has_position() && std::fabs(position.x - 0.25f) < 0.001f && std::fabs(position.y - 0.75f) < 0.001f, "the touch pad touches the GamePad screen");
		controller->set_rumble(0.5f);
		emulated->start_rumble();
		check(pad.large == 127 && pad.small == 127, "rumble at 50% runs both motors at half");
		emulated->stop_rumble();
		check(pad.large == 0 && pad.small == 0, "rumble stops");
		controller->set_rumble(0.f);
		pad.large = 9;
		emulated->start_rumble();
		check(pad.large == 9, "rumble 0% (Cemu's default) leaves the motors alone");
		// motion: one second of a still pad lying flat, 1 g along the pad's y (SDL's frame)
		controller->set_use_motion(true);
		for (int i = 1; i <= 250; ++i)
		{
			ps5::input::MotionSample m;
			m.timestampUs = 1000000 + i * 4000;
			m.motion.accel[1] = ps5::input::kSdlGravity;
			pad.motion.push_back(m);
		}
		emulated->controllers_update_states();
		check(emulated->has_motion(), "motion is used when enabled");
		GamePadMotionTest(pad, std::static_pointer_cast<VPADController>(emulated), check);
		// the profile, written and read back
		controller->set_rumble(0.3f);
		emulated->set_mapping(VPADController::kButtonId_Y, controller, kButton3);
		check(manager.save(0), "controller0.xml is written");
		const auto file = ActiveSettings::GetConfigPath("controllerProfiles/controller0.xml");
		std::ifstream in(file);
		std::string xml((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
		check(xml.find("<api>PS5Pad</api>") != std::string::npos && xml.find("Wii U GamePad") != std::string::npos, "the profile names the PS5Pad API and the GamePad");
		manager.delete_controller(0);
		check(!manager.get_controller(0), "the controller is gone");
		check(manager.load(0), "controller0.xml is read back");
		auto loaded = manager.get_controller(0);
		check(loaded && loaded->type() == EmulatedController::VPAD, "a Wii U GamePad again");
		check(loaded && loaded->get_mapping_name(VPADController::kButtonId_Y) == "Triangle" && loaded->get_mapping_name(VPADController::kButtonId_A) == "Circle",
			  "its mappings came back");
		check(loaded && !loaded->get_controllers().empty() && std::fabs(loaded->get_controllers()[0]->get_settings().rumble - 0.3f) < 0.01f &&
				  loaded->get_controllers()[0]->get_settings().motion,
			  "its rumble and motion came back");
		manager.delete_controller(0, true);

		// every emulated controller of Cemu's list on a DualSense (player 2, as Input settings sets it):
		// its default mapping, a press, and controller1.xml written and read back with its type
		auto typeOnPad = [&](EmulatedController::Type type) {
			manager.delete_controller(1, true);
			auto e = manager.set_controller(1, type);
			if (!e)
				return e;
			auto c = ControllerFactory::CreateController(InputAPI::PS5Pad, PS5PadController::make_uuid(0), "DualSense 1");
			e->add_controller(c);
			e->set_default_mapping(c);
			return e;
		};
		auto saveAndLoad = [&](const char* what) -> EmulatedControllerPtr {
			check(manager.save(1), what);
			manager.delete_controller(1);
			return manager.load(1) ? manager.get_controller(1) : EmulatedControllerPtr{};
		};
		auto pressOnly = [&](const EmulatedControllerPtr& e, uint32_t padButton, uint64 mapping) {
			pad.frame = {};
			pad.frame.connected = true;
			e->controllers_update_states();
			pad.frame.buttons = 1u << padButton;
			e->controllers_update_states();
			const bool down = e->is_mapping_down(mapping);
			pad.frame.buttons = 0;
			e->controllers_update_states();
			return down;
		};
		{
			auto pro = typeOnPad(EmulatedController::Pro);
			check(pro && pro->get_mapping_name(ProController::kButtonId_A) == "Circle" && pro->get_mapping_name(ProController::kButtonId_ZR) == "Y-Trigger+",
				  "Wii U Pro Controller: A is Circle, ZR is the right trigger (Y-Trigger+)");
			auto loaded = saveAndLoad("controller1.xml is written for the Pro Controller");
			check(loaded && loaded->type() == EmulatedController::Pro && loaded->type_string() == "Wii U Pro Controller", "a Wii U Pro Controller again");
		}
		{
			auto classic = typeOnPad(EmulatedController::Classic);
			check(classic && classic->get_mapping_name(ClassicController::kButtonId_A) == "Circle" &&
					  classic->get_mapping_name(ClassicController::kButtonId_Y) == "Square" &&
					  classic->get_mapping_name(ClassicController::kButtonId_Plus) == "Touch Pad Right" &&
					  classic->get_mapping_name(ClassicController::kButtonId_StickR_Up) == "Y-Rotation-",
				  "Wii U Classic Controller: Cemu's SDL layout (A Circle, Y Square, + the touch pad's right half, the right stick)");
			check(classic && pressOnly(classic, ps5::input::kCircle, ClassicController::kButtonId_A), "Circle presses the Classic Controller's A");
			auto loaded = saveAndLoad("controller1.xml is written for the Classic Controller");
			check(loaded && loaded->type() == EmulatedController::Classic && loaded->get_mapping_name(ClassicController::kButtonId_B) == "Cross",
				  "a Wii U Classic Controller again, with its mapping");
		}
		{
			auto wiimote = std::static_pointer_cast<WiimoteController>(typeOnPad(EmulatedController::Wiimote));
			check(wiimote && wiimote->get_device_type() == kWAPDevCore, "a Wiimote starts with no extension (Cemu's kWAPDevCore)");
			check(wiimote && wiimote->get_mapping_name(WiimoteController::kButtonId_A) == "Circle" &&
					  wiimote->get_mapping_name(WiimoteController::kButtonId_1) == "Square" && wiimote->get_mapping_name(WiimoteController::kButtonId_2) == "Cross" &&
					  wiimote->get_mapping_name(WiimoteController::kButtonId_B) == "Y-Trigger+",
				  "Wiimote: A Circle, B R2 (Y-Trigger+), 1 Square, 2 Cross");
			check(wiimote && wiimote->get_mapping_name(WiimoteController::kButtonId_Right) == "Up" &&
					  wiimote->get_mapping_name(WiimoteController::kButtonId_Up) == "Left",
				  "Wiimote alone: held sideways (the pad's up is its right, the pad's left its up)");
			check(wiimote && pressOnly(wiimote, ps5::input::kUp, WiimoteController::kButtonId_Right), "the D-pad's up presses the sideways Wiimote's right");
			// the pointer: a finger on the touch pad, as Cemu's DSU controller gives one
			pad.frame = {};
			pad.frame.connected = true;
			pad.frame.touching = true;
			pad.frame.touchX = 0.75f;
			pad.frame.touchY = 0.5f;
			wiimote->controllers_update_states();
			check(wiimote && wiimote->has_position() && wiimote->GetPositionVisibility() == PositionVisibility::FULL &&
					  std::fabs(wiimote->get_position().x - 0.75f) < 0.001f,
				  "the touch pad points the Wiimote (position seen while touched)");
			pad.frame.touching = false;
			wiimote->controllers_update_states();
			check(wiimote && wiimote->GetPositionVisibility() == PositionVisibility::NONE, "no pointer without a finger, before a game reads it");
			WiiRemoteTest(pad, wiimote, check);
			// the Nunchuck: Cemu's device type, the upright D-pad by default
			wiimote->set_device_type(kWAPDevMPLSFreeStyle);
			wiimote->clear_mappings();
			wiimote->set_default_mapping(wiimote->get_controllers()[0]);
			check(wiimote->get_mapping_name(WiimoteController::kButtonId_Up) == "Up" &&
					  wiimote->get_mapping_name(WiimoteController::kButtonId_Nunchuck_C) == "L1" &&
					  wiimote->get_mapping_name(WiimoteController::kButtonId_Nunchuck_Z) == "X-Trigger+" &&
					  wiimote->get_mapping_name(WiimoteController::kButtonId_Nunchuck_Up) == "Y-Axis-",
				  "Wiimote with Nunchuck: upright D-pad, C L1, Z L2 (X-Trigger+), the stick the left stick (Y-Axis-)");
			auto loaded = std::static_pointer_cast<WiimoteController>(saveAndLoad("controller1.xml is written for the Wiimote"));
			{
				const auto file = ActiveSettings::GetConfigPath("controllerProfiles/controller1.xml");
				std::ifstream in(file);
				std::string xml((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
				check(xml.find("<type>Wiimote</type>") != std::string::npos && xml.find(fmt::format("<device_type>{}</device_type>", (int)kWAPDevMPLSFreeStyle)) != std::string::npos,
					  "the profile names the Wiimote and its device type, as Cemu writes them");
			}
			check(loaded && loaded->type() == EmulatedController::Wiimote && loaded->get_device_type() == kWAPDevMPLSFreeStyle,
				  "a Wiimote with MotionPlus and Nunchuck again");
			check(loaded && loaded->get_data_format() == loaded->get_default_data_format(), "with that device's data format");
		}
		manager.delete_controller(1, true);
		MicrophoneTest(pad, check);
		RealGamePadTest(pad, check);
		LauncherServicesTest(pad, check);
		RealWiiRemoteTest(pad, check);
		ps5::input::SetPadSource(nullptr);
		std::printf("input test: %u checks, %u failed: %s\n", checks, failed, failed ? "FAIL" : "pass");
		// Ended as the other modes end (_exit): Cemu's static InputManager keeps its update thread, which a
		// normal exit would destroy while it runs (std::terminate)
		std::fflush(stdout);
		std::fflush(stderr);
		_exit(failed ? 1 : 0);
	}
}

int UpdateTest(const std::string& what); // launcher_updates.cpp
int SavesTest(); // launcher_saves.cpp
bool TakeOnlineFilesFrom(const std::string& folder); // launcher_online.cpp
int StatesFolderTest(const std::string& other); // launcher_states.cpp
int CoversTest(); // launcher_covers.cpp
int SaveCloseTest(const std::string& program);

int main(int argc, char** argv)
{
	Options o;
	if (!ParseOptions(argc, argv, o) || !ProfileMode(o.mode))
	{
		std::fprintf(stderr, "usage: %s --rpx FILE [--mode interpreter|singlecore|multicore] [--args ARGS] [--work FOLDER] [--out RESULTS] "
							 "[--timeout SECONDS]\n       %s --title-test --games FOLDER [--work FOLDER] [--timeout SECONDS]\n",
					 argv[0], argv[0]);
		return 2;
	}
	std::error_code ec;
	fs::path work = o.work.empty() ? fs::temp_directory_path() / fmt::format("cemu-guest-host-{}", getpid()) : fs::path(o.work);
	fs::create_directories(work, ec);
	const fs::path self = fs::read_symlink("/proc/self/exe", ec);
	SaveState::SetBuild(fmt::format("{} {}", fs::file_size(self, ec), fs::last_write_time(self, ec).time_since_epoch().count()));
	const fs::path rpx = fs::absolute(o.rpx, ec);

	// --forward-console-logging: the guest's OSReport lines on standard output, as the PC's command
	// line gives them to homebrew test setups.
	{
		char program[] = "cemu-guest-host";
		char option[] = "--forward-console-logging";
		char* args[] = {program, option, nullptr};
		LaunchSettings::HandleCommandline(2, args);
	}
	if (!o.net.empty() && !ps5::play::Mount(o.net))
	{
		std::fprintf(stderr, "cemu-guest-host: %s cannot be mounted\n", o.net.c_str());
		return 2;
	}
	if (!HeadlessInit(work, o.games.empty() ? std::string() : o.games.starts_with("/smb/") ? o.games : _pathToUtf8(fs::absolute(o.games, ec)), o.packFolder, o.settings))
	{
		std::fprintf(stderr, "the work folder %s cannot be used\n", work.string().c_str());
		return 2;
	}

	if (o.dumpCode)
	{
		fs::create_directories(ActiveSettings::GetUserDataPath("dump/recompiler"), ec);
		ActiveSettings::EnableDumpRecompilerFunctions(true);
	}
	if (o.inputTest)
		return InputTest();
	if (o.play)
	{
		CafeTitleList::JoinRefresh();
		for (const auto type : {TitleIdParser::TITLE_TYPE::BASE_TITLE, TitleIdParser::TITLE_TYPE::SYSTEM_TITLE})
			for (const TitleId id : CafeTitleList::GetAllTitleIds())
				if (TitleIdParser(id).GetType() == type)
					return ps5::play::Run(id, o.play, o.phone, o.pauseAt, o.pauseFor, o.loadingOut, o.script, std::atoi(o.playState.c_str()), o.playPatch);
		std::fprintf(stderr, "--play: no title in --games\n");
		return 2;
	}
	if (!o.update.empty())
		return UpdateTest(o.update);
	if (o.coversTest)
		return CoversTest();
	if (o.savesTest)
		return SavesTest();
	if (!o.statesFolderTest.empty())
		return StatesFolderTest(o.statesFolderTest);
	if (o.saveCloseTest)
		return SaveCloseTest(o.rpx);
	if (!o.live.empty())
	{
		CafeTitleList::JoinRefresh();
		for (const TitleId id : CafeTitleList::GetAllTitleIds())
			if (TitleIdParser(id).GetType() == TitleIdParser::TITLE_TYPE::BASE_TITLE)
				return ps5::live::Run(id, o.live, o.shownOut);
		std::fprintf(stderr, "--live: no title in --games\n");
		return 2;
	}

	// after HeadlessInit: its ExceptionHandler_Init (upstream's handler) is replaced for these signals
	if (!o.crashReport.empty() && !InstallCrashReport(o.crashReport))
	{
		std::fprintf(stderr, "the crash report %s cannot be written\n", o.crashReport.c_str());
		return 2;
	}

	if (o.titleTest)
	{
		OutputTap tap;
		if (!tap.Start())
			return 2;
	{
		g_ps5UseTitleUpdate = !o.noUpdate;
		return TitleTest(tap, o.timeout);
	}
	}

	if (!o.onlineFrom.empty() && !TakeOnlineFilesFrom(o.onlineFrom))
		return 1;

	// The CPU mode: a game profile for the program's placeholder title id (CafeSystem derives it
	// from the RPX's hash; the profile is loaded before the run, as the PC's game list loads it).
	{
		const std::string profile = fmt::format("[CPU]\ncpuMode = {}\n", ProfileMode(o.mode));
		const fs::path path = ActiveSettings::GetConfigPath("gameProfiles/{:016x}.ini", 0);
		std::ofstream(path) << profile;
		g_current_game_profile->Reset();
		g_current_game_profile->Load(0);
	}

	if (o.capture || o.shown || !o.shownPausedOut.empty())
		return CaptureRuns(o, rpx);

	OutputTap tap;
	if (!tap.Start())
		return 2;
	ps5::frontend::GuestRunOptions run;
	run.program = _pathToUtf8(rpx);
	run.arguments = o.args;
	run.timeoutSeconds = o.timeout;
	// --pause-at: the quick menu's pause in the middle of the run, from the poll (the console's game
	// session pauses from its poll too). While paused, no core may run and the guest's clock must stand
	// still; after the resume the program must end as an unpaused run ends, with the same results.
	struct PauseCheck
	{
		uint64_t launchNs = 0;
		bool paused = false, done = false, ok = true;
		uint64_t pausedNs = 0, guestTicksAtPause = 0;
		int coresStopped = 0;
		std::string why;
	} pause;
	if (o.pauseAt)
	{
		pause.launchNs = NowNs();
		run.poll = [&pause, &o]() {
			if (pause.done)
				return false;
			const uint64_t now = NowNs();
			if (!pause.paused)
			{
				if (now - pause.launchNs < uint64_t(o.pauseAt) * 1000000ull || !CafeSystem::IsTitleRunning())
					return false;
				if (!CafeSystem::PauseTitle() || !CafeSystem::IsTitlePaused())
				{
					pause.ok = false;
					pause.why = "PauseTitle did not pause";
					pause.done = true;
					return false;
				}
				pause.paused = true;
				pause.pausedNs = now;
				std::this_thread::sleep_for(std::chrono::milliseconds(50)); // every core reaches the gate within a time slice
				pause.guestTicksAtPause = PPCTimer_getFromRDTSC();
				return false;
			}
			if (now - pause.pausedNs < uint64_t(o.pauseFor) * 1000000ull)
			{
				pause.coresStopped = std::max(pause.coresStopped, coreinit::OSPS5PausedCoreCount());
				return false;
			}
			const uint64_t ticks = PPCTimer_getFromRDTSC();
			if (ticks != pause.guestTicksAtPause)
			{
				pause.ok = false;
				pause.why = fmt::format("the guest clock moved by {} ticks while paused", ticks - pause.guestTicksAtPause);
			}
			if (pause.coresStopped < 1)
			{
				pause.ok = false;
				pause.why = "no core stopped at the pause";
			}
			if (CafeSystem::PauseTitle())
			{
				pause.ok = false;
				pause.why = "a second PauseTitle paused again";
			}
			if (!CafeSystem::ResumeTitle() || CafeSystem::IsTitlePaused())
			{
				pause.ok = false;
				pause.why = "ResumeTitle did not resume";
			}
			pause.done = true;
			return false;
		};
	}
	// --state-save, --state-load (run-state-test.py)
	StateRun states(o);
	if (o.UsesStates())
		run.poll = [&states]() { return states.Poll(); };
	ps5::stuck::Watch stuckWatch;
	auto started = std::chrono::steady_clock::now();
	bool held = false;
	if (o.stuckWatch || o.holdCoreAt)
		run.poll = [&, pausePoll = run.poll]() {
			if (o.stuckWatch)
				stuckWatch.Look();
			if (coreinit::OSGetSchedulerThreads().empty())
				started = std::chrono::steady_clock::now();
			else if (o.holdCoreAt && !held && std::chrono::steady_clock::now() - started >= std::chrono::milliseconds(o.holdCoreAt))
			{
				held = true;
				struct sigaction action{};
				action.sa_handler = [](int) { for (;;) ::pause(); };
				sigaction(SIGUSR1, &action, nullptr);
				pthread_kill(coreinit::OSGetSchedulerThreads().at(0), SIGUSR1);
			}
			return pausePoll && pausePoll();
		};
	ps5::stuck::g_neverEnds = [] {
		// The log has a thread of its own. When that takes the second line, it has written all that came before the first.
		cemuLog_waitForFlush();
		cemuLog_log(LogType::Force, "the title's end was given up");
		cemuLog_waitForFlush();
		std::fprintf(stderr, "cemu-guest-host: the title's end was given up\n");
		std::fflush(nullptr);
		_exit(3);
	};
	const ps5::frontend::GuestRunResult result = ps5::frontend::RunGuestProgram(run);
	tap.Stop();
	if (o.pauseAt)
	{
		if (!pause.done)
		{
			pause.ok = false;
			pause.why = "the program ended before the pause ended";
		}
		std::printf("cemu-guest-host: pause: %s after %u ms for %u ms, %d core(s) stopped, the guest clock %s%s%s\n", pause.ok ? "passed" : "FAILED",
					o.pauseAt, o.pauseFor, pause.coresStopped, pause.ok ? "stood still" : "checked", pause.why.empty() ? "" : ": ", pause.why.c_str());
	}

	const ps5::frontend::GuestTestReport& report = tap.Report();
	std::printf("cemu-guest-host: %s, mode %s (%s), %s, %.1f s\n", run.program.c_str(), o.mode.c_str(), result.cpuMode,
				!result.prepared ? "did not load" : result.exited ? "exited" : "TIME LIMIT", result.seconds);
	std::printf("cemu-guest-host: %s\n", report.Summary().c_str());
#if defined(CEMU_PS5_ABI_ON_HOST)
	// pc-ps5abi: the recompiler's host calls went through the PS5's thunks
	const ps5::cpu::AbiThunkStats thunks = ps5::cpu::GetAbiThunkStats();
	std::printf("cemu-guest-host: PS5 ABI path: %u host-call thunks in %u chunks, %llu lookups\n", thunks.thunks, thunks.chunks,
				static_cast<unsigned long long>(thunks.lookups));
#endif
	if (!o.out.empty())
	{
		std::ofstream out(o.out);
		out << "# cemu-guest-test results: mode " << o.mode << " (" << result.cpuMode << ")\n";
		for (const std::string& line : report.Deterministic())
			out << line << "\n";
	}
	CafeSystem::Shutdown();
	std::fflush(stdout);
	// Cemu's threads (audio, title list, timers) are not all joined by Shutdown: leave at once.
	_exit(result.exited && report.Passed() && pause.ok && states.Right() ? 0 : 1);
}
