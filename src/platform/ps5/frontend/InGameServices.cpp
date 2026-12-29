// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the In-Game Menu's pages with Cemu's state. See InGameServices.h.

#include "frontend/InGameServices.h"

#include "diag/bootlog.h"
#include "frontend/GraphicPackServices.h"
#include "frontend/GuestRun.h" // CpuModeName
#include "frontend/LauncherConfig.h"
#include "frontend/ModServices.h"
#include "frontend/PhoneServices.h"

#include "Cafe/GraphicPack/GraphicPack2.h"
#include "config/CemuConfig.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace ps5::frontend
{
	namespace
	{
		using ps5::ui::MenuPage;
		using ps5::ui::MenuRow;

		template <size_t N>
		void Copy(char (&to)[N], const std::string& from)
		{
			std::snprintf(to, N, "%s", from.c_str());
		}

		MenuRow Row(MenuRow::Kind kind, const std::string& label, const std::string& value = {}, bool accent = false)
		{
			MenuRow row;
			row.kind = kind;
			row.accent = accent;
			Copy(row.label, label);
			Copy(row.value, value);
			return row;
		}

		std::string Flat(std::string text)
		{
			for (char& c : text)
				if (c == '\n')
					c = ' ';
			return text;
		}

		// Cemu's words (src/gui/wxgui at the pin): GameProfileWindow.cpp, GeneralSettings2.cpp (the
		// overlay, the audio), DefaultControllerSettings.cpp.
		constexpr const char* kPositions[] = {"Disabled", "Top left", "Top center", "Top right", "Bottom left", "Bottom center", "Bottom right"};
		constexpr const char* kRestartTheGame = ps5::ui::kPackRestartRequired;

		// The rows' keys: what a row of a page is.
		enum Key : int
		{
			kNone = 0,
			kOverlayPosition,
			kOverlayScale,
			kOverlayFps,
			kOverlayDrawcalls,
			kOverlayRam,
			kOverlayVram,
			kTvVolume,
			kPadVolume,
			kScreenLayout,
			kSecondPosition,
			kSecondSize,
			kPhone,
			kPhoneStatus,
			kPhoneKey,
			kRumble = 100,	// + player, + kPlayers for the second controller
			kMotion = 200,	// the same
			kHeld = 300,	// + player: what the player holds
		};

		std::string OnOff(bool on) { return on ? "Enabled" : "Disabled"; }

		std::string SizeText(uint32_t size)
		{
			char text[32];
			std::snprintf(text, sizeof(text), "%ux%u", size >> 16, size & 0xFFFF);
			return text;
		}

	}

	InGameServices::InGameServices(uint64_t titleId, StateSlots::TakePicture picture) : m_titleId(titleId), m_states(titleId, std::move(picture))
	{
		m_game.SetRunning(true);
		m_game.Open(titleId);
	}
	InGameServices::~InGameServices() = default;

	bool InGameServices::RestartPending()
	{
		return GraphicPacks().RestartPending() || m_game.RestartPending();
	}

	// The value of Settings a row changes; Count: none
	static ps5::ui::SettingId ScreenSetting(int key)
	{
		return key == kScreenLayout ? ps5::ui::SettingId::ScreenLayout : key == kSecondPosition ? ps5::ui::SettingId::SecondScreenPosition
				 : key == kSecondSize ? ps5::ui::SettingId::SecondScreenSize : ps5::ui::SettingId::Count;
	}

	void InGameServices::Facts(std::vector<MenuRow>& facts)
	{
		facts.push_back(Row(MenuRow::Kind::Info, "Screen on the TV", m_facts.bothScreens ? "Both screens" : m_facts.gamepadScreen ? "GamePad's screen" : "TV's screen", m_facts.bothScreens));
		if (m_facts.renderSize)
		{
			const bool scaled = m_facts.renderSize != m_facts.nativeSize;
			facts.push_back(Row(MenuRow::Kind::Info, "Rendered at",
								scaled ? SizeText(m_facts.renderSize) + " (game: " + SizeText(m_facts.nativeSize) + ")" : SizeText(m_facts.renderSize), scaled));
		}
		char rate[48];
		std::snprintf(rate, sizeof(rate), "%.1f FPS (paced to %.0f)", m_facts.frameRate, m_facts.pacing);
		facts.push_back(Row(MenuRow::Kind::Info, "Frame rate", rate, m_facts.pacing > 100.0));
		facts.push_back(Row(MenuRow::Kind::Info, "Community Patches", Detail("packs")));
		if (const size_t mods = ActiveMods())
			facts.push_back(Row(MenuRow::Kind::Info, "Mods", std::to_string(mods) + " active"));
		facts.push_back(Row(MenuRow::Kind::Info, "CPU", CpuModeName()));
		char id[32];
		std::snprintf(id, sizeof(id), "%08X-%08X", static_cast<unsigned>(m_titleId >> 32), static_cast<unsigned>(m_titleId));
		facts.push_back(Row(MenuRow::Kind::Info, "Title ID", id));
	}

	std::string InGameServices::Detail(const char* id)
	{
		const std::string which = id;
		if (which == "packs")
		{
			const size_t active = GraphicPack2::GetActiveGraphicPacks().size();
			return active == 0 ? "None active" : std::to_string(active) + " active";
		}
		if (which == "states")
		{
			const auto used = std::ranges::count_if(m_states.Slots(), [](const ps5::ui::StateSlot& slot) { return slot.used; });
			return used == 0 ? "None" : std::to_string(used) + " saved";
		}
		if (which == "overlay")
			return kPositions[std::clamp(static_cast<int>(GetConfig().overlay.position), 0, 6)];
		if (which == "layout")
			{
				const std::string value = ps5::ui::ValueName(m_game.Own().Over(LauncherSettings()), ps5::ui::SettingId::ScreenLayout);
				return value.substr(0, value.find(" (recommended)"));
			}
		if (which == "audio")
		{
			const auto& config = GetConfig();
			const ps5::ui::UiSettings values = m_game.Own().Over(LauncherSettings());
			const auto volume = [&](ps5::ui::SettingId id, int percent) {
				return ps5::ui::SettingApplies(values, id) ? std::to_string(percent) + "%" : std::string("off");
			};
			return "TV " + volume(ps5::ui::SettingId::TvVolume, config.tv_volume) + "  \xc2\xb7  Gamepad " + volume(ps5::ui::SettingId::PadVolume, config.pad_volume);
		}
		if (which == "phone")
			return OnOff(PhonePadSetting().on);
		if (which == "restart")
			return RestartPending() ? "A change waits for it" : "";
		if (which == "profile")
			return m_game.AnyOwn() ? "This game's own" : "";
		return "";
	}

	void InGameServices::Rows(MenuPage page, std::vector<MenuRow>& rows)
	{
		m_rowKeys.clear();
		auto add = [&](int key, const MenuRow& row) {
			rows.push_back(row);
			m_rowKeys.push_back(key);
		};
		switch (page)
		{
		case MenuPage::GraphicPacks:
		{
			m_packs = GraphicPacks().PacksFor(m_titleId);
			m_packRows = ps5::ui::MakePackRows(m_packs, false);
			for (const ps5::ui::PackRow& r : m_packRows)
			{
				MenuRow row = Row(r.kind == ps5::ui::PackRow::Kind::Folder ? MenuRow::Kind::Heading
								  : r.kind == ps5::ui::PackRow::Kind::Pack	 ? MenuRow::Kind::Toggle
																			 : MenuRow::Kind::Choice,
								  r.label, r.value);
				row.indent = r.kind == ps5::ui::PackRow::Kind::Preset;
				row.accent = r.kind == ps5::ui::PackRow::Kind::Pack && r.value == "On";
				add(kNone, row);
			}
			break;
		}
		case MenuPage::GameSettings:
		{
			using From = ps5::ui::GameSettingRow;
			m_gameRows.clear();
			m_game.Rows(m_gameRows);
			for (const ps5::ui::GameSettingRow& r : m_gameRows)
			{
				MenuRow row = Row(r.kind == From::Kind::Heading ? MenuRow::Kind::Heading : r.kind == From::Kind::Toggle ? MenuRow::Kind::Toggle : MenuRow::Kind::Choice,
								  r.label, r.kind == From::Kind::Heading ? std::string() : ps5::ui::GameRowValue(r), r.from == From::From::Own);
				row.own = r.kind != From::Kind::Heading && r.from == From::From::Own;
				row.enabled = r.enabled;
				add(kNone, row);
			}
			break;
		}
		case MenuPage::Overlay:
		{
			const auto& o = GetConfig().overlay;
			add(kOverlayPosition, Row(MenuRow::Kind::Choice, "Position", kPositions[std::clamp(static_cast<int>(o.position), 0, 6)]));
			add(kOverlayScale, Row(MenuRow::Kind::Choice, "Scale", std::to_string(o.text_scale) + "%"));
			add(kOverlayFps, Row(MenuRow::Kind::Toggle, "FPS", OnOff(o.fps)));
			add(kOverlayDrawcalls, Row(MenuRow::Kind::Toggle, "Draw calls per frame", OnOff(o.drawcalls)));
			add(kOverlayRam, Row(MenuRow::Kind::Toggle, "RAM usage", OnOff(o.ram_usage)));
			add(kOverlayVram, Row(MenuRow::Kind::Toggle, "VRAM usage", OnOff(o.vram_usage)));
			break;
		}
		case MenuPage::ScreenLayout:
		{
			const ps5::ui::UiSettings values = m_game.Own().Over(LauncherSettings());
			for (const int key : {kScreenLayout, kSecondPosition, kSecondSize})
			{
				const ps5::ui::SettingId id = ScreenSetting(key);
				if (ps5::ui::SettingApplies(values, id))
					add(key, Row(MenuRow::Kind::Choice, ps5::ui::Info(id).label, ps5::ui::ValueName(values, id)));
			}
			break;
		}
		case MenuPage::Phone:
		{
			const ps5::ui::PhonePadInfo info = PhonePad().Info();
			add(kPhone, Row(MenuRow::Kind::Toggle, ps5::ui::kPhonePadLabel, OnOff(info.on), info.on));
			if (info.on)
			{
				add(kPhoneKey, Row(MenuRow::Kind::Action, ps5::ui::kPhonePadNewKey, ""));
				add(kPhoneStatus, Row(MenuRow::Kind::Info, "Status", info.status));
			}
			break;
		}
		case MenuPage::Audio:
		{
			const auto& config = GetConfig();
			const ps5::ui::UiSettings values = m_game.Own().Over(LauncherSettings());
			// a device that is off has no volume; it is turned on under Game Settings
			const auto volume = [&](const char* heading, int key, ps5::ui::SettingId id, int percent) {
				add(kNone, Row(MenuRow::Kind::Heading, heading));
				if (ps5::ui::SettingApplies(values, id))
					add(key, Row(MenuRow::Kind::Choice, "Volume", std::to_string(percent) + "%"));
				else
					add(kNone, Row(MenuRow::Kind::Info, "Device", "Disabled"));
			};
			volume("TV", kTvVolume, ps5::ui::SettingId::TvVolume, config.tv_volume);
			volume("Gamepad", kPadVolume, ps5::ui::SettingId::PadVolume, config.pad_volume);
			break;
		}
		case MenuPage::Controls:
		{
			for (int player = 0; player < ps5::ui::IControllerSettings::kPlayers; ++player)
			{
				add(kNone, Row(MenuRow::Kind::Heading, "Player " + std::to_string(player + 1)));
				add(kHeld + player, Row(MenuRow::Kind::Choice, "Controller", ps5::ui::held::Name(ps5::ui::held::Of(m_controllers, player))));
				if (m_controllers.Type(player) == 0)
					continue;
				const bool two = m_controllers.Pad(player, 1) >= 0;
				for (int index = 0; index < (two ? 2 : 1); ++index)
				{
					const std::string of = two ? " (" + m_controllers.PadName(m_controllers.Pad(player, index)) + ")" : std::string();
					const int key = player + index * ps5::ui::IControllerSettings::kPlayers;
					add(kRumble + key, Row(MenuRow::Kind::Choice, "Rumble" + of, std::to_string(m_controllers.Rumble(player, index)) + "%"));
					add(kMotion + key, Row(MenuRow::Kind::Toggle, "Use motion" + of, OnOff(m_controllers.Motion(player, index))));
				}
			}
			break;
		}
		case MenuPage::NfcTags: m_tags.Rows(rows); break;
		case MenuPage::SaveStates: // slots, not rows
		case MenuPage::None: break;
		}
	}

	std::string InGameServices::Help(MenuPage page, int row)
	{
		if (page == MenuPage::NfcTags)
			return m_tags.Help(row);
		if (page == MenuPage::GraphicPacks)
		{
			if (row < 0 || row >= static_cast<int>(m_packRows.size()))
				return {};
			std::string help = ps5::ui::PackRowHelp(m_packs, m_packRows[static_cast<size_t>(row)], true);
			if (GraphicPacks().RestartPending())
				help += std::string("  ") + ps5::ui::kPackRestartRequired + " Restart Game is in More.";
			return help;
		}
		if (page == MenuPage::GameSettings)
		{
			const ps5::ui::GameSettingRow* r = GameRow(row);
			if (!r)
				return {};
			return r->help + (r->help.ends_with('.') ? " " : ". ") + (GameSettingsServices::AtOnce(r->key) ? "It is used at once." : kRestartTheGame);
		}
		const int key = row >= 0 && row < static_cast<int>(m_rowKeys.size()) ? m_rowKeys[static_cast<size_t>(row)] : kNone;
		if (const ps5::ui::SettingId id = ScreenSetting(key); id != ps5::ui::SettingId::Count)
			return Flat(ps5::ui::Info(id).description);
		// Cemu's tooltips (GeneralSettings2.cpp at the pin), on one line
		switch (key)
		{
		case kPhone: return PhonePad().Info().link.empty() ? ps5::ui::kPhonePadHelp : ps5::ui::kPhonePadScan;
		case kPhoneStatus: return ps5::ui::kPhonePadScan;
		case kPhoneKey: return {};
		case kOverlayPosition: return "Controls the overlay which displays technical information while playing";
		case kOverlayScale: return "Sets the scale of the overlay text";
		case kOverlayFps: return "The number of frames per second. Average over last 5 seconds";
		case kOverlayDrawcalls: return "The number of draw calls per frame. Average over last 5 seconds";
		case kOverlayRam: return "Cemu RAM usage in MB";
		case kOverlayVram: return "The VRAM usage of Cemu in MB";
		case kTvVolume: return "Sets the volume of the TV's sound. The change is heard when the game resumes.";
		case kPadVolume: return "Sets the volume of the GamePad's sound. The change is heard when the game resumes.";
		default: break;
		}
		if (key >= kHeld)
			return ps5::ui::held::Help(ps5::ui::held::Of(m_controllers, key - kHeld));
		if (key >= kMotion)
			return "When enabled, the controller's motion sensor is used as the Wii U controller's.";
		if (key >= kRumble)
			return "Sets the strength of the controller's rumble.";
		return {};
	}

	std::string InGameServices::Change(MenuPage page, int row, int dir)
	{
		if (page == MenuPage::NfcTags)
		{
			m_tags.Choose(row);
			return {};
		}
		if (page == MenuPage::GraphicPacks)
		{
			if (row < 0 || row >= static_cast<int>(m_packRows.size()))
				return {};
			const ps5::ui::PackRow& r = m_packRows[static_cast<size_t>(row)];
			if (r.pack < 0 || r.pack >= static_cast<int>(m_packs.size()))
				return {};
			const ps5::ui::PackInfo& p = m_packs[static_cast<size_t>(r.pack)];
			bool atOnce = true;
			if (r.kind == ps5::ui::PackRow::Kind::Pack)
			{
				atOnce = GraphicPacks().SetEnabled(p.id, !p.enabled);
				ps5::bootlog::Line("menu: graphic pack %s turned %s%s", p.id.c_str(), p.enabled ? "off" : "on", atOnce ? "" : " (after a restart)");
			}
			else if (r.kind == ps5::ui::PackRow::Kind::Preset)
			{
				const ps5::ui::PackPresetBox& box = p.presets[static_cast<size_t>(r.box)];
				const int n = static_cast<int>(box.presets.size());
				const int next = (box.active + (dir < 0 ? -1 : 1) + n) % n;
				atOnce = GraphicPacks().SetPreset(p.id, box.category, box.presets[static_cast<size_t>(next)]);
				ps5::bootlog::Line("menu: graphic pack %s: %s is %s%s", p.id.c_str(), box.category.empty() ? "the preset" : box.category.c_str(),
								   box.presets[static_cast<size_t>(next)].c_str(), atOnce ? "" : " (after a restart)");
			}
			return atOnce ? std::string() : std::string(ps5::ui::kPackRestartRequired);
		}
		const int key = row >= 0 && row < static_cast<int>(m_rowKeys.size()) ? m_rowKeys[static_cast<size_t>(row)] : kNone;
		const int step = dir < 0 ? -1 : 1;
		auto& config = GetConfig();
		if (page == MenuPage::GameSettings)
		{
			const ps5::ui::GameSettingRow* r = GameRow(row);
			if (!r)
				return {};
			const int changed = r->key;
			m_game.Change(changed, dir);
			return GameSettingsServices::AtOnce(changed) ? std::string() : std::string(kRestartTheGame);
		}
		switch (key)
		{
		case kOverlayPosition:
			config.overlay.position = static_cast<ScreenPosition>((static_cast<int>(config.overlay.position) + step + 7) % 7);
			break;
		case kOverlayScale: config.overlay.text_scale = std::clamp(config.overlay.text_scale + step * 25, 50, 300); break;
		case kOverlayFps: config.overlay.fps = !config.overlay.fps; break;
		case kOverlayDrawcalls: config.overlay.drawcalls = !config.overlay.drawcalls; break;
		case kOverlayRam: config.overlay.ram_usage = !config.overlay.ram_usage; break;
		case kOverlayVram: config.overlay.vram_usage = !config.overlay.vram_usage; break;
		case kPhone: PhonePad().SetOn(!PhonePadSetting().on); return {};
		case kPhoneKey: PhonePad().NewKey(); return ps5::ui::kPhonePadNewKeyMade;
		case kPhoneStatus: return {};
		case kTvVolume:
			ChangeSetting(ps5::ui::SettingId::TvVolume, step);
			break;
		case kScreenLayout:
		case kSecondPosition:
		case kSecondSize:
			ChangeSetting(ScreenSetting(key), step);
			break;
		case kPadVolume:
			ChangeSetting(ps5::ui::SettingId::PadVolume, step);
			break;
		default:
			constexpr int kPlayers = ps5::ui::IControllerSettings::kPlayers, kKeys = kPlayers * ps5::ui::IControllerSettings::kPads;
			if (key >= kHeld && key < kHeld + kPlayers)
			{
				const int player = key - kHeld;
				int kind = ps5::ui::held::Of(m_controllers, player);
				do
					kind = (kind + ps5::ui::held::kKinds + (step < 0 ? -1 : 1)) % ps5::ui::held::kKinds;
				while (!ps5::ui::held::Available(m_controllers, player, kind)); // a third GamePad is passed over
				ps5::ui::held::Set(m_controllers, player, kind);
				m_controllersChanged[player] = true;
			}
			else if (key >= kMotion && key < kMotion + kKeys)
			{
				const int player = (key - kMotion) % kPlayers, index = (key - kMotion) / kPlayers;
				m_controllers.SetMotion(player, index, !m_controllers.Motion(player, index));
				m_controllersChanged[player] = true;
			}
			else if (key >= kRumble && key < kRumble + kKeys)
			{
				const int player = (key - kRumble) % kPlayers, index = (key - kRumble) / kPlayers;
				// as the launcher's Input settings: steps of 10%
				m_controllers.SetRumble(player, index, std::clamp(m_controllers.Rumble(player, index) + step * 10, 0, 100));
				m_controllersChanged[player] = true;
			}
			return {};
		}
		m_configChanged = true;
		return {};
	}

	// A value of Settings that is used at once (a volume, the screen layout): the game's own when it has one, else that of Settings
	void InGameServices::ChangeSetting(ps5::ui::SettingId id, int step)
	{
		const int next = ps5::ui::NextChoice(id, m_game.Own().Over(LauncherSettings()).Get(id), step);
		if (m_game.Own().Has(id))
			m_game.SetOwn(id, next);
		else
		{
			SetGlobalValue(id, next);
			m_game.ApplyAtOnce(static_cast<int>(id));
		}
	}

	const ps5::ui::GameSettingRow* InGameServices::GameRow(int row) const
	{
		return row >= 0 && row < static_cast<int>(m_gameRows.size()) ? &m_gameRows[static_cast<size_t>(row)] : nullptr;
	}

	std::string InGameServices::PutBack(MenuPage page, int row)
	{
		const ps5::ui::GameSettingRow* r = page == MenuPage::GameSettings ? GameRow(row) : nullptr;
		if (!r)
			return {};
		const int key = r->key;
		m_game.PutBack(key);
		return GameSettingsServices::AtOnce(key) ? std::string() : std::string(kRestartTheGame);
	}

	std::string InGameServices::PutBackLabel(MenuPage page, int row)
	{
		const ps5::ui::GameSettingRow* r = page == MenuPage::GameSettings ? GameRow(row) : nullptr;
		return r ? ps5::ui::GameRowPutBack(*r, m_game.HasGlobal(r->key)) : "";
	}

	bool InGameServices::AnyOwn(MenuPage page)
	{
		return page == MenuPage::GameSettings && m_game.AnyOwn();
	}

	std::string InGameServices::Code(MenuPage page)
	{
		return page == MenuPage::Phone ? PhonePad().Info().link : std::string();
	}

	void InGameServices::ResetPage(MenuPage page)
	{
		if (page == MenuPage::GameSettings)
			m_game.ResetAll();
	}

	void InGameServices::Leave(MenuPage page)
	{
		switch (page)
		{
		case MenuPage::GraphicPacks: GraphicPacks().Save(); break;
		case MenuPage::GameSettings:
			if (!m_game.Save())
				ps5::bootlog::Line("menu: the game's settings could NOT be saved");
			break;
		case MenuPage::ScreenLayout:
		case MenuPage::Overlay:
		case MenuPage::Audio:
			if (m_configChanged)
			{
				const auto& config = GetConfig();
				GetConfigHandle().Save();
				m_game.Save(); // a volume of the game's own
				m_configChanged = false;
				ps5::bootlog::Line("menu: Cemu's settings saved (overlay %s at %d%%; volume TV %d%%, Gamepad %d%%; screen layout: %s)",
								   kPositions[std::clamp(static_cast<int>(config.overlay.position), 0, 6)], config.overlay.text_scale, config.tv_volume,
								   config.pad_volume, Detail("layout").c_str());
			}
			break;
		case MenuPage::Controls:
			for (int player = 0; player < ps5::ui::IControllerSettings::kPlayers; ++player)
			{
				if (!m_controllersChanged[player])
					continue;
				m_controllersChanged[player] = false;
				std::string error;
				const bool saved = m_controllers.Save(player, error);
				ps5::bootlog::Line("menu: controller %d: %s, rumble %d%%, motion %s; %s%s", player + 1,
								   ps5::ui::held::Name(ps5::ui::held::Of(m_controllers, player)), m_controllers.Rumble(player, 0),
								   m_controllers.Motion(player, 0) ? "on" : "off", saved ? "saved" : "NOT saved: ", error.c_str());
			}
			break;
		case MenuPage::Phone: // saved as it is changed
		case MenuPage::NfcTags:
		case MenuPage::SaveStates:
		case MenuPage::None: break;
		}
	}

	std::string InGameServices::Layout()
	{
		return QuickMenuLayout();
	}

	void InGameServices::SetLayout(const std::string& line)
	{
		if (SetQuickMenuLayout(line))
			ps5::bootlog::Line("menu: More shows %s", line.empty() ? "its entries as it comes" : line.c_str());
	}
}
