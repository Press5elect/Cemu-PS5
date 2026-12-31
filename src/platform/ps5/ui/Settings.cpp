// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher's settings and their inventory (Settings.h).
//
// Sections and keys follow Cemu's settings.xml: a section of the launcher's own named as Cemu names
// its sections ("Launcher", like the wx GUI's "GameList", with lower_case keys), and the diagnostic
// switches in "Diagnostics" with CamelCase keys, like Cemu's own "Debug" section (CrashDumpUnix,
// GDBPort); the console's output in "Display", also CamelCase (Cemu's own graphics settings are in
// "Graphic", which is not reused either, for the same reason). A setting Cemu has keeps Cemu's own key
// where Cemu keeps it: CPU > Mode is CemuConfig's cpu_mode, directly under <content> (section ""). Cemu's "Debug" element is not reused: Cemu's config writer makes each section afresh, so
// a second "Debug" would be a second element nobody reads.

#include "ui/Settings.h"
#include "ui/ButtonText.h"

#include <cstddef>
#include <cstdio>
#include <cstring>

namespace ps5::ui
{
	namespace
	{
		constexpr const char* kMenuButtonChoices[] = {DUALSENSE_OPTIONS " (recommended)", "Hold " DUALSENSE_OPTIONS};
		constexpr const char* kClockChoices[] = {"24-Hour (recommended)", "12-Hour", "Hidden"};
		constexpr const char* kMotionChoices[] = {"Full (recommended)", "Reduced"};
		constexpr const char* kResolutionChoices[] = {"2160p (recommended)", "1440p", "1080p"};
		constexpr const char* kRefreshRateChoices[] = {"60 Hz (recommended)", "120 Hz"};
		// Graphics > Screen Layout, in ps5::screens::Layout's and Corner's order; the size's stored value is the percentage
		constexpr const char* kScreenLayoutChoices[] = {"One Screen (recommended)", "Side by Side", "Top and Bottom", "Picture in Picture"};
		constexpr const char* kSecondScreenPositionChoices[] = {"Top Left", "Top Right", "Bottom Left", "Bottom Right (recommended)"};
		constexpr const char* kSecondScreenSizeChoices[] = {"20%", "25%", "33% (recommended)", "40%", "50%"};
		constexpr int kSecondScreenSizeValues[] = {20, 25, 33, 40, 50};
		constexpr const char* kBootLogChoices[] = {"When Needed (recommended)", "Always"};
		// Cemu's own names for an on/off choice (GeneralSettings2.cpp, Crash dump: "Disabled", "Enabled").
		constexpr const char* kSwitchChoices[] = {"Disabled", "Enabled"};
		// Debug > Graphics Driver Test, in GraphicsDriverTest's order
		constexpr const char* kDriverTestChoices[] = {"None (recommended)", "No NGG Culling", "No Image Compression",
													  "No Fast Clears", "Full Synchronization", "No Shader Optimizations",
													  "No Threaded Recording", "Wait Between Render Passes"};
		// Debug > Shader Multiplication, in ShaderMultiplication's order
		constexpr const char* kShaderMulChoices[] = {"Game Profile (recommended)", "Accurate", "IEEE"};
		// Cemu's CPU modes, word for word (src/gui/wxgui/GameProfileWindow.cpp:60), and the CPUMode value
		// Cemu keeps for each (src/config/CemuConfig.h: SinglecoreInterpreter 0, SinglecoreRecompiler 1,
		// MulticoreRecompiler 3, Auto 4).
		constexpr const char* kCpuModeChoices[] = {"Single-core interpreter", "Single-core recompiler", "Multi-core recompiler",
												   "Auto (recommended)"};
		constexpr int kCpuModeValues[] = {0, 1, 3, 4};

		// Cemu's Audio tab (src/gui/wxgui/GeneralSettings2.cpp at the pin): the latency slider's steps
		// (0 to kBlockCount - 1, shown "%dms" of 12 ms a block), the volume sliders' (shown "%d%%"),
		// Cemu's channel names, and the devices, "Disabled" first as Cemu lists them, then the PS5 audio
		// API's devices by their names (src/audio/PS5AudioAPI.cpp).
		constexpr const char* kMicrophoneChoices[] = {"Disabled", "DualSense Microphone"}; // src/audio/PS5MicrophoneAPI.h
		const char* kLatencyChoices[24];
		const char* kVolumeChoices[101];
		char s_latencyText[24][8];
		char s_volumeText[101][8];
		struct NumberNames
		{
			NumberNames()
			{
				for (int i = 0; i < 24; ++i)
				{
					std::snprintf(s_latencyText[i], sizeof(s_latencyText[i]), "%dms", i * 12);
					kLatencyChoices[i] = s_latencyText[i];
				}
				for (int i = 0; i <= 100; ++i)
				{
					std::snprintf(s_volumeText[i], sizeof(s_volumeText[i]), "%d%%", i);
					kVolumeChoices[i] = s_volumeText[i];
				}
			}
		} s_numberNames;
		constexpr const char* kThemeChoices[] = {"White (recommended)", "Dark", "Blue", "Green", "Orange", "Red", "Pink", "Purple"};
		// 1, 2 and 3 were themes that are gone (Acrylic, Pill, Cemu): never given again, they mean the default
		constexpr int kThemeValues[] = {0, 4, 5, 6, 7, 8, 9, 10};
		constexpr const char* kChannelChoices[] = {"Mono", "Stereo", "Surround"};
		constexpr const char* kUpscaleFilterChoices[] = {"Bilinear", "Bicubic", "Hermite", "Nearest Neighbor", "FSR1"};
		constexpr const char* kDeviceChoices[] = {"Disabled", "Default Device", "DualSense Speaker"};

		template<std::size_t N>
		constexpr int Count(const char* const (&)[N])
		{
			return static_cast<int>(N);
		}

		const SettingInfo kSettings[] = {
			{SettingId::Theme, "General", "Launcher", "theme", "Theme",
			 "Sets the color of the interface and the in-game menu.",
			 kThemeChoices, Count(kThemeChoices), 0, TextOrigin::Written, "", false, kThemeValues},
			{SettingId::AnimatedLogo, "General", "Launcher", "animated_logo", "Animated Logo",
			 "When enabled, the logo on the home screen glows gently. When disabled, the logo is still.",
			 kSwitchChoices, Count(kSwitchChoices), 1, TextOrigin::Written, "", false},
			{SettingId::MenuButton, "Controls", "Launcher", "menu_button", "In-Game Menu Button",
			 "Determines which button opens the in-game menu; the PS button opens it too. With " DUALSENSE_OPTIONS ", the GamePad's + button is "
			 "the right half of the touch pad; with Hold " DUALSENSE_OPTIONS ", a short press of " DUALSENSE_OPTIONS " is the + button. The - button is the left half.",
			 kMenuButtonChoices, Count(kMenuButtonChoices), 0, TextOrigin::Written, "", false},
			{SettingId::Clock, "General", "Launcher", "clock", "Clock", "Shows the time in the header, in 24-hour or 12-hour format.",
			 kClockChoices, Count(kClockChoices), 0, TextOrigin::Written, "", false},
			{SettingId::Motion, "General", "Launcher", "motion", "Motion",
			 "Determines how much the interface animates. Reduced disables the focus zoom and the pulsing highlight and shortens "
			 "the splash screen.",
			 kMotionChoices, Count(kMotionChoices), 0, TextOrigin::Written, "", false},
			{SettingId::CheckUpdates, "General", "", "check_update", "Automatically check for updates",
			 "Automatically checks for new cemu versions on startup",
			 kSwitchChoices, Count(kSwitchChoices), 1, TextOrigin::CemuExact, "src/gui/wxgui/GeneralSettings2.cpp:260", false},
			{SettingId::DisplayResolution, "Graphics", "Display", "Resolution", "Display Resolution",
			 "Sets the resolution of the picture sent to the TV. The interface and the game image are scaled to fill it; a lower "
			 "resolution uses less memory.",
			 kResolutionChoices, Count(kResolutionChoices), 0, TextOrigin::Written, "", true},
			// The refresh rate and VRR: Crux2's and OGBox's switches (Crux2's ps5/frontend/ps5_host.cpp,
			// OGBox's ps5/src/ogbox_display.cpp), worded as Cemu would word them. 60 Hz is the Wii U's rate.
			{SettingId::RefreshRate, "Graphics", "Display", "RefreshRate", "Refresh Rate",
			 "Sets the refresh rate of the picture sent to the TV. 120 Hz requires a TV that supports it; holding " DUALSENSE_L1 " and " DUALSENSE_R1 " while "
			 "Cemu starts switches back to 60 Hz.",
			 kRefreshRateChoices, Count(kRefreshRateChoices), 0, TextOrigin::Written, "", true},
			{SettingId::VariableRefreshRate, "Graphics", "Display", "VariableRefreshRate", "Variable Refresh Rate (VRR)",
			 "When enabled, the TV shows each frame as soon as it is ready instead of at the next fixed refresh. Only applies at "
			 "120 Hz on a TV that supports VRR.",
			 kSwitchChoices, Count(kSwitchChoices), 0, TextOrigin::Written, "", true},
			// Both of the Wii U's screens on the TV; the layouts of Cemu's libretro and Switch forks.
			{SettingId::ScreenLayout, "Graphics", "Display", "ScreenLayout", "Screen Layout",
			 "Determines how the TV shows the Wii U's two screens. One Screen shows the TV's screen, or the GamePad's after "
			 "switching to it; the other layouts show both at the same time.",
			 kScreenLayoutChoices, Count(kScreenLayoutChoices), 0, TextOrigin::Written, "", false},
			{SettingId::SecondScreenPosition, "Graphics", "Display", "SecondScreenPosition", "Second Screen Position",
			 "Determines where the second screen is when both are shown. Side by Side uses its left or right, Top and Bottom its "
			 "top or bottom.",
			 kSecondScreenPositionChoices, Count(kSecondScreenPositionChoices), 3, TextOrigin::Written, "", false},
			{SettingId::SecondScreenSize, "Graphics", "Display", "SecondScreenSize", "Second Screen Size",
			 "Sets how much of the picture the second screen takes when both are shown. 50% makes both the same size in Side by "
			 "Side and in Top and Bottom.",
			 kSecondScreenSizeChoices, Count(kSecondScreenSizeChoices), 2, TextOrigin::Written, "", false, kSecondScreenSizeValues},
			// Cemu's own Upscale filter (CemuConfig upscale_filter, in <Graphic>): its Graphics tab's label, tooltip
			// and choices, and FSR1, which Cemu does not have (OGBox's name for it). Used from the next frame.
			{SettingId::UpscaleFilter, "Graphics", "Graphic", "UpscaleFilter", "Upscale filter",
			 "Upscaling filters are used when the game resolution is smaller than the window size", kUpscaleFilterChoices,
			 Count(kUpscaleFilterChoices), 2, TextOrigin::CemuExact, "src/gui/wxgui/GeneralSettings2.cpp:481", false, nullptr, nullptr,
			 "src/Cafe/HW/Latte/Renderer/RendererOuputShader.cpp", true},
			// Cemu's own Async shader compile (CemuConfig async_compile, kept by Cemu's writer in <Graphic>), in
			// the words of its Graphics tab: the checkbox's label and its tooltip, word for word. Used by the
			// next title, as on the PC.
			{SettingId::AsyncShaderCompile, "Graphics", "Graphic", "AsyncCompile", "Async shader compile",
			 "Enables async shader and pipeline compilation. Reduces stutter at the cost of objects not rendering for a short "
			 "time.\nVulkan only",
			 kSwitchChoices, Count(kSwitchChoices), 1, TextOrigin::CemuExact, "src/gui/wxgui/GeneralSettings2.cpp:403", false, nullptr,
			 nullptr, nullptr, true},
			// Cemu's own Full sync at GX2DrawDone() (CemuConfig gx2drawdone_sync), the checkbox's label and tooltip
			// word for word. Cemu forces it with Vulkan; here it is the player's choice (GX2_Event.cpp).
			{SettingId::DrawDoneSync, "Graphics", "Graphic", "GX2DrawdoneSync", "Full sync at GX2DrawDone()",
			 "If synchronization is requested by the game, the emulated CPU will wait for the GPU to finish all operations.\nThis is "
			 "more accurate behavior, but may cause lower performance",
			 kSwitchChoices, Count(kSwitchChoices), 1, TextOrigin::CemuExact, "src/gui/wxgui/GeneralSettings2.cpp:407", false, nullptr,
			 nullptr, nullptr, true},
			// Cemu's CPU mode (CemuConfig's cpu_mode, the key directly under <content>), in the words of
			// Cemu's game profile window: its "CPU" box, the "Mode" label and its tooltip. A game profile's
			// own mode still wins, as on the PC.
			{SettingId::CpuMode, "General", "", "cpu_mode", "Mode", "Set the CPU emulation mode", kCpuModeChoices, Count(kCpuModeChoices),
			 3, TextOrigin::CemuExact, "src/gui/wxgui/GameProfileWindow.cpp:58", false, kCpuModeValues},
			// Cemu's Audio tab, in its words: the labels, the boxes ("TV", "Gamepad"), the tooltips, the
			// choices. Kept where Cemu keeps them (CemuConfig's <Audio>: delay, TVDevice, ...) and used by
			// the next title, as on the PC. The Gamepad's channels are Cemu's one choice (Stereo), so no row.
			{SettingId::AudioLatency, "Audio", "Audio", "delay", "Latency",
			 "Controls the amount of buffered audio data\nHigher values will create a delay in audio playback, but may avoid audio "
			 "problems when emulation is too slow",
			 kLatencyChoices, 24, 2, TextOrigin::CemuExact, "src/gui/wxgui/GeneralSettings2.cpp:543", false, nullptr, nullptr, nullptr,
			 true},
			{SettingId::TvDevice, "Audio", "Audio", "TVDevice", "Device", "Select the active audio output device for Wii U TV", kDeviceChoices,
			 Count(kDeviceChoices), 1, TextOrigin::CemuExact, "src/gui/wxgui/GeneralSettings2.cpp:565", false, nullptr, "TV",
			 "src/audio/PS5AudioAPI.cpp", true},
			{SettingId::TvChannels, "Audio", "Audio", "TVChannels", "Channels",
			 "Sets the number of channels the game sends to the TV. Surround is mixed down to two channels for the console's audio output.",
			 kChannelChoices, Count(kChannelChoices), 1, TextOrigin::CemuExact, "src/gui/wxgui/GeneralSettings2.cpp:574", false, nullptr,
			 "TV", nullptr, true, true},
			{SettingId::TvVolume, "Audio", "Audio", "TVVolume", "Volume", "Sets the volume of the TV sound.", kVolumeChoices, 101, 50,
			 TextOrigin::CemuExact, "src/gui/wxgui/GeneralSettings2.cpp:583", false, nullptr, "TV", nullptr, true, true},
			{SettingId::PadDevice, "Audio", "Audio", "PadDevice", "Device", "Select the active audio output device for Wii U GamePad",
			 kDeviceChoices, Count(kDeviceChoices), 0, TextOrigin::CemuExact, "src/gui/wxgui/GeneralSettings2.cpp:604", false, nullptr,
			 "Gamepad", "src/audio/PS5AudioAPI.cpp", true},
			{SettingId::PadVolume, "Audio", "Audio", "PadVolume", "Volume", "Sets the volume of the GamePad sound.", kVolumeChoices, 101, 0,
			 TextOrigin::CemuExact, "src/gui/wxgui/GeneralSettings2.cpp:624", false, nullptr, "Gamepad", nullptr, true, true},
			// Cemu's Microphone box, its Device. None in Cemu; the DualSense's here, as the GamePad has one.
			{SettingId::Microphone, "Audio", "Launcher", "microphone", "Device", "Select the active audio input device for Wii U GamePad",
			 kMicrophoneChoices, Count(kMicrophoneChoices), 1, TextOrigin::CemuExact, "src/gui/wxgui/GeneralSettings2.cpp:645", false, nullptr,
			 "Microphone", "src/audio/PS5MicrophoneAPI.h"},
			// Cemu's "Enable intro sound", in its words. Off in Cemu; on here, as the Wii U plays it.
			{SettingId::IntroSound, "Audio", "Launcher", "intro_sound", "Enable intro sound", "Play bootSound file while compiling shaders/pipelines.",
			 kSwitchChoices, Count(kSwitchChoices), 1, TextOrigin::CemuExact, "src/gui/wxgui/GeneralSettings2.cpp:255", false},
			{SettingId::BootLog, "Debug", "Diagnostics", "BootLog", "Boot Log",
			 "Determines when the boot log is written to the title folder. When Needed writes it only after a crash or an error; "
			 "Always writes it every time Cemu runs, as each line is logged, which adds writes to the system storage.",
			 kBootLogChoices, Count(kBootLogChoices), 0, TextOrigin::Written, "", true},
			{SettingId::PlatformSelfTest, "Debug", "Diagnostics", "PlatformSelfTest", "Platform Self-Test",
			 "Runs the memory, fiber, clock, storage and display checks at startup and writes their results to the boot log. Only "
			 "enable when requested by a developer!",
			 kSwitchChoices, Count(kSwitchChoices), 0, TextOrigin::Written, "", true},
			{SettingId::DenormalsAreZero, "Debug", "Diagnostics", "DenormalsAreZero", "Denormals Are Zero",
			 "When enabled, the emulated CPU threads treat denormal floating-point inputs as zero. Reduces accuracy. Only enable "
			 "when requested by a developer!",
			 kSwitchChoices, Count(kSwitchChoices), 0, TextOrigin::Written, "", true},
			{SettingId::CapabilityDump, "Debug", "Diagnostics", "CapabilityDump", "Capability Dump",
			 "When enabled, Cemu writes what the graphics driver supports to capabilities.txt in the title folder at startup. "
			 "Only enable when requested by a developer!",
			 kSwitchChoices, Count(kSwitchChoices), 0, TextOrigin::Written, "", true},
			// Graphics diagnostics: each turns one thing off or on to find the cause of a graphics problem
			// in a console run; the defaults are the driver and Cemu as they are.
			{SettingId::GraphicsDriverTest, "Debug", "Diagnostics", "GraphicsDriverTest", "Graphics Driver Test",
			 "Determines which optimization of the graphics driver is turned off, to find the cause of a graphics problem. "
			 "Full Synchronization makes the GPU finish each draw before the next one starts, and No Shader Optimizations "
			 "compiles shaders without the driver's shader cache, so both are slow. Only change when requested by a developer!",
			 kDriverTestChoices, Count(kDriverTestChoices), 0, TextOrigin::Written, "", true},
			{SettingId::ShaderMultiplication, "Debug", "Diagnostics", "ShaderMultiplication", "Shader Multiplication",
			 "Determines how shaders multiply floating-point numbers, for every game. Game Profile uses the setting of the "
			 "game's profile, Accurate gives zero when either number is zero as the Wii U does, and IEEE uses the GPU's own "
			 "multiplication. Only change when requested by a developer!",
			 kShaderMulChoices, Count(kShaderMulChoices), 0, TextOrigin::Written, "", true},
			{SettingId::ShaderDump, "Debug", "Diagnostics", "ShaderDump", "Shader Dump",
			 "When enabled, Cemu writes every shader it translates to dump/shaders in the data folder, as Cemu's Debug > Dump > "
			 "Shaders does, which adds writes to the system storage. Only enable when requested by a developer!",
			 kSwitchChoices, Count(kSwitchChoices), 0, TextOrigin::Written, "", true},
			{SettingId::CpuProfiler, "Debug", "Diagnostics", "CpuProfiler", "CPU Profiler",
			 "When enabled, Cemu measures what the emulated CPU, the GPU thread and the shader compile threads spend their time on in "
			 "each game, and writes it to the boot log every 30 seconds. Slightly reduces performance. Only enable when requested by a developer!",
			 kSwitchChoices, Count(kSwitchChoices), 0, TextOrigin::Written, "", true},
			{SettingId::CpuTestProgram, "Debug", "Diagnostics", "CpuTestProgram", "CPU Test Program",
			 "Runs the CPU test program (tests/cemu-guest-test.rpx in the data folder) once at the next startup, before the game list, "
			 "and writes its results to the boot log; holding " DUALSENSE_L1 " and " DUALSENSE_R1 " at startup skips it. Only enable when requested by a developer!",
			 kSwitchChoices, Count(kSwitchChoices), 0, TextOrigin::Written, "", true},
			{SettingId::TitleMountTest, "Debug", "Diagnostics", "TitleMountTest", "Title Mount Test",
			 "Runs a mount test of every game in the game list once at the next startup, mounting each one as starting it would, and "
			 "writes each mount to the boot log; holding " DUALSENSE_L1 " and " DUALSENSE_R1 " at startup skips it. Only enable when requested by a developer!",
			 kSwitchChoices, Count(kSwitchChoices), 0, TextOrigin::Written, "", true},
			{SettingId::GraphicsTestProgram, "Debug", "Diagnostics", "GraphicsTestProgram", "Graphics Test Program",
			 "Runs the graphics test program (tests/cemu-gfx-test.rpx in the data folder) once at the next startup, on the display, and "
			 "saves its 2D and 3D pictures as gfx-2d.png and gfx-3d.png in the title folder; holding " DUALSENSE_L1 " and " DUALSENSE_R1 " at startup skips it. Only "
			 "enable when requested by a developer!",
			 kSwitchChoices, Count(kSwitchChoices), 0, TextOrigin::Written, "", true},
			{SettingId::GuestCrashTest, "Debug", "Diagnostics", "GuestCrashTest", "Guest Crash Test",
			 "Runs the CPU test program once at the next startup with a deliberate read of an address the emulated console does not "
			 "have, which stops Cemu and writes the crash report, with the emulated CPU's state, to the boot log. Holding " DUALSENSE_L1 " and " DUALSENSE_R1 " at "
			 "startup skips it. Only enable when requested by a developer!",
			 kSwitchChoices, Count(kSwitchChoices), 0, TextOrigin::Written, "", true},
			// Scanning the USB drives for games. Crux2's switch (Settings > Folders), on by default as in Crux2.
			// It takes effect at the next start. The sandbox is left either way (sys/Sandbox.h).
			{SettingId::SearchUsbDrives, "Folders", "Launcher", "usb_drives", "Search USB Drives",
			 "When enabled, Cemu scans a folder named cemu, cemu-ps5, wiiu, wii u or games at the top of each USB drive for games, "
			 "alongside your game paths. Turn it off if your games are not on a USB drive.",
			 kSwitchChoices, Count(kSwitchChoices), 1, TextOrigin::Written, "", true},
		};
		static_assert(sizeof(kSettings) / sizeof(kSettings[0]) == kSettingCount, "one row per SettingId, in order");
	}

	const SettingInfo* Settings(int& count)
	{
		count = kSettingCount;
		return kSettings;
	}

	const SettingInfo& Info(SettingId id)
	{
		return kSettings[static_cast<int>(id)];
	}

	int StoredValue(const SettingInfo& info, int choice)
	{
		return info.storedValues && choice >= 0 && choice < info.choiceCount ? info.storedValues[choice] : choice;
	}

	int ChoiceOfStored(const SettingInfo& info, int stored)
	{
		if (!info.storedValues)
			return stored >= 0 && stored < info.choiceCount ? stored : info.defaultChoice;
		for (int i = 0; i < info.choiceCount; ++i)
			if (info.storedValues[i] == stored)
				return i;
		return info.defaultChoice;
	}

	int UiSettings::Get(SettingId id) const
	{
		switch (id)
		{
		case SettingId::Theme: return static_cast<int>(theme);
		case SettingId::AnimatedLogo: return animatedLogo ? 1 : 0;
		case SettingId::MenuButton: return static_cast<int>(menuButton);
		case SettingId::Clock: return static_cast<int>(clock);
		case SettingId::CheckUpdates: return checkUpdates ? 1 : 0;
		case SettingId::Motion: return static_cast<int>(motion);
		case SettingId::DisplayResolution: return static_cast<int>(resolution);
		case SettingId::RefreshRate: return static_cast<int>(refreshRate);
		case SettingId::VariableRefreshRate: return variableRefreshRate ? 1 : 0;
		case SettingId::ScreenLayout: return screenLayout;
		case SettingId::SecondScreenPosition: return secondScreenPosition;
		case SettingId::SecondScreenSize: return secondScreenSize;
		case SettingId::UpscaleFilter: return upscaleFilter;
		case SettingId::AsyncShaderCompile: return asyncShaderCompile ? 1 : 0;
		case SettingId::DrawDoneSync: return drawDoneSync ? 1 : 0;
		case SettingId::BootLog: return static_cast<int>(bootLog);
		case SettingId::PlatformSelfTest: return platformSelfTest ? 1 : 0;
		case SettingId::DenormalsAreZero: return denormalsAreZero ? 1 : 0;
		case SettingId::CapabilityDump: return capabilityDump ? 1 : 0;
		case SettingId::GraphicsDriverTest: return static_cast<int>(graphicsDriverTest);
		case SettingId::ShaderMultiplication: return static_cast<int>(shaderMultiplication);
		case SettingId::ShaderDump: return shaderDump ? 1 : 0;
		case SettingId::CpuProfiler: return cpuProfiler ? 1 : 0;
		case SettingId::CpuMode: return static_cast<int>(cpuMode);
		case SettingId::AudioLatency: return audioLatency;
		case SettingId::TvDevice: return tvDevice;
		case SettingId::TvChannels: return tvChannels;
		case SettingId::TvVolume: return tvVolume;
		case SettingId::PadDevice: return padDevice;
		case SettingId::PadVolume: return padVolume;
		case SettingId::Microphone: return microphone ? 1 : 0;
		case SettingId::IntroSound: return introSound ? 1 : 0;
		case SettingId::CpuTestProgram: return cpuTestProgram ? 1 : 0;
		case SettingId::TitleMountTest: return titleMountTest ? 1 : 0;
		case SettingId::GraphicsTestProgram: return graphicsTestProgram ? 1 : 0;
		case SettingId::GuestCrashTest: return guestCrashTest ? 1 : 0;
		case SettingId::SearchUsbDrives: return searchUsbDrives ? 1 : 0;
		case SettingId::Count: break;
		}
		return 0;
	}

	void UiSettings::Set(SettingId id, int value)
	{
		if (id == SettingId::Count || value < 0 || value >= Info(id).choiceCount)
			return;
		switch (id)
		{
		case SettingId::Theme: theme = static_cast<ThemeId>(value); break;
		case SettingId::AnimatedLogo: animatedLogo = value != 0; break;
		case SettingId::MenuButton: menuButton = static_cast<MenuButton>(value); break;
		case SettingId::Clock: clock = static_cast<ClockMode>(value); break;
		case SettingId::CheckUpdates: checkUpdates = value != 0; break;
		case SettingId::Motion: motion = static_cast<Motion>(value); break;
		case SettingId::DisplayResolution: resolution = static_cast<DisplayResolution>(value); break;
		case SettingId::RefreshRate: refreshRate = static_cast<RefreshRate>(value); break;
		case SettingId::VariableRefreshRate: variableRefreshRate = value != 0; break;
		case SettingId::ScreenLayout: screenLayout = value; break;
		case SettingId::SecondScreenPosition: secondScreenPosition = value; break;
		case SettingId::SecondScreenSize: secondScreenSize = value; break;
		case SettingId::UpscaleFilter: upscaleFilter = static_cast<uint8_t>(value); break;
		case SettingId::AsyncShaderCompile: asyncShaderCompile = value != 0; break;
		case SettingId::DrawDoneSync: drawDoneSync = value != 0; break;
		case SettingId::BootLog: bootLog = static_cast<BootLogMode>(value); break;
		case SettingId::PlatformSelfTest: platformSelfTest = value != 0; break;
		case SettingId::DenormalsAreZero: denormalsAreZero = value != 0; break;
		case SettingId::CapabilityDump: capabilityDump = value != 0; break;
		case SettingId::GraphicsDriverTest: graphicsDriverTest = static_cast<GraphicsDriverTest>(value); break;
		case SettingId::ShaderMultiplication: shaderMultiplication = static_cast<ShaderMultiplication>(value); break;
		case SettingId::ShaderDump: shaderDump = value != 0; break;
		case SettingId::CpuProfiler: cpuProfiler = value != 0; break;
		case SettingId::CpuMode: cpuMode = static_cast<CpuMode>(value); break;
		case SettingId::AudioLatency: audioLatency = value; break;
		case SettingId::TvDevice: tvDevice = value; break;
		case SettingId::TvChannels: tvChannels = value; break;
		case SettingId::TvVolume: tvVolume = value; break;
		case SettingId::PadDevice: padDevice = value; break;
		case SettingId::PadVolume: padVolume = value; break;
		case SettingId::Microphone: microphone = value != 0; break;
		case SettingId::IntroSound: introSound = value != 0; break;
		case SettingId::CpuTestProgram: cpuTestProgram = value != 0; break;
		case SettingId::TitleMountTest: titleMountTest = value != 0; break;
		case SettingId::GraphicsTestProgram: graphicsTestProgram = value != 0; break;
		case SettingId::GuestCrashTest: guestCrashTest = value != 0; break;
		case SettingId::SearchUsbDrives: searchUsbDrives = value != 0; break;
		case SettingId::Count: break;
		}
	}

	bool UiSettings::operator==(const UiSettings& o) const
	{
		for (int i = 0; i < kSettingCount; ++i)
			if (Get(static_cast<SettingId>(i)) != o.Get(static_cast<SettingId>(i)))
				return false;
		return true;
	}

	bool SettingApplies(const UiSettings& values, SettingId id)
	{
		switch (id)
		{
		case SettingId::VariableRefreshRate: return values.refreshRate == RefreshRate::Hz120;
		case SettingId::SecondScreenPosition:
		case SettingId::SecondScreenSize: return values.screenLayout != 0; // One Screen
		case SettingId::TvChannels:
		case SettingId::TvVolume: return values.tvDevice != 0; // Disabled
		case SettingId::PadVolume: return values.padDevice != 0;
		default: return true;
		}
	}

	const char* ValueName(const UiSettings& settings, SettingId id)
	{
		const SettingInfo& info = Info(id);
		const int v = settings.Get(id);
		return v >= 0 && v < info.choiceCount ? info.choices[v] : "";
	}
}

namespace ps5::ui
{
	namespace
	{
		// The In-Game Menu's tiles and More's entries (ui/InGameMenu.h). The tiles first, then More as it comes.
		const SettingInfo kInGameEntries[] = {
			{SettingId::Count, "In-Game Menu", "InGameMenu", "resume", "Resume", "Returns to the game. The game is paused while this menu is open.",
			 nullptr, 0, 0, TextOrigin::Written, "", false},
			{SettingId::Count, "In-Game Menu", "InGameMenu", "states", "Save States",
			 "Saves the game at any moment, or goes on from a saved moment. The game's own saves are not changed.", nullptr, 0, 0,
			 TextOrigin::Written, "", false},
			{SettingId::Count, "In-Game Menu", "InGameMenu", "screen", "Screen",
			 "Switches the TV between the TV's screen and the GamePad's screen, as Cemu's toggle screen hotkey does. When both are shown, they "
			 "change places.", nullptr, 0, 0,
			 TextOrigin::Written, "", false},
			{SettingId::Count, "In-Game Menu", "InGameMenu", "phone", "Phone GamePad",
			 "Shows a code to scan with your phone. The phone then shows the GamePad's screen, and its touch screen is the GamePad's.", nullptr, 0, 0,
			 TextOrigin::Written, "", false},
			{SettingId::Count, "In-Game Menu", "InGameMenu", "packs", "Community Patches",
			 "Changes this game's community patches: turns them on or off and selects their presets.", nullptr, 0, 0, TextOrigin::Written, "", false},
			{SettingId::Count, "In-Game Menu", "InGameMenu", "quit", "Return to Library",
			 "Ends the game and returns to the library. Progress the game has not saved is lost.", nullptr, 0, 0, TextOrigin::Written, "", false},
			{SettingId::Count, "In-Game Menu", "InGameMenu", "profile", "Game Settings",
			 "Changes the settings of this game only: its CPU mode, graphics, audio and controllers. What is not set there follows Settings.",
			 nullptr, 0, 0, TextOrigin::Written, "", false},
			{SettingId::Count, "In-Game Menu", "InGameMenu", "layout", "Screen Layout",
			 "Shows the TV's screen and the GamePad's screen at the same time, and changes where and how large the second one is.", nullptr, 0, 0,
			 TextOrigin::Written, "", false},
			{SettingId::Count, "In-Game Menu", "InGameMenu", "overlay", "Overlay", "Controls the overlay which displays technical information while playing",
			 nullptr, 0, 0, TextOrigin::CemuExact, "src/gui/wxgui/GeneralSettings2.cpp:720", false},
			{SettingId::Count, "In-Game Menu", "InGameMenu", "audio", "Audio", "Sets the volume of the TV and of the GamePad while the game plays.",
			 nullptr, 0, 0, TextOrigin::CemuExact, "src/gui/wxgui/GeneralSettings2.cpp:1083", false, nullptr, nullptr, nullptr, false, true},
			{SettingId::Count, "In-Game Menu", "InGameMenu", "controls", "Controls", "Changes what each player holds, its rumble and whether it uses motion.",
			 nullptr, 0, 0, TextOrigin::Written, "", false},
			// (the label is Cemu's menu entry, without its &)
			{SettingId::Count, "In-Game Menu", "InGameMenu", "nfc", "Scan NFC tag/amiibo from file", "Shows your own amiibo and NFC tag files, to hold one to the GamePad when the game asks for a figure.",
			 nullptr, 0, 0, TextOrigin::CemuExact, "src/gui/wxgui/MainWindow.cpp:2458", false, nullptr, nullptr, nullptr, false, true},
			{SettingId::Count, "In-Game Menu", "InGameMenu", "savelog", "Save Boot Log",
			 "Saves the boot log to cemu-boot.log in the title folder, with every line logged so far.", nullptr, 0, 0, TextOrigin::Written, "", false},
			{SettingId::Count, "In-Game Menu", "InGameMenu", "capture", "Capture Frame",
			 "Saves how the game's next frame is drawn, for finding the cause of wrong graphics. The menu closes, the picture stops for some "
			 "seconds, and the files go to the dump/captures folder of Cemu's user data.",
			 nullptr, 0, 0, TextOrigin::Written, "", false},
			{SettingId::Count, "In-Game Menu", "InGameMenu", "restart", "Restart Game",
			 "Ends the game and starts it again, so that changes which wait for a restart are applied.", nullptr, 0, 0, TextOrigin::Written, "",
			 false},
		};
	}

	const SettingInfo* InGameMenuEntries(int& count)
	{
		count = static_cast<int>(sizeof(kInGameEntries) / sizeof(kInGameEntries[0]));
		return kInGameEntries;
	}

	const SettingInfo* InGameMenuEntry(const char* key)
	{
		for (const SettingInfo& info : kInGameEntries)
			if (std::strcmp(info.key, key) == 0)
				return &info;
		return nullptr;
	}
}
