// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher's state, shared by Launcher.cpp (frame, header, hints, overlays, navigation
// between tabs) and Screens.cpp (Home, Library, Settings, About).
#pragma once

#include "ui/Controllers.h"
#include "ui/GameSettings.h"
#include "ui/GraphicPacks.h"
#include "ui/PhonePad.h"
#include "ui/ShaderCaches.h"
#include "ui/Folders.h"
#include "ui/Launcher.h"
#include "ui/ModsPage.h"
#include "ui/SavesPage.h"
#include "ui/StatesPage.h"
#include "ui/SystemUpdates.h"
#include "ui/UpdatePage.h"
#include "ui/Widgets.h"

#include <vector>

namespace ps5::ui
{
	// Where the focus is.
	enum class Zone : uint8_t
	{
		Tabs,		// the header's tabs and gear
		Content,	// the screen's main list (grid, library rows, settings categories, about)
		Actions,	// Home: the info panel's actions; Settings: the rows
	};

	enum class Overlay : uint8_t
	{
		None,
		MainMenu,
		Context,
		GameInfo,
		Message, // env.message, once (back from a game), until Cross or Circle
		Close, // whether to close Cemu PS5: Circle held on Home
	};

	// A smoothly animated value.
	struct Anim
	{
		float value = 0.f;
		void Step(float target, float dt, float tau) { value = Approach(value, target, dt, tau); }
	};

	struct LogoSet
	{
		Image source;		  // the owner's wordmark PNG, decoded once (RAM only)
		Texture large;		  // About and splash (whole image or lettering)
		bool loaded = false;
		bool wantLarge = false;	 // largePixels waiting for upload
		int failures = 0;		 // uploads the host refused (given up after a few)
		Image largePixels;
		// The header: the square logo, resized to the header's height, uploaded once
		Image buttonSource;
		bool buttonLoaded = false;
		Texture button;
		bool wantButton = false;
		Image buttonPixels;
		float time = 0.f; // the glow's clock: runs only while the header is drawn
		char note[200] = "not loaded";
	};

	// Home (WiiUHome.cpp)
	struct WiiUHome
	{
		static constexpr int kColumns = 5, kRows = 3, kPerPage = kColumns * kRows;
		enum class Dock : uint8_t
		{
			Library,
			Account,
			Updates,
			Controllers,
			Folders,
			Settings,
			About,
		};
		static constexpr int kDockCount = 7;
		static const char* DockLabel(int index);
		static ImVec2 Place(int place); // its middle, logical, with the pages side by side
	};

	struct HomeState
	{
		int selected = 0;	   // a place on Home (its game: HomeGame)
		HomeOrder order;
		std::vector<uint64_t> games; // the entries' title IDs
		std::vector<int> places;	 // place -> index into entries
		std::vector<ImVec2> slide;	 // by entry: how far its tile still is from its place, logical
		float crossHeld = -1.f;		 // Cross went down on a game this long ago; negative: it did not
		float circleHeld = -1.f;	 // Circle went down on Home this long ago; negative: it did not
		bool circleOnDock = false;	 // and where the focus was
		uint64_t grabbed = 0;		 // the game in the player's hand
		std::vector<uint64_t> before; // the order it was taken from
		bool dragged = false;		 // by the Wii Remote's cursor with its A held, or by a finger
		float atSide = 0.f;			 // how much of the wait at a side of the screen is over
		Anim lift;					 // 0 to 1 as it is picked up
		Anim pageScroll;	   // animated page (fractional while sliding)
		Anim tileFocus[64];	   // per visible slot (two pages during a slide)
		int dock = 0; // the dock's button
		Anim dockFocus[WiiUHome::kDockCount];
		uint64_t cornerTitle = ~0ull; // the game cornerOwn was read for
		int cornerOwn = -1;			  // IControllerSettings::GameType
		bool cornerPro = false;		  // the corner shows the Pro Controller
		Anim cornerShown;			  // 0 to 1 as it changes
	};

	struct LibraryState
	{
		int selected = 0;
		Anim scroll; // first visible row, animated
		int view = 0; // 0 the games, 1 the saves (Left and Right)
		int saveSelected = 0;
		Anim saveScroll;
	};

	struct SettingsState
	{
		int category = 0;
		int row = 0;
		int scroll = 0; // the first row shown (a category with more rows than fit above the description)
		UiSettings entered; // the values when the screen was entered: saved on leaving if changed
	};

	struct MenuState
	{
		int index = 0;
	};

	// The menu (Options): what is not among Home's own buttons, or not found there at once.
	enum class MainAction : uint8_t
	{
		Controllers,
		Phone,
		Folders,
		Rescan,
		Theme,
		Quit,
	};
	constexpr int kMenuColumns = 3; // both menus are tiles

	// A game's menu (Square), in the order shown; an entry whose services are not there is left out.
	enum class GameAction : uint8_t
	{
		Information,
		Settings,
		Patches,
		Mods,
		Update,
		ShaderCaches,
		Saves,
		States,
		SortHome, // on Home, once it is arranged
	};

	struct Launcher::Impl
	{
		LauncherEnv env;
		Theme theme;
		Fonts fonts;
		ArtworkLoader art;
		TextureQueue queue{4};
		UiSettings settings;
		UiSettings started; // the values this start runs with: a next-start setting changed from these waits for a restart
		LogoSet logo;

		std::vector<LibraryEntry> entries;
		SystemSnapshot system; // saves, accounts, left-out folders (with the entries)
		uint64_t libraryGeneration = ~0ull;
		bool scanning = false;

		Tab tab = Tab::Home;
		Zone zone = Zone::Content;
		Overlay overlay = Overlay::None;
		MenuState menu;
		MenuState context;
		FoldersUI folders; // Settings > Folders: drawn full-screen over Settings while open
		ControllersUI controllers; // Settings > Controls > Input settings: the same, for Cemu's input settings
		GameSettingsUI gameSettings; // a game's own settings: the same
		GraphicPacksUI packs;	   // a game's Graphic Packs (its options) and the community packs' download: the same
		ModsUI mods;			   // a game's mods: the same
		SavesUI saves;			   // a game's saves: the same
		StatesUI states;		   // a game's save states: the same
		UpdateUI update;		   // a game's update: the same
		SystemUpdatesUI systemUpdates; // System Updates (the dock): the same
		bool newPatches = false;   // the community patches the start's check found: not looked at yet
		bool changesAsked = false; // What's New after an update, looked at once
		PhonePadUI phonePad; // Settings > Controls > Phone GamePad: the code, in its row while it is open
		bool phoneFromHome = false; // opened with Home's Options: Home again when the code is hidden
		void OpenSystemUpdates();
		bool PageOpen() const; // one of these is open
		void OpenPhonePad(); // from Home: Settings, Controls, its row open
		ShaderCachesUI shaderCaches; // a game's Shader Caches: drawn over the launcher while open
		HomeState home;
		LibraryState library;
		SettingsState settingsScreen;
		Anim overlayFade;

		int connected = 1;
		bool everConnected = false;
		float sinceDisconnect = 0.f;

		char toast[192] = "";
		float toastTime = 0.f;
		bool startNoticeShown = false;
		bool dataAsked = false; // the start's question about the data folder, looked at once
		bool accountAsked = false; // and for the account after it
		bool messageShown = false;
		uint64_t pendingFocus = 0;	// env.focusTitleId until the library has it
		bool starting = false;		// Play taken: the "Starting" screen
		Tab startedFrom = Tab::Home;
		char startingName[160] = "";
		float startingTime = 0.f;
		float leavingTime = -1.f; // since the title was handed to the host; negative before
		int startingState = -1;		   // the save state it starts from
		uint64_t startingTitle = 0;	   // not yet handed to the host: its shader caches are looked for first

		float time = 0.f;
		float frameDt = 1.f / 60.f;
		float splash = 0.f; // seconds left of the splash
		uint64_t frame = 0;
		bool holdOptions = false;
		float optionsHeld = 0.f;

		Ctx ctx;
		Pointer pointer;

		// Launcher.cpp
		void RefreshLibrary();
		void SetTab(Tab tab, bool focusContent);
		void SaveChangedSettings();
		void ShowToast(const char* text, float seconds = 0.f); // 0: the theme's time
		void RequestPlay(int state = -1);
		void PrepareStart(const NavFrame& in); // the shader caches before the game, then the host's turn
		void HandToHost();
		const LibraryEntry* Selected() const;
		void TurnSlide(NavFrame& in);
		void HandleInput(const NavFrame& in, float dt);
		void HandleOverlay(const NavFrame& in);
		void HandleTabs(const NavFrame& in);
		bool ClockText(char* out, size_t size) const; // Interface > Clock: false when it is off or there is no time
		std::vector<MainAction> MainActions() const;
		std::vector<GameAction> GameActions() const;
		void DrawHints();
		void DrawHintRow();
		void DrawOverlay();
		void DrawToast(float dt);
		void DrawSplash();
		void DrawStarting();
		void DrawStartingScreen();
		void DrawMessage();
		void DrawClose();
		void PrepareLogo();
		void UploadLogo();

		// Screens.cpp
		void HomeInput(const NavFrame& in, float dt);
		int HomeStep(const NavFrame& in, bool& dock) const; // the place the directions lead to
		void HomeMove(int to);								// the game in hand
		void PickUp(bool dragged);
		void HomeDrop(bool keep);
		void ShowCategory(int category);
		void PlaceHome();									// after the entries or the order changed
		int HomeGame(int place) const { return place >= 0 && place < static_cast<int>(home.places.size()) ? home.places[static_cast<size_t>(place)] : -1; }
		void LibraryInput(const NavFrame& in);
		void SettingsInput(const NavFrame& in);
		void AboutInput(const NavFrame& in);
		void DrawLibrary(float dt);
		void DrawSaves(float dt); // the Library's saves view
		const char* SettingsCrossHint() const; // Screens.cpp: "Change", "Open", or nullptr on an information line
		void DrawAbout(float dt);
		void DrawGameInfo();
		int HomePageCount() const;

		// WiiUHome.cpp: Home, its dock and the background
		void DrawWiiUBackground();
		void DrawWiiUTop();
		void DrawWiiUSettings();
		float DrawWiiUClock(float right, float middle);
		void DrawWiiUHome(float dt);
		void DrawDock(float dt);
		bool GameUsesPro(); // the controller the corner shows: the Pro Controller, or the GamePad
		void DockInput(const NavFrame& in);
		void OpenDock(int index);
	};

	// Settings rows (Screens.cpp), for the settings screen and the main menu.
	int SettingsCategoryCount();
	int SettingsFoldersCategory();
}
