// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
// The layout follows Crux2's quick menu (ps5/frontend/bigpicture/bp_quick.cpp; keep the attribution
// "Crux2 by Press5elect"), which follows OGBox's (keep the attribution "OGBox by Press5elect").
//
// Cemu-PS5 - the In-Game Menu. See InGameMenu.h.

#include "ui/InGameMenu.h"
#include "ui/Pointer.h"
#include "ui/ButtonText.h"
#include "ui/Widgets.h"
#include "ui/WiiUInGame.h"

#include "ui/GameSettings.h"

#include "ui/DrawKit.h"
#include "ui/Theme.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <utility>
#include <cstring>

namespace ps5::ui
{
	namespace
	{
		// The tiles, always there, in this order.
		const char* const kTileIds[InGameMenu::kTiles] = {"resume", "states", "screen", "phone", "packs", "quit"};

		template <size_t N>
		void Copy(char (&to)[N], const char* from)
		{
			std::snprintf(to, N, "%s", from ? from : "");
		}

		const char* LabelOf(const char* id)
		{
			const SettingInfo* info = InGameMenuEntry(id);
			return info ? info->label : id;
		}

		const char* DescriptionOf(const char* id)
		{
			const SettingInfo* info = InGameMenuEntry(id);
			return info ? info->description : "";
		}

		MenuPage PageOf(const std::string& id)
		{
			if (id == "packs")
				return MenuPage::GraphicPacks;
			if (id == "states")
				return MenuPage::SaveStates;
			if (id == "profile")
				return MenuPage::GameSettings;
			if (id == "layout")
				return MenuPage::ScreenLayout;
			if (id == "phone")
				return MenuPage::Phone;
			if (id == "overlay")
				return MenuPage::Overlay;
			if (id == "audio")
				return MenuPage::Audio;
			if (id == "controls")
				return MenuPage::Controls;
			if (id == "nfc")
				return MenuPage::NfcTags;
			return MenuPage::None;
		}

		bool Focusable(const MenuRow& row)
		{
			return row.kind != MenuRow::Kind::Heading;
		}
	}

	void InGameMenu::SetTitle(const char* name)
	{
		Copy(m_view.title, name);
	}

	void InGameMenu::ShowMessage(const char* text)
	{
		Copy(m_view.message, text);
		m_view.messageTime = text && text[0] ? 4.f : 0.f;
	}

	void InGameMenu::SetSaving(bool saving, bool leaves)
	{
		const bool ended = m_saving && !saving;
		m_saving = saving;
		if (saving)
			ShowMessage(leaves ? "The game is saving. It closes as soon as the save is complete." : "The game is saving. It pauses as soon as the save is complete.");
		if (!m_view.open || (!saving && !ended))
			return;
		if (ended)
			ShowMessage("");
		if (m_view.zone != 2)
			Refresh();
	}

	void InGameMenu::SetOnline(bool online)
	{
		if (std::exchange(m_online, online) != online && m_view.open && m_view.zone != 2)
			Refresh();
	}

	void InGameMenu::Opened()
	{
		View& v = m_view;
		v.open = true;
		v.zone = 0;
		v.tile = 0;
		v.focus = 0;
		v.hold = 0.f;
		v.page = MenuPage::None;
		v.tilesOnly = kit::WiiUButtons();
		m_held = 0.f;
		m_layout = quicklayout::Parse(m_services ? m_services->Layout() : std::string());
		Refresh();
	}

	void InGameMenu::OpenNow()
	{
		if (m_view.open)
			return;
		Opened();
	}

	void InGameMenu::Refresh()
	{
		View& v = m_view;
		// the header: paused for how long this time
		{
			std::string paused = m_saving ? "SAVING" : m_online ? "ONLINE, THE GAME GOES ON" : "PAUSED";
			if (m_services)
			{
				const long minutes = static_cast<long>(m_services->PlayedSeconds() / 60.0);
				char played[64];
				if (minutes < 1)
					std::snprintf(played, sizeof(played), "  \xc2\xb7  LESS THAN A MINUTE THIS TIME");
				else if (minutes < 60)
					std::snprintf(played, sizeof(played), "  \xc2\xb7  %ld MIN THIS TIME", minutes);
				else
					std::snprintf(played, sizeof(played), "  \xc2\xb7  %ld H %ld MIN THIS TIME", minutes / 60, minutes % 60);
				paused += played;
			}
			if (v.zone == 3)
				paused = "CHOOSING WHAT MORE SHOWS";
			Copy(v.paused, paused.c_str());
		}
		for (int i = 0; i < kTiles; ++i)
		{
			const char* id = kTileIds[i];
			Copy(v.tiles[i].label, LabelOf(id));
			std::string detail = m_services ? m_services->Detail(id) : std::string();
			if (std::strcmp(id, "screen") == 0)
				detail = v.gamepadScreen ? "GamePad's screen" : "TV's screen";
			Copy(v.tiles[i].detail, detail.c_str());
		}
		m_scratch.clear();
		if (m_services)
			m_services->Facts(m_scratch);
		v.facts = std::min<int>(kFactsMax, static_cast<int>(m_scratch.size()));
		for (int i = 0; i < v.facts; ++i)
			v.fact[i] = m_scratch[static_cast<size_t>(i)];
		// More: the layout's entries, or every entry while it is chosen
		const bool restart = m_services && m_services->RestartPending();
		if (v.zone == 3)
		{
			v.more = std::min<int>(kMoreMax, static_cast<int>(m_edit.rows.size()));
			for (int i = 0; i < v.more; ++i)
			{
				const auto& row = m_edit.rows[static_cast<size_t>(i)];
				Copy(v.entry[i].id, row.id.c_str());
				Copy(v.entry[i].label, LabelOf(row.id.c_str()));
				v.entry[i].detail[0] = 0;
				v.entry[i].shown = row.shown;
				v.entry[i].accent = false;
			}
		}
		else
		{
			v.more = std::min<int>(kMoreMax, static_cast<int>(m_layout.size()));
			for (int i = 0; i < v.more; ++i)
			{
				const std::string& id = m_layout[static_cast<size_t>(i)];
				Copy(v.entry[i].id, id.c_str());
				Copy(v.entry[i].label, LabelOf(id.c_str()));
				Copy(v.entry[i].detail, m_services ? m_services->Detail(id.c_str()).c_str() : "");
				v.entry[i].shown = true;
				v.entry[i].accent = id == "restart" && restart;
			}
		}
		v.moreFocus = std::clamp(v.moreFocus, 0, std::max(0, v.more - 1));
		if (v.zone == 1 && v.more == 0)
			v.zone = 0;
		// the description of what is in focus
		std::string help;
		if (v.zone == 0)
		{
			const char* id = kTileIds[std::clamp(v.tile, 0, kTiles - 1)];
			help = DescriptionOf(id);
			if (std::strcmp(id, "screen") == 0 && v.gamepadScreen)
				help = "Switches the TV back to the TV's screen.";
			if (m_online && std::strcmp(id, "resume") == 0)
				help = "Returns to the game. Online, the game goes on while this menu is open.";
			if (v.tilesOnly && restart)
				help += " A change waits for Restart Game, in More.";
		}
		else if ((v.zone == 1 || v.zone == 3) && v.more > 0)
		{
			help = DescriptionOf(v.entry[v.moreFocus].id);
			if (v.tilesOnly && v.zone == 3)
				help = std::string(UI_CROSS " shows it in More or takes it out; left and right move it up and down. ") + help;
			if (v.zone == 1 && v.entry[v.moreFocus].accent)
				help += " A change waits for it.";
		}
		else if (v.zone == 3)
			help = "";
		Copy(v.help, help.c_str());
		v.focus = v.tile;
	}

	void InGameMenu::RefreshPage()
	{
		View& v = m_view;
		if (v.page == MenuPage::SaveStates)
			return RefreshStates();
		m_scratch.clear();
		if (m_services)
			m_services->Rows(v.page, m_scratch);
		v.rows = std::min<int>(kRowsMax, static_cast<int>(m_scratch.size()));
		for (int i = 0; i < v.rows; ++i)
			v.row[i] = m_scratch[static_cast<size_t>(i)];
		// the focus on a row that can be focused, as near as it can be to where it was
		v.rowFocus = std::clamp(v.rowFocus, 0, std::max(0, v.rows - 1));
		if (v.rows > 0 && !Focusable(v.row[v.rowFocus]))
		{
			int down = v.rowFocus;
			while (down < v.rows && !Focusable(v.row[down]))
				++down;
			if (down < v.rows)
				v.rowFocus = down;
			else
			{
				int up = v.rowFocus;
				while (up >= 0 && !Focusable(v.row[up]))
					--up;
				v.rowFocus = std::max(0, up);
			}
		}
		const std::string help = m_services && v.rows > 0 ? m_services->Help(v.page, v.rowFocus) : std::string();
		Copy(v.help, help.c_str());
		v.anyOwn = m_services && m_services->AnyOwn(v.page);
		m_looked = 0.f;
		const std::string code = m_services ? m_services->Code(v.page) : std::string();
		if (code != v.codeText)
		{
			Copy(v.codeText, code.c_str());
			v.code = QrCode::Of(code);
		}
		Copy(v.putBack, (m_services && v.rows > 0 && v.row[v.rowFocus].own ? m_services->PutBackLabel(v.page, v.rowFocus) : std::string()).c_str());
	}

	void InGameMenu::RefreshStates()
	{
		View& v = m_view;
		v.rows = 0;
		v.anyOwn = false;
		v.putBack[0] = 0;
		if (!m_services)
			return;
		const std::vector<StateSlot>& slots = m_services->States();
		for (int i = 0; i < kStateSlots; ++i)
			v.state[i] = i < static_cast<int>(slots.size()) ? slots[static_cast<size_t>(i)] : StateSlot{};
		Copy(v.stateSpace, m_services->StatesSpace().c_str());
		const StateSlot& slot = v.state[v.stateFocus];
		const char* help = "";
		if (m_services->StatesReading())
			help = "Reading the save states\xE2\x80\xA6";
		else if (v.stateBusy)
			help = v.stateAction == StateAction::Load ? "Loading\xE2\x80\xA6" : v.stateAction == StateAction::Save ? "Saving\xE2\x80\xA6 Do not turn off the console." : "Deleting\xE2\x80\xA6";
		else if (v.stateAsked)
			help = v.stateAction == StateAction::Load && slot.restarts ? "It was made with other Community Patches: the game restarts with them. What you have done since then is lost. Press " UI_SQUARE " again to load it."
				   : v.stateAction == StateAction::Load	? "What you have done in the game since then is lost. Press " UI_SQUARE " again to load it."
				   : v.stateAction == StateAction::Save ? "This slot has a save state. Press " UI_CROSS " again to replace it."
														: "Press " UI_TRIANGLE " again to delete this save state.";
		else if (slot.used && !slot.usable)
			help = "Another version of Cemu PS5 made this save state. It cannot be loaded.";
		else
			help = "A save state holds the game as it is right now. It fits this version of Cemu PS5 only, so save in the game too.";
		Copy(v.help, help);
	}

	int MoveStateFocus(const NavFrame& in, int focus)
	{
		constexpr int kColumns = 3;
		if (in.Repeat(kLeft) && focus % kColumns > 0)
			return focus - 1;
		if (in.Repeat(kRight) && focus % kColumns < kColumns - 1)
			return focus + 1;
		if (in.Repeat(kUp) && focus >= kColumns)
			return focus - kColumns;
		if (in.Repeat(kDown) && focus + kColumns < kStateSlots)
			return focus + kColumns;
		return focus;
	}

	void InGameMenu::StatesInput(const NavFrame& in)
	{
		View& v = m_view;
		if (v.stateBusy)
			return;
		if (in.Pressed(kCircle))
		{
			v.stateAsked = false;
			ClosePage();
			return;
		}
		if (m_services->StatesReading())
			return RefreshStates();
		const int from = v.stateFocus;
		v.stateFocus = MoveStateFocus(in, from);
		const StateSlot& slot = v.state[v.stateFocus];
		const auto want = [&](StateAction action, bool ask) {
			if (ask && !(v.stateAsked && v.stateAction == action))
			{
				v.stateAsked = true;
				v.stateAction = action;
				return;
			}
			v.stateAsked = false;
			v.stateAction = action;
			v.stateBusy = true;
			ShowMessage("");
			m_services->StartState(action, v.stateFocus);
		};
		if (v.stateFocus != from)
			v.stateAsked = false;
		else if (in.Pressed(kCross))
			want(StateAction::Save, slot.used);
		else if (in.Pressed(kSquare) && slot.used && slot.usable)
			want(StateAction::Load, true);
		else if (in.Pressed(kTriangle) && slot.used)
			want(StateAction::Delete, true);
		else if (in.pressed)
			v.stateAsked = false;
		RefreshStates();
	}

	void InGameMenu::OpenPage(MenuPage page, const char* title)
	{
		View& v = m_view;
		v.page = page;
		v.zone = 2;
		v.rowFocus = 0;
		v.rowFirst = 0;
		Copy(v.pageTitle, title);
		RefreshPage();
	}

	void InGameMenu::ClosePage()
	{
		View& v = m_view;
		if (m_services)
			m_services->Leave(v.page);
		v.page = MenuPage::None;
		v.zone = m_pageFrom;
		Refresh();
	}

	InGameChoice InGameMenu::Choose(const char* id)
	{
		View& v = m_view;
		const std::string which = id;
		if (which == "resume")
		{
			v.open = false;
			m_held = 0.f;
			return InGameChoice::Resume;
		}
		if (which == "screen")
		{
			v.gamepadScreen = !v.gamepadScreen;
			Refresh();
			return InGameChoice::ToggleScreen;
		}
		if (which == "quit")
			return InGameChoice::ReturnToLibrary;
		if (which == "capture")
		{
			v.open = false;
			m_held = 0.f;
			return InGameChoice::CaptureFrame;
		}
		if (which == "savelog")
			return InGameChoice::SaveBootLog;
		if (which == "restart")
			return InGameChoice::RestartGame;
		const MenuPage page = PageOf(which);
		if (page != MenuPage::None && !m_saving)
		{
			m_pageFrom = v.zone;
			OpenPage(page, LabelOf(id));
			// One press to the code: the tile opens with it and turns Phone GamePad on; Square turns it off
			if (page == MenuPage::Phone && m_services && v.rows > 0 && v.row[0].kind == MenuRow::Kind::Toggle && !v.row[0].accent)
			{
				m_services->Change(page, 0, 0);
				RefreshPage();
			}
		}
		return InGameChoice::None;
	}

	InGameChoice InGameMenu::PageInput(const NavFrame& in)
	{
		View& v = m_view;
		if (v.page == MenuPage::Phone) // no page: the opened tile (WiiUInGame.cpp). Cross or Circle hides the code
		{
			if (in.Pressed(kSquare) && m_services)
				m_services->Change(v.page, 0, 0);
			if (in.Pressed(kSquare) || in.Pressed(kCircle) || in.Pressed(kCross))
			{
				ClosePage();
				return InGameChoice::None;
			}
			if (in.Pressed(kTriangle) && m_services && v.rows > 1)
			{
				ShowMessage(m_services->Change(v.page, 1, 0).c_str());
				RefreshPage();
			}
			return InGameChoice::None;
		}
		if (in.Pressed(kCircle))
		{
			if (!m_services || !m_services->Back(v.page))
			{
				ClosePage();
				return InGameChoice::None;
			}
			v.rowFocus = std::max(0, m_services->TakeFocus());
			RefreshPage();
			return InGameChoice::None;
		}
		auto move = [&](int dir) {
			int i = v.rowFocus + dir;
			while (i >= 0 && i < v.rows && !Focusable(v.row[i]))
				i += dir;
			if (i >= 0 && i < v.rows)
				v.rowFocus = i;
		};
		if (in.repeated && !in.Pressed(kSquare))
			m_resetAsked = false;
		if (in.Repeat(kUp))
			move(-1);
		else if (in.Repeat(kDown))
			move(+1);
		else if (in.Pressed(kSquare) && v.anyOwn && m_services)
		{
			if (m_resetAsked)
				m_services->ResetPage(v.page);
			ShowMessage(m_resetAsked ? kGameSettingsRemoved : kGameSettingsAsk);
			m_resetAsked = !m_resetAsked;
		}
		else if (in.Pressed(kTriangle) && v.rows > 0 && v.row[v.rowFocus].own && m_services)
		{
			const std::string said = m_services->PutBack(v.page, v.rowFocus);
			if (!said.empty())
				ShowMessage(said.c_str());
		}
		else if (v.rows > 0)
		{
			const int dir = in.Repeat(kLeft) ? -1 : in.Repeat(kRight) ? +1 : in.Pressed(kCross) ? 0 : 2;
			const MenuRow& row = v.row[v.rowFocus];
			if (dir != 2 && row.enabled && row.kind != MenuRow::Kind::Info && (row.kind != MenuRow::Kind::Action || dir == 0) && m_services)
			{
				const std::string said = m_services->Change(v.page, v.rowFocus, dir);
				if (!said.empty())
					ShowMessage(said.c_str());
				if (m_services->TakeTouch())
				{
					ClosePage();
					v.open = false;
					m_held = 0.f;
					return InGameChoice::TouchTag;
				}
				if (const int focus = m_services->TakeFocus(); focus >= 0)
					v.rowFocus = focus;
			}
		}
		RefreshPage();
		return InGameChoice::None;
	}

	void InGameMenu::EditInput(const NavFrame& in)
	{
		View& v = m_view;
		const int n = static_cast<int>(m_edit.rows.size());
		if (in.Pressed(kTriangle) || in.Pressed(kCircle))
		{
			m_layout = m_edit.Layout();
			if (m_services)
				m_services->SetLayout(quicklayout::Serialise(m_layout));
			v.zone = m_layout.empty() ? 0 : 1;
			v.moreFocus = 0;
			Refresh();
			return;
		}
		if (in.Repeat(kUp) && v.moreFocus > 0)
			--v.moreFocus;
		else if (in.Repeat(kDown) && v.moreFocus + 1 < n)
			++v.moreFocus;
		else if (in.Pressed(kCross))
			m_edit.Toggle(v.moreFocus);
		else if (in.Repeat(kLeft))
			v.moreFocus = m_edit.Move(v.moreFocus, -1);
		else if (in.Repeat(kRight))
			v.moreFocus = m_edit.Move(v.moreFocus, +1);
		else if (in.Pressed(kSquare))
			m_edit = quicklayout::Edit::Of(quicklayout::Defaults());
		Refresh();
	}

	void InGameMenu::Aim(int kind, int value)
	{
		View& v = m_view;
		if (!v.open || value < 0)
			return;
		if (kind == kTargetTile && value < kTiles && (v.zone == 0 || (v.zone == 1 && !v.tilesOnly)))
		{
			v.zone = 0;
			v.tile = value;
			Refresh();
		}
		else if (kind == kTargetMore && value < v.more && (v.zone == 1 || (v.zone == 0 && !v.tilesOnly)))
		{
			v.zone = 1;
			v.moreFocus = value;
			Refresh();
		}
		else if (kind == kTargetMore && value < v.more && v.zone == 3)
		{
			v.moreFocus = value;
			Refresh();
		}
		else if (kind == kTargetRow && value < v.rows && v.zone == 2 && v.page != MenuPage::SaveStates && v.rowFocus != value)
		{
			v.rowFocus = value;
			m_resetAsked = false;
			RefreshPage();
		}
		else if (kind == kTargetState && value < kStateSlots && v.zone == 2 && v.page == MenuPage::SaveStates && !v.stateBusy && v.stateFocus != value)
		{
			v.stateFocus = value;
			v.stateAsked = false;
			RefreshStates();
		}
	}

	InGameChoice InGameMenu::Update(const NavFrame& in, float dt)
	{
		View& v = m_view;
		if (v.messageTime > 0.f)
		{
			v.messageTime = std::max(0.f, v.messageTime - dt);
			if (v.messageTime == 0.f)
				v.message[0] = 0;
		}
		if (!v.open)
		{
			v.opened = 0.f;
			if (in.Pressed(kHome)) // a Wii Remote's, whatever button of the pad it is
			{
				Opened();
				return InGameChoice::None;
			}
			if (m_button == MenuButton::Options)
			{
				if (in.Pressed(kOptions))
					Opened();
				return InGameChoice::None;
			}
			// Hold Options: a short press is the game's (the GamePad's +, GameSession.cpp); a hold opens the menu.
			if (in.held & kOptions)
			{
				if (!m_holdUsed)
				{
					m_held += dt;
					v.hold = std::min(1.f, m_held / kInGameMenuHold);
					if (m_held >= kInGameMenuHold)
					{
						Opened();
						m_holdUsed = true;
					}
				}
			}
			else
			{
				// A short press, let go before the ring filled: the game's + (GameSession.cpp gives it on)
				const bool shortPress = m_held > 0.f && !m_holdUsed;
				m_held = 0.f;
				v.hold = 0.f;
				m_holdUsed = false;
				if (shortPress)
					return InGameChoice::ShortOptions;
			}
			return InGameChoice::None;
		}
		v.opened = std::min(1.f, v.opened + dt / 0.15f);
		if (const bool tilesOnly = kit::WiiUButtons(); std::exchange(v.tilesOnly, tilesOnly) != tilesOnly)
		{
			// the player took the other controller: what is under a finger is not what it touched
			if (in.touch.down && !in.touch.pad)
				GamePointer().ForgetTouch(true);
			if (v.zone != 2)
				Refresh();
		}
		if (!(in.held & kOptions))
			m_holdUsed = false;

		if (v.zone == 2 && v.page == MenuPage::SaveStates && m_services)
		{
			std::string says;
			StateEnd end = StateEnd::Stays;
			if (v.stateBusy && m_services->StateDone(says, end))
			{
				v.stateBusy = false;
				if (end == StateEnd::StartAgain)
					return InGameChoice::StartState;
				ShowMessage(says.c_str());
				if (end == StateEnd::Loaded) // the game goes on from there
				{
					ClosePage();
					v.open = false;
					m_held = 0.f;
					m_holdUsed = (in.held & kOptions) != 0;
					return InGameChoice::StateLoaded;
				}
				RefreshStates();
				return InGameChoice::None; // (a button pressed meanwhile does nothing)
			}
			StatesInput(in);
			return InGameChoice::None;
		}
		if (const bool reading = m_services && m_services->StatesReading(); std::exchange(m_reading, reading) && !reading && v.zone < 2)
			Refresh(); // the tile's count
		if (v.zone == 2)
		{
			m_looked += dt;
			if (v.page == MenuPage::Phone && m_looked > 0.5f)
				RefreshPage();
			return PageInput(in);
		}
		if (v.zone == 3)
		{
			EditInput(in);
			return InGameChoice::None;
		}
		if (v.tilesOnly && v.zone == 1 && in.Pressed(kCircle)) // the tiles again
		{
			v.zone = 0;
			Refresh();
			return InGameChoice::None;
		}
		// Options (or Circle) closes the menu, wherever the focus is
		if (in.Pressed(kCircle) || in.Pressed(kHome) || (in.Pressed(kOptions) && !m_holdUsed))
		{
			v.open = false;
			m_held = 0.f;
			// Hold Options: the press that closed it does not fill the ring again while it is held
			m_holdUsed = (in.held & kOptions) != 0;
			return InGameChoice::Resume;
		}
		if (v.tilesOnly && in.Pressed(kTriangle) && v.zone == 0 && v.more > 0)
		{
			v.zone = 1;
			v.moreFocus = 0;
			Refresh();
			return InGameChoice::None;
		}
		if (in.Pressed(kTriangle))
		{
			m_edit = quicklayout::Edit::Of(m_layout);
			v.zone = 3;
			v.moreFocus = 0;
			Refresh();
			return InGameChoice::None;
		}
		InGameChoice choice = InGameChoice::None;
		if (v.zone == 0)
		{
			if (in.Repeat(kLeft) && v.tile > 0)
				--v.tile;
			else if (in.Repeat(kRight) && v.tile + 1 < kTiles)
				++v.tile;
			else if (v.tilesOnly && in.Repeat(kUp) && v.tile >= kTileColumns)
				v.tile -= kTileColumns;
			else if (v.tilesOnly && in.Repeat(kDown) && v.tile + kTileColumns < kTiles)
				v.tile += kTileColumns;
			else if (in.Repeat(kDown) && v.more > 0 && !v.tilesOnly)
			{
				v.zone = 1;
				v.moreFocus = 0;
			}
			else if (in.Pressed(kCross))
				choice = Choose(kTileIds[v.tile]);
		}
		else
		{
			if (in.Repeat(kUp))
			{
				if (v.moreFocus > 0)
					--v.moreFocus;
				else if (!v.tilesOnly)
					v.zone = 0;
			}
			else if (in.Repeat(kDown) && v.moreFocus + 1 < v.more)
				++v.moreFocus;
			else if (in.Pressed(kCross) && v.more > 0)
				choice = Choose(v.entry[v.moreFocus].id);
		}
		if (v.open && v.zone != 2)
			Refresh();
		return choice;
	}

	// ---- drawing

	void DrawInGameMessage(ImDrawList* dl, ImFont* font, float width, float height, const char* text, float left)
	{
		if (!dl || !font || !text[0] || left <= 0.f)
			return;
		DrawWiiUInGameMessage(dl, font, width, height, text, left);
	}

	void DrawInGameMenu(ImDrawList* dl, ImFont* font, float width, float height, const InGameMenu::View& view, ImFont* large)
	{
		if (!dl || !font)
			return;
		if (view.open)
		{
			DrawWiiUInGameMenu(dl, font, large, width, height, view);
			return;
		}
		if (view.hold <= 0.f)
			return;
		// Hold Options: a ring filling up at the top right until the menu opens.
		const float s = height / 1080.f;
		const ImVec2 c((width - 1920.f * s) * 0.5f + 1820.f * s, 100.f * s); // a wider frame keeps the menu centred
		const float r = 34.f * s;
		dl->AddCircleFilled(c, r + 10.f * s, Rgb(0x000000, 120), 40);
		dl->AddCircle(c, r, Rgb(0xFFFFFF, 90), 40, 6.f * s);
		const float a0 = -1.5707963f;
		dl->PathArcTo(c, r, a0, a0 + 6.2831853f * view.hold, 40);
		dl->PathStroke(ActivePalette().selection, 0, 6.f * s);
	}
}
