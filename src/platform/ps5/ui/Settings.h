// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher's settings and their inventory.
//
// Naming (the owner's rule, ps5/docs/FRONTEND.md "Settings and their names"):
//   - a setting Cemu has keeps Cemu's own words (its wx GUI at the pin, matched by the CemuConfig key)
//     and is stored under Cemu's key; there is no second copy of it here;
//   - a setting Cemu does not have is written in Cemu's voice: a Title Case label, a description of one
//     to three sentences that starts with what the option does, Cemu's terms and American spelling, and
//     choice names in Title Case with the default marked as Cemu marks one ("(recommended)").
// Every row is in kSettings (Settings.cpp): its section and key in the saved file, label, description,
// choices, default, and where its words come from. ps5/tests/settings checks the table against the
// baseline (no setting may disappear) and Cemu's source (an "exact" label must still be Cemu's).
//
// Stored in Cemu's settings.xml, in Cemu's XML style: an element per section, named as Cemu names its
// sections, with keys in that style (frontend/LauncherConfig.cpp on the console, through Cemu's
// XMLChildConfig as the wx GUI stores its own; the PC preview writes the same shape). Saved once, when
// the Settings screen is left and only if something changed (no writes while browsing: ARCHITECTURE
// 4.11).
#pragma once

#include <cstdint>

namespace ps5::ui
{
	// The palettes of the one look there is, the Wii U Menu's: Theme.h.
	enum class ThemeId : uint8_t
	{
		White, // default
		Dark,
		Blue,
		Green,
		Orange,
		Red,
		Pink,
		Purple,
	};

	enum class MenuButton : uint8_t
	{
		Options,	 // default (Crux2's): the Wii U + is the touch pad's right half
		HoldOptions, // hold Options 0.5 s; a short press is the Wii U +
	};

	enum class ClockMode : uint8_t
	{
		H24, // default
		H12,
		Off,
	};

	enum class Motion : uint8_t
	{
		Full, // default
		Reduced,
	};

	enum class BootLogMode : uint8_t
	{
		WhenNeeded, // default: kept in memory, written after a crash or an error, or when a test asks
		Always,		// written at every exit
	};

	enum class DisplayResolution : uint8_t
	{
		R2160p, // default: 3840x2160
		R1440p, // 2560x1440
		R1080p, // 1920x1080
	};

	enum class RefreshRate : uint8_t
	{
		Hz60,  // default: 59.94 Hz, as the Wii U's TV output
		Hz120, // 119.88 Hz where the TV takes it (each 59.94 Hz frame shown for two refreshes)
	};

	// CPU > Mode: Cemu's choices in the order of its game profile window (GameProfileWindow.cpp). The
	// value Cemu keeps is its CPUMode (SettingInfo::storedValues): 0, 1, 3, 4.
	enum class CpuMode : uint8_t
	{
		SingleCoreInterpreter,
		SingleCoreRecompiler,
		MultiCoreRecompiler,
		Auto, // default, as Cemu's (CemuConfig cpu_mode, GameProfile)
	};

	// Debug > Graphics Driver Test: one of the graphics driver's optimizations off for a test run (RADV_DEBUG /
	// ACO_DEBUG / RADV_THREADED_RECORDING / RADV_PS5_DRAW_ON, set before Vulkan starts: vulkan/RadvEnv.cpp). None is the driver as it ships.
	enum class GraphicsDriverTest : uint8_t
	{
		None, // default
		NoNggCulling,
		NoImageCompression,
		NoFastClears,
		FullSynchronization,
		NoShaderOptimizations,
		NoThreadedRecording,
		WaitBetweenPasses,
	};

	// Debug > Shader Multiplication: Cemu's accurateShaderMul for every game (Game Profile: the game's own, as Cemu)
	enum class ShaderMultiplication : uint8_t
	{
		GameProfile, // default
		Accurate,	 // AccurateShaderMulOption::True
		Ieee,		 // AccurateShaderMulOption::False
	};

	enum class SettingId : uint8_t
	{
		Theme,
		AnimatedLogo,
		MenuButton,
		Clock,
		Motion,
		CheckUpdates, // Cemu's check_update (wxCemuConfig), kept by the launcher under Cemu's own key
		DisplayResolution,
		RefreshRate,
		VariableRefreshRate,
		ScreenLayout, // both of the Wii U's screens on the TV (vulkan/ScreenLayout.h)
		SecondScreenPosition,
		SecondScreenSize,
		UpscaleFilter, // Cemu's own (CemuConfig upscale_filter, <Graphic><UpscaleFilter>), and FSR1
		AsyncShaderCompile, // Cemu's own (CemuConfig async_compile, <Graphic><AsyncCompile>)
		DrawDoneSync,		// Cemu's own (CemuConfig gx2drawdone_sync, <Graphic><GX2DrawdoneSync>)
		CpuMode,
		AudioLatency, // Cemu's Audio tab (GeneralSettings2.cpp): kept in Cemu's own <Audio> element
		TvDevice,
		TvChannels,
		TvVolume,
		PadDevice,
		PadVolume,
		Microphone, // Cemu's input_device, on here (kept by the launcher, for the reason below)
		IntroSound, // Cemu's play_boot_sound, on here (kept by the launcher: Cemu's own key says off in every settings.xml so far)
		BootLog,
		PlatformSelfTest,
		DenormalsAreZero,
		CapabilityDump,
		GraphicsDriverTest,
		ShaderMultiplication,
		ShaderDump,
		CpuProfiler,
		CpuTestProgram,
		TitleMountTest,
		GraphicsTestProgram,
		GuestCrashTest,
		SearchUsbDrives,
		Count,
	};
	constexpr int kSettingCount = static_cast<int>(SettingId::Count);

	// Where a row's words come from.
	enum class TextOrigin : uint8_t
	{
		CemuExact, // Cemu's own label at `source` (file:line at the pin), byte for byte
		Written,   // a setting Cemu does not have, written in Cemu's style
	};

	struct SettingInfo
	{
		SettingId id;
		const char* category;	 // the Settings screen's category (Cemu's tab names where Cemu has them)
		const char* section;	 // the element in settings.xml; "" for Cemu's own keys directly under <content>
		const char* key;		 // the key under it
		const char* label;
		const char* description; // shown under the label
		const char* const* choices;
		int choiceCount;
		int defaultChoice;
		TextOrigin origin;
		const char* source;		 // CemuExact: "src/...cpp:line"; Written: ""
		bool nextStart;			 // takes effect at the next start (the row says so by its flag, not its words)
		const int* storedValues = nullptr; // the value kept in settings.xml for each choice (nullptr: the choice's index)
		const char* group = nullptr;	   // a box of Cemu's the row sits in ("TV", "Gamepad"), drawn before the label
		const char* choiceSource = nullptr; // CemuExact: a second file the choice names come from (a device's name)
		bool cemuConfig = false;		   // Cemu's own setting, read from and kept in CemuConfig (not written by the launcher)
		bool writtenDescription = false;   // CemuExact without a tooltip of Cemu's: the description is written in its style
	};

	// The value settings.xml keeps for a choice, and back (an unknown stored value gives the default).
	int StoredValue(const SettingInfo& info, int choice);
	int ChoiceOfStored(const SettingInfo& info, int stored);

	// The inventory: every setting the launcher has, in screen order.
	const SettingInfo* Settings(int& count);
	const SettingInfo& Info(SettingId id);
	// The In-Game Menu's tiles and More's entries (ui/InGameMenu.h), section "InGameMenu", key their id:
	// their labels and descriptions, checked as the settings' are (ps5/tests/settings). id is Count.
	const SettingInfo* InGameMenuEntries(int& count);
	const SettingInfo* InGameMenuEntry(const char* key); // nullptr: none

	struct UiSettings
	{
		ThemeId theme = ThemeId::White;
		bool animatedLogo = true; // Home's logo has a glow that rises and falls
		MenuButton menuButton = MenuButton::Options;
		ClockMode clock = ClockMode::H24;
		bool checkUpdates = true;
		Motion motion = Motion::Full;
		DisplayResolution resolution = DisplayResolution::R2160p;
		RefreshRate refreshRate = RefreshRate::Hz60; // accurate: the Wii U's rate
		bool variableRefreshRate = false;			  // at 120 Hz only
		int screenLayout = 0;		  // accurate: one screen, as Cemu
		int secondScreenPosition = 3; // Bottom Right
		int secondScreenSize = 2;	  // 33%
		uint8_t upscaleFilter = 2;					  // Cemu's UpscalingFilter; its default (Hermite)
		bool asyncShaderCompile = true;				  // Cemu's default (CemuConfig.h)
		bool drawDoneSync = true;					  // the same
		BootLogMode bootLog = BootLogMode::WhenNeeded;
		bool platformSelfTest = false;
		bool denormalsAreZero = false; // accurate: off (the PC's guest cores keep denormal inputs)
		bool capabilityDump = false;
		GraphicsDriverTest graphicsDriverTest = GraphicsDriverTest::None;		   // accurate: the driver as it ships
		ShaderMultiplication shaderMultiplication = ShaderMultiplication::GameProfile; // accurate: the game profile's, as Cemu
		bool shaderDump = false;
		bool cpuProfiler = false;
		CpuMode cpuMode = CpuMode::Auto; // Cemu's default
		// Cemu's Audio tab, as Cemu's defaults (CemuConfig.h): latency 2 blocks (24ms), the TV on the
		// default device in stereo at 50%, no GamePad sound
		int audioLatency = 2;
		bool microphone = true; // the DualSense's is the GamePad's, opened when a game opens it
		bool introSound = true; // as the console: a title's own start-up sound
		int tvDevice = 1;	// 0 Disabled, 1 Default Device, 2 DualSense Speaker
		int tvChannels = 1; // Mono, Stereo, Surround
		int tvVolume = 50;
		int padDevice = 0;
		int padVolume = 0;
		bool cpuTestProgram = false;
		bool titleMountTest = false;
		bool graphicsTestProgram = false;
		bool guestCrashTest = false;
		bool searchUsbDrives = true; // Crux2's default: on

		int Get(SettingId id) const;
		void Set(SettingId id, int value); // out-of-range values are ignored

		bool operator==(const UiSettings& o) const;
		bool operator!=(const UiSettings& o) const { return !(*this == o); }
	};

	// The choice name of the current value.
	// Whether the setting does anything with these values: a row is shown only then (VRR at 120 Hz, the second
	// screen's place with a layout that shows it, a volume of a device that is on).
	bool SettingApplies(const UiSettings& values, SettingId id);
	const char* ValueName(const UiSettings& settings, SettingId id);

	class ISettingsStore
	{
	public:
		virtual ~ISettingsStore() = default;
		virtual bool Load(UiSettings& out) = 0;
		virtual bool Save(const UiSettings& settings) = 0;
		virtual uint32_t Writes() const = 0; // how many times it wrote (the preview checks browsing writes nothing)
	};
}
