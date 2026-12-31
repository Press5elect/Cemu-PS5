// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher's screens: Home (cover grid and info panel), Library (every title, as a list),
// Settings (the launcher's own settings; the rest read-only until F-M5), About, and Game Information.

#include "ui/LauncherImpl.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>

namespace ps5::ui
{
	namespace
	{

		// Settings categories.
		enum Category
		{
			kGeneral,  // Cemu's General Settings tab of the same name: the interface, the CPU mode, the account, the patches
			kGraphics, // Cemu's General Settings tab of the same name
			kAudio,	   // Cemu's General Settings tab of the same name
			kControls,
			kFolders,  // game paths, network shares, system files, the MLC and data folders (ui/Folders.h)
			kDebug,	   // Cemu's General Settings tab of the same name
			kCategoryCount,
		};
		const char* const kCategoryNames[kCategoryCount] = {"General", "Graphics", "Audio", "Controls", "Folders", "Debug"};
		const Icon kCategoryIcons[kCategoryCount] = {Icon::Sliders, Icon::Display, Icon::Speaker, Icon::Gamepad, Icon::Folder, Icon::Gear};
		constexpr int kRowCapacity = 16;

		// A setting that applies at the next start (SettingInfo::nextStart), in Cemu's own words
		// (src/gui/wxgui/GeneralSettings2.cpp at the pin): the last line of the tooltip of an option
		// that needs a restart (line 170), and the message after such a change (line 2410).
		constexpr const char* kCemuRestartTooltip = "A restart will be required for any changes to take effect";
		constexpr const char* kCemuRestartMessage = "Cemu needs to be restarted for the changes to take effect.";

		struct SettingRow
		{
			const char* label = "";
			const char* help = "";
			char value[160] = "";
			int setting = -1;	 // an editable row: its SettingId; -1: a row that opens a page
			int folderPage = -1; // a row that opens a page of ui/Folders.h (FoldersUI::Page); -1: none
			bool controllers = false; // the row that opens Input settings (ui/Controllers.h)
			bool phonePad = false; // the row that opens Phone GamePad (ui/PhonePad.h)
			bool packDownload = false; // System Updates (ui/SystemUpdates.h), or the community packs' download alone
			const char* group = nullptr; // Cemu's box the setting is in ("TV", "Gamepad"), drawn before the label
			bool Editable() const { return setting >= 0; }
			bool OpensPage() const { return folderPage >= 0 || controllers || phonePad || packDownload; }
		};
	}

	int SettingsCategoryCount()
	{
		return kCategoryCount;
	}

	int SettingsFoldersCategory()
	{
		return kFolders;
	}

	namespace
	{
		// The rows of a category, made into `rows` (no allocation); returns the count. The settings come
		// from the inventory (Settings.cpp) in its order; information lines follow.
		int MakeRows(const Launcher::Impl& s, int category, SettingRow* rows, int capacity)
		{
			int n = 0;
			auto add = [&](const char* label, const char* help) -> SettingRow* {
				if (n >= capacity)
					return nullptr;
				SettingRow& r = rows[n++];
				r.label = label;
				r.help = help;
				r.setting = -1;
				r.folderPage = -1;
				r.controllers = false;
				r.packDownload = false;
				r.phonePad = false;
				r.group = nullptr;
				r.value[0] = '\0';
				return &r;
			};
			// the inventory's settings of the category (Settings.cpp), in its order, those that do something now
			const auto settings = [&] {
				int settingCount = 0;
				const SettingInfo* all = Settings(settingCount);
				for (int i = 0; i < settingCount; ++i)
				{
					if (std::strcmp(all[i].category, kCategoryNames[category]) != 0 || !SettingApplies(s.settings, all[i].id))
						continue;
					if (SettingRow* r = add(all[i].label, all[i].description))
					{
						r->setting = static_cast<int>(all[i].id);
						r->group = all[i].id == SettingId::CpuMode ? "CPU" : all[i].group; // Cemu's box around its "Mode"
						std::snprintf(r->value, sizeof(r->value), "%s", ValueName(s.settings, all[i].id));
					}
				}
			};
			SettingRow* r = nullptr;
			switch (category)
			{
			case kGeneral:
				settings();
				// Cemu's Account tab (GeneralSettings2.cpp at the pin, line 875): the account's page (ui/AccountPage.cpp)
				if ((r = add("Active account", "Opens the profile name, the Mii and the other settings of the account, and chooses, creates and deletes accounts.")))
				{
					r->folderPage = static_cast<int>(FoldersUI::Page::Account);
					std::snprintf(r->value, sizeof(r->value), "None");
					for (const AccountEntry& a : s.system.accounts)
						if (a.active)
							std::snprintf(r->value, sizeof(r->value), "%s (%08x)", a.miiName.c_str(), a.persistentId);
				}
				// Cemu's graphic packs window's button (GraphicPacksWindow2.cpp at the pin, line 315); the
				// packs themselves are a game's (its options: Community Patches)
				if (s.env.systemUpdates && (r = add("System Updates", "New versions of Cemu PS5 and of the community patches, and what each version changed.")))
				{
					r->packDownload = true;
					std::snprintf(r->value, sizeof(r->value), "%s", s.newPatches || s.systemUpdates.Waiting() ? "New" : s.env.systemUpdates->Version().c_str());
				}
				else if (!s.env.systemUpdates && s.env.graphicPacks && (r = add(kPackDownloadLabel, kPackDownloadHelp)))
				{
					r->packDownload = true;
					const std::string release = s.env.graphicPacks->DownloadedRelease();
					std::snprintf(r->value, sizeof(r->value), "%s", release.empty() ? "None downloaded" : release.c_str());
				}
				break;
			case kFolders:
			{
				if ((r = add("Game Paths", "Opens the folders Cemu looks in for games. A folder can be on the console, a USB drive or a network share.")))
				{
					r->folderPage = static_cast<int>(FoldersUI::Page::GamePaths);
					std::snprintf(r->value, sizeof(r->value), "%zu", s.env.folders ? s.env.folders->GamePaths().size() : (size_t)0);
				}
				settings(); // Search USB Drives
				if ((r = add("Network Shares", "Opens the SMB and NFS shares Cemu can read games from. A share is tested before it is saved.")))
				{
					r->folderPage = static_cast<int>(FoldersUI::Page::Shares);
					std::snprintf(r->value, sizeof(r->value), "%zu", s.env.folders ? s.env.folders->Shares().size() : (size_t)0);
				}
				if ((r = add("Community Patch Folders", "Opens the folders Cemu loads community patches from besides its graphicPacks folder. A folder can be on the console, a USB drive or a network share.")))
				{
					r->folderPage = static_cast<int>(FoldersUI::Page::GraphicPackFolders);
					std::snprintf(r->value, sizeof(r->value), "%zu", s.env.folders ? s.env.folders->GraphicPackFolders().size() : (size_t)0);
				}
				if ((r = add("System Files", "Opens the keys, the shared fonts and the hardware files Cemu uses. Each is chosen from any folder and copied to the console.")))
					r->folderPage = static_cast<int>(FoldersUI::Page::SystemFiles);
				// Cemu's label (GeneralSettings2.cpp at the pin, line 282)
				if ((r = add("Custom MLC path", "Opens the folder Cemu keeps its saves, accounts and installed titles in. The default is on the console.")))
				{
					r->folderPage = static_cast<int>(FoldersUI::Page::Mlc);
					std::string mlc = s.env.folders ? s.env.folders->MlcPath() : std::string();
					std::snprintf(r->value, sizeof(r->value), "%s", mlc.empty() ? "Default" : "Custom");
				}
				if ((r = add("Save State Folder", "Opens where your save states are kept: with Cemu's data, on the console, the M.2 drive, a USB drive or a network share. Choose another place and the save states are moved there.")))
				{
					r->folderPage = static_cast<int>(FoldersUI::Page::StateFolder);
					const std::string path = s.env.folders ? s.env.folders->StateFolder() : std::string();
					const std::string data = s.env.folders ? s.env.folders->DataFolder().path : std::string();
					std::snprintf(r->value, sizeof(r->value), "%s", path == data + "/saveStates" ? "With Cemu's Data" : path.rfind("/smb/", 0) == 0 ? "Network Share" : path.rfind("/mnt/usb", 0) == 0 ? "USB Drive"
																			  : path.rfind("/mnt/ext1", 0) == 0 ? "M.2 Storage" : "Console Storage");
				}
				if ((r = add("NFC Tag Folder", "Opens the folder with your own amiibo and NFC tag files. A folder can be on the console, a USB drive or a network share. While you play, choose one with Scan NFC tag/amiibo from file in the In-Game Menu.")))
				{
					r->folderPage = static_cast<int>(FoldersUI::Page::NfcFolder);
					std::snprintf(r->value, sizeof(r->value), "%s", !s.env.folders || s.env.folders->NfcFolder().empty() ? "Default" : "Custom");
				}
				if ((r = add("Data Folder", "Opens the folder Cemu keeps its data in: the MLC with your saves, the shader caches, the community patches and the screenshots. Choose another place and the data is moved there.")))
				{
					r->folderPage = static_cast<int>(FoldersUI::Page::DataFolder);
					const std::string path = s.env.folders ? s.env.folders->DataFolder().path : std::string();
					std::snprintf(r->value, sizeof(r->value), "%s", path.rfind("/mnt/usb", 0) == 0 ? "USB Drive" : path.rfind("/mnt/ext1", 0) == 0 ? "M.2 Storage" : "Console Storage");
				}
				break;
			}
			case kControls:
				// Cemu's input settings window, by its title (InputSettings2.cpp at the pin, line 70)
				if (s.env.controllers && (r = add("Input settings", "Opens the controllers of each player: the Wii U controller emulated, the controller that "
																	   "plays it, its button mapping, rumble and motion.")))
				{
					r->controllers = true;
					std::snprintf(r->value, sizeof(r->value), "%s", s.env.controllers->Type(0) == 0 ? "Disabled" : s.env.controllers->TypeName(s.env.controllers->Type(0)));
				}
				if (s.env.phonePad && (r = add(kPhonePadLabel, kPhonePadHelp)))
				{
					r->phonePad = true;
					std::snprintf(r->value, sizeof(r->value), "%s", s.env.phonePad->Info().on ? "Enabled" : "Disabled");
				}
				settings(); // In-Game Menu Button
				break;
			default: settings(); break;
			}
			return n;
		}

		// What Cross does on the focused row: "Change" a setting, "Open" a Folders page, nothing on an information line.
		const char* CrossWord(const Launcher::Impl& s, int category, int row, bool inRows)
		{
			if (!inRows)
				return "Open";
			SettingRow rows[kRowCapacity];
			const int count = MakeRows(s, category, rows, kRowCapacity);
			if (row < 0 || row >= count)
				return nullptr;
			return rows[row].OpensPage() ? "Open" : rows[row].Editable() ? "Change" : nullptr;
		}

	}

	const char* Launcher::Impl::SettingsCrossHint() const
	{
		return CrossWord(*this, settingsScreen.category, settingsScreen.row, zone == Zone::Actions);
	}

	// ---------------------------------------------------------------- Home

	int Launcher::Impl::HomePageCount() const
	{
		const size_t perPage = static_cast<size_t>(WiiUHome::kPerPage);
		return std::max(1, static_cast<int>((entries.size() + perPage - 1) / perPage));
	}

	void Launcher::Impl::PlaceHome()
	{
		home.places = home.order.Places(home.games);
	}

	int Launcher::Impl::HomeStep(const NavFrame& in, bool& dock) const
	{
		dock = false;
		const int n = static_cast<int>(entries.size()), selected = home.selected;
		const int kPerPage = WiiUHome::kPerPage, cols = WiiUHome::kColumns, rows = WiiUHome::kRows;
		const int page = selected / kPerPage;
		const int pages = HomePageCount();
		const int slot = selected % kPerPage;
		const int col = slot % cols, row = slot / cols;
		if (in.Repeat(kLeft))
		{
			if (col > 0)
				return selected - 1;
			if (page > 0)
				return std::min(n - 1, (page - 1) * kPerPage + row * cols + cols - 1);
		}
		else if (in.Repeat(kRight))
		{
			if (col < cols - 1 && selected + 1 < n && (selected + 1) / kPerPage == page)
				return selected + 1;
			if (page + 1 < pages)
			{
				const int target = (page + 1) * kPerPage + row * cols;
				return target < n ? target : (page + 1) * kPerPage;
			}
		}
		else if (in.Repeat(kUp))
		{
			if (row > 0)
				return selected - cols;
		}
		else if (in.Repeat(kDown))
		{
			const int lastOnPage = std::min(n, (page + 1) * kPerPage) - 1;
			const int below = selected + cols;
			if (row + 1 < rows && below <= lastOnPage)
				return below;
			if (row + 1 < rows && lastOnPage >= page * kPerPage + (row + 1) * cols)
				return lastOnPage; // a shorter next row: its last tile
			dock = true;
		}
		else if (in.Repeat(kL2) && page > 0)
			return std::max(0, selected - kPerPage);
		else if (in.Repeat(kR2) && page + 1 < pages)
			return std::min(n - 1, selected + kPerPage);
		return selected;
	}

	void Launcher::Impl::HomeMove(int to)
	{
		HomeState& h = home;
		const std::vector<int> old = h.places;
		h.order.Move(h.games, h.selected, to);
		PlaceHome();
		// Every tile starts where it was and slides to its new place.
		for (size_t place = 0; place < h.places.size(); ++place)
		{
			const int game = h.places[place];
			const int was = static_cast<int>(std::find(old.begin(), old.end(), game) - old.begin());
			if (was == static_cast<int>(place) || ctx.reducedMotion)
				continue;
			const ImVec2 a = WiiUHome::Place(was), b = WiiUHome::Place(static_cast<int>(place));
			h.slide[static_cast<size_t>(game)].x += a.x - b.x;
			h.slide[static_cast<size_t>(game)].y += a.y - b.y;
		}
		h.selected = to;
	}

	void Launcher::Impl::PickUp(bool dragged)
	{
		home.before = home.order.arranged;
		home.grabbed = Selected()->titleId;
		home.dragged = dragged;
		home.atSide = 0.f;
	}

	void Launcher::Impl::HomeDrop(bool keep)
	{
		HomeState& h = home;
		const uint64_t game = std::exchange(h.grabbed, 0);
		h.crossHeld = -1.f;
		if (std::exchange(h.dragged, false) && !ctx.reducedMotion)
			if (const int entry = HomeGame(h.selected); entry >= 0) // from the cursor to its place
			{
				const ImVec2 at = pointer.At(), place = theme.P(WiiUHome::Place(h.selected % WiiUHome::kPerPage).x, WiiUHome::Place(h.selected % WiiUHome::kPerPage).y);
				h.slide[static_cast<size_t>(entry)] = ImVec2((at.x - place.x) / theme.Scale(), (at.y - place.y) / theme.Scale());
			}
		if (keep)
		{
			if (h.order.arranged != h.before && !env.homeOrder->Save(h.order.arranged))
				ShowToast("The order of Home could not be saved.");
			return;
		}
		const int now = h.selected;
		const auto place = [&] {
			for (size_t i = 0; i < h.places.size(); ++i)
				if (h.games[static_cast<size_t>(h.places[i])] == game)
					return static_cast<int>(i);
			return now;
		};
		HomeOrder back;
		back.arranged = h.before;
		if (std::find(h.games.begin(), h.games.end(), game) != h.games.end())
		{
			const std::vector<int> places = back.Places(h.games);
			for (size_t i = 0; i < places.size(); ++i)
				if (h.games[static_cast<size_t>(places[i])] == game)
					HomeMove(static_cast<int>(i)); // it slides back
		}
		h.order.arranged = h.before;
		PlaceHome();
		h.selected = place();
	}

	void Launcher::Impl::HomeInput(const NavFrame& in, float dt)
	{
		constexpr float kHold = 0.5f; // Cross held this long picks the game up
		const int n = static_cast<int>(entries.size());
		if (n == 0)
		{
			if (in.Pressed(kUp) || in.Pressed(kCircle) || in.Pressed(kDown))
			{
				zone = Zone::Tabs;
			}
			return;
		}
		HomeState& h = home;
		h.selected = std::clamp(h.selected, 0, n - 1);
		bool dock = false;
		const int to = HomeStep(in, dock);
		if (h.grabbed && h.dragged) // in the Wii Remote's hand, for as long as its A is held
		{
			if (!in.touchCarries && !(in.pointer.shown && (in.held & kCross)))
			{
				HomeDrop(true);
				return;
			}
			// at a side of the screen: the next page, the sooner the nearer to the edge
			constexpr float kSide = 196.f, kSlow = 0.9f, kFast = 0.22f; // logical px, seconds
			const ImVec2 at = pointer.At(), corner = theme.P(0.f, 0.f);
			const float x = (at.x - corner.x) / theme.Scale(), y = (at.y - corner.y) / theme.Scale();
			const bool right = x > 960.f;
			const float inside = kSide - (right ? 1920.f - x : x);
			const int page = h.selected / WiiUHome::kPerPage, to = page + (right ? 1 : -1);
			if (inside <= 0.f || y > 880.f || to < 0 || to >= HomePageCount())
			{
				h.atSide = 0.f;
				return;
			}
			h.atSide += dt / (kSlow + (kFast - kSlow) * std::clamp(inside / (kSide - 20.f), 0.f, 1.f));
			if (h.atSide >= 1.f)
			{
				h.atSide = 0.f;
				HomeMove(std::clamp(h.selected + (right ? WiiUHome::kPerPage : -WiiUHome::kPerPage), 0, n - 1));
			}
			return;
		}
		if (h.grabbed)
		{
			if (to != h.selected)
				HomeMove(to);
			else if (in.Pressed(kCross))
				HomeDrop(true);
			else if (in.Pressed(kCircle))
				HomeDrop(false);
			return;
		}
		if (in.touchHeld && !in.held && env.homeOrder && n > 1 && (in.touch.pad || pointer.Over() == kCross))
		{
			h.crossHeld = -1.f;
			const ImVec2 place = WiiUHome::Place(h.selected % WiiUHome::kPerPage);
			pointer.CarryFrom(theme.P(place.x, place.y));
			PickUp(true);
			return;
		}
		// A short press starts the game when it ends; a long one picks it up.
		if (in.pointLeft)
			h.crossHeld = -1.f; // the cursor went elsewhere with A held: nothing is started
		if (h.crossHeld >= 0.f && !in.pressed)
		{
			if (!(in.held & kCross))
			{
				h.crossHeld = -1.f;
				RequestPlay();
			}
			else if ((h.crossHeld += dt) >= kHold && env.homeOrder && n > 1)
			{
				h.crossHeld = -1.f;
				PickUp(in.pointed);
			}
			return;
		}
		h.crossHeld = -1.f;
		if (dock)
			zone = Zone::Tabs;
		else if (to != h.selected)
			h.selected = to;
		else if (in.Pressed(kCross))
			h.crossHeld = 0.f;
		else if (in.Pressed(kSquare))
		{
			overlay = Overlay::Context;
			context.index = 0;
		}
		else if (in.Pressed(kTriangle))
			overlay = Overlay::GameInfo;
		else if (in.Pressed(kCircle))
		{
			zone = Zone::Tabs;
		}
	}

	// ---------------------------------------------------------------- Library

	void Launcher::Impl::LibraryInput(const NavFrame& in)
	{
		LibraryState& l = library;
		if (in.Pressed(kCircle))
		{
			SetTab(Tab::Home, false); // the dock again
			return;
		}
		// Left and Right: the games or the saves
		if (in.Pressed(kLeft) || in.Pressed(kRight))
		{
			l.view = in.Pressed(kRight) ? 1 : 0;
			return;
		}
		const int visible = 9;
		if (l.view == 1)
		{
			const int saves = static_cast<int>(system.saves.size());
			if (saves == 0)
				return;
			if (in.Repeat(kUp))
				l.saveSelected = std::max(0, l.saveSelected - 1);
			else if (in.Repeat(kDown) && l.saveSelected + 1 < saves)
				++l.saveSelected;
			else if (in.Repeat(kL2))
				l.saveSelected = std::max(0, l.saveSelected - visible);
			else if (in.Repeat(kR2))
				l.saveSelected = std::min(saves - 1, l.saveSelected + visible);
			else if (in.Pressed(kCross))
			{
				const SaveEntry& save = system.saves[static_cast<size_t>(std::min(l.saveSelected, saves - 1))];
				this->saves.Open(save.titleId, save.name.empty() ? "Unknown title" : save.name);
			}
			return;
		}
		const int n = static_cast<int>(entries.size());
		if (n == 0)
			return;
		if (in.Repeat(kUp))
			l.selected = std::max(0, l.selected - 1);
		else if (in.Repeat(kDown) && l.selected + 1 < n)
			++l.selected;
		else if (in.Repeat(kL2))
			l.selected = std::max(0, l.selected - visible);
		else if (in.Repeat(kR2))
			l.selected = std::min(n - 1, l.selected + visible);
		else if (in.Pressed(kCross))
			RequestPlay();
		else if (in.Pressed(kTriangle))
			overlay = Overlay::GameInfo;
		else if (in.Pressed(kSquare))
		{
			overlay = Overlay::Context;
			context.index = 0;
		}
	}

	// The clock on Library and About, its right end and middle given; the width it takes.
	float Launcher::Impl::DrawWiiUClock(float right, float middle)
	{
		char text[16];
		if (!ClockText(text, sizeof(text)))
			return 0.f;
		ImFont* font = ctx.F(Weight::SemiBold, 38.f);
		const ImVec2 ts = kit::TextSize(font, theme.S(38.f), text), at = theme.P(right, middle);
		kit::Text(ctx.dl, font, theme.S(38.f), ImVec2(at.x - ts.x, at.y - ts.y * 0.5f), theme.colours.textSecondary, text);
		return ts.x / theme.Scale() + 36.f;
	}

	void Launcher::Impl::DrawLibrary(float dt)
	{
		const Metrics& mt = theme.m;
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		const int n = static_cast<int>(entries.size());
		LibraryState& l = library;
		l.selected = std::clamp(l.selected, 0, std::max(0, n - 1));
		const Rect panel = ctx.R(44.f, 150.f, 1876.f, 1000.f);
		widget::Panel(ctx, panel, theme.S(28.f));
		char count[96];
		if (l.view == 1)
		{
			const size_t saves = system.saves.size();
			std::snprintf(count, sizeof(count), "%zu save%s in mlc01", saves, saves == 1 ? "" : "s");
		}
		else
			std::snprintf(count, sizeof(count), "%d game%s%s", n, n == 1 ? "" : "s", scanning ? " \xE2\x80\xA2 looking for more\xE2\x80\xA6" : "");
		float countRight = 1836.f;
		widget::ColourButton(ctx, ctx.R(84.f, 168.f, 142.f, 226.f), Icon::Grid, 0.f);
		kit::Text(dl, ctx.F(Weight::SemiBold, 38.f), theme.S(38.f), theme.P(164.f, 172.f), p.text, "Library");
		countRight -= DrawWiiUClock(1836.f, 197.f);
		const ImVec2 cs = kit::TextSize(ctx.F(Weight::Regular, mt.fontSmall), theme.S(mt.fontSmall), count);
		kit::Text(dl, ctx.F(Weight::Regular, mt.fontSmall), theme.S(mt.fontSmall), ImVec2(theme.P(countRight, 0).x - cs.x, theme.P(0, 184.f).y),
				  p.textSecondary, count);
		// Games | Saves, switched with Left and Right
		{
			const char* names[2] = {"Games", "Saves"};
			float x = 420.f;
			for (int i = 0; i < 2; ++i)
			{
				ImFont* f = ctx.F(Weight::SemiBold, mt.fontSmall);
				const float fs = theme.S(mt.fontSmall);
				const ImVec2 ts = kit::TextSize(f, fs, names[i]);
				const float w = ts.x / theme.Scale() + 56.f;
				const Rect r = ctx.R(x, 176.f, x + w, 222.f);
				const bool on = l.view == i;
				widget::Choice(ctx, r, on);
				ctx.PointButton(r, i ? kRight : kLeft);
				kit::Text(dl, f, fs, ImVec2(r.x0 + (r.W() - ts.x) * 0.5f, r.y0 + (r.H() - ts.y) * 0.5f), on ? p.textOnAccent : p.textSecondary, names[i]);
				x += w + 12.f;
			}
		}
		if (l.view == 1)
		{
			DrawSaves(dt);
			return;
		}

		struct Column
		{
			const char* title;
			float x;
		};
		const Column cols[] = {{"Name", 184.f}, {"Publisher", 820.f}, {"Region", 1150.f}, {"Version", 1290.f}, {"Play time", 1430.f}, {"Last played", 1640.f}};
		for (const Column& c : cols)
			kit::Text(dl, ctx.F(Weight::SemiBold, mt.fontTiny), theme.S(mt.fontTiny), theme.P(c.x, 236.f), p.textSecondary, c.title);
		dl->AddLine(theme.P(84.f, 266.f), theme.P(1836.f, 266.f), p.hairline, std::max(1.f, theme.S(1.5f)));

		if (n == 0)
		{
			kit::Text(dl, ctx.F(Weight::Regular, mt.fontBody), theme.S(mt.fontBody), theme.P(184.f, 300.f), p.textSecondary,
					  scanning ? "Looking for games\xE2\x80\xA6" : "No games found in Cemu's game folders.");
			return;
		}
		const float rowH = 76.f;
		const int visible = 9;
		const int maxFirst = std::max(0, n - visible);
		float target = l.scroll.value;
		if (l.selected < target + 1)
			target = static_cast<float>(std::max(0, l.selected - 1));
		if (l.selected > target + visible - 2)
			target = static_cast<float>(std::min(maxFirst, l.selected - visible + 2));
		target = std::clamp(target, 0.f, static_cast<float>(maxFirst));
		l.scroll.Step(target, dt, settings.motion == Motion::Reduced ? 0.f : 0.06f);
		const float top = 280.f;
		const ImVec2 clip0 = theme.P(44.f, top - 6.f), clip1 = theme.P(1876.f, top + rowH * visible - 2.f);
		dl->PushClipRect(clip0, clip1, true);
		const int first = std::max(0, static_cast<int>(std::floor(l.scroll.value)));
		ctx.PointMore(ctx.R(70.f, top, 1850.f, top + rowH * visible - 8.f), target > 0.f, target < static_cast<float>(maxFirst));
		for (int i = first; i < std::min(n, first + visible + 1); ++i)
		{
			const LibraryEntry& e = entries[static_cast<size_t>(i)];
			const float y = top + (i - l.scroll.value) * rowH;
			const Rect row = ctx.R(70.f, y, 1850.f, y + rowH - 8.f);
			const bool focused = i == l.selected && zone == Zone::Content && overlay == Overlay::None;
			if (row.Centre().y > clip0.y && row.Centre().y < clip1.y)
				ctx.Point(row, &l.selected, i);
			if (focused)
			{
				kit::RoundedRect(dl, row, theme.S(16.f), p.panel);
				widget::Selection(ctx, row, theme.S(16.f), 1.f);
			}
			else if (i % 2 == 1)
				kit::RoundedRect(dl, row, theme.S(16.f), p.row);
			const float iconSize = rowH - 18.f;
			const Rect ir = ctx.R(92.f, y + 1.f, 92.f + iconSize, y + 1.f + iconSize);
			const ArtView icon = art.Get(e.titleId, ArtKind::Icon, static_cast<int>(theme.S(mt.tileW - mt.tileInset * 2) * mt.tileFocusScale),
										 static_cast<int>(theme.S(mt.tileH - mt.tileInset * 2) * mt.tileFocusScale), frame);
			if (icon.state == ArtState::Ready)
				kit::RoundedImage(dl, icon.texture, ir, theme.S(10.f));
			else
				widget::Placeholder(ctx, ir, theme.S(10.f), "", icon.state == ArtState::Loading, mt.fontTiny);
			const float cy = y + (rowH - 8.f) * 0.5f;
			auto cell = [&](float x, float w, Weight weight, float size, ImU32 colour, const char* text) {
				ImFont* f = ctx.F(weight, size);
				const float s = theme.S(size);
				kit::TextEllipsis(dl, f, s, ImVec2(theme.P(x, 0).x, theme.P(0, cy).y - kit::TextSize(f, s, "Ag").y * 0.5f), theme.S(w), colour, text);
			};
			cell(184.f, 610.f, Weight::SemiBold, mt.fontBody, p.text, e.name.c_str());
			cell(820.f, 310.f, Weight::Regular, mt.fontSmall, p.textSecondary, e.publisher.c_str());
			cell(1150.f, 130.f, Weight::Regular, mt.fontSmall, p.textSecondary, RegionShort(e.region));
			char text[48];
			if (e.hasUpdate)
				std::snprintf(text, sizeof(text), "v%u (update)", static_cast<unsigned>(e.updateVersion));
			else
				std::snprintf(text, sizeof(text), "v%u", static_cast<unsigned>(e.baseVersion));
			cell(1290.f, 130.f, Weight::Regular, mt.fontSmall, p.textSecondary, text);
			FormatPlayTime(e.minutesPlayed, text, sizeof(text));
			cell(1430.f, 200.f, Weight::Regular, mt.fontSmall, p.textSecondary, text);
			FormatDate(e.lastPlayed, text, sizeof(text));
			cell(1640.f, 190.f, Weight::Regular, mt.fontSmall, p.textSecondary, text);
		}
		dl->PopClipRect();
		// Scroll bar.
		if (n > visible)
		{
			const Rect track = ctx.R(1858.f, top, 1864.f, top + rowH * visible - 8.f);
			kit::RoundedRect(dl, track, track.W() * 0.5f, p.chip);
			const float frac = static_cast<float>(visible) / n;
			const float pos = l.scroll.value / std::max(1, n - visible);
			const float th = track.H() * frac;
			const float ty = track.y0 + (track.H() - th) * pos;
			kit::RoundedRect(dl, Rect(track.x0, ty, track.x1, ty + th), track.W() * 0.5f, p.accent);
		}
	}

	// ---------------------------------------------------------------- Settings

	void Launcher::Impl::SettingsInput(const NavFrame& in)
	{
		SettingsState& st = settingsScreen;
		SettingRow rows[kRowCapacity];
		const int count = MakeRows(*this, st.category, rows, kRowCapacity);
		if (zone != Zone::Actions)
		{
			// as in the console's System Settings: a category fills the screen, Left and Right turn to the next
			zone = Zone::Content;
			if (in.Repeat(kLeft) && st.category > 0)
				--st.category;
			else if (in.Repeat(kRight) && st.category + 1 < kCategoryCount)
				++st.category;
			else if ((in.Pressed(kDown) || in.Pressed(kCross)) && count > 0)
			{
				zone = Zone::Actions;
				st.row = 0;
			}
			else if (in.Pressed(kCircle))
				SetTab(Tab::Home, false); // Quit: the dock again
			if (zone == Zone::Content)
				st.scroll = 0;
			return;
		}
		st.row = std::clamp(st.row, 0, std::max(0, count - 1));
		if (in.Repeat(kUp) && st.row > 0)
			--st.row;
		else if (in.Repeat(kDown) && st.row + 1 < count)
			++st.row;
		else if (count > 0 && rows[st.row].OpensPage() && in.Pressed(kCross))
		{
			if (rows[st.row].controllers)
				controllers.Open();
			else if (rows[st.row].phonePad)
				phonePad.Open();
			else if (rows[st.row].packDownload)
				OpenSystemUpdates();
			else
				folders.Open(static_cast<FoldersUI::Page>(rows[st.row].folderPage));
		}
		else if (in.Pressed(kCircle) || (in.Pressed(kLeft) && !(count > 0 && rows[st.row].Editable())))
		{
			zone = Zone::Content;
			SaveChangedSettings(); // the category's changes saved
		}
		else if (count > 0 && rows[st.row].Editable() && (in.Repeat(kLeft) || in.Repeat(kRight) || in.Pressed(kCross)))
		{
			const int step = in.Repeat(kLeft) ? -1 : 1;
			const SettingId id = static_cast<SettingId>(rows[st.row].setting);
			const int choices = Info(id).choiceCount;
			if (choices > 30)
				// a slider of Cemu's (a volume, 0% to 100%): steps of 5, held to the ends
				settings.Set(id, std::clamp((settings.Get(id) / 5 + step) * 5, 0, choices - 1));
			else
				settings.Set(id, (settings.Get(id) + choices + step) % choices);
		}
	}

	void Launcher::Impl::ShowCategory(int category)
	{
		if (zone == Zone::Actions)
			SaveChangedSettings();
		zone = Zone::Content;
		settingsScreen.category = std::clamp(category, 0, kCategoryCount - 1);
		settingsScreen.scroll = settingsScreen.row = 0;
	}

	void Launcher::Impl::OpenPhonePad()
	{
		SetTab(Tab::Settings, true);
		settingsScreen.category = kControls;
		SettingRow rows[kRowCapacity];
		const int count = MakeRows(*this, kControls, rows, kRowCapacity);
		zone = Zone::Actions;
		for (int i = 0; i < count; ++i)
			if (rows[i].phonePad)
				settingsScreen.row = i;
		phonePad.Open();
		phoneFromHome = phonePad.Active();
	}

	// Settings as the console's System Settings: the category as a large tile, its settings beside it, all the
	// categories in a row below, and the way out in a dark corner. The console's description stands on the TV;
	// here it is under the settings.
	void Launcher::Impl::DrawWiiUSettings()
	{
		constexpr int kRows = 5;
		constexpr float kRowTop = 142.f, kRowPitch = 98.f, kX0 = 772.f, kX1 = 1762.f;
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		SettingsState& st = settingsScreen;
		const bool onCategory = zone != Zone::Actions && overlay == Overlay::None;

		char version[48];
		std::snprintf(version, sizeof(version), "%s", env.version ? env.version : "");
		const ImVec2 vs = kit::TextSize(ctx.F(Weight::SemiBold, 38.f), theme.S(38.f), version);
		kit::Text(dl, ctx.F(Weight::SemiBold, 38.f), theme.S(38.f), ImVec2(theme.P(1800.f, 0).x - vs.x, theme.P(0, 26.f).y), Fade(p.textSecondary, 0.65f), version);

		bool restartPending = false;
		int settingCount = 0;
		const SettingInfo* all = Settings(settingCount);
		for (int i = 0; i < settingCount; ++i)
			restartPending |= all[i].nextStart && settings.Get(all[i].id) != started.Get(all[i].id);
		if (restartPending)
			kit::TextEllipsis(dl, ctx.F(Weight::SemiBold, 26.f), theme.S(26.f), theme.P(124.f, 36.f), theme.S(1400.f), p.accentText, kCemuRestartMessage);

		const Rect panel = ctx.R(120.f, 104.f, 1800.f, 828.f);
		widget::Panel(ctx, panel, theme.S(24.f));

		// the category
		const Rect tile = ctx.R(168.f, 164.f, 712.f, 708.f);
		if (onCategory)
		{
			kit::Glow(dl, tile.Expand(theme.S(8.f)), theme.S(56.f), theme.S(18.f), Fade(p.selection, 0.6f));
			kit::GradientRect(dl, tile.Expand(theme.S(8.f)), theme.S(56.f), p.frameTop, p.frameBottom);
		}
		else
			kit::SoftShadow(dl, tile.Offset(0, theme.S(5.f)), theme.S(48.f), theme.S(18.f), Fade(p.glassShadow, 1.2f), true);
		kit::GradientRect(dl, tile, theme.S(48.f), p.tileTop, p.tileBottom);
		kit::RoundedRectOutline(dl, tile.Expand(-theme.S(7.f)), theme.S(41.f), Fade(p.glassLine, 0.8f), theme.S(6.f));
		DrawIcon(dl, kCategoryIcons[st.category], theme.P(440.f, 386.f), theme.S(200.f), p.text, p.tileTop);
		kit::TextCentred(dl, ctx.F(Weight::SemiBold, 48.f), theme.S(48.f), theme.P(440.f, 604.f), p.text, kCategoryNames[st.category]);

		// its settings
		SettingRow rows[kRowCapacity];
		const int count = MakeRows(*this, st.category, rows, kRowCapacity);
		if (zone == Zone::Actions)
		{
			if (st.row < st.scroll)
				st.scroll = st.row;
			if (st.row >= st.scroll + kRows)
				st.scroll = st.row - kRows + 1;
		}
		st.scroll = std::clamp(st.scroll, 0, std::max(0, count - kRows));
		if (count > kRows && !phonePad.Active())
		{
			const float h = kRows * kRowPitch - 10.f;
			ctx.PointMore(ctx.R(kX0, kRowTop, kX1, kRowTop + h), st.scroll > 0, st.scroll + kRows < count);
			const float y0 = kRowTop + h * st.scroll / count, y1 = kRowTop + h * (st.scroll + kRows) / count;
			kit::RoundedRect(dl, ctx.R(1777.f, kRowTop, 1783.f, kRowTop + h), theme.S(3.f), p.hairline);
			kit::RoundedRect(dl, ctx.R(1775.f, y0, 1785.f, y1), theme.S(5.f), p.accent);
		}
		const char* help = nullptr;
		bool helpRestart = false;
		if (phonePad.Active()) // its row, opened over the others and their description
		{
			constexpr float y1 = 808.f;
			const Rect r = ctx.R(kX0, kRowTop, kX1, y1);
			widget::Selection(ctx, r, theme.S(18.f), 1.f);
			const float mid = theme.P(0, kRowTop + (kRowPitch - 10.f) * 0.5f).y;
			const char* state = phonePad.State();
			ImFont* lf = ctx.F(Weight::SemiBold, 38.f);
			ImFont* vf = ctx.F(Weight::Regular, 28.f);
			const float lh = kit::TextSize(lf, theme.S(38.f), "A").y;
			const ImVec2 ts = kit::TextSize(vf, theme.S(28.f), state);
			kit::Text(dl, lf, theme.S(38.f), ImVec2(r.x0 + theme.S(28.f), mid - lh * 0.5f), p.text, kPhonePadLabel);
			kit::Text(dl, vf, theme.S(28.f), ImVec2(r.x1 - theme.S(28.f) - ts.x, mid - ts.y * 0.5f), p.textSecondary, state);
			phonePad.Draw(ctx, theme, kX0, kRowTop + kRowPitch, kX1, y1);
		}
		for (int i = phonePad.Active() ? count : st.scroll; i < std::min(count, st.scroll + kRows); ++i)
		{
			const SettingRow& row = rows[i];
			const float y = kRowTop + (i - st.scroll) * kRowPitch;
			const Rect r = ctx.R(kX0, y, kX1, y + kRowPitch - 10.f);
			const float mid = r.Centre().y;
			const bool focused = zone == Zone::Actions && overlay == Overlay::None && st.row == i;
			const auto aim = [this, i] {
				zone = Zone::Actions;
				settingsScreen.row = i;
			};
			ctx.Point(r, aim);
			if (focused)
			{
				widget::Selection(ctx, r, theme.S(18.f), 1.f);
				help = row.help;
				helpRestart = row.Editable() && Info(static_cast<SettingId>(row.setting)).nextStart;
			}
			else if (i + 1 < std::min(count, st.scroll + kRows) && !(zone == Zone::Actions && st.row == i + 1))
				kit::RoundedRect(dl, ctx.R(kX0 + 24.f, y + kRowPitch - 6.f, kX1 - 24.f, y + kRowPitch - 4.f), 0.f, p.hairline);
			const bool marks = row.Editable() || row.OpensPage();
			// the value first: what it leaves is the label's
			ImFont* vf = ctx.F(row.Editable() ? Weight::SemiBold : Weight::Regular, 28.f);
			const float valueSize = theme.S(28.f), right = r.x1 - theme.S(marks ? 62.f : 26.f);
			const ImVec2 ts = kit::TextSize(vf, valueSize, row.value);
			const float vw = std::min(ts.x, theme.S(row.Editable() ? 440.f : 560.f)), vx = right - vw;
			kit::TextEllipsis(dl, vf, valueSize, ImVec2(vx, mid - ts.y * 0.5f), vw + 1.f, row.Editable() ? p.accentText : p.textSecondary, row.value);
			float left = vx;
			if (row.Editable())
			{
				const SettingId id = static_cast<SettingId>(row.setting);
				DrawIcon(dl, Icon::ChevronLeft, ImVec2(vx - theme.S(24.f), mid), theme.S(18.f), focused ? p.accent : p.disabled);
				ctx.Point(Rect(vx - theme.S(48.f), r.y0, vx, r.y1), aim, kLeft);
				left -= theme.S(40.f);
				if (Info(id).nextStart && settings.Get(id) != started.Get(id))
				{
					DrawIcon(dl, Icon::Refresh, ImVec2(left - theme.S(16.f), mid), theme.S(20.f), p.accentText, p.panel);
					left -= theme.S(36.f);
				}
			}
			if (marks)
				DrawIcon(dl, Icon::ChevronRight, ImVec2(r.x1 - theme.S(34.f), mid), theme.S(18.f), focused ? p.accent : p.disabled);
			float lx = r.x0 + theme.S(28.f);
			if (row.group)
				lx += widget::Chip(ctx, ImVec2(lx, mid - theme.S(20.f)), theme.S(40.f), row.group, false, Icon::Display, false) + theme.S(14.f);
			// a label too long for one line's size is written smaller, then cut
			const float room = left - lx - theme.S(16.f);
			float size = 38.f;
			const float wide = kit::TextSize(ctx.F(Weight::SemiBold, 38.f), theme.S(38.f), row.label).x;
			if (wide > room)
				size = std::max(26.f, 38.f * room / wide - 0.5f);
			ImFont* lf = ctx.F(Weight::SemiBold, size);
			const float lh = kit::TextSize(lf, theme.S(size), "A").y;
			kit::TextEllipsis(dl, lf, theme.S(size), ImVec2(lx, mid - lh * 0.5f), room, p.text, row.label);
		}

		// what the setting does; on the category, when its changes are saved
		if (!phonePad.Active())
		{
			if (!help)
				help = "Saved when you leave the category.";
			const Rect box = ctx.R(kX0, 642.f, kX1, 808.f);
			kit::RoundedRect(dl, box, theme.S(18.f), Fade(p.panel, 0.7f));
			kit::TextWrapped(dl, ctx.F(Weight::Regular, 26.f), theme.S(26.f), theme.P(kX0 + 28.f, 656.f), theme.S(kX1 - kX0 - 56.f), p.textSecondary, help);
		}
		if (helpRestart)
		{
			DrawIcon(dl, Icon::Refresh, theme.P(kX0 + 40.f, 784.f), theme.S(18.f), p.accentText, p.panel);
			kit::Text(dl, ctx.F(Weight::SemiBold, 22.f), theme.S(22.f), theme.P(kX0 + 62.f, 769.f), p.accentText, kCemuRestartTooltip);
		}

		// the categories
		constexpr float kPitch = 150.f, kFirst = 1060.f - kPitch * (kCategoryCount - 1) * 0.5f;
		for (int i = 0; i < kCategoryCount; ++i)
		{
			const bool here = i == st.category;
			const ImVec2 o = theme.P(kFirst + kPitch * i, here ? 910.f : 940.f);
			if (!phonePad.Active())
				ctx.Point(Rect(o.x - theme.S(kPitch * 0.5f), o.y - theme.S(50.f), o.x + theme.S(kPitch * 0.5f), o.y + theme.S(50.f)), [this, i] { ShowCategory(i); }, 0);
			DrawIcon(dl, kCategoryIcons[i], o, theme.S(here ? 74.f : 62.f), here ? p.text : p.mark, p.background);
			if (here)
				kit::GradientRect(dl, Rect(o.x - theme.S(30.f), o.y + theme.S(52.f), o.x + theme.S(30.f), o.y + theme.S(59.f)), theme.S(3.f), p.frameTop, p.frameBottom);
		}
		if (st.category > 0 && !phonePad.Active())
			ctx.Point(ctx.R(10.f, 360.f, 122.f, 572.f), [this] { ShowCategory(settingsScreen.category - 1); }, 0);
		if (st.category + 1 < kCategoryCount && !phonePad.Active())
			ctx.Point(ctx.R(1798.f, 360.f, 1910.f, 572.f), [this] { ShowCategory(settingsScreen.category + 1); }, 0);
		widget::PageArrow(ctx, false, 66.f, 466.f, 0.62f, st.category > 0);
		widget::PageArrow(ctx, true, 1854.f, 466.f, 0.62f, st.category + 1 < kCategoryCount);
	}

	// ---------------------------------------------------------------- About

	void Launcher::Impl::AboutInput(const NavFrame& in)
	{
		if (in.Pressed(kCircle))
			SetTab(Tab::Home, false);
	}

	void Launcher::Impl::DrawAbout(float dt)
	{
		(void)dt;
		const Metrics& mt = theme.m;
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		const Rect panel = ctx.R(44.f, 150.f, 1876.f, 1000.f);
		widget::Panel(ctx, panel, theme.S(28.f));
		DrawWiiUClock(1836.f, 197.f);
		// The owner's image, whole.
		float y = 182.f;
		if (logo.large.Valid())
		{
			const float w = logo.large.width / theme.Scale(), h = logo.large.height / theme.Scale();
			const Rect r = ctx.R(960.f - w * 0.5f, y, 960.f + w * 0.5f, y + h);
			kit::SoftShadow(dl, r.Offset(0, theme.S(8)), theme.S(26.f), theme.S(26.f), p.shadow, true);
			kit::RoundedImage(dl, logo.large, r, theme.S(26.f), IM_COL32_WHITE, false);
			y += h + 30.f;
		}
		else
		{
			kit::TextCentred(dl, ctx.F(Weight::Bold, 44.f), theme.S(44.f), theme.P(960.f, y + 60.f), p.text, "Cemu-PS5");
			y += 140.f;
		}
		char line[256];
		std::snprintf(line, sizeof(line), "Cemu-PS5 %s by Press5elect", env.version);
		kit::TextCentred(dl, ctx.F(Weight::Bold, mt.fontLarge), theme.S(mt.fontLarge), theme.P(960.f, y + 18.f), p.text, line);
		std::snprintf(line, sizeof(line), "%s  \xE2\x80\xA2  build %s%s%s", env.titleId, env.buildIdentity, env.platformNote[0] ? "  \xE2\x80\xA2  " : "",
					  env.platformNote);
		kit::TextCentred(dl, ctx.F(Weight::Regular, mt.fontSmall), theme.S(mt.fontSmall), theme.P(960.f, y + 58.f), p.textSecondary, line);
		y += 100.f;
		const char* const lines[] = {
			"A native PlayStation 5 port of Cemu, the Wii U emulator.",
			"Cemu-PS5: GPL-3.0-or-later, with the attribution term of section 7(b): keep \"Cemu-PS5 by Press5elect\".",
			"Cemu: MPL-2.0, Cemu project contributors.   Dear ImGui: MIT, Omar Cornut.",
			"M PLUS 1 and Lato (fallback): SIL OFL 1.1, The M+ FONTS Project Authors, tyPoland.",
			"RADV (Mesa): MIT.   The full notices are in LEGAL.txt, NOTICE.txt and licenses/ in the title folder.",
			"Not affiliated with or endorsed by Nintendo or Sony. Wii U is a trademark of Nintendo.",
			"Play only games you own, dumped from your own console.",
		};
		for (const char* text : lines)
		{
			kit::TextCentred(dl, ctx.F(Weight::Regular, mt.fontSmall), theme.S(mt.fontSmall), theme.P(960.f, y), p.text, text);
			y += 40.f;
		}
	}

	// ---------------------------------------------------------------- Game Information

	void Launcher::Impl::DrawSaves(float dt)
	{
		const Metrics& mt = theme.m;
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		LibraryState& l = library;
		const int n = static_cast<int>(system.saves.size());
		l.saveSelected = std::clamp(l.saveSelected, 0, std::max(0, n - 1));
		struct Column
		{
			const char* title;
			float x;
		};
		const Column cols[] = {{"Name", 184.f}, {"Title ID", 820.f}, {"Accounts", 1110.f}, {"Size", 1430.f}, {"Last changed", 1640.f}};
		for (const Column& c : cols)
			kit::Text(dl, ctx.F(Weight::SemiBold, mt.fontTiny), theme.S(mt.fontTiny), theme.P(c.x, 236.f), p.textSecondary, c.title);
		dl->AddLine(theme.P(84.f, 266.f), theme.P(1836.f, 266.f), p.hairline, std::max(1.f, theme.S(1.5f)));
		if (n == 0)
		{
			kit::Text(dl, ctx.F(Weight::Regular, mt.fontBody), theme.S(mt.fontBody), theme.P(184.f, 300.f), p.textSecondary,
					  "No saves in mlc01 yet. A game makes its save the first time it saves.");
			return;
		}
		const float rowH = 76.f;
		const int visible = 9;
		const int maxFirst = std::max(0, n - visible);
		float target = l.saveScroll.value;
		if (l.saveSelected < target + 1)
			target = static_cast<float>(std::max(0, l.saveSelected - 1));
		if (l.saveSelected > target + visible - 2)
			target = static_cast<float>(std::min(maxFirst, l.saveSelected - visible + 2));
		target = std::clamp(target, 0.f, static_cast<float>(maxFirst));
		l.saveScroll.Step(target, dt, settings.motion == Motion::Reduced ? 0.f : 0.06f);
		const float top = 280.f;
		dl->PushClipRect(theme.P(44.f, top - 6.f), theme.P(1876.f, top + rowH * visible - 2.f), true);
		const int first = std::max(0, static_cast<int>(std::floor(l.saveScroll.value)));
		ctx.PointMore(ctx.R(70.f, top, 1850.f, top + rowH * visible - 8.f), target > 0.f, target < static_cast<float>(maxFirst));
		for (int i = first; i < std::min(n, first + visible + 1); ++i)
		{
			const SaveEntry& e = system.saves[static_cast<size_t>(i)];
			const float y = top + (i - l.saveScroll.value) * rowH;
			const Rect row = ctx.R(70.f, y, 1850.f, y + rowH - 8.f);
			const bool focused = i == l.saveSelected && zone == Zone::Content && overlay == Overlay::None;
			if (row.Centre().y > theme.P(0, top).y && row.Centre().y < theme.P(0, top + rowH * visible).y)
				ctx.Point(row, &l.saveSelected, i);
			if (focused)
			{
				kit::RoundedRect(dl, row, theme.S(16.f), p.panel);
				widget::Selection(ctx, row, theme.S(16.f), 1.f);
			}
			else if (i % 2 == 1)
				kit::RoundedRect(dl, row, theme.S(16.f), p.row);
			const float iconSize = rowH - 18.f;
			const Rect ir = ctx.R(92.f, y + 1.f, 92.f + iconSize, y + 1.f + iconSize);
			const ArtView icon = art.Get(e.titleId, ArtKind::Icon, static_cast<int>(theme.S(mt.tileW - mt.tileInset * 2) * mt.tileFocusScale),
										 static_cast<int>(theme.S(mt.tileH - mt.tileInset * 2) * mt.tileFocusScale), frame);
			if (icon.state == ArtState::Ready)
				kit::RoundedImage(dl, icon.texture, ir, theme.S(10.f));
			else
				widget::Placeholder(ctx, ir, theme.S(10.f), "", icon.state == ArtState::Loading, mt.fontTiny);
			const float cy = y + (rowH - 8.f) * 0.5f;
			auto cell = [&](float x, float w, Weight weight, float size, ImU32 colour, const char* text) {
				ImFont* f = ctx.F(weight, size);
				const float s = theme.S(size);
				kit::TextEllipsis(dl, f, s, ImVec2(theme.P(x, 0).x, theme.P(0, cy).y - kit::TextSize(f, s, "Ag").y * 0.5f), theme.S(w), colour, text);
			};
			cell(184.f, 610.f, Weight::SemiBold, mt.fontBody, p.text, e.name.empty() ? "Unknown title" : e.name.c_str());
			char text[96];
			std::snprintf(text, sizeof(text), "%016llX%s", static_cast<unsigned long long>(e.titleId), e.inLibrary ? "" : "  (not in the game list)");
			cell(820.f, 280.f, Weight::Regular, mt.fontSmall, e.inLibrary ? p.textSecondary : p.disabled, text);
			// The accounts by Mii name, as Cemu's account list names them
			text[0] = '\0';
			size_t used = 0;
			for (size_t a = 0; a < e.accounts.size() && used + 1 < sizeof(text); ++a)
			{
				const char* name = e.accounts[a] == 0 ? "common" : nullptr;
				for (const AccountEntry& account : system.accounts)
					if (!name && account.persistentId == e.accounts[a])
						name = account.miiName.c_str();
				char id[16];
				if (!name)
				{
					std::snprintf(id, sizeof(id), "%08x", e.accounts[a]);
					name = id;
				}
				const int wrote = std::snprintf(text + used, sizeof(text) - used, "%s%s", a ? ", " : "", name);
				if (wrote < 0 || used + static_cast<size_t>(wrote) >= sizeof(text))
					break;
				used += static_cast<size_t>(wrote);
			}
			cell(1110.f, 300.f, Weight::Regular, mt.fontSmall, p.textSecondary, e.accounts.empty() ? "None" : text);
			FormatBytes(e.bytes, text, sizeof(text));
			cell(1430.f, 200.f, Weight::Regular, mt.fontSmall, p.textSecondary, text);
			FormatDate(e.changed, text, sizeof(text));
			cell(1640.f, 190.f, Weight::Regular, mt.fontSmall, p.textSecondary, text);
		}
		dl->PopClipRect();
		if (n > visible)
		{
			const Rect track = ctx.R(1858.f, top, 1864.f, top + rowH * visible - 8.f);
			kit::RoundedRect(dl, track, track.W() * 0.5f, p.chip);
			const float frac = static_cast<float>(visible) / n;
			const float pos = l.saveScroll.value / std::max(1, n - visible);
			const float th = track.H() * frac;
			const float ty = track.y0 + (track.H() - th) * pos;
			kit::RoundedRect(dl, Rect(track.x0, ty, track.x1, ty + th), track.W() * 0.5f, p.accent);
		}
	}

	void Launcher::Impl::DrawGameInfo()
	{
		const LibraryEntry* e = Selected();
		if (!e)
			return;
		const Metrics& mt = theme.m;
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		const float x0 = 340.f, y0 = 150.f, w = 1240.f, h = 780.f;
		const Rect panel = ctx.R(x0, y0, x0 + w, y0 + h);
		widget::Panel(ctx, panel, theme.S(30.f), false, 1.4f);
		widget::CloseBar(ctx, 960.f, y0 + h, Glyph::Circle, "Close");
		const Rect ir = ctx.R(x0 + 40.f, y0 + 40.f, x0 + 280.f, y0 + 290.f);
		const ArtView icon = art.Get(e->titleId, ArtKind::Icon, static_cast<int>(theme.S(mt.tileW - mt.tileInset * 2) * mt.tileFocusScale),
									 static_cast<int>(theme.S(mt.tileH - mt.tileInset * 2) * mt.tileFocusScale), frame);
		kit::SoftShadow(dl, ir.Offset(0, theme.S(6)), theme.S(18), theme.S(20), p.shadow, true);
		if (icon.state == ArtState::Ready)
			kit::RoundedImage(dl, icon.texture, ir, theme.S(18));
		else
			widget::Placeholder(ctx, ir, theme.S(18), e->name.c_str(), icon.state == ArtState::Loading, mt.fontBody);
		kit::Text(dl, ctx.F(Weight::Regular, mt.fontSmall), theme.S(mt.fontSmall), theme.P(x0 + 320.f, y0 + 44.f), p.textSecondary, "Game Information");
		kit::TextEllipsis(dl, ctx.F(Weight::Bold, mt.fontTitle), theme.S(mt.fontTitle), theme.P(x0 + 320.f, y0 + 76.f), theme.S(w - 370.f), p.text,
						  e->name.c_str());

		char value[256];
		struct Field
		{
			const char* label;
		};
		float y = y0 + 150.f;
		auto field = [&](const char* label, const char* text) {
			kit::Text(dl, ctx.F(Weight::Regular, mt.fontSmall), theme.S(mt.fontSmall), theme.P(x0 + 320.f, y), p.textSecondary, label);
			kit::TextEllipsis(dl, ctx.F(Weight::SemiBold, mt.fontSmall), theme.S(mt.fontSmall), theme.P(x0 + 580.f, y), theme.S(w - 620.f), p.text, text);
			y += 40.f;
		};
		std::snprintf(value, sizeof(value), "%016llX", static_cast<unsigned long long>(e->titleId));
		field("Title ID", value);
		field("Publisher", e->publisher.empty() ? "Unknown" : e->publisher.c_str());
		std::snprintf(value, sizeof(value), "%s%s%s", e->productCode.empty() ? "-" : e->productCode.c_str(), e->companyCode.empty() ? "" : "  /  company ",
					  e->companyCode.c_str());
		field("Product code", value);
		field("Region", RegionShort(e->region));
		std::snprintf(value, sizeof(value), "base v%u%s", static_cast<unsigned>(e->baseVersion), e->hasUpdate ? "" : ", no update installed");
		if (e->hasUpdate)
			std::snprintf(value + std::strlen(value), sizeof(value) - std::strlen(value), ", update v%u", static_cast<unsigned>(e->updateVersion));
		field("Versions", value);
		if (e->hasSave)
		{
			char when[32];
			FormatBytes(e->saveBytes, value, sizeof(value));
			FormatDate(e->saveChanged, when, sizeof(when));
			std::snprintf(value + std::strlen(value), sizeof(value) - std::strlen(value), ", last changed %s", when);
		}
		field("Save data", e->hasSave ? value : "None yet");
		FormatPlayTime(e->minutesPlayed, value, sizeof(value));
		field("Play time", value);
		FormatDate(e->lastPlayed, value, sizeof(value));
		field("Last played", value);
		y += 16.f;
		// What starting the game mounts: each part, its format and file, and where the game sees it
		kit::Text(dl, ctx.F(Weight::SemiBold, mt.fontSmall), theme.S(mt.fontSmall), theme.P(x0 + 40.f, y), p.text, "Contents");
		y += 40.f;
		ImFont* tiny = ctx.F(Weight::Regular, mt.fontTiny);
		ImFont* tinyBold = ctx.F(Weight::SemiBold, mt.fontTiny);
		const float ts = theme.S(mt.fontTiny);
		int dlcSeen = 0;
		for (size_t i = 0; i < e->parts.size() && i < 4; ++i)
		{
			const TitlePart& part = e->parts[i];
			// CafeSystem mounts the first DLC only (its "todo - support for multi-title AOC")
			const bool dlcMounted = part.kind != PartKind::Dlc || dlcSeen++ == 0;
			kit::Text(dl, tinyBold, ts, theme.P(x0 + 40.f, y), p.text, PartName(part.kind));
			std::snprintf(value, sizeof(value), "v%u  %s", static_cast<unsigned>(part.version), FormatName(part.format));
			kit::Text(dl, tiny, ts, theme.P(x0 + 160.f, y), p.textSecondary, value);
			kit::TextEllipsis(dl, tiny, ts, theme.P(x0 + 360.f, y), theme.S(560.f), p.textSecondary, part.path.c_str());
			if (part.kind == PartKind::Dlc && !dlcMounted)
				std::snprintf(value, sizeof(value), "not mounted (Cemu mounts the first DLC only)");
			else if (part.kind == PartKind::Dlc)
				std::snprintf(value, sizeof(value), "at /vol/aoc%016llx", static_cast<unsigned long long>(part.titleId));
			else
				std::snprintf(value, sizeof(value), "at /vol/content and code%s", part.kind == PartKind::Update ? " (over the base)" : "");
			kit::TextEllipsis(dl, tiny, ts, theme.P(x0 + 940.f, y), theme.S(w - 980.f), p.textSecondary, value);
			y += 32.f;
		}
		for (size_t i = 0; e->parts.empty() && i < e->sources.size() && i < 4; ++i)
		{
			kit::TextEllipsis(dl, tiny, ts, theme.P(x0 + 40.f, y), theme.S(w - 80.f), p.textSecondary, e->sources[i].c_str());
			y += 32.f;
		}
	}
}
