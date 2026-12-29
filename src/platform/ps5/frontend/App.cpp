// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the title's main (M6: games from the launcher; M3: the launcher on the display; M2: the
// core started headless).
//
// ps5/docs/ROADMAP.md: the title starts, hides the splash, starts Cemu's core without a window
// (frontend/Init.cpp: /data/cemu, settings.xml, mlc01, CafeSystem::Initialize, the title list from
// games/ and the save list, the graphics driver's environment and Vulkan's global commands), runs the
// platform self-test when asked, then shows the launcher on Cemu's own VulkanRenderer
// (frontend/LauncherDisplay.cpp) until Quit, and exits through the shell. Play runs the game on its
// own renderer (frontend/GameSession.h) and shows the launcher again when it ends, any number of times
// in one process. The CPU runs in CPU > Mode (Cemu's cpu_mode, Auto by default: the recompiler, M4b),
// and Debug > CPU Test Program runs the CPU test program headless first, once (M4a, frontend/CpuTest.h).
// The order of main follows ARCHITECTURE.md 4.1:
//   boot log, klog capture, crash reporter, splash, the harness's one-shot request, platform facts
//   (MXCSR, BSS, memory, firmware), the headless init, the Debug settings, paths, the CPU mode, the
//   controllers at start (L1 and R1 held: the safety net), the self-test, the CPU test, the title
//   mount test, the display prepared (the rate, the output size), the graphics test, the launcher
//   on the display (the renderer made, shown, shut down) and each game played from it, the core shut down
//   (the title list's refresh joined), the bytes written, then the exit: main returns, and
//   catchReturnFromMain asks the shell to close the title (never exit(): ps5-homebrew platform
//   contracts, "Ending a title").
// Write policy (ARCHITECTURE.md 4.11): the boot log stays in memory unless Debug > Boot Log is
// Always, the harness asked for this run, the start failed or the title crashed.
//
// Console functions used, and where each is declared or proven:
//   ps5_klog_capture_stderr, sceKernelDebugOutText    ps5platform/klog.h
//   ps5_memory_query                                  ps5platform/memory.h
//   ps5_heap_stats, ps5_heap_set_arenas               ps5platform/heap.h
//   sceKernelGetSystemSwVersion                       ps5platform/kernel.h
//   sceSystemServiceHideSplashScreen, sceSystemServiceLoadExec, sceKernelUsleep
//       no SDK header; declared as PS5_VulkanTemplate's ps5/src/platform.c and Crux2's ps5/src/platform.c
//       declare them (owner-verified on the console: ARCHITECTURE.md 7)

#include "diag/bootlog.h"
#include "diag/crash.h"
#include "cpu/fp_env.h"
#include "diag/selftest.h"
#include "Cafe/SaveState/SaveState.h"
#include "frontend/CemuLibrary.h"
#include "frontend/CpuTest.h"
#include "frontend/GameSession.h"
#include "frontend/GraphicPackServices.h"
#include "frontend/ModServices.h"
#include "frontend/SaveServices.h"
#include "frontend/RealRemotes.h"
#include "frontend/ShaderCacheServices.h"
#include "frontend/TitleTest.h"
#include "frontend/TitleUpdateServices.h"
#include "frontend/UpdateServices.h"
#include "frontend/GuestRun.h"
#include "frontend/Init.h"
#include "frontend/LauncherConfig.h"
#include "frontend/LauncherDisplay.h"
#include "frontend/TestRequest.h"
#include "storage/WriteHelper.h"
#include "storage/WritePolicy.h"
#include "sys/crt.h"
#include "sys/Sandbox.h"
#include "sys/SystemModules.h"
#include "sys/threads.h"
#include "ui/PadHubPS5.h"
#include "vfs/ps5_vfs.h"

#include "config/ActiveSettings.h"
#include "config/CemuConfig.h"
#include "ui/Settings.h"
#include "vulkan/RadvEnv.h"

#include <chrono>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#include <sys/stat.h>
#include <thread>

#include <ps5platform/heap.h>
#include <ps5platform/kernel.h>
#include <ps5platform/klog.h>
#include <ps5platform/memory.h>

#include "cemu_ps5_identity.h" // generated: ps5/tools/build.sh (or CMake's placeholder)

extern "C"
{
	int sceSystemServiceHideSplashScreen(void);
	int sceSystemServiceLoadExec(const char* path, const char* const* argv);
	int sceKernelUsleep(unsigned microseconds);
	extern const char __executable_start[] __attribute__((weak)); // ps5/link/cemu-title.ld
}

#define CEMU_PS5_TITLE_ID "PPSA99250"

namespace
{
	char s_titleFolder[160] = "/app0";

	bool Exists(const char* path, bool* isDirectory = nullptr)
	{
		struct stat st;
		if (stat(path, &st) != 0)
			return false;
		if (isDirectory)
			*isDirectory = S_ISDIR(st.st_mode);
		return true;
	}

	// Inside the sandbox the title's folder is /app0; it is installed at /data/homebrew/<id>
	// (ps5-homebrew title packaging, "The title folder"; Crux2's FindTitleFolder). Outside the sandbox
	// /app0 is gone: sys/Sandbox.h's FindTitleFolderOutside finds it again.
	void FindTitleFolder()
	{
		static constexpr const char* kCandidates[] = {"/app0", "/data/homebrew/" CEMU_PS5_TITLE_ID};
		for (const char* candidate : kCandidates)
		{
			char probe[192];
			std::snprintf(probe, sizeof(probe), "%s/eboot.bin", candidate);
			if (Exists(probe))
			{
				std::snprintf(s_titleFolder, sizeof(s_titleFolder), "%s", candidate);
				return;
			}
		}
	}

	// The virtual file layer's shadow file (a stream's stand-in FILE): param.json in the title folder,
	// wherever that is now (ps5_vfs.cpp's default names /app0's, which is gone outside the sandbox).
	char s_shadowPath[192] = "";

	void LogPlatform()
	{
		struct ps5_kernel_sw_version version{};
		version.size = sizeof(version);
		if (sceKernelGetSystemSwVersion(&version) == 0)
			ps5::bootlog::Line("system software: %.*s (0x%08x)", static_cast<int>(sizeof(version.text)), version.text,
							   version.version);
		else
			ps5::bootlog::Line("system software: not read");
		// The same at every start up to firmware 13; at random from 14.00 on, unless the homebrew enabler prevents it.
		ps5::bootlog::Line("loaded at: the program 0x%llx, libc.prx 0x%llx",
						   static_cast<unsigned long long>(reinterpret_cast<uintptr_t>(&__executable_start[0])), ps5::sys::ModuleAddress("libc"));

		ps5::threads::LogMxcsr("start");
		ps5::bootlog::Line("bss: %llu KiB; %llu bytes were not zero at _start and were cleared",
						   static_cast<unsigned long long>(g_ps5_crt_bss_bytes >> 10),
						   static_cast<unsigned long long>(g_ps5_crt_bss_dirty_bytes));

		struct ps5_memory_stats memory{};
		if (ps5_memory_query(&memory))
			ps5::bootlog::Line("memory: direct %llu MiB, free %llu MiB in %u ranges (largest %llu MiB); flexible free %llu MiB",
							   static_cast<unsigned long long>(memory.total_bytes >> 20),
							   static_cast<unsigned long long>(memory.free_bytes >> 20), memory.free_ranges,
							   static_cast<unsigned long long>(memory.largest_bytes >> 20),
							   static_cast<unsigned long long>(memory.flexible_bytes >> 20));
		else
			ps5::bootlog::Line("memory: not read");
		struct ps5_heap_stats heap{};
		ps5_heap_stats(&heap);
		ps5::bootlog::Line("heap: %llu MiB mapped (peak %llu MiB) in %u segments, %u arenas, %llu libc fallbacks",
						   static_cast<unsigned long long>(heap.mapped_bytes >> 20),
						   static_cast<unsigned long long>(heap.peak_bytes >> 20), heap.segments, heap.arenas,
						   heap.libc_fallbacks);
	}

	// The paths of ARCHITECTURE.md 4.10 (the headless init made the data folder).
	void LogPaths()
	{
		ps5::bootlog::Line("paths: title folder %s", s_titleFolder);
		bool isDirectory = false;
		const std::string data = _pathToUtf8(ActiveSettings::GetUserDataPath());
		const bool dataThere = Exists(data.c_str(), &isDirectory);
		ps5::bootlog::Line("paths: home folder /data/cemu, its games/ %s; data folder %s: %s; keys.txt %s", Exists("/data/cemu/games") ? "there" : "NOT there",
						   data.c_str(), dataThere ? (isDirectory ? "there" : "there, but not a folder") : "NOT there",
						   Exists((data + "/keys.txt").c_str()) ? "there" : "not there (the user supplies it)");
		char resources[192];
		std::snprintf(resources, sizeof(resources), "%s/resources", s_titleFolder);
		ps5::bootlog::Line("paths: %s: %s", resources, Exists(resources) ? "there" : "NOT there (the package is incomplete)");
	}

	// CPU > Mode (Cemu's cpu_mode, loaded with settings.xml by the init), or the harness's
	// testing.cpu for this run. A game profile's own mode still wins at a game's start, as on the PC.
	void ApplyCpuMode(const ps5::frontend::TestRequest& request)
	{
		if (request.cpuMode >= 0)
			GetConfig().cpu_mode = static_cast<CPUMode>(request.cpuMode);
		ps5::bootlog::Line("cpu: CPU > Mode: %s%s; the next title runs as %s", ps5::ui::ValueName(ps5::frontend::LauncherSettings(), ps5::ui::SettingId::CpuMode),
						   request.cpuMode >= 0 ? " (the test asked for another for this run)" : "", ps5::frontend::CpuModeName());
	}

	// Debug > CPU Test Program runs once: it is turned off and saved before the program starts (one
	// write to settings.xml), so a crash or a hang in the program cannot keep the launcher from the
	// next start. When that save fails the program does not run. L1 and R1 held at start skip it (it
	// is off already). The harness's testing.cpu_test runs it whatever the setting and the pads.
	// Debug > Title Mount Test runs once the same way (frontend/TitleTest.h).
	bool OneShotWanted(const char* what, const char* setting, bool ps5::ui::UiSettings::*flag, bool fromSetting, bool fromRequest, bool padsHeld)
	{
		bool turnedOff = true;
		if (fromSetting)
		{
			ps5::ui::UiSettings off = ps5::frontend::LauncherSettings();
			off.*flag = false;
			ps5::frontend::LauncherConfigStore store;
			turnedOff = store.Save(off);
			ps5::bootlog::Line("%s: Debug > %s runs once: %s", what, setting, turnedOff ? "turned off and saved" : "it could NOT be turned off (settings.xml not saved)");
		}
		if (fromRequest)
			return true;
		if (!turnedOff)
		{
			ps5::bootlog::Line("%s: not run (it would run at every start)", what);
			return false;
		}
		if (padsHeld)
		{
			ps5::bootlog::Line("%s: skipped: L1 and R1 were held at start", what);
			return false;
		}
		return true;
	}

	bool CpuTestWanted(bool fromSetting, bool fromRequest, bool padsHeld)
	{
		return OneShotWanted("cpu test", "CPU Test Program", &ps5::ui::UiSettings::cpuTestProgram, fromSetting, fromRequest, padsHeld);
	}

	bool GuestCrashWanted(bool fromSetting, bool fromRequest, bool padsHeld)
	{
		return OneShotWanted("guest crash test", "Guest Crash Test", &ps5::ui::UiSettings::guestCrashTest, fromSetting, fromRequest, padsHeld);
	}

	bool TitleTestWanted(bool fromSetting, bool fromRequest, bool padsHeld)
	{
		return OneShotWanted("title test", "Title Mount Test", &ps5::ui::UiSettings::titleMountTest, fromSetting, fromRequest, padsHeld);
	}

	bool GfxTestWanted(bool fromSetting, bool fromRequest, bool padsHeld)
	{
		return OneShotWanted("gfx test", "Graphics Test Program", &ps5::ui::UiSettings::graphicsTestProgram, fromSetting, fromRequest, padsHeld);
	}

	// The game list's name of a title, for the log before the title is prepared.
	std::string LibraryName(const ps5::ui::ILibrary& library, uint64_t titleId)
	{
		std::vector<ps5::ui::LibraryEntry> entries;
		library.Snapshot(entries);
		for (const ps5::ui::LibraryEntry& entry : entries)
			if (entry.titleId == titleId)
				return entry.name;
		return std::string();
	}
}

int main(int, char**)
{
	FindTitleFolder();
	// the eboot.bin that runs, to know its folder again outside the sandbox (OGBox)
	const ps5::sys::EbootIdentity running = ps5::sys::EbootOf(s_titleFolder);
	umask(0); // folders 0777 and files 0666, usable over FTP (ARCHITECTURE.md 4.10)
	ps5::bootlog::Begin(s_titleFolder);
	// before any compile thread: with the SDK's 8 arenas they wait on each other's (the RPCS3 port measured 9 of
	// 13 waiting with 8, 1 of 13 with 32; ps5/patches/PS5_PayloadSDK)
	ps5::bootlog::Line("heap: threads share %u arenas", ps5_heap_set_arenas(32));

	const std::time_t now = std::time(nullptr);
	char when[64] = "";
	if (const std::tm* const tm = std::gmtime(&now))
		std::strftime(when, sizeof(when), "%Y-%m-%d %H:%M:%S UTC", tm);
	// Line 1: the title and its version. Line 2: the build identity (dist/<id>/build-identity.txt).
	ps5::bootlog::Line("Cemu-PS5 %s (%s), Cemu %s, starts %s", CEMU_PS5_VERSION, CEMU_PS5_TITLE_ID, CEMU_PS5_CEMU_REVISION, when);
	SaveState::SetBuild(CEMU_PS5_BUILD_IDENTITY);
	ps5::bootlog::Line("build: %s (source %s%s; built %s)", CEMU_PS5_BUILD_IDENTITY, CEMU_PS5_SOURCE_REVISION,
					   CEMU_PS5_SOURCE_DIRTY ? ", uncommitted changes" : "", CEMU_PS5_BUILD_DATE);
	ps5::bootlog::Line("pins: payload SDK %s, PS5_Vulkan tree %s, RADV from PS5_Mesa tree %s (archive sha256 %s)", CEMU_PS5_PIN_SDK, CEMU_PS5_PIN_VULKAN,
					   CEMU_PS5_PIN_MESA, CEMU_PS5_RADV_SHA256);
	ps5::bootlog::Line("compiler: %s", __VERSION__);

	// Leaving the sandbox for USB drives, first of all, on this one thread before any worker exists
	// (the credential edit is not safe once a thread could be opening a file). ps5/elevation, Crux2's
	// helper with OGBox's reference-count fix; the setting is read raw (the config system has not run).
	// Debug > Boot Log: Always: the log is on the disk before the helper runs, so a console that goes down there leaves
	// one. Without a thread yet (WriteOut); the lines follow one another to the file once the title folder is known.
	const bool logFromTheStart = ps5::sys::RawSetting("/data/cemu/config/settings.xml", "BootLog") == "1";
	if (logFromTheStart)
	{
		ps5::bootlog::Line("sandbox: the helper is started next; when this is the log's last line, the console went down there");
		(void)ps5::bootlog::WriteOut("Debug > Boot Log: Always");
	}
	const ps5::sys::SandboxResult sandbox = ps5::sys::LeaveSandbox(s_titleFolder, "/data/cemu/config", "/data/cemu");
	ps5::bootlog::Line("sandbox: Search USB Drives %s; elevation: %s", sandbox.usbWanted ? "on" : "off", sandbox.statusText.c_str());
	for (const std::string& step : sandbox.steps)
		ps5::bootlog::Line("sandbox:   %s", step.c_str());
	if (sandbox.unbalanced)
		ps5::bootlog::Line("sandbox: WARNING: the elevation was granted the old way (ok_unbalanced): each start and exit of the "
						   "title unbalances the root's references, and enough of them bring the console down. Update the payload "
						   "loader, or turn Search USB Drives off");
	if (sandbox.elevated)
	{
		// /app0 is gone now: the title folder under the name that reaches it, for the boot log, resources/,
		// the test request, param.json (120 Hz) and the virtual file layer's shadow file
		std::string note;
		char outside[sizeof(s_titleFolder)];
		if (ps5::sys::FindTitleFolderOutside(running, outside, sizeof(outside), note))
		{
			std::snprintf(s_titleFolder, sizeof(s_titleFolder), "%s", outside);
			ps5::bootlog::SetTitleFolder(s_titleFolder);
		}
		ps5::bootlog::Line("sandbox: %s", note.c_str());
		std::string drives;
		for (const ps5::sys::Drive& drive : ps5::sys::Drives())
			drives += (drives.empty() ? "" : ", ") + drive.label + " " + drive.root;
		ps5::bootlog::Line("sandbox: drives: %s", drives.empty() ? "none mounted" : drives.c_str());
	}
	ps5::frontend::SetRealRemotesSandbox(sandbox.elevated);
	if (logFromTheStart)
		(void)ps5::bootlog::Stream("Debug > Boot Log: Always");
	ps5::writehelper::SetTitleFolder(s_titleFolder); // the elevation is over: the payload loader is free
	ps5::frontend::RecoverTitleUpdate(s_titleFolder);
	std::snprintf(s_shadowPath, sizeof(s_shadowPath), "%s/sce_sys/param.json", s_titleFolder);
	ps5vfs_set_shadow_path(s_shadowPath);

	const int klog = ps5_klog_capture_stderr("[Cemu] ");
	ps5::bootlog::Line("klog: standard error captured: %s", klog == 0 ? "yes" : std::strerror(errno));
	ps5::crash::Install();
	ps5::bootlog::Line("splash: hidden (sceSystemServiceHideSplashScreen %d)", sceSystemServiceHideSplashScreen());

	const ps5::frontend::TestRequest request = ps5::frontend::TakeTestRequest(s_titleFolder);
	// A run the harness asked for streams its log to the file from here on, so a hang or a kill
	// still leaves it (the harness deleted the previous one before the launch).
	if (request.present)
		ps5::bootlog::KlogInGames();
	if (request.present && !ps5::bootlog::Stream("asked by the test harness"))
		std::fprintf(stderr, "boot log: could not be written to %s\n", s_titleFolder);

	LogPlatform();

	const uintptr_t base = reinterpret_cast<uintptr_t>(&__executable_start[0]);
	const uintptr_t init = reinterpret_cast<uintptr_t>(&ps5::frontend::HeadlessInit);
	ps5::bootlog::Line("core: the headless init (program + 0x%llx) starts", static_cast<unsigned long long>(init - base));
	const bool started = ps5::frontend::HeadlessInit(s_titleFolder);

	// Debug settings (settings.xml, loaded by the init), or the harness's request for this run.
	const ps5::ui::UiSettings& settings = ps5::frontend::LauncherSettings();
	const bool bootLogAlways = settings.bootLog == ps5::ui::BootLogMode::Always || request.present;
	const bool selfTest = settings.platformSelfTest || request.platformSelfTest;
	ps5::cpu::SetDenormalsAreZero(settings.denormalsAreZero || request.denormalsAreZero);
	const bool capabilityDump = settings.capabilityDump || request.capabilityDump;
	const int resolution = request.display >= 0 ? request.display : static_cast<int>(settings.resolution);
	const bool refresh120 = request.refresh >= 0 ? request.refresh == 1 : settings.refreshRate == ps5::ui::RefreshRate::Hz120;
	const bool vrr = request.vrr >= 0 ? request.vrr == 1 : settings.variableRefreshRate;
	ps5::bootlog::Line("settings: Boot Log: %s; Platform Self-Test: %s; Denormals Are Zero: %s; Capability Dump: %s; Display "
					   "Resolution: %s%s; Refresh Rate: %s%s; Variable Refresh Rate (VRR): %s%s",
					   ps5::ui::ValueName(settings, ps5::ui::SettingId::BootLog),
					   ps5::ui::ValueName(settings, ps5::ui::SettingId::PlatformSelfTest),
					   ps5::ui::ValueName(settings, ps5::ui::SettingId::DenormalsAreZero),
					   ps5::ui::ValueName(settings, ps5::ui::SettingId::CapabilityDump),
					   ps5::ui::ValueName(settings, ps5::ui::SettingId::DisplayResolution), request.display >= 0 ? " (the test asked for another)" : "",
					   ps5::ui::ValueName(settings, ps5::ui::SettingId::RefreshRate), request.refresh >= 0 ? " (the test asked for another)" : "",
					   ps5::ui::ValueName(settings, ps5::ui::SettingId::VariableRefreshRate), request.vrr >= 0 ? " (the test asked for another)" : "");
	LogPaths();
	ApplyCpuMode(request);
	// Debug > Graphics Driver Test was set before Vulkan started (the init, vulkan/RadvEnv.cpp); Debug >
	// Shader Multiplication and Shader Dump apply to every shader Cemu translates from here on.
	ps5::vulkan::SetShaderMultiplication(static_cast<int>(settings.shaderMultiplication));
	if (settings.shaderDump)
	{
		std::error_code ec;
		fs::create_directories(ActiveSettings::GetUserDataPath("dump/shaders"), ec);
		ActiveSettings::EnableDumpShaders(true);
	}
	ps5::bootlog::Line("settings: Graphics Driver Test: %s; Shader Multiplication: %s; Shader Dump: %s%s",
					   ps5::ui::ValueName(settings, ps5::ui::SettingId::GraphicsDriverTest),
					   ps5::ui::ValueName(settings, ps5::ui::SettingId::ShaderMultiplication),
					   ps5::ui::ValueName(settings, ps5::ui::SettingId::ShaderDump),
					   settings.shaderDump ? " (to dump/shaders in the data folder)" : "");
	// Debug > Boot Log: Always: the lines go to the file from here on, as they are logged.
	if (settings.bootLog == ps5::ui::BootLogMode::Always && !request.present && !ps5::bootlog::Streaming() && !ps5::bootlog::Stream("Debug > Boot Log: Always"))
		std::fprintf(stderr, "boot log: could not be written to %s\n", s_titleFolder);

	// The controllers at start, before anything long runs: L1 and R1 held skip the CPU test and set
	// 60 Hz (the safety net). The hub stays open for the launcher.
	ps5::ui::PadHubPS5 pads;
	ps5::frontend::StartPads startPads;
	if (started)
		startPads = ps5::frontend::ReadStartPads(pads);

	unsigned selfTestFailed = 0;
	if (started && selfTest)
		selfTestFailed = ps5::diag::RunPlatformSelfTest();

	// Debug > CPU Test Program, once (or testing.cpu_test): the CPU test before the launcher, headless.
	bool cpuTestFailed = false;
	if (started && (settings.cpuTestProgram || request.cpuTest) && CpuTestWanted(settings.cpuTestProgram, request.cpuTest, startPads.held))
	{
		ps5::frontend::CpuTestOptions cpuTest;
		if (request.cpuTestClock > 0)
			cpuTest.clockSeconds = static_cast<unsigned>(request.cpuTestClock);
		cpuTestFailed = !ps5::frontend::RunCpuTest(cpuTest);
	}

	// Debug > Guest Crash Test, once (or testing.guest_crash): the CPU test program's guest null read. It
	// is turned off and saved first, so the next start is a normal one; the title stops on the fault.
	if (started && (settings.guestCrashTest || request.guestCrash) && GuestCrashWanted(settings.guestCrashTest, request.guestCrash, startPads.held))
	{
		ps5::frontend::CpuTestOptions crashTest;
		crashTest.clockSeconds = 0;
		crashTest.timeoutSeconds = 120;
		crashTest.guestCrash = true;
		cpuTestFailed = !ps5::frontend::RunCpuTest(crashTest) || cpuTestFailed;
		ps5::bootlog::Line("guest crash test: the program did NOT stop on the null read (the launcher follows)");
	}

	// Debug > Title Mount Test, once (or testing.title_test): every game mounted, the test titles run.
	bool titleTestFailed = false;
	if (started && (settings.titleMountTest || request.titleTest) && TitleTestWanted(settings.titleMountTest, request.titleTest, startPads.held))
	{
		ps5::frontend::TitleTestOptions titleTest;
		titleTest.line = [](const std::string& line) { ps5::bootlog::Line("%s", line.c_str()); };
		titleTest.attachReport = [](ps5::frontend::GuestTestReport* report) { ps5::frontend::AttachGuestReport(report); };
		titleTestFailed = !ps5::frontend::RunTitleMountTest(titleTest).Passed();
	}

	unsigned displayFailed = 0;
	bool gfxTestFailed = false;
	if (started)
	{
		ps5::frontend::CemuLibrary library;
		library.Start(); // the scan runs in the background; the launcher shows it as it goes
		ps5::frontend::DisplayOptions display;
		display.titleFolder = s_titleFolder;
		display.resolution = resolution;
		display.refresh120 = refresh120;
		display.vrr = vrr;
		display.refreshWhy = request.refresh >= 0 ? "the test request" : "Graphics > Refresh Rate";
		display.selfTest = selfTest;
		display.capabilityDump = capabilityDump;
		display.screenshot = request.screenshot;
		// A run the harness asked for closes itself; otherwise the launcher runs until Quit.
		display.seconds = request.present ? (request.seconds > 0 ? request.seconds : (selfTest ? 40 : 20)) : 0;
		display.version = CEMU_PS5_VERSION;
		display.buildIdentity = CEMU_PS5_BUILD_IDENTITY;
		display.titleId = CEMU_PS5_TITLE_ID;
		display.platformNote = "";
		// Once: L1 and R1 held at start, the rate asked of the driver, the output size.
		const bool displayReady = ps5::frontend::PrepareDisplay(startPads, display);
		int width = 0, height = 0;
		ps5::frontend::OutputSize(width, height);

		// Debug > Graphics Test Program, once (or testing.gfx_test): on the display, before the launcher.
		if (displayReady && (settings.graphicsTestProgram || request.gfxTest) &&
			GfxTestWanted(settings.graphicsTestProgram, request.gfxTest, startPads.held))
			gfxTestFailed = !ps5::frontend::RunGraphicsTest(pads, "/data/cemu", s_titleFolder, width, height);

		// The launcher, and each game played from it in this process (frontend/GameSession.h): the
		// launcher's renderer is gone when a game starts, and the game's when the launcher is back.
		unsigned games = 0;
		for (;;)
		{
			const ps5::frontend::DisplayResult shown = ps5::frontend::RunLauncherOnDisplay(library, pads, startPads, display);
			if (display.firstShow)
				displayFailed = shown.shown ? shown.selfTestFailed : 1;
			else if (!shown.shown)
			{
				// After a game: no launcher to come back to (its renderer could not be made again): the title
				// ends, and the boot log is written for it
				ps5::bootlog::Line("display: the launcher could not be shown again after the game; the title ends");
				displayFailed = 1;
			}
			if (!shown.playTitle)
				break;
			ps5::frontend::GameRequest game;
			game.titleId = shown.playTitle;
			game.name = LibraryName(library, shown.playTitle);
			game.state = shown.playState;
			++games;
			ps5::bootlog::Line("game: game %u of this session", games);
			ps5::frontend::GameResult played = ps5::frontend::RunGame(game, pads, width, height);
			// The In-Game Menu's Restart Game: the same game again, straight away; or a title that starts another
			// one (the Wii U Menu a game, a game itself again). A few times at most in a row, longer runs not counted.
			for (int restarts = 0; (played.restart || played.startsTitle) && played.launched && restarts < 8; ++restarts)
			{
				if (played.seconds > 10.0)
					restarts = 0;
				if (played.startsTitle)
				{
					game.titleId = played.startsTitle;
					game.name = LibraryName(library, game.titleId);
				}
				game.state = played.startsState;
				++games;
				ps5::bootlog::Line("game: game %u of this session (%s)", games, played.startsTitle ? "started by the title before it" : played.startsState >= 0 ? "a save state with other Community Patches" : "Restart Game");
				played = ps5::frontend::RunGame(game, pads, width, height);
			}
			display.firstShow = false;
			display.startTab = shown.playTab;
			display.focusTitle = shown.playTitle;
			display.messageTitle = played.messageTitle;
			display.message = played.message;
		}
		library.Stop();
	}
	// PS5: a community graphic packs download still running is cancelled and its thread joined
	ps5::frontend::StopGraphicPackDownload(true);
	ps5::frontend::StopShaderCacheDownload(true);
	ps5::frontend::StopModWork();
	ps5::frontend::StopSaveWork();
	ps5::frontend::StopGameUpdate(true);
	ps5::frontend::StopTitleUpdates();
	ps5::frontend::StopRealRemotes(); // they are switched off, and the adapter or the console's Bluetooth is let go
	if (started)
	{
		// ARCHITECTURE.md 4.1 step 4: the core shut down, after the title list's refresh (and the
		// cache it stores) ended.
		ps5::frontend::HeadlessShutdown();
		ps5::bootlog::Line("core: shut down");
	}

	ps5::threads::LogMxcsr("exit");
	ps5::storage::LogTotals("exit");
	const ps5::writehelper::Totals helper = ps5::writehelper::Counted();
	ps5::bootlog::Line("write helper: %.1f MB in %u writes by the helper, %.1f MB in %u by the title itself, %u failures", helper.helperBytes / 1048576.0,
					   helper.helperWrites, helper.ownBytes / 1048576.0, helper.ownWrites, helper.failures);
	const char* why = !started		   ? "the start failed"
					  : selfTestFailed ? "the self-test failed"
					  : cpuTestFailed  ? "the CPU test failed"
					  : titleTestFailed ? "the title mount test failed"
					  : gfxTestFailed  ? "the graphics test failed"
					  : displayFailed  ? (selfTest ? "the display or its checks failed" : "the display failed")
					  : bootLogAlways  ? "asked"
					  : ps5::bootlog::WrittenOut() ? "written out earlier in this session; now to the exit"
									   : nullptr;
	if (why)
	{
		if (!ps5::bootlog::WriteOut(why))
			std::fprintf(stderr, "boot log: could not be written to %s\n", s_titleFolder);
	}
	else
		ps5::bootlog::Line("boot log: kept in memory (Debug > Boot Log: When Needed); nothing written");
	return 0;
}

// The CRT (sys/crt.cpp) calls this after main returns: the title asks the shell to close it, then
// waits, and never returns (ps5-homebrew platform contracts, "Ending a title").
extern "C" void catchReturnFromMain(int status)
{
	ps5::bootlog::Line("exit status %d: asking the shell to close the title", status);
	(void)ps5::bootlog::Flush(3.0);
	std::fflush(nullptr);
	(void)sceSystemServiceLoadExec("exit", nullptr);
	for (;;)
		sceKernelUsleep(100000);
}
