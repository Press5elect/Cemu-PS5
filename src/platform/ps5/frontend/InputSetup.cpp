// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Cemu's controllers on the console. See InputSetup.h.

#include "frontend/GameSettingsFile.h"
#include "frontend/InputSetup.h"

#include "diag/bootlog.h"
#include "input/PadMath.h"
#include "ui/PadHubPS5.h"

#include "config/ActiveSettings.h"
#include "input/ControllerFactory.h"
#include "input/InputManager.h"
#include "input/api/PS5Pad/PS5PadController.h"
#include "input/emulated/ClassicController.h"
#include "input/emulated/ProController.h"
#include "input/emulated/VPADController.h"
#include "input/emulated/WiimoteController.h"

#include <pugixml.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>

namespace
{
	std::atomic<ps5::ui::PadHubPS5*> s_hub{nullptr};
	uint64_t s_gameControllers = 0; // the game whose own controllers are loaded (the main thread's)

	// The controller profile's name of a player: Cemu's "" (controllerN) or the game's own
	std::string ProfileName(uint64_t titleId, int player)
	{
		return titleId ? fmt::format("game-{:016x}-controller{}", titleId, player) : std::string();
	}

	fs::path ProfilePath(uint64_t titleId, int player)
	{
		fs::path path = ActiveSettings::GetConfigPath("controllerProfiles") / (titleId ? ProfileName(titleId, player) : fmt::format("controller{}", player));
		path += ".xml";
		return path;
	}

	std::shared_ptr<ControllerBase> MakePad(int slot)
	{
		return ControllerFactory::CreateController(InputAPI::PS5Pad, PS5PadController::make_uuid(slot), fmt::format("DualSense {}", slot + 1));
	}

	// For a player who had none: as the Wii U's controllers are, with motion and rumble (Cemu's settings start with both
	// off). One that is saved keeps what it has.
	std::shared_ptr<ControllerBase> MakeNewPad(int slot)
	{
		auto pad = MakePad(slot);
		pad->set_use_motion(true);
		pad->set_rumble(1.f);
		return pad;
	}

	// The DualSense a player's emulated controller uses (its first PS5Pad controller; index 1: the second), or null.
	std::shared_ptr<ControllerBase> PadOf(const EmulatedControllerPtr& emulated, int index = 0)
	{
		if (!emulated)
			return {};
		for (const auto& c : emulated->get_controllers())
			if (c->api() == InputAPI::PS5Pad && index-- == 0)
				return c;
		return {};
	}

	int SlotOf(const std::shared_ptr<ControllerBase>& pad)
	{
		return pad ? std::clamp(std::atoi(pad->uuid().c_str()), 0, 3) : -1;
	}

	// The player whose controller the DualSense in `slot` is, but for `except`; -1: nobody's.
	int PlayerOn(int slot, int except)
	{
		for (int player = 0; player < ps5::ui::IControllerSettings::kPlayers; ++player)
			for (int i = 0; player != except && i < ps5::ui::IControllerSettings::kPads; ++i)
				if (SlotOf(PadOf(InputManager::instance().get_controller(player), i)) == slot)
					return player;
		return -1;
	}

	EmulatedController::Type ToCemuType(int type)
	{
		switch (type)
		{
		case 2: return EmulatedController::Pro;
		case 3: return EmulatedController::Classic;
		case 4: return EmulatedController::Wiimote;
		default: return EmulatedController::VPAD;
		}
	}

	// A Wiimote's device type from the extension checkboxes, as WiimoteInputPanel::on_extension_change
	WPADDeviceType WiimoteDeviceType(bool motionPlus, bool nunchuck)
	{
		if (motionPlus && nunchuck)
			return kWAPDevMPLSFreeStyle;
		if (motionPlus)
			return kWAPDevMPLS;
		if (nunchuck)
			return kWAPDevFreestyle;
		return kWAPDevCore;
	}

	bool HasMotionPlus(WPADDeviceType type)
	{
		return type == kWAPDevMPLS || type == kWAPDevMPLSFreeStyle || type == kWAPDevMPLSClassic;
	}

	bool HasNunchuck(WPADDeviceType type)
	{
		return type == kWAPDevFreestyle || type == kWAPDevMPLSFreeStyle;
	}

	// "Wiimote with MotionPlus, Nunchuck" for the boot log
	std::string TypeForLog(const EmulatedControllerPtr& emulated)
	{
		std::string text(emulated->type_string());
		if (emulated->type() == EmulatedController::Wiimote)
		{
			const auto wiimote = std::static_pointer_cast<WiimoteController>(emulated);
			const WPADDeviceType device = wiimote->get_device_type();
			if (HasMotionPlus(device) && HasNunchuck(device))
				text += " with MotionPlus, Nunchuck";
			else if (HasMotionPlus(device))
				text += " with MotionPlus";
			else if (HasNunchuck(device))
				text += " with Nunchuck";
			else
				text += " (no extension)";
			text += wiimote->ps5_sideways() ? ", held sideways" : ", pointed at the TV";
		}
		return text;
	}

	// The rows of Cemu's input panels (src/gui/wxgui/input/panels/*InputPanel.cpp at the pin): the
	// buttons, then the boxes "Left Axis", "Right Axis" and "D-pad", in the panels' order.
	struct PanelRow
	{
		const char* group;
		uint64_t id;
	};
	const PanelRow kVpadRows[] = {
		{"", VPADController::kButtonId_A},		   {"", VPADController::kButtonId_B},
		{"", VPADController::kButtonId_X},		   {"", VPADController::kButtonId_Y},
		{"", VPADController::kButtonId_L},		   {"", VPADController::kButtonId_R},
		{"", VPADController::kButtonId_ZL},		   {"", VPADController::kButtonId_ZR},
		{"", VPADController::kButtonId_Plus},	   {"", VPADController::kButtonId_Minus},
		{"Left Axis", VPADController::kButtonId_StickL},	  {"Left Axis", VPADController::kButtonId_StickL_Up},
		{"Left Axis", VPADController::kButtonId_StickL_Down}, {"Left Axis", VPADController::kButtonId_StickL_Left},
		{"Left Axis", VPADController::kButtonId_StickL_Right}, {"Right Axis", VPADController::kButtonId_StickR},
		{"Right Axis", VPADController::kButtonId_StickR_Up},  {"Right Axis", VPADController::kButtonId_StickR_Down},
		{"Right Axis", VPADController::kButtonId_StickR_Left}, {"Right Axis", VPADController::kButtonId_StickR_Right},
		{"D-pad", VPADController::kButtonId_Up},	   {"D-pad", VPADController::kButtonId_Down},
		{"D-pad", VPADController::kButtonId_Left},	   {"D-pad", VPADController::kButtonId_Right},
		{"", VPADController::kButtonId_Mic},	   {"", VPADController::kButtonId_Screen},
		{"", VPADController::kButtonId_Home},
	};
	const PanelRow kProRows[] = {
		{"", ProController::kButtonId_A},		  {"", ProController::kButtonId_B},
		{"", ProController::kButtonId_X},		  {"", ProController::kButtonId_Y},
		{"", ProController::kButtonId_L},		  {"", ProController::kButtonId_R},
		{"", ProController::kButtonId_ZL},		  {"", ProController::kButtonId_ZR},
		{"", ProController::kButtonId_Plus},	  {"", ProController::kButtonId_Minus},
		{"Left Axis", ProController::kButtonId_StickL},		 {"Left Axis", ProController::kButtonId_StickL_Up},
		{"Left Axis", ProController::kButtonId_StickL_Down},	 {"Left Axis", ProController::kButtonId_StickL_Left},
		{"Left Axis", ProController::kButtonId_StickL_Right}, {"Right Axis", ProController::kButtonId_StickR},
		{"Right Axis", ProController::kButtonId_StickR_Up},	 {"Right Axis", ProController::kButtonId_StickR_Down},
		{"Right Axis", ProController::kButtonId_StickR_Left}, {"Right Axis", ProController::kButtonId_StickR_Right},
		{"D-pad", ProController::kButtonId_Up},	  {"D-pad", ProController::kButtonId_Down},
		{"D-pad", ProController::kButtonId_Left},	  {"D-pad", ProController::kButtonId_Right},
		{"", ProController::kButtonId_Home},
	};
	// WiimoteInputPanel.cpp: its first column, the "D-pad" box, the "Nunchuck" box (shown here only while
	// the Nunchuck is attached; Cemu greys it out otherwise)
	const PanelRow kWiimoteRows[] = {
		{"", WiimoteController::kButtonId_A},	  {"", WiimoteController::kButtonId_B},
		{"", WiimoteController::kButtonId_1},	  {"", WiimoteController::kButtonId_2},
		{"", WiimoteController::kButtonId_Plus},   {"", WiimoteController::kButtonId_Minus},
		{"", WiimoteController::kButtonId_Home},
		{"D-pad", WiimoteController::kButtonId_Up},   {"D-pad", WiimoteController::kButtonId_Down},
		{"D-pad", WiimoteController::kButtonId_Left}, {"D-pad", WiimoteController::kButtonId_Right},
	};
	const PanelRow kNunchuckRows[] = {
		{"Nunchuck", WiimoteController::kButtonId_Nunchuck_C},	   {"Nunchuck", WiimoteController::kButtonId_Nunchuck_Z},
		{"Nunchuck", WiimoteController::kButtonId_Nunchuck_Up},   {"Nunchuck", WiimoteController::kButtonId_Nunchuck_Down},
		{"Nunchuck", WiimoteController::kButtonId_Nunchuck_Left}, {"Nunchuck", WiimoteController::kButtonId_Nunchuck_Right},
	};
	const PanelRow kClassicRows[] = {
		{"", ClassicController::kButtonId_A},		  {"", ClassicController::kButtonId_B},
		{"", ClassicController::kButtonId_X},		  {"", ClassicController::kButtonId_Y},
		{"", ClassicController::kButtonId_L},		  {"", ClassicController::kButtonId_R},
		{"", ClassicController::kButtonId_ZL},		  {"", ClassicController::kButtonId_ZR},
		{"", ClassicController::kButtonId_Plus},	  {"", ClassicController::kButtonId_Minus},
		{"Left Axis", ClassicController::kButtonId_StickL_Up},	 {"Left Axis", ClassicController::kButtonId_StickL_Down},
		{"Left Axis", ClassicController::kButtonId_StickL_Left},	 {"Left Axis", ClassicController::kButtonId_StickL_Right},
		{"Right Axis", ClassicController::kButtonId_StickR_Up},	 {"Right Axis", ClassicController::kButtonId_StickR_Down},
		{"Right Axis", ClassicController::kButtonId_StickR_Left}, {"Right Axis", ClassicController::kButtonId_StickR_Right},
		{"D-pad", ClassicController::kButtonId_Up},	  {"D-pad", ClassicController::kButtonId_Down},
		{"D-pad", ClassicController::kButtonId_Left},	  {"D-pad", ClassicController::kButtonId_Right},
		{"", ClassicController::kButtonId_Home},
	};

	std::string ButtonLabel(EmulatedController::Type type, uint64_t id)
	{
		switch (type)
		{
		case EmulatedController::VPAD:
			// the panel's own words for these two (VPADInputPanel.cpp: "blow mic", "show screen")
			if (id == VPADController::kButtonId_Mic)
				return "blow mic";
			if (id == VPADController::kButtonId_Screen)
				return "show screen";
			return std::string(VPADController::get_button_name(static_cast<VPADController::ButtonId>(id)));
		case EmulatedController::Pro: return std::string(ProController::get_button_name(static_cast<ProController::ButtonId>(id)));
		case EmulatedController::Classic:
			return std::string(ClassicController::get_button_name(static_cast<ClassicController::ButtonId>(id)));
		case EmulatedController::Wiimote:
			return std::string(WiimoteController::get_button_name(static_cast<WiimoteController::ButtonId>(id)));
		default: return {};
		}
	}

	void LogPlayer(size_t player, const EmulatedControllerPtr& emulated, const char* how)
	{
		const auto pad = PadOf(emulated);
		const auto settings = pad ? pad->get_settings() : ControllerBase::Settings{};
		ps5::bootlog::Line("input: player %zu: %s on %s, %s (%s; rumble %.0f%%, motion %s)", player + 1, TypeForLog(emulated).c_str(),
						   pad ? pad->display_name().c_str() : "no controller", !pad ? "nothing to read" : pad->is_connected() ? "connected" : "not connected",
						   how, settings.rumble * 100.f, settings.motion ? "on" : "off");
		if (const auto second = PadOf(emulated, 1))
			ps5::bootlog::Line("input: player %zu: second controller: %s, %s (rumble %.0f%%, motion %s)", player + 1, second->display_name().c_str(),
							   second->is_connected() ? "connected" : "not connected", second->get_settings().rumble * 100.f,
							   second->get_settings().motion ? "on" : "off");
	}
}

namespace ps5::frontend
{
	void SetInputHub(ps5::ui::PadHubPS5* hub)
	{
		s_hub.store(hub);
	}

	void EnsureDefaultControllers(const char* why)
	{
		auto& manager = InputManager::instance();
		ps5::input::IPadSource* source = ps5::input::PadSource();
		for (int player = 0; player < ps5::ui::IControllerSettings::kPlayers; ++player)
		{
			if (auto existing = manager.get_controller(player))
			{
				// which profile it came from: Cemu's controllerN.xml, or a default made earlier in this run
				std::error_code ec;
				const fs::path profile = ProfilePath(s_gameControllers, player);
				const std::string how = std::string(why) + (fs::exists(profile, ec) ? ", profile " + _pathToUtf8(profile.filename()) : std::string(", no profile saved"));
				LogPlayer(player, existing, how.c_str());
				continue;
			}
			ps5::input::PadFrame frame;
			const bool connected = source && source->Frame(player, frame) && frame.connected;
			if (player > 0 && !connected)
			{
				ps5::bootlog::Line("input: player %d: Disabled (%s; no DualSense %d connected)", player + 1, why, player + 1);
				continue;
			}
			if (const int by = PlayerOn(player, player); player > 0 && by >= 0)
			{
				ps5::bootlog::Line("input: player %d: Disabled (%s; DualSense %d plays as player %d)", player + 1, why, player + 1, by + 1);
				continue;
			}
			const auto type = player == 0 ? EmulatedController::VPAD : EmulatedController::Pro;
			auto emulated = manager.set_controller(player, type);
			if (!emulated)
				continue;
			auto pad = MakeNewPad(player);
			emulated->add_controller(pad);
			emulated->set_default_mapping(pad);
			LogPlayer(player, emulated, "the default, not saved");
		}
	}

	static int TypeNumber(EmulatedController::Type type)
	{
		switch (type)
		{
		case EmulatedController::VPAD: return 1;
		case EmulatedController::Pro: return 2;
		case EmulatedController::Classic: return 3;
		case EmulatedController::Wiimote: return 4;
		default: return 0;
		}
	}

	int ControllerSettings::Type(int player)
	{
		auto emulated = InputManager::instance().get_controller(player);
		return emulated ? TypeNumber(emulated->type()) : 0;
	}

	int ControllerSettings::GameType(uint64_t titleId)
	{
		if (!titleId || !HasOwnControllers(titleId))
			return -1;
		pugi::xml_document file;
		if (!file.load_file(ProfilePath(titleId, 0).c_str()))
			return -1;
		try
		{
			return TypeNumber(EmulatedController::type_from_string(file.document_element().child_value("type")));
		}
		catch (const std::exception&)
		{
			return -1; // a file Cemu would not load either
		}
	}

	bool ControllerSettings::TypeAvailable(int player, int type)
	{
		if (type != 1)
			return type >= 0 && type < kTypes;
		// InputSettings2::on_emulated_controller_dropdown: the GamePad while fewer than two have one
		const auto [vpads, wpads] = InputManager::instance().get_controller_count();
		(void)wpads; // seven Wii controllers at most: four players never reach it
		return vpads < InputManager::kMaxVPADControllers || Type(player) == 1;
	}

	bool ControllerSettings::Extension(int player, int extension)
	{
		auto emulated = InputManager::instance().get_controller(player);
		if (!emulated || emulated->type() != EmulatedController::Wiimote)
			return false;
		const WPADDeviceType device = std::static_pointer_cast<WiimoteController>(emulated)->get_device_type();
		return extension == 0 ? HasMotionPlus(device) : HasNunchuck(device);
	}

	bool ControllerSettings::Sideways(int player)
	{
		auto emulated = InputManager::instance().get_controller(player);
		return emulated && emulated->type() == EmulatedController::Wiimote && std::static_pointer_cast<WiimoteController>(emulated)->ps5_sideways();
	}

	// A change of how a Wii Remote is held: the D-pad's default turns with it. When the D-pad still has the default of
	// the old way of holding, it gets the new one's.
	template<typename Change>
	static void ChangeHold(int player, const std::shared_ptr<WiimoteController>& wiimote, Change&& change)
	{
		const auto pad = PadOf(wiimote);
		const uint64 dpad[] = {WiimoteController::kButtonId_Up, WiimoteController::kButtonId_Down, WiimoteController::kButtonId_Left,
							   WiimoteController::kButtonId_Right};
		const bool before = wiimote->ps5_sideways();
		bool wasDefault = pad != nullptr;
		if (pad)
		{
			WiimoteController reference(player);
			reference.set_device_type(wiimote->get_device_type());
			reference.ps5_set_sideways(before);
			reference.set_default_mapping(pad);
			for (const uint64 id : dpad)
				wasDefault = wasDefault && wiimote->get_mapping_controller(id) == pad && wiimote->get_mapping_name(id) == reference.get_mapping_name(id);
		}
		change();
		if (!wasDefault || wiimote->ps5_sideways() == before)
			return;
		for (const uint64 id : dpad)
			wiimote->delete_mapping(id);
		wiimote->set_default_mapping(pad); // fills only what is not mapped
	}

	void ControllerSettings::SetSideways(int player, bool on)
	{
		auto emulated = InputManager::instance().get_controller(player);
		if (!emulated || emulated->type() != EmulatedController::Wiimote)
			return;
		const auto wiimote = std::static_pointer_cast<WiimoteController>(emulated);
		ChangeHold(player, wiimote, [&] { wiimote->ps5_set_sideways(on); });
	}

	void ControllerSettings::SetExtension(int player, int extension, bool on)
	{
		auto emulated = InputManager::instance().get_controller(player);
		if (!emulated || emulated->type() != EmulatedController::Wiimote)
			return;
		const auto wiimote = std::static_pointer_cast<WiimoteController>(emulated);
		const WPADDeviceType before = wiimote->get_device_type();
		const bool motionPlus = extension == 0 ? on : HasMotionPlus(before);
		const bool nunchuck = extension == 1 ? on : HasNunchuck(before);
		ChangeHold(player, wiimote, [&] { wiimote->set_device_type(WiimoteDeviceType(motionPlus, nunchuck)); });
		wiimote->m_extension_status = WPADController::ConnectCallbackStatus::ReportConnect; // a game that runs is told
	}

	const char* ControllerSettings::TypeName(int type)
	{
		static std::string names[kTypes];
		if (type <= 0 || type >= kTypes)
			return "Disabled";
		if (names[type].empty())
			names[type] = std::string(EmulatedController::type_to_string(ToCemuType(type)));
		return names[type].c_str();
	}

	void ControllerSettings::SetType(int player, int type)
	{
		auto& manager = InputManager::instance();
		auto old = manager.get_controller(player);
		if (type == 0)
		{
			manager.delete_controller(player);
			return;
		}
		// As Cemu's window: the controllers move to the new emulated controller, with the default mapping. Each is a
		// new one with the old one's settings (what the last kind of controller made of it stays behind), and each
		// once. The old player goes first: set_controller would give its controllers to the new one as well.
		manager.delete_controller(player);
		auto emulated = manager.set_controller(player, ToCemuType(type));
		if (!emulated)
			return;
		std::vector<std::shared_ptr<ControllerBase>> pads;
		for (int i = 0; old && i < static_cast<int>(old->get_controllers().size()); ++i)
		{
			const auto was = PadOf(old, i);
			if (!was || std::any_of(pads.begin(), pads.end(), [&](const auto& c) { return SlotOf(c) == SlotOf(was); }) || pads.size() >= kPads)
				continue;
			pads.push_back(MakePad(SlotOf(was)));
			pads.back()->set_settings(was->get_settings());
		}
		if (pads.empty())
			pads.push_back(MakeNewPad(player));
		// a game that runs is told that the old one is gone, then that this one is there
		if (const auto wpad = std::dynamic_pointer_cast<WPADController>(emulated))
			wpad->m_status = WPADController::ConnectCallbackStatus::ReportDisconnect;
		for (const auto& c : pads)
		{
			emulated->add_controller(c);
			emulated->set_default_mapping(c);
		}
	}

	bool MakeGameControllers(uint64_t titleId)
	{
		auto& manager = InputManager::instance();
		std::error_code ec;
		for (int player = 0; player < ps5::ui::IControllerSettings::kPlayers; ++player)
			if (fs::exists(ProfilePath(titleId, player), ec))
				return true;
		bool written = false;
		for (int player = 0; player < ps5::ui::IControllerSettings::kPlayers; ++player)
			if (manager.get_controller(player))
				written = manager.save(player, ProfileName(titleId, player)) || written;
		ps5::bootlog::Line("input: the game's own controllers: %s", written ? "made from the controllers in use" : "could NOT be written");
		return written;
	}

	static void LoadControllers(uint64_t titleId, const char* why)
	{
		auto& manager = InputManager::instance();
		s_gameControllers = titleId;
		manager.reset_game_profile();
		for (int player = 0; player < static_cast<int>(InputManager::kMaxController); ++player)
		{
			manager.delete_controller(player);
			if (player < ps5::ui::IControllerSettings::kPlayers)
				manager.load(player, ProfileName(titleId, player));
			else if (!titleId)
				manager.load(player);
		}
		EnsureDefaultControllers(why);
	}

	void UseGameControllers(uint64_t titleId, const char* why)
	{
		LoadControllers(titleId, why);
	}

	void UseGlobalControllers(const char* why)
	{
		LoadControllers(0, why);
	}

	void RemoveGameControllers(uint64_t titleId)
	{
		std::error_code ec;
		for (int player = 0; player < ps5::ui::IControllerSettings::kPlayers; ++player)
			fs::remove(ProfilePath(titleId, player), ec);
	}

	bool GameProfileControllers()
	{
		for (size_t player = 0; player < InputManager::kMaxController; ++player)
			if (InputManager::instance().is_gameprofile_set(player))
				return true;
		return false;
	}

	bool GameControllersInUse()
	{
		return s_gameControllers != 0;
	}

	std::string ControllerSettings::PadName(int pad)
	{
		return fmt::format("DualSense {}", pad + 1);
	}

	bool ControllerSettings::PadConnected(int pad)
	{
		ps5::input::IPadSource* source = ps5::input::PadSource();
		ps5::input::PadFrame frame;
		return source && source->Frame(pad, frame) && frame.connected;
	}

	int ControllerSettings::Pad(int player, int index)
	{
		return SlotOf(PadOf(InputManager::instance().get_controller(player), index));
	}

	void ControllerSettings::SetPad(int player, int index, int pad)
	{
		auto emulated = InputManager::instance().get_controller(player);
		if (!emulated)
			return;
		const auto old = PadOf(emulated, index);
		if (pad >= 0 && old)
		{
			// another one in its place: its settings and mappings stay
			auto c = MakePad(pad);
			c->set_settings(old->get_settings());
			emulated->ps5_replace_controller(old, c);
			return;
		}
		if (old)
			emulated->remove_controller(old); // its mappings go with it, as in Cemu's window
		else if (pad >= 0)
			emulated->add_controller(MakeNewPad(pad));
		// Cemu's window sets the default mapping when a controller is added: it fills what is not mapped. A
		// controller left alone gets the buttons of the one taken away the same way.
		const auto fills = pad >= 0 ? PadOf(emulated, index) : PadOf(emulated);
		if (fills)
			emulated->set_default_mapping(fills);
	}

	std::vector<ps5::ui::MappingRow> ControllerSettings::Rows(int player)
	{
		std::vector<ps5::ui::MappingRow> rows;
		auto emulated = InputManager::instance().get_controller(player);
		if (!emulated)
			return rows;
		const PanelRow* table = kVpadRows;
		size_t count = std::size(kVpadRows);
		if (emulated->type() == EmulatedController::Pro)
		{
			table = kProRows;
			count = std::size(kProRows);
		}
		else if (emulated->type() == EmulatedController::Classic)
		{
			table = kClassicRows;
			count = std::size(kClassicRows);
		}
		else if (emulated->type() == EmulatedController::Wiimote)
		{
			table = kWiimoteRows;
			count = std::size(kWiimoteRows);
		}
		const auto second = PadOf(emulated, 1);
		const auto add = [&](const PanelRow& row) {
			rows.push_back({row.group, ButtonLabel(emulated->type(), row.id), emulated->get_mapping_name(row.id), row.id,
							second && emulated->get_mapping_controller(row.id) == second ? 1 : 0});
		};
		for (size_t i = 0; i < count; ++i)
			add(table[i]);
		if (emulated->type() == EmulatedController::Wiimote && Extension(player, 1))
			for (const PanelRow& row : kNunchuckRows)
				add(row);
		return rows;
	}

	void ControllerSettings::BeginCapture(int player, uint64_t id)
	{
		m_capturePlayer = player;
		m_captureId = id;
		m_captureIdle[0] = m_captureIdle[1] = false; // the Cross that began it is let go first
		m_captureTime = 0.f;
	}

	ps5::ui::CaptureState ControllerSettings::PollCapture(float dt)
	{
		auto emulated = InputManager::instance().get_controller(m_capturePlayer);
		m_captureTime += dt;
		ps5::ui::PadHubPS5* hub = s_hub.load();
		if (!PadOf(emulated) || m_captureTime > 5.f)
			return ps5::ui::CaptureState::Cancelled;
		// from either of the player's controllers
		for (int index = 0; index < kPads; ++index)
			if (const int slot = Pad(m_capturePlayer, index); hub && slot >= 0 && (hub->RawButtons(slot) & ps5::input::kPadOptions))
				return ps5::ui::CaptureState::Cancelled;
		for (int index = 0; index < kPads; ++index)
		{
			const auto pad = PadOf(emulated, index);
			if (!pad)
				continue;
			// Cemu's InputPanel::on_timer: wait for no button, then take the first one pressed (an axis
			// only past a third of its travel, and only its stronger direction)
			const ControllerState& state = pad->update_state();
			if (state.buttons.IsIdle())
			{
				m_captureIdle[index] = true;
				continue;
			}
			if (!m_captureIdle[index])
				continue;
			for (const auto& id : state.buttons.GetButtonList())
			{
				auto pressed = [&](uint64 b) { return state.buttons.GetButtonState(b); };
				if ((id == kAxisXP || id == kAxisXN) && (pressed(kAxisYP) || pressed(kAxisYN)) && std::abs(state.axis.y) > std::abs(state.axis.x))
					continue;
				if ((id == kAxisYP || id == kAxisYN) && (pressed(kAxisXP) || pressed(kAxisXN)) && std::abs(state.axis.x) > std::abs(state.axis.y))
					continue;
				if ((id == kRotationXP || id == kRotationXN) && (pressed(kRotationYP) || pressed(kRotationYN)) &&
					std::abs(state.rotation.y) > std::abs(state.rotation.x))
					continue;
				if ((id == kRotationYP || id == kRotationYN) && (pressed(kRotationXP) || pressed(kRotationXN)) &&
					std::abs(state.rotation.x) > std::abs(state.rotation.y))
					continue;
				if (id >= kButtonAxisStart && pad->get_axis_value(id) < 0.33f)
					break;
				emulated->set_mapping(m_captureId, pad, id);
				return ps5::ui::CaptureState::Mapped;
			}
		}
		return ps5::ui::CaptureState::Waiting;
	}

	void ControllerSettings::Clear(int player, uint64_t id)
	{
		if (auto emulated = InputManager::instance().get_controller(player))
			emulated->delete_mapping(id);
	}

	void ControllerSettings::DefaultMapping(int player)
	{
		auto emulated = InputManager::instance().get_controller(player);
		auto pad = PadOf(emulated);
		if (!pad)
			return;
		emulated->clear_mappings();
		emulated->set_default_mapping(pad);
	}

	int ControllerSettings::Rumble(int player, int index)
	{
		auto pad = PadOf(InputManager::instance().get_controller(player), index);
		return pad ? static_cast<int>(std::lround(pad->get_settings().rumble * 100.f)) : 0;
	}

	void ControllerSettings::SetRumble(int player, int index, int percent)
	{
		if (auto pad = PadOf(InputManager::instance().get_controller(player), index))
			pad->set_rumble(std::clamp(percent, 0, 100) / 100.f);
	}

	bool ControllerSettings::Motion(int player, int index)
	{
		auto pad = PadOf(InputManager::instance().get_controller(player), index);
		return pad && pad->get_settings().motion;
	}

	void ControllerSettings::SetMotion(int player, int index, bool on)
	{
		if (auto pad = PadOf(InputManager::instance().get_controller(player), index))
			pad->set_use_motion(on);
	}

	// ------------------------------------------------------------------ the named profiles

	// Cemu's rule (is_valid_profilename), without two names that would not come back: one with a '.', which
	// InputManager::save and load cut off, and a game's own controllers'.
	static bool ProfileNameOk(const std::string& name)
	{
		return !name.empty() && name.find('.') == std::string::npos && InputManager::is_valid_profilename(name) &&
			   !InputManager::ps5_is_game_controllers(name);
	}

	static fs::path NamedProfilePath(const std::string& name)
	{
		return ActiveSettings::GetConfigPath("controllerProfiles") / _utf8ToPath(name + ".xml");
	}

	std::vector<std::string> ControllerSettings::Profiles()
	{
		std::vector<std::string> names;
		try
		{
			names = InputManager::get_profiles();
		}
		catch (const std::exception& ex) // a folder that cannot be listed
		{
			ps5::bootlog::Line("input: the controller profiles could not be listed: %s", ex.what());
		}
		std::erase_if(names, [](const std::string& name) { return !ProfileNameOk(name); });
		return names;
	}

	std::string ControllerSettings::Profile(int player)
	{
		auto emulated = InputManager::instance().get_controller(player);
		if (!emulated || !emulated->has_profile_name() || !ProfileNameOk(emulated->get_profile_name()))
			return {};
		return emulated->get_profile_name();
	}

	bool ControllerSettings::LoadProfile(int player, const std::string& name, std::string& error)
	{
		auto& manager = InputManager::instance();
		if (!ProfileNameOk(name))
		{
			error = "invalid profile name";
			return false;
		}
		pugi::xml_document doc;
		if (!doc.load_file(NamedProfilePath(name).c_str()))
		{
			error = "the file could not be read";
			return false;
		}
		// Cemu's set_controller has no place for a third GamePad and would leave the player with none
		if (std::string_view(doc.document_element().child_value("type")) == EmulatedController::type_to_string(EmulatedController::VPAD) && !TypeAvailable(player, 1))
		{
			error = "two players have a Wii U GamePad already";
			return false;
		}
		const int before = std::max(Pad(player, 0), 0);
		const bool had = Pad(player, 0) >= 0;
		if (!manager.load(player, name))
		{
			error = "it is not a controller profile";
			return false;
		}
		// A profile from a PC names controllers the console has none of: the default mapping on the player's DualSense
		auto emulated = manager.get_controller(player);
		bool mapped = false;
		for (uint64 id = 0; emulated && id <= emulated->get_highest_mapping_id(); ++id)
			mapped = mapped || emulated->get_mapping_controller(id);
		if (emulated && !mapped)
		{
			if (!PadOf(emulated))
				emulated->add_controller(MakePad(had ? before : player));
			emulated->set_default_mapping(PadOf(emulated));
		}
		LogPlayer(player, emulated, "a named profile loaded");
		return true;
	}

	bool ControllerSettings::SaveProfile(int player, const std::string& name, std::string& error)
	{
		auto& manager = InputManager::instance();
		if (!ProfileNameOk(name))
			error = "invalid profile name";
		else if (manager.is_gameprofile_set(player))
			error = "the controller is set by the game's profile"; // InputManager::save writes nothing then
		else
		{
			try
			{
				if (manager.save(player, name))
				{
					ps5::bootlog::Line("input: player %d: saved as a named profile", player + 1);
					return true;
				}
				error = "the file could not be written";
			}
			catch (const std::exception& ex)
			{
				error = ex.what();
			}
		}
		return false;
	}

	bool ControllerSettings::DeleteProfile(const std::string& name, std::string& error)
	{
		if (!ProfileNameOk(name))
		{
			error = "invalid profile name";
			return false;
		}
		std::error_code ec;
		fs::remove(NamedProfilePath(name), ec);
		if (ec)
			error = ec.message();
		ps5::bootlog::Line("input: a named profile %s", ec ? "could NOT be deleted" : "deleted");
		return !ec;
	}

	bool ControllerSettings::FromGameProfile(int player)
	{
		return InputManager::instance().is_gameprofile_set(player);
	}

	bool ControllerSettings::Save(int player, std::string& error)
	{
		auto& manager = InputManager::instance();
		if (!manager.get_controller(player))
		{
			// Disabled: Cemu's window deletes the profile (InputManager::delete_controller(player, true))
			const fs::path profile = ProfilePath(s_gameControllers, player);
			manager.delete_controller(player);
			std::error_code ec;
			fs::remove(profile, ec);
			ps5::bootlog::Line("input: player %d: Disabled; %s deleted", player + 1, _pathToUtf8(profile.filename()).c_str());
			return true;
		}
		try
		{
			if (!manager.save(player, ProfileName(s_gameControllers, player)))
			{
				error = "the file could not be written";
				return false;
			}
		}
		catch (const std::exception& ex)
		{
			error = ex.what();
			return false;
		}
		LogPlayer(player, manager.get_controller(player), "saved");
		// A DualSense this player took from a player whose controller was only the default (never saved) plays for
		// this one alone from now on, as EnsureDefaultControllers has it at the next start
		for (int index = 0; index < kPads; ++index)
		{
			const int slot = Pad(player, index);
			const int other = slot < 0 ? -1 : PlayerOn(slot, player);
			std::error_code ec;
			if (other <= 0 || fs::exists(ProfilePath(s_gameControllers, other), ec) || manager.is_gameprofile_set(other))
				continue;
			manager.delete_controller(other);
			ps5::bootlog::Line("input: player %d: Disabled (DualSense %d plays as player %d)", other + 1, slot + 1, player + 1);
		}
		return true;
	}
}
