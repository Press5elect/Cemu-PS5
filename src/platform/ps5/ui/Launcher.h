// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher: Home (grid and info panel), Library, Settings, About, and their navigation.
//
// Renderer-agnostic: the launcher only adds to an ImGui draw list and asks an ITextureHost for textures.
// What drives it each frame is the host's business (the integration point):
//
//   console (M3, frontend/LauncherDisplay.cpp), on the main thread, with Cemu's own VulkanRenderer:
//     g_renderer = std::make_unique<VulkanRenderer>(); InitializeSurface({w, h}, true); Initialize();
//     launcher.Init(env, the renderer's TV ImGui atlas)   (fonts added before its font texture is made)
//     each frame: hub.Poll → acquire and clear → ImGui::NewFrame → launcher.Frame(...) (texture uploads
//                 recorded outside the render pass) → the ImGui pass → ImguiEnd() → SwapBuffers(true, false)
//     textures: ImGui_ImplVulkan_GenerateTexture (RGBA) through vulkan/RendererAccess.h's LauncherTextures;
//                 deletes wait for the frames that drew them, not for the whole device
//     at Quit: launcher.ReleaseTextures(); g_renderer->Shutdown(); ps5::frontend::DeleteRenderer(). At Play (M6) the
//     same, then the title's renderer is made after PrepareForegroundTitle (one renderer at a time,
//     ARCHITECTURE 4.6)
//   PC preview (ps5/tests/ui-preview): stock ImGui, CPU textures, a software rasteriser, PNG pictures.
//
// The launcher never blocks: the library scan and the artwork decode run on other threads, uploads are
// limited per frame, and a steady frame allocates nothing (the preview's bench counts).
#pragma once

#include "ui/HomeOrder.h"
#include "ui/ArtworkLoader.h"
#include "ui/Fonts.h"
#include "ui/Input.h"
#include "ui/Library.h"
#include "ui/Settings.h"
#include "ui/Theme.h"

#include <memory>
#include <string>

namespace ps5::ui
{
	class IControllerSettings; // Settings > Controls > Input settings (ui/Controllers.h)
	class IFolderServices; // Settings > Folders (ui/Folders.h): game paths, the MLC folder, shares, system files
	class IGameSettings; // a game's own settings (ui/GameSettings.h)
	class IPhonePad; // Phone GamePad (ui/PhonePad.h)
	class IMods; // a game's mods (ui/ModsPage.h)
	class IStates; // the games' save states (ui/StatesPage.h)
	class ISaves; // the games' saves (ui/SavesPage.h)
	class IGameUpdates; // a game's update from Nintendo's servers (ui/UpdatePage.h)
	class IShaderCaches; // a game's shader caches and their download (ui/ShaderCaches.h)
	class IGraphicPacks; // a game's Graphic Packs and the community packs' download (ui/GraphicPacks.h)

	// Starting a game (Play). On the console (frontend/LauncherDisplay.cpp) a request ends the launcher's
	// loop a few frames later, with the "Starting" screen shown, and the game runs (frontend/GameSession.h).
	class ILaunchRequest
	{
	public:
		virtual ~ILaunchRequest() = default;
		// False with a reason when no game can be started now.
		virtual bool Available(char* why, size_t size) const = 0;
		// True when the game will start; false with a reason (shown as a message) when it cannot.
		// `state`: the save state's slot it starts from, -1 for the beginning.
		virtual bool Request(uint64_t titleId, int state, char* why, size_t size) = 0;
	};

	class ISystemUpdates;
	struct LauncherEnv
	{
		ILibrary* library = nullptr;
		ITextureHost* textures = nullptr;
		ILaunchRequest* launch = nullptr;
		ISettingsStore* settings = nullptr; // may be null: nothing is saved
		IFolderServices* folders = nullptr; // Settings > Folders; may be null (the pages are then not offered)
		IControllerSettings* controllers = nullptr; // Settings > Controls > Input settings; may be null (not offered)
		IGameSettings* gameSettings = nullptr; // a game's Game Settings; may be null (not offered)
		IGraphicPacks* graphicPacks = nullptr; // a game's Graphic Packs, Settings > Graphics' download; may be null (not offered)
		IPhonePad* phonePad = nullptr; // Settings > Controls > Phone GamePad; may be null (not offered)
		IMods* mods = nullptr; // a game's Mods; may be null (not offered)
		ISaves* saves = nullptr; // copying, exporting, importing and deleting saves; may be null (not offered)
		IStates* states = nullptr; // a game's save states; may be null (not offered)
		IGameUpdates* updates = nullptr; // a game's Game Update; may be null (not offered)
		ISystemUpdates* systemUpdates = nullptr; // System Updates; may be null (the dock then has the community patches alone)
		IHomeOrder* homeOrder = nullptr; // Home as the player arranged it; may be null (by name)
		IShaderCaches* shaderCaches = nullptr; // a game's Shader Caches; may be null (not offered)
		std::string resourceFolder;			// <title>/resources: ui/cemu-banner.png, ui/cemu-button.png, fonts/
		Fonts::FallbackFn fallbackFont = nullptr;
		const char* version = "";
		const char* buildIdentity = "";
		const char* titleId = "";
		const char* platformNote = ""; // a line for About (e.g. "PC preview" or the console's firmware)
		// The clock's time; null: the system's local time. The preview sets a fixed one.
		bool (*clock)(int& hour, int& minute) = nullptr;
		// Asked by the main menu's Quit; null hides the entry.
		void (*requestQuit)(void* user) = nullptr;
		void* quitUser = nullptr;
		// A message for the start, shown once the splash is gone ("" for none): L1 and R1 held at startup.
		const char* startNotice = "";
		// A start the player made (not a test's): the data folder's question, when there is one, and the
		// community graphic packs' check.
		bool atStart = false;
		// Back from a game: no splash, the screen and the title it was started from, and a message to
		// confirm ("" for none: the game could not start, or an error stopped it).
		bool skipSplash = false;
		uint8_t startTab = 0; // a Tab
		uint64_t focusTitleId = 0;
		const char* messageTitle = "";
		const char* message = "";
	};

	enum class Tab : uint8_t
	{
		Home,
		Library,
		Settings,
		About,
	};

	class Launcher
	{
	public:
		Launcher();
		~Launcher();
		Launcher(const Launcher&) = delete;
		Launcher& operator=(const Launcher&) = delete;

		// Before the first frame: the output size decides the scale, the fonts go into `atlas` (the host
		// then builds its font texture). Returns false only if nothing could be set up.
		bool Init(const LauncherEnv& env, ImFontAtlas* atlas, float outputW, float outputH);
		// One frame: input in, the screen drawn into `dl` (the background draw list of the frame).
		void Frame(const NavFrame& input, float dt, ImDrawList* dl);
		// Every texture to the delete list and the list handed to the host (before the renderer goes).
		void ReleaseTextures();
		void Shutdown();

		// For the preview and the boot log.
		Tab CurrentTab() const;
		bool Idle() const; // no artwork pending, no animation running
		// Play was asked and taken: the launcher shows "Starting" and takes no input (the host ends it).
		bool Starting() const;
		// The title is handed to the host and the Starting screen has gone out: the launcher can end.
		bool Left() const;
		// Settings > Controls > Input settings: open, and its focused row.
		bool ControllersOpen() const;
		int ControllersFocus() const;
		// The screen Play was asked from (a Tab), for the launcher shown after the game.
		uint8_t StartedFromTab() const;
		// The Wii Remote's cursor came to something: a short rumble.
		bool PointerTick();
		int HomePage() const; // which of Home's pages is shown, from 0
		const char* FontNote() const;
		const char* LogoNote() const;
		void SkipSplash();
		struct Impl;

	private:
		std::unique_ptr<Impl> m;
	};
}
