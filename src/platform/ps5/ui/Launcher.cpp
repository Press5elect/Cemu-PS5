// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher (Launcher.h): the frame, the header, the hint bar, the overlays, the logo and
// the navigation between tabs. The screens themselves are in Screens.cpp.

#include "ui/LauncherImpl.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <utility>

namespace ps5::ui
{
	namespace
	{
		// The pages' numbers leave room for a header there is none of: they are moved up, and the lists over the
		// screen have larger letters, as Settings has.
		struct PageShift
		{
			PageShift(Theme& theme, float shift, float body = 0.f, float small = 0.f) : theme(theme), was(theme.m), wasShift(theme.shiftY)
			{
				theme.shiftY = shift;
				if (body > 0.f)
					theme.m.fontBody = body;
				if (small > 0.f)
					theme.m.fontSmall = small;
			}
			~PageShift()
			{
				theme.m = was;
				theme.shiftY = wasShift;
			}
			Theme& theme;
			const Metrics was;
			const float wasShift;
		};
	}

	Launcher::Launcher() : m(std::make_unique<Impl>()) {}

	Launcher::~Launcher()
	{
		Shutdown();
	}

	bool Launcher::Init(const LauncherEnv& env, ImFontAtlas* atlas, float outputW, float outputH)
	{
		Impl& s = *m;
		s.env = env;
		s.theme.SetOutput(outputW, outputH);
		std::vector<std::string> names; // a game found later, with a new character in its name, has it at the next start
		if (env.library)
		{
			std::vector<LibraryEntry> games;
			env.library->Snapshot(games);
			for (LibraryEntry& game : games)
			{
				names.push_back(std::move(game.name));
				names.push_back(std::move(game.publisher));
			}
		}
		const bool fonts = s.fonts.Build(atlas, env.resourceFolder + "/fonts", s.theme.Scale(), env.fallbackFont, names,
										 env.resourceFolder + "/sharedFonts/CafeStd.ttf");
		if (env.settings)
			env.settings->Load(s.settings);
		if (env.homeOrder)
			s.home.order.arranged = env.homeOrder->Load();
		s.folders.Bind(env.folders);
		s.controllers.Bind(env.controllers);
		s.packs.Bind(env.graphicPacks);
		s.gameSettings.Bind(env.gameSettings, env.controllers);
		s.shaderCaches.Bind(env.shaderCaches);
		s.update.Bind(env.updates);
		s.systemUpdates.Bind(env.systemUpdates, env.graphicPacks, env.requestQuit, env.quitUser);
		s.mods.Bind(env.mods, &s.folders);
		s.saves.Bind(env.saves, &s.folders);
		s.states.Bind(env.states);
		s.phonePad.Bind(env.phonePad);
		s.started = s.settings;
		if (env.library)
			s.art.Start(env.library, 120);
		s.PrepareLogo();
		s.splash = env.skipSplash ? 0.f : (s.settings.motion == Motion::Reduced ? 0.4f : s.theme.t.splash);
		// Back from a game: the screen it was started from, its title focused once the library has it.
		const int startTab = env.startTab <= static_cast<uint8_t>(Tab::About) ? env.startTab : 0;
		s.tab = static_cast<Tab>(startTab);
		s.pendingFocus = env.focusTitleId;
		s.RefreshLibrary();
		return fonts || atlas != nullptr;
	}

	void Launcher::Shutdown()
	{
		if (!m)
			return;
		m->art.Stop();
		ReleaseTextures();
	}

	void Launcher::ReleaseTextures()
	{
		Impl& s = *m;
		s.art.ReleaseAll(s.queue);
		s.states.Release(s.queue);
		s.queue.Release(s.logo.large);
		s.queue.Release(s.logo.button);
		s.logo.large = Texture();
		s.logo.button = Texture();
		if (s.logo.loaded || s.logo.buttonLoaded)
			s.PrepareLogo(); // made again when a renderer is back
		if (s.env.textures)
			s.queue.Flush(*s.env.textures);
	}

	Tab Launcher::CurrentTab() const
	{
		return m->tab;
	}

	namespace
	{
		constexpr float kStartingIn = 0.2f, kStartingStays = 0.35f, kStartingOut = 0.2f; // the Starting screen, in seconds
	}

	bool Launcher::Left() const
	{
		return m->leavingTime >= kStartingOut;
	}

	bool Launcher::Starting() const
	{
		return m->starting;
	}

	bool Launcher::ControllersOpen() const
	{
		return m->controllers.Active();
	}

	int Launcher::ControllersFocus() const
	{
		return m->controllers.Focus();
	}

	uint8_t Launcher::StartedFromTab() const
	{
		return static_cast<uint8_t>(m->startedFrom);
	}

	bool Launcher::Idle() const
	{
		return m->art.Idle() && !m->logo.wantLarge && !m->logo.wantButton && m->splash <= 0.f && m->toastTime <= 0.f;
	}

	bool Launcher::PointerTick()
	{
		return m->pointer.TakeTick();
	}

	int Launcher::HomePage() const
	{
		return m->home.selected / WiiUHome::kPerPage;
	}

	const char* Launcher::FontNote() const
	{
		return m->fonts.Describe();
	}

	const char* Launcher::LogoNote() const
	{
		return m->logo.note;
	}

	void Launcher::SkipSplash()
	{
		m->splash = 0.f;
	}

	void Launcher::Frame(const NavFrame& input, float dt, ImDrawList* dl)
	{
		Impl& s = *m;
		s.time += dt;
		s.frameDt = dt;
		++s.frame;
		s.ctx.dl = dl;
		s.ctx.theme = &s.theme;
		s.ctx.fonts = &s.fonts;
		s.ctx.time = s.time;
		s.ctx.reducedMotion = s.settings.motion == Motion::Reduced;
		s.queue.BeginFrame();
		s.ctx.pointer = &s.pointer;
		if (s.env.textures)
		{
			s.UploadLogo();
			s.states.Upload(s.queue, *s.env.textures);
			s.art.Pump(*s.env.textures, s.queue, s.frame);
		}
		if (s.env.library && s.env.library->Generation() != s.libraryGeneration)
			s.RefreshLibrary();
		s.scanning = s.env.library && s.env.library->Scanning();

		s.pointer.Carry(s.home.grabbed && s.home.dragged);
		NavFrame in = input;
		if (s.splash > 0.f || s.starting)
			s.pointer.ForgetTouch(in.touch.down);
		else
		{
			in = s.pointer.Apply(in);
			s.TurnSlide(in);
		}
		if (in.Pressed(kHome)) // a Wii Remote's
		{
			in.pressed |= kOptions;
			in.repeated |= kOptions;
		}
		s.HandleInput(in, dt);
		s.pointer.Begin(s.theme.OutputW(), s.theme.OutputH(), s.theme.P(0.f, 0.f).x, s.theme.P(1920.f, 0.f).x);
		SetActiveTheme(s.settings.theme); // a change shows at once
		s.theme.colours = ActivePalette();
		// The start's message, once the splash is gone (longer than a toast: it explains a setting changed).
		if (!s.startNoticeShown && s.splash <= 0.f && s.env.startNotice && s.env.startNotice[0])
		{
			s.startNoticeShown = true;
			s.ShowToast(s.env.startNotice, 6.f);
		}

		// The player's start: where the data goes (the first start, or its drive is not there), who plays, then the
		// community graphic packs, while nothing else is open or said.
		if (s.env.atStart && s.splash <= 0.f && !s.starting && s.overlay == Overlay::None)
		{
			if (!s.dataAsked)
			{
				s.dataAsked = true;
				s.folders.OpenDataQuestion();
			}
			else if (!s.accountAsked && !s.folders.Active())
			{
				s.accountAsked = true;
				s.folders.OpenAccountQuestion();
			}
			std::string notice;
			if (s.accountAsked && !s.PageOpen() && s.toastTime <= 0.f)
			{
				if (s.env.systemUpdates && !std::exchange(s.changesAsked, true))
				{
					if (auto lines = s.env.systemUpdates->ChangesSinceLastStart(); !lines.empty())
						s.systemUpdates.OpenChanges(std::move(lines));
				}
				else if (s.env.graphicPacks && s.env.graphicPacks->AutomaticUpdate(notice))
				{
					s.newPatches = true;
					s.ShowToast(notice.c_str(), 4.f);
				}
				else if (s.env.systemUpdates && s.settings.checkUpdates && s.env.systemUpdates->AutomaticCheck(notice))
					s.ShowToast(notice.c_str(), 6.f);
			}
		}

		s.DrawWiiUBackground();
		switch (s.tab)
		{
		case Tab::Home:
			s.DrawWiiUHome(dt);
			break;
		case Tab::Library:
		{
			const PageShift shift(s.theme, -120.f);
			s.DrawLibrary(dt);
			break;
		}
		case Tab::Settings:
			s.DrawWiiUSettings();
			break;
		case Tab::About:
		{
			const PageShift shift(s.theme, -120.f);
			s.DrawAbout(dt);
			break;
		}
		}
		{
			PageShift shift(s.theme, -60.f, 30.f, 24.f);
			if (s.mods.Active() && !s.folders.Active())
				s.mods.Draw(s.ctx, s.theme);
			if (s.saves.Active() && !s.folders.Active())
				s.saves.Draw(s.ctx, s.theme);
			if (s.states.Active())
				s.states.Draw(s.ctx, s.theme);
			if (s.folders.Active())
				s.folders.Draw(s.ctx, s.theme, s.fonts, dt);
			if (s.controllers.Active())
				s.controllers.Draw(s.ctx, s.theme, s.fonts, dt);
			if (s.gameSettings.Active())
				s.gameSettings.Draw(s.ctx, s.theme, s.fonts, dt);
			if (s.systemUpdates.Active())
				s.systemUpdates.Draw(s.ctx, s.theme);
			if (s.packs.Active())
				s.packs.Draw(s.ctx, s.theme, s.fonts, dt);
		}
		s.DrawHints();
		if (s.shaderCaches.Active())
			s.shaderCaches.Draw(s.ctx, s.theme);
		if (s.update.Active())
			s.update.Draw(s.ctx, s.theme);
		s.DrawOverlay();
		s.DrawToast(dt);
		s.DrawStarting();
		s.DrawSplash();
		s.pointer.End();
		if (s.splash <= 0.f && !s.starting)
			s.pointer.Draw(dl, s.theme.Scale());
		if (s.splash > 0.f)
			s.splash = std::max(0.f, s.splash - dt);
		// Deletes wait for the GPU on the console: handed over in batches, not one by one.
		if (s.env.textures)
			s.queue.Flush(*s.env.textures, 32);
	}

	// ---------------------------------------------------------------- library and actions

	void Launcher::Impl::RefreshLibrary()
	{
		if (!env.library)
			return;
		const int homeGame = HomeGame(home.selected);
		const uint64_t keepHome = homeGame >= 0 ? entries[static_cast<size_t>(homeGame)].titleId : 0;
		const uint64_t keepLibrary =
			(library.selected >= 0 && library.selected < static_cast<int>(entries.size())) ? entries[library.selected].titleId : 0;
		libraryGeneration = env.library->Generation();
		env.library->Snapshot(entries);
		env.library->System(system);
		// Focus follows the title, not the index, across a rescan.
		home.games.clear();
		for (const LibraryEntry& entry : entries)
			home.games.push_back(entry.titleId);
		if (home.grabbed && std::find(home.games.begin(), home.games.end(), home.grabbed) == home.games.end())
			HomeDrop(false); // it is gone
		PlaceHome();
		home.slide.assign(entries.size(), ImVec2(0.f, 0.f));
		const auto placeOf = [this](size_t entry) {
			return static_cast<int>(std::find(home.places.begin(), home.places.end(), static_cast<int>(entry)) - home.places.begin());
		};
		home.selected = 0;
		library.selected = 0;
		for (size_t i = 0; i < entries.size(); ++i)
		{
			if (entries[i].titleId == keepHome)
				home.selected = placeOf(i);
			if (entries[i].titleId == keepLibrary)
				library.selected = static_cast<int>(i);
		}
		// Back from a game: its title, once the scan has found it again (on its page, without a slide).
		if (pendingFocus)
		{
			for (size_t i = 0; i < entries.size(); ++i)
			{
				if (entries[i].titleId != pendingFocus)
					continue;
				home.selected = placeOf(i);
				library.selected = static_cast<int>(i);
				home.pageScroll.value = static_cast<float>(home.selected / WiiUHome::kPerPage);
				library.scroll.value = static_cast<float>(std::max(0, library.selected - 4));
				pendingFocus = 0;
				break;
			}
		}
	}

	const LibraryEntry* Launcher::Impl::Selected() const
	{
		const int index = tab == Tab::Library ? library.selected : HomeGame(home.selected);
		if (index < 0 || index >= static_cast<int>(entries.size()))
			return nullptr;
		return &entries[static_cast<size_t>(index)];
	}

	bool Launcher::Impl::PageOpen() const
	{
		return folders.Active() || packs.Active() || gameSettings.Active() || mods.Active() || saves.Active() || states.Active() || update.Active() || systemUpdates.Active() ||
			   controllers.Active() || shaderCaches.Active() || phonePad.Active();
	}

	void Launcher::Impl::ShowToast(const char* text, float seconds)
	{
		std::snprintf(toast, sizeof(toast), "%s", text);
		toastTime = seconds > 0.f ? seconds : theme.t.toast;
	}

	void Launcher::Impl::RequestPlay(int state)
	{
		const LibraryEntry* entry = Selected();
		if (!entry || !env.launch)
			return;
		char why[192] = "";
		if (!env.launch->Available(why, sizeof(why)))
		{
			ShowToast(why);
			return;
		}
		starting = true;
		startingTitle = entry->titleId;
		startingState = state;
		startedFrom = tab;
		startingTime = 0.f;
		leavingTime = -1.f;
		std::snprintf(startingName, sizeof(startingName), "%s", entry->name.c_str());
		if (!env.shaderCaches || !env.shaderCaches->DownloadBeforeStart(startingTitle))
			HandToHost();
	}

	void Launcher::Impl::HandToHost()
	{
		char why[192] = "";
		if (!env.launch->Request(startingTitle, startingState, why, sizeof(why)))
		{
			starting = false;
			ShowToast(why);
		}
		else
			leavingTime = std::min(0.f, startingTime - kStartingStays);
		startingTitle = 0;
	}

	// The download is never in the game's way: Circle starts the game without it, and so does a collection
	// that has not answered after some seconds, or a failure (the boot log says which).
	void Launcher::Impl::PrepareStart(const NavFrame& in)
	{
		constexpr float kAnswerSeconds = 8.f;
		const CacheDownloadStatus status = env.shaderCaches->PollDownload();
		const bool ended = status.stage == CacheDownloadStage::Finished || status.stage == CacheDownloadStage::Failed || status.stage == CacheDownloadStage::Idle;
		if (!ended && status.stage == CacheDownloadStage::Installing)
			return; // a second or two, and the files are being put in place
		if (!ended && !in.Pressed(kCircle) && (status.stage != CacheDownloadStage::Checking || startingTime < kAnswerSeconds))
			return;
		if (!ended)
			env.shaderCaches->CancelDownload();
		HandToHost();
	}

	void Launcher::Impl::SetTab(Tab next, bool focusContent)
	{
		if (tab == Tab::Settings && next != Tab::Settings)
			SaveChangedSettings();
		if (next == Tab::Settings && tab != Tab::Settings)
			settingsScreen.entered = settings;
		if (next != tab && env.textures)
			queue.Flush(*env.textures); // a screen change: the pending deletes in one batch
		tab = next;
		zone = focusContent || next != Tab::Home ? Zone::Content : Zone::Tabs; // Home's dock; the others have none
		if (next == Tab::Settings)
			settingsScreen.row = 0;
	}

	void Launcher::Impl::SaveChangedSettings()
	{
		// Saved once, when a category or the screen is left, and only if something changed: a title
		// closed from the PS button keeps what was changed before (one write a visit with changes).
		if (settings != settingsScreen.entered && env.settings)
			env.settings->Save(settings);
		settingsScreen.entered = settings;
	}

	// ---------------------------------------------------------------- input

	// A slide to the side turns the page: Home's, the Library's (games, saves), Settings' (its categories).
	void Launcher::Impl::TurnSlide(NavFrame& in)
	{
		const bool pages = overlay == Overlay::None && !PageOpen() && !home.grabbed && tab != Tab::About;
		if (!pages || !in.slideX)
		{
			if (pages && tab == Tab::Home && !in.touch.pad)
				in.slideY = 0; // nothing there goes up or down
			SlideToButtons(in);
			return;
		}
		const bool next = in.slideX < 0; // the finger pulls it in from the right
		if (tab == Tab::Settings)
		{
			ShowCategory(settingsScreen.category + (next ? 1 : -1));
			return;
		}
		if (tab == Tab::Home)
			zone = Zone::Content; // also from the dock
		const uint32_t button = tab == Tab::Home ? (next ? kR2 : kL2) : (next ? kRight : kLeft);
		in.pressed |= button;
		in.repeated |= button;
	}

	void Launcher::Impl::HandleInput(const NavFrame& in, float dt)
	{
		connected = in.connected;
		if (connected > 0)
		{
			everConnected = true;
			sinceDisconnect = 0.f;
		}
		else
		{
			sinceDisconnect += dt;
		}
		if (in.connectionChanged && connected > 0 && everConnected)
			ShowToast("Controller connected.");
		if (splash > 0.f)
		{
			if (in.pressed || in.touch.down)
				splash = 0.f;
			return;
		}
		if (starting)
		{
			if (startingTitle)
				PrepareStart(in);
			return; // the game is about to start: nothing more is taken
		}
		if (overlay == Overlay::None && !messageShown && env.message && env.message[0])
		{
			messageShown = true;
			overlay = Overlay::Message;
		}
		// Settings > Folders takes the whole screen and all input while it is open.
		if (folders.Active())
		{
			folders.Input(in, dt);
			return;
		}
		if (mods.Active()) // under the browser it opens
		{
			mods.Input(in, dt);
			return;
		}
		if (saves.Active())
		{
			saves.Input(in);
			return;
		}
		if (states.Active())
		{
			states.Input(in);
			if (const int slot = states.TakeStart(); slot >= 0)
				RequestPlay(slot);
			return;
		}
		if (controllers.Active())
		{
			controllers.Input(in, dt);
			return;
		}
		if (gameSettings.Active())
		{
			gameSettings.Input(in, dt);
			return;
		}
		if (packs.Active())
		{
			packs.Input(in, dt);
			return;
		}
		if (systemUpdates.Active()) // under the community patches' window it opens
		{
			if (systemUpdates.Input(in))
				packs.OpenDownload();
			return;
		}
		if (phonePad.Active())
		{
			phonePad.Input(in, dt);
			if (!phonePad.Active() && std::exchange(phoneFromHome, false))
				SetTab(Tab::Home, false);
			return;
		}
		if (update.Active())
		{
			update.Input(in, dt);
			return;
		}
		if (shaderCaches.Active())
		{
			shaderCaches.Input(in);
			return;
		}
		if (overlay != Overlay::None)
		{
			HandleOverlay(in);
			return;
		}
		if (home.grabbed) // nothing else until it is put down
		{
			HomeInput(in, dt);
			return;
		}
		// Circle held on Home asks whether to close Cemu PS5; its press does what it always does.
		if (tab == Tab::Home && env.requestQuit)
		{
			constexpr float kHold = 0.7f;
			if (in.Pressed(kCircle))
			{
				home.circleHeld = 0.f;
				home.circleOnDock = zone == Zone::Tabs;
			}
			else if (!(in.held & kCircle) || in.pressed)
				home.circleHeld = -1.f;
			else if (home.circleHeld >= 0.f && (home.circleHeld += dt) >= kHold)
			{
				home.circleHeld = -1.f;
				zone = home.circleOnDock ? Zone::Tabs : Zone::Content;
				overlay = Overlay::Close;
				return;
			}
		}
		else
			home.circleHeld = -1.f;
		if (in.Pressed(kOptions))
		{
			overlay = Overlay::MainMenu;
			menu.index = 0;
			return;
		}
		if (in.Pressed(kL1) && tab != Tab::Home)
		{
			SetTab(static_cast<Tab>(static_cast<int>(tab) - 1), zone != Zone::Tabs);
			return;
		}
		if (in.Pressed(kR1) && tab != Tab::About)
		{
			SetTab(static_cast<Tab>(static_cast<int>(tab) + 1), zone != Zone::Tabs);
			return;
		}
		if (zone == Zone::Tabs)
		{
			HandleTabs(in);
			return;
		}
		switch (tab)
		{
		case Tab::Home:
			HomeInput(in, dt);
			break;
		case Tab::Library:
			LibraryInput(in);
			break;
		case Tab::Settings:
			SettingsInput(in);
			break;
		case Tab::About:
			AboutInput(in);
			break;
		}
	}

	void Launcher::Impl::HandleTabs(const NavFrame& in)
	{
		if (tab == Tab::Home)
			DockInput(in);
		else
			zone = Zone::Content; // no dock to go to
	}

	void Launcher::Impl::HandleOverlay(const NavFrame& in)
	{
		if (overlay == Overlay::Message)
		{
			if (in.Pressed(kCross) || in.Pressed(kCircle))
				overlay = Overlay::None;
			return;
		}
		if (overlay == Overlay::Close)
		{
			if (in.Pressed(kCross))
			{
				overlay = Overlay::None;
				env.requestQuit(env.quitUser);
			}
			else if (in.Pressed(kCircle))
				overlay = Overlay::None;
			return;
		}
		if (overlay == Overlay::GameInfo)
		{
			if (in.Pressed(kCircle) || in.Pressed(kCross) || in.Pressed(kTriangle) || in.Pressed(kOptions))
				overlay = Overlay::None;
			return;
		}
		const bool main = overlay == Overlay::MainMenu;
		MenuState& state = main ? menu : context;
		const std::vector<MainAction> mains = main ? MainActions() : std::vector<MainAction>();
		const int count = static_cast<int>(main ? mains.size() : GameActions().size());
		const int column = state.index % kMenuColumns;
		if (in.Repeat(kLeft))
			state.index = (state.index + count - 1) % count;
		else if (in.Repeat(kRight))
			state.index = (state.index + 1) % count;
		else if (in.Repeat(kUp))
			state.index -= state.index >= kMenuColumns ? kMenuColumns : 0;
		else if (in.Repeat(kDown))
		{
			if (state.index / kMenuColumns < (count - 1) / kMenuColumns)
				state.index = std::min(count - 1, (state.index / kMenuColumns + 1) * kMenuColumns + column);
		}
		else if (in.Pressed(kCircle) || (main && in.Pressed(kOptions)) || (!main && in.Pressed(kSquare)))
			overlay = Overlay::None;
		else if (in.Pressed(kCross))
		{
			if (main && mains[static_cast<size_t>(state.index)] == MainAction::Theme) // the next colour; the menu stays
			{
				const SettingInfo& theme = Info(SettingId::Theme);
				settings.Set(SettingId::Theme, (settings.Get(SettingId::Theme) + 1) % theme.choiceCount);
				SaveChangedSettings();
				return;
			}
			overlay = Overlay::None;
			if (main)
			{
				switch (mains[static_cast<size_t>(state.index)])
				{
				case MainAction::Controllers: controllers.Open(); break;
				case MainAction::Phone: OpenPhonePad(); break;
				case MainAction::Folders: folders.Open(FoldersUI::Page::GamePaths); break;
				case MainAction::Rescan:
					env.library->Rescan();
					ShowToast("Looking for new games\xE2\x80\xA6");
					break;
				case MainAction::Theme: break;
				case MainAction::Quit:
					if (tab == Tab::Settings)
						SaveChangedSettings();
					env.requestQuit(env.quitUser);
					break;
				}
			}
			else
			{
				switch (GameActions()[static_cast<size_t>(state.index)])
				{
				case GameAction::Information:
					if (Selected())
						overlay = Overlay::GameInfo;
					break;
				case GameAction::Settings:
					if (Selected())
						gameSettings.Open(Selected()->titleId, Selected()->name);
					break;
				case GameAction::Patches:
					if (Selected())
						packs.Open(Selected()->titleId, Selected()->name);
					break;
				case GameAction::Mods:
					if (Selected())
						mods.Open(Selected()->titleId, Selected()->name);
					break;
				case GameAction::Saves:
					if (Selected())
						saves.Open(Selected()->titleId, Selected()->name);
					break;
				case GameAction::States:
					if (Selected())
						states.Open(Selected()->titleId, Selected()->name);
					break;
				case GameAction::Update:
					if (Selected())
						update.Open(Selected()->titleId, Selected()->name);
					break;
				case GameAction::ShaderCaches:
					if (Selected())
						shaderCaches.Open(Selected()->titleId, Selected()->name);
					break;
				case GameAction::SortHome:
				{
					const LibraryEntry* game = Selected();
					home.order.arranged.clear();
					PlaceHome();
					home.selected = game ? static_cast<int>(game - entries.data()) : 0; // by name: the library's own order
					if (!env.homeOrder->Save({}))
						ShowToast("The order of Home could not be saved.");
					break;
				}
				}
			}
		}
	}

	// ---------------------------------------------------------------- the logo

	void Launcher::Impl::PrepareLogo()
	{
		const auto load = [this](const char* name, Image& out, const char* missing) -> std::string {
			std::vector<uint8_t> file;
			const std::string path = env.resourceFolder + "/ui/" + name;
			std::string error;
			if (!LoadFile(path, file))
				return path + ": not found (" + missing + ")";
			if (!DecodePng(file.data(), file.size(), out, &error))
				return path + ": " + error;
			return {};
		};
		std::string wordmarkNote, buttonNote;
		if (!logo.loaded)
		{
			wordmarkNote = load("cemu-banner.png", logo.source, "About shows a text wordmark");
			logo.loaded = wordmarkNote.empty();
		}
		if (!logo.buttonLoaded)
		{
			buttonNote = load("cemu-button.png", logo.buttonSource, "Home shows the name alone");
			logo.buttonLoaded = buttonNote.empty();
		}
		// Home: the square logo in output pixels
		int side = 0;
		if (logo.buttonLoaded)
		{
			side = static_cast<int>(std::lround(theme.S(theme.m.logoSide)));
			Resize(logo.buttonSource, side, side, logo.buttonPixels);
			logo.wantButton = true;
		}
		// About and the splash: the banner, 880 logical px wide
		int lw = 0, lh = 0;
		if (logo.loaded)
		{
			FitSize(logo.source.width, logo.source.height, static_cast<int>(theme.S(880.f)), static_cast<int>(theme.S(400.f)), lw, lh);
			Resize(logo.source, lw, lh, logo.largePixels);
			logo.wantLarge = true;
		}
		logo.failures = 0;
		std::snprintf(logo.note, sizeof(logo.note), "button %s, Home %dx%d (%s); wordmark %s, large %dx%d",
					  logo.buttonLoaded ? "loaded" : buttonNote.c_str(), side, side, settings.animatedLogo ? "animated" : "still",
					  logo.loaded ? "loaded" : wordmarkNote.c_str(), lw, lh);
	}

	// The pictures each go up once, as the frame's upload budget allows: one that is up is never
	// uploaded again, and one the host refuses is tried a few frames more, then left out (Home
	// falls back to the name alone, About to the text wordmark).
	void Launcher::Impl::UploadLogo()
	{
		constexpr int kMaxFailures = 3;
		const auto upload = [this](bool& want, Texture& texture, Image& pixels) {
			if (!want || !queue.CanUpload())
				return;
			queue.Release(texture);
			texture = queue.Upload(*env.textures, pixels);
			if (texture.Valid() || ++logo.failures >= kMaxFailures)
			{
				pixels.Clear();
				want = false;
			}
		};
		upload(logo.wantButton, logo.button, logo.buttonPixels);
		upload(logo.wantLarge, logo.large, logo.largePixels);
	}

	// ---------------------------------------------------------------- drawing

	bool Launcher::Impl::ClockText(char* out, size_t size) const
	{
		if (settings.clock == ClockMode::Off)
			return false;
		int hour = 0, minute = 0;
		if (env.clock)
		{
			if (!env.clock(hour, minute))
				return false;
		}
		else
		{
			const std::time_t now = std::time(nullptr);
			std::tm local{};
			if (!localtime_r(&now, &local))
				return false;
			hour = local.tm_hour;
			minute = local.tm_min;
		}
		if (settings.clock == ClockMode::H24)
			std::snprintf(out, size, "%02d:%02d", hour, minute);
		else
			std::snprintf(out, size, "%d:%02d %s", (hour + 11) % 12 + 1, minute, hour < 12 ? "AM" : "PM");
		return true;
	}

	std::vector<GameAction> Launcher::Impl::GameActions() const
	{
		std::vector<GameAction> actions{GameAction::Information};
		if (env.gameSettings)
			actions.push_back(GameAction::Settings);
		if (env.graphicPacks)
			actions.push_back(GameAction::Patches);
		if (env.mods)
			actions.push_back(GameAction::Mods);
		if (env.updates)
			actions.push_back(GameAction::Update);
		if (env.shaderCaches)
			actions.push_back(GameAction::ShaderCaches);
		if (env.states)
			actions.push_back(GameAction::States);
		if (env.saves)
			actions.push_back(GameAction::Saves);
		if (tab == Tab::Home && env.homeOrder && !home.order.arranged.empty())
			actions.push_back(GameAction::SortHome);
		return actions;
	}

	std::vector<MainAction> Launcher::Impl::MainActions() const
	{
		std::vector<MainAction> actions;
		if (env.controllers)
			actions.push_back(MainAction::Controllers);
		if (env.phonePad)
			actions.push_back(MainAction::Phone);
		if (env.folders)
			actions.push_back(MainAction::Folders);
		if (env.library)
			actions.push_back(MainAction::Rescan);
		actions.push_back(MainAction::Theme);
		if (env.requestQuit)
			actions.push_back(MainAction::Quit);
		return actions;
	}

	void Launcher::Impl::DrawHints()
	{
		if (overlay != Overlay::None)
			return; // a dialog has its bar
		ctx.cornerHints = true;
		ctx.corner = nullptr;
		DrawHintRow();
		ctx.cornerHints = false;
		if (ctx.corner)
			widget::BackCorner(ctx, ctx.corner);
	}

	void Launcher::Impl::DrawHintRow()
	{
		if (folders.Active())
		{
			folders.Hints(ctx, theme);
			return;
		}
		if (mods.Active())
		{
			mods.Hints(ctx, theme);
			return;
		}
		if (saves.Active())
		{
			saves.Hints(ctx, theme);
			return;
		}
		if (states.Active())
		{
			states.Hints(ctx, theme);
			return;
		}
		if (controllers.Active())
		{
			controllers.Hints(ctx, theme);
			return;
		}
		if (gameSettings.Active())
		{
			gameSettings.Hints(ctx, theme);
			return;
		}
		if (packs.Active())
		{
			packs.Hints(ctx, theme);
			return;
		}
		if (systemUpdates.Active())
		{
			systemUpdates.Hints(ctx, theme);
			return;
		}
		if (tab == Tab::Home)
			return; // drawn with the dock
		const Metrics& mt = theme.m;
		const float y = theme.P(0, mt.hintY).y;
		float x = theme.P(64.f, 0).x;
		const float gap = theme.S(40.f);
		struct Item
		{
			Glyph glyph;
			const char* label;
		};
		Item items[6];
		int count = 0;
		if (tab == Tab::Library && library.view == 1)
		{
			items[count++] = {Glyph::DPad, "Navigate"};
			if (env.saves && !system.saves.empty())
				items[count++] = {Glyph::Cross, "Save Options"};
			items[count++] = {Glyph::Circle, "Back"};
		}
		else if (tab == Tab::Library)
		{
			items[count++] = {Glyph::DPad, "Navigate"};
			items[count++] = {Glyph::Cross, "Confirm"};
			items[count++] = {Glyph::Circle, "Back"};
			items[count++] = {Glyph::Square, "Game Options"};
			items[count++] = {Glyph::Triangle, "Info"};
		}
		else if (tab == Tab::Settings && phonePad.Active())
		{
			items[count++] = {Glyph::Cross, "Hide Code"};
			items[count++] = {Glyph::Square, "Turn Off"};
			items[count++] = {Glyph::Triangle, kPhonePadNewKey};
			items[count++] = {Glyph::Circle, "Back"};
		}
		else if (tab == Tab::Settings)
		{
			items[count++] = {Glyph::DPad, "Navigate"};
			if (const char* cross = SettingsCrossHint())
				items[count++] = {Glyph::Cross, cross};
			items[count++] = {Glyph::Circle, "Back"};
		}
		else
			items[count++] = {Glyph::Circle, "Back"}; // About: nothing to move to
		for (int i = 0; i < count; ++i)
			x += widget::Hint(ctx, x, y, items[i].glyph, items[i].label, false) + gap;
	}

	void Launcher::Impl::DrawToast(float dt)
	{
		const Palette& p = theme.colours;
		const bool disconnected = everConnected ? connected <= 0 : (connected <= 0 && time > 1.5f);
		const char* text = nullptr;
		float alpha = 0.f;
		if (disconnected)
		{
			text = "No controller connected. Connect a controller to continue.";
			alpha = 1.f;
		}
		else if (toastTime > 0.f)
		{
			toastTime = std::max(0.f, toastTime - dt);
			text = toast;
			alpha = std::min(1.f, toastTime / 0.3f);
		}
		if (!text)
			return;
		ImFont* font = ctx.F(Weight::SemiBold, theme.m.fontBody);
		const float size = theme.S(theme.m.fontBody);
		const ImVec2 ts = kit::TextSize(font, size, text);
		const float h = theme.S(64.f);
		const float w = ts.x + theme.S(110.f);
		const ImVec2 c = theme.P(960.f, 704.f);
		const Rect r(c.x - w * 0.5f, c.y - h * 0.5f, c.x + w * 0.5f, c.y + h * 0.5f);
		kit::SoftShadow(ctx.dl, r.Offset(0, theme.S(8)), h * 0.5f, theme.S(26), Fade(p.shadow, 1.6f * alpha), true);
		widget::Message(ctx, r, alpha);
		DrawIcon(ctx.dl, disconnected ? Icon::Gamepad : Icon::Info, ImVec2(r.x0 + theme.S(40), c.y), theme.S(32),
				 Fade(disconnected ? p.bad : p.accent, alpha), Fade(p.panel, alpha));
		kit::Text(ctx.dl, font, size, ImVec2(r.x0 + theme.S(72), c.y - ts.y * 0.5f), Fade(p.text, alpha), text);
	}

	void Launcher::Impl::DrawOverlay()
	{
		overlayFade.Step(overlay != Overlay::None ? 1.f : 0.f, frameDt, 0.05f);
		if (overlay == Overlay::None)
			return;
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		pointer.Layer();
		dl->AddRectFilled(ImVec2(0, 0), ImVec2(theme.OutputW(), theme.OutputH()), Fade(theme.colours.dim, overlayFade.value));
		if (overlay == Overlay::GameInfo)
		{
			DrawGameInfo();
			return;
		}
		if (overlay == Overlay::Message)
		{
			DrawMessage();
			return;
		}
		if (overlay == Overlay::Close)
		{
			DrawClose();
			return;
		}
		// A tile each: its button in colour, its name, and what it is for.
		struct Tile
		{
			std::string label, about;
			Icon icon;
		};
		std::vector<Tile> tiles;
		const char* title = "Menu";
		if (overlay == Overlay::MainMenu)
		{
			for (const MainAction action : MainActions())
				switch (action)
				{
				case MainAction::Controllers: tiles.push_back({"Controllers", std::string("Player 1: ") + held::Name(held::Of(*env.controllers, 0)), Icon::Gamepad}); break;
				case MainAction::Phone: tiles.push_back({"Phone GamePad", "Use your phone as the GamePad's screen", Icon::Display}); break;
				case MainAction::Folders: tiles.push_back({"Add Games", "Choose the folders with your games", Icon::Folder}); break;
				case MainAction::Rescan: tiles.push_back({"Refresh Games", "Look for games you just copied", Icon::Refresh}); break;
				case MainAction::Theme:
				{
					const std::string colour = Info(SettingId::Theme).choices[settings.Get(SettingId::Theme)];
					tiles.push_back({"Color", "Now: " + colour.substr(0, colour.find(" (")), Icon::Star});
					break;
				}
				case MainAction::Quit: tiles.push_back({"Close Cemu", "Back to the PS5's home screen", Icon::Power}); break;
				}
		}
		else
		{
			const LibraryEntry* entry = Selected();
			title = entry ? entry->name.c_str() : "";
			for (const GameAction action : GameActions())
				switch (action)
				{
				case GameAction::Information: tiles.push_back({"Game Information", "Version, update, play time", Icon::Info}); break;
				case GameAction::Settings: tiles.push_back({"Game Settings", "Settings for this game only", Icon::Gear}); break;
				case GameAction::Patches: tiles.push_back({"Community Patches", "60 FPS, resolution, fixes", Icon::Display}); break;
				case GameAction::Mods: tiles.push_back({"Mods", "Add mods, turn them on or off", Icon::Star}); break;
				case GameAction::States: tiles.push_back({"Save States", "Start the game from one", Icon::Clock}); break;
				case GameAction::Saves: tiles.push_back({"Saves", "Copy, import, export, delete", Icon::Folder}); break;
				case GameAction::Update: tiles.push_back({"Game Update", "Get the newest update", Icon::Download}); break;
				case GameAction::ShaderCaches: tiles.push_back({"Shader Caches", "For less stutter while playing", Icon::Chip}); break;
				case GameAction::SortHome: tiles.push_back({"Sort by Name", "Home in order of name again", Icon::Grid}); break;
				}
		}
		MenuState& state = overlay == Overlay::MainMenu ? menu : context;
		const int count = static_cast<int>(tiles.size()), rows = (count + kMenuColumns - 1) / kMenuColumns;
		constexpr float tileW = 356.f, tileH = 262.f, gap = 22.f;
		const float w = 60.f + tileW * kMenuColumns + gap * (kMenuColumns - 1), h = 124.f + (tileH + gap) * static_cast<float>(rows) + 40.f;
		const float x0 = 960.f - w * 0.5f, y0 = 520.f - h * 0.5f;
		const Rect panel = ctx.R(x0, y0, x0 + w, y0 + h);
		widget::Panel(ctx, panel, theme.S(28.f), false, 1.4f);
		ImFont* titleFont = ctx.F(Weight::Bold, theme.m.fontLarge);
		const float titleW = std::min(kit::TextSize(titleFont, theme.S(theme.m.fontLarge), title).x, theme.S(w - 80.f));
		kit::TextEllipsis(dl, titleFont, theme.S(theme.m.fontLarge), ImVec2(theme.P(960.f, 0).x - titleW * 0.5f, theme.P(0, y0 + 26.f).y),
						  theme.S(w - 80.f) + 1.f, p.text, title);
		kit::GradientRect(dl, ctx.R(x0 + 4.f, y0 + 88.f, x0 + w - 4.f, y0 + 90.f), 0.f, p.hairline, p.hairline);
		widget::CloseBar(ctx, 960.f, y0 + h, Glyph::Circle, "Close");
		for (int i = 0; i < count; ++i)
		{
			const Tile& tile = tiles[static_cast<size_t>(i)];
			const float x = x0 + 30.f + (tileW + gap) * static_cast<float>(i % kMenuColumns), y = y0 + 118.f + (tileH + gap) * static_cast<float>(i / kMenuColumns);
			const Rect r = ctx.R(x, y, x + tileW, y + tileH);
			const bool focus = i == state.index;
			ctx.Point(r, &state.index, i);
			look::Raised(dl, p, r, theme.S(22.f), theme.Scale());
			if (focus)
				look::Focus(dl, p, r, theme.S(22.f), theme.Scale());
			const float half = theme.S(focus ? 58.f : 52.f);
			const ImVec2 o(r.Centre().x, r.y0 + theme.S(90.f));
			widget::ColourButton(ctx, Rect(o.x - half, o.y - half, o.x + half, o.y + half), tile.icon, 0.f);
			const auto line = [&](Weight weight, float size, float below, ImU32 colour, const std::string& text) {
				ImFont* font = ctx.F(weight, size);
				const float wide = kit::TextSize(font, theme.S(size), text.c_str()).x, most = r.W() - theme.S(28.f);
				kit::TextCentred(dl, font, theme.S(size) * std::min(1.f, most / std::max(1.f, wide)), ImVec2(o.x, r.y0 + theme.S(below)), colour, text.c_str());
			};
			line(Weight::Bold, theme.m.fontBody, 184.f, p.text, tile.label);
			line(Weight::Regular, theme.m.fontSmall, 222.f, p.textSecondary, tile.about);
		}
	}

	// Play taken: the launcher's last frames, until the host ends it and the game's renderer takes the
	// display (the loading screen follows). It comes up over the screen it was asked on, and goes out to the
	// black between the two.
	void Launcher::Impl::DrawStarting()
	{
		if (!starting)
			return;
		const int first = ctx.dl->VtxBuffer.Size;
		DrawStartingScreen();
		const float in = std::clamp(startingTime / kStartingIn, 0.f, 1.f);
		if (in < 1.f)
			for (int i = first; i < ctx.dl->VtxBuffer.Size; ++i)
				ctx.dl->VtxBuffer[i].col = Fade(ctx.dl->VtxBuffer[i].col, in);
		if (!startingTitle)
			leavingTime += frameDt;
		if (leavingTime > 0.f)
			ctx.dl->AddRectFilled(ImVec2(0, 0), ImVec2(theme.OutputW(), theme.OutputH()), Fade(IM_COL32(0, 0, 0, 255), std::min(leavingTime / kStartingOut, 1.f)));
	}

	void Launcher::Impl::DrawStartingScreen()
	{
		startingTime += frameDt;
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		const float a = 1.f;
		dl->AddRectFilled(ImVec2(0, 0), ImVec2(theme.OutputW(), theme.OutputH()), Fade(p.secondary, a));
		const LibraryEntry* game = Selected();
		if (game && game->name != startingName)
			game = nullptr;
		if (game)
		{
			// the game's picture in its glass, alone on the light
			widget::WiiUBackground(ctx);
			const Rect tile = ctx.R(840.f, 236.f, 1080.f, 476.f);
			look::Raised(dl, p, tile, theme.S(20.f), theme.Scale());
			const int px = static_cast<int>(theme.S(224.f));
			const ArtView view = art.Get(game->titleId, ArtKind::Icon, px, px, frame);
			const Rect picture = tile.Expand(-theme.S(18.f));
			if (view.state == ArtState::Ready)
				kit::RoundedImage(dl, view.texture, picture, theme.S(12.f));
			else
				widget::Placeholder(ctx, picture, theme.S(12.f), startingName, false, theme.m.fontBody);
		}
		else
		{
			const Rect panel = ctx.R(560.f, 380.f, 1360.f, 700.f);
			widget::Panel(ctx, panel, theme.S(28.f), false, 1.4f * a);
			DrawIcon(dl, Icon::Play, theme.P(960.f, 452.f), theme.S(64.f), Fade(p.accent, a), p.panel);
		}
		kit::TextCentred(dl, ctx.F(Weight::Bold, theme.m.fontLarge), theme.S(theme.m.fontLarge), theme.P(960.f, 532.f), Fade(p.text, a),
						 "Starting\xE2\x80\xA6");
		ImFont* body = ctx.F(Weight::Regular, theme.m.fontBody);
		const float bodySize = theme.S(theme.m.fontBody);
		const ImVec2 ts = kit::TextSize(body, bodySize, startingName);
		const float maxW = theme.S(720.f);
		kit::TextEllipsis(dl, body, bodySize, ImVec2(theme.P(960.f, 0).x - std::min(ts.x, maxW) * 0.5f, theme.P(0, 580.f).y), maxW,
						  Fade(p.textSecondary, a), startingName);
		if (startingTitle)
		{
			const CacheDownloadStatus status = env.shaderCaches->PollDownload();
			char text[96] = "Checking for shader caches\xE2\x80\xA6";
			if (status.stage == CacheDownloadStage::Downloading)
				std::snprintf(text, sizeof(text), "Downloading shader caches (%.1f MB)", std::max(0.1, static_cast<double>(status.bytes) / 1e6));
			else if (status.stage == CacheDownloadStage::Installing)
				std::snprintf(text, sizeof(text), "Installing shader caches\xE2\x80\xA6");
			kit::TextCentred(dl, body, theme.S(theme.m.fontSmall), theme.P(960.f, 626.f), Fade(p.text, a), text);
			if (status.stage == CacheDownloadStage::Downloading || status.stage == CacheDownloadStage::Installing)
			{
				const Rect track = ctx.R(660.f, 654.f, 1260.f, 668.f);
				kit::RoundedRect(dl, track, track.H() * 0.5f, p.chip);
				const float f = std::clamp(status.progress, 0.f, 1.f);
				if (f > 0.f)
					kit::GradientRect(dl, Rect(track.x0, track.y0, track.x0 + track.W() * f, track.y1), track.H() * 0.5f, p.accentLight, p.accentDeep, true);
			}
			if (status.stage != CacheDownloadStage::Installing)
				widget::Hint(ctx, theme.P(900.f, 0).x, theme.P(0, 740.f).y, Glyph::Circle, "Skip", false);
			return;
		}
		kit::TextCentred(dl, ctx.F(Weight::Regular, theme.m.fontTiny), theme.S(19.f), theme.P(960.f, 652.f), Fade(p.textSecondary, a),
						 "The first start of a game can take longer while its shaders are compiled.");
	}

	// Back from a game, once: why it could not start, or what stopped it.
	void Launcher::Impl::DrawClose()
	{
		const Palette& p = theme.colours;
		constexpr float w = 900.f, h = 230.f, x0 = 960.f - w * 0.5f, y0 = 540.f - h * 0.5f;
		widget::Panel(ctx, ctx.R(x0, y0, x0 + w, y0 + h), theme.S(28.f), false, 1.4f);
		kit::TextCentred(ctx.dl, ctx.F(Weight::Bold, theme.m.fontLarge), theme.S(theme.m.fontLarge), theme.P(960.f, y0 + 84.f), p.text, "Close Cemu PS5?");
		kit::TextCentred(ctx.dl, ctx.F(Weight::Regular, theme.m.fontBody), theme.S(theme.m.fontBody), theme.P(960.f, y0 + 144.f), p.textSecondary, "You go back to the PS5's home screen.");
		widget::CloseBar(ctx, 750.f, y0 + h, Glyph::Cross, "Close");
		widget::CloseBar(ctx, 1170.f, y0 + h, Glyph::Circle, "Cancel");
	}

	void Launcher::Impl::DrawMessage()
	{
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		const float w = 900.f;
		ImFont* body = ctx.F(Weight::Regular, theme.m.fontBody);
		const float bodySize = theme.S(theme.m.fontBody);
		// The body's height first (wrapped), then the panel around it.
		const float textW = w - 96.f;
		const float textH = body ? kit::WrappedHeight(body, bodySize, theme.S(textW), env.message) / theme.S(1.f) : theme.m.fontBody;
		const float h = 120.f + textH + 56.f;
		const float x0 = 960.f - w * 0.5f, y0 = 540.f - h * 0.5f;
		const Rect panel = ctx.R(x0, y0, x0 + w, y0 + h);
		widget::Panel(ctx, panel, theme.S(28.f), false, 1.4f);
		DrawIcon(dl, Icon::Info, theme.P(x0 + 70.f, y0 + 66.f), theme.S(40.f), p.bad, p.panel);
		kit::TextEllipsis(dl, ctx.F(Weight::Bold, theme.m.fontLarge), theme.S(theme.m.fontLarge), theme.P(x0 + 110.f, y0 + 40.f), theme.S(w - 150.f),
						  p.text, env.messageTitle && env.messageTitle[0] ? env.messageTitle : "Message");
		kit::TextWrapped(dl, body, bodySize, theme.P(x0 + 48.f, y0 + 120.f), theme.S(textW), p.textSecondary, env.message);
		widget::CloseBar(ctx, 960.f, y0 + h + 14.f, Glyph::Cross, "OK");
	}

	void Launcher::Impl::DrawSplash()
	{
		if (splash <= 0.f)
			return;
		const float total = settings.motion == Motion::Reduced ? 0.4f : theme.t.splash;
		const float elapsed = total - splash;
		// Fade in over the first 0.35 s, hold, fade out over the last 0.3 s.
		const float in = std::min(1.f, elapsed / 0.35f);
		const float out = std::min(1.f, splash / 0.3f);
		const float alpha = std::min(1.f, out);
		const Palette& p = theme.colours;
		ctx.dl->AddRectFilled(ImVec2(0, 0), ImVec2(theme.OutputW(), theme.OutputH()), Fade(p.secondary, alpha));
		if (logo.large.Valid())
		{
			const float w = theme.S(960.f), h = w * logo.large.height / std::max(1, logo.large.width);
			const ImVec2 c = theme.P(960.f, 520.f);
			const Rect r(c.x - w * 0.5f, c.y - h * 0.5f, c.x + w * 0.5f, c.y + h * 0.5f);
			kit::RoundedImage(ctx.dl, logo.large, r, theme.S(28.f), Fade(IM_COL32_WHITE, alpha * EaseOutCubic(in)), false);
		}
		else
		{
			kit::TextCentred(ctx.dl, ctx.F(Weight::Bold, 44.f), theme.S(44.f), theme.P(960.f, 520.f), Fade(p.text, alpha * in), "Cemu-PS5");
		}
	}
}
