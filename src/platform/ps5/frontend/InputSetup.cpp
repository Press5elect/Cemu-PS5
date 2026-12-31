// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Cemu's controllers on the console. See InputSetup.h.

#include "frontend/GameSettingsFile.h"
#include "frontend/InputSetup.h"
#include "frontend/RealGamePad.h"
#include "frontend/RealRemotes.h"
#include "frontend/RemotePads.h"

#include "diag/bootlog.h"
#include "input/PadMath.h"
#include "input/WiiRemotes.h"
#include "ui/PadHubPS5.h"

#include "config/ActiveSettings.h"
#include "input/ControllerFactory.h"
#include "input/InputManager.h"
#include "input/api/PS5Pad/PS5PadController.h"
#include "input/api/Wiimote/NativeWiimoteController.h"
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

	// Slots 0 to 3 are the DualSense controllers, 4 to 7 the real Wii Remotes by their place.
	constexpr int kDualSenses = 4;
	bool IsRemote(int slot) { return slot >= kDualSenses; }

	std::shared_ptr<ControllerBase> MakePad(int slot)
	{
		if (IsRemote(slot))
			return ControllerFactory::CreateController(InputAPI::Wiimote, std::to_string(slot - kDualSenses), fmt::format("Real Wii Remote {}", slot - kDualSenses + 1));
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

	// The DualSense or real Wii Remote a player's emulated controller uses (its first; index 1: the second), or null.
	std::shared_ptr<ControllerBase> PadOf(const EmulatedControllerPtr& emulated, int index = 0)
	{
		if (!emulated)
			return {};
		for (const auto& c : emulated->get_controllers())
			if ((c->api() == InputAPI::PS5Pad || c->api() == InputAPI::Wiimote) && index-- == 0)
				return c;
		return {};
	}

	int SlotOf(const std::shared_ptr<ControllerBase>& pad)
	{
		return pad ? std::clamp(std::atoi(pad->uuid().c_str()), 0, 3) + (pad->api() == InputAPI::Wiimote ? kDualSenses : 0) : -1;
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
						   !pad ? "no controller" : IsRemote(SlotOf(pad)) ? fmt::format("real Wii Remote {}", SlotOf(pad) - kDualSenses + 1).c_str() : pad->display_name().c_str(), !pad ? "nothing to read" : pad->is_connected() ? "connected" : "not connected",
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

	// What RemotesTick did without the player's word: which Remote a player waits for, and what the player had before.
	struct RemotePlayer
	{
		int place = -1;		// the Remote this player has back when it comes
		int dualSense = -1; // what was in its stead
		bool made = false;	// the player took part only because of it
	};
	static struct
	{
		RemotePlayer players[ps5::ui::IControllerSettings::kPlayers];
		uint32_t connection[ps5::input::WiiRemotes::kPlaces] = {};
		int extension[ps5::input::WiiRemotes::kPlaces] = {-1, -1, -1, -1}; // the last one that was made the player's
		int newer[ps5::input::WiiRemotes::kPlaces] = {-1, -1, -1, -1}, steady[ps5::input::WiiRemotes::kPlaces] = {};
		int away[ps5::input::WiiRemotes::kPlaces] = {}; // ticks without it
		std::chrono::steady_clock::time_point next{};
	} s_remotes;

	// A real GamePad is the game's GamePad alone. The DualSense that was it goes on as a Wii U Pro Controller of a player who
	// has none, as on a Wii U with both, for as long as the GamePad is there and the game runs. Never saved.
	static struct
	{
		EmulatedControllerPtr made;
		int player = -1;
		int away = 0; // ticks without the GamePad
	} s_beside;

	static void PlayBesideGamePad()
	{
		auto& manager = InputManager::instance();
		if (s_beside.made && manager.get_controller(s_beside.player) != s_beside.made)
			s_beside = {}; // the profiles were loaded anew, or the player chose something else
		const bool there = RealGamePadPlays();
		if (s_beside.made)
		{
			s_beside.away = there ? 0 : s_beside.away + 1;
			if (s_beside.away < 20) // five seconds, as for a Wii Remote
				return;
			manager.delete_controller(s_beside.player);
			ps5::bootlog::Line("input: player %d: the DualSense is the GamePad again", s_beside.player + 1);
			s_beside = {};
			return;
		}
		const EmulatedControllerPtr first = there ? manager.get_vpad_controller(0) : nullptr;
		const int slot = first ? SlotOf(PadOf(first)) : -1;
		if (slot < 0 || IsRemote(slot) || PlayerOn(slot, static_cast<int>(first->player_index())) >= 0)
			return;
		// Cemu takes a controller's first state for its rest: a button held then would be dead from there on
		ps5::input::PadFrame frame;
		if (ps5::input::IPadSource* source = ps5::input::PadSource(); !source || !source->Frame(slot, frame) || !frame.connected || frame.buttons ||
			std::max({std::abs(frame.lx), std::abs(frame.ly), std::abs(frame.rx), std::abs(frame.ry), frame.lt, frame.rt}) > 0.15f)
			return;
		int player = ps5::ui::IControllerSettings::kPlayers - 1; // the last: the others are the next DualSenses' own
		while (player > 0 && manager.get_controller(player))
			--player;
		if (player == 0)
			return;
		manager.set_controller(player, EmulatedController::Pro);
		const auto emulated = manager.get_controller(player);
		if (!emulated)
			return;
		auto pad = MakeNewPad(slot);
		emulated->add_controller(pad);
		emulated->set_default_mapping(pad);
		emulated->controllers_update_states();
		s_beside = {emulated, player, 0};
		LogPlayer(player, emulated, "beside the real GamePad, not saved");
	}

	void EndBesideGamePad()
	{
		if (s_beside.made && InputManager::instance().get_controller(s_beside.player) == s_beside.made)
			InputManager::instance().delete_controller(s_beside.player);
		s_beside = {};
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
			if (was && IsRemote(SlotOf(was)) && type != 4 && type != 3) // a real Wii Remote is not a GamePad
				continue;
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
			if (const auto emulated = manager.get_controller(player); emulated && emulated != s_beside.made)
				written = manager.save(player, ProfileName(titleId, player)) || written;
		ps5::bootlog::Line("input: the game's own controllers: %s", written ? "made from the controllers in use" : "could NOT be written");
		return written;
	}

	static void LoadControllers(uint64_t titleId, const char* why)
	{
		auto& manager = InputManager::instance();
		s_gameControllers = titleId;
		manager.reset_game_profile();
		for (RemotePlayer& player : s_remotes.players)
			player = {}; // the profiles say who has which; the next tick gives out the rest
		std::fill(std::begin(s_remotes.connection), std::end(s_remotes.connection), 0u);
		std::fill(std::begin(s_remotes.away), std::end(s_remotes.away), 0);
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
		return IsRemote(pad) ? fmt::format("Real Wii Remote {}", pad - kDualSenses + 1) : fmt::format("DualSense {}", pad + 1);
	}

	bool ControllerSettings::PadConnected(int pad)
	{
		if (IsRemote(pad))
			return ps5::input::WiiRemotes::Instance().Connection(pad - kDualSenses) != 0;
		ps5::input::IPadSource* source = ps5::input::PadSource();
		ps5::input::PadFrame frame;
		return source && source->Frame(pad, frame) && frame.connected;
	}

	int ControllerSettings::Pad(int player, int index)
	{
		return SlotOf(PadOf(InputManager::instance().get_controller(player), index));
	}

	bool ControllerSettings::PadOffered(int player, int pad)
	{
		if (!IsRemote(pad))
			return true;
		const int type = Type(player);
		return (type == 4 || type == 3) && (PadConnected(pad) || Pad(player, 0) == pad || Pad(player, 1) == pad);
	}

	void ControllerSettings::SetPad(int player, int index, int pad)
	{
		auto emulated = InputManager::instance().get_controller(player);
		if (!emulated)
			return;
		s_remotes.players[player] = {}; // the player's own choice stays
		const auto old = PadOf(emulated, index);
		if (pad >= 0 && old && IsRemote(pad) != IsRemote(SlotOf(old)))
		{
			// a DualSense for a real Wii Remote or the other way round: other buttons, so the default mapping
			auto c = MakeNewPad(pad);
			emulated->remove_controller(old);
			emulated->add_controller(c);
			emulated->set_default_mapping(c);
			c->connect(); // a Remote's player light
			return;
		}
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
			if (const int slot = Pad(m_capturePlayer, index); hub && slot >= 0 && !IsRemote(slot) && (hub->RawButtons(slot) & ps5::input::kPadOptions))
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

	// The two mappings of an axis of an emulated stick: up and down, or left and right.
	static bool StickMappings(const EmulatedControllerPtr& emulated, int stick, int axis, uint64& first, uint64& second)
	{
		if (!emulated)
			return false;
		const auto pick = [&](uint64 up, uint64 down, uint64 left, uint64 right) {
			first = axis == 0 ? up : left;
			second = axis == 0 ? down : right;
			return true;
		};
		switch (emulated->type())
		{
		case EmulatedController::VPAD:
			return stick == 0 ? pick(VPADController::kButtonId_StickL_Up, VPADController::kButtonId_StickL_Down, VPADController::kButtonId_StickL_Left, VPADController::kButtonId_StickL_Right)
							  : pick(VPADController::kButtonId_StickR_Up, VPADController::kButtonId_StickR_Down, VPADController::kButtonId_StickR_Left, VPADController::kButtonId_StickR_Right);
		case EmulatedController::Pro:
			return stick == 0 ? pick(ProController::kButtonId_StickL_Up, ProController::kButtonId_StickL_Down, ProController::kButtonId_StickL_Left, ProController::kButtonId_StickL_Right)
							  : pick(ProController::kButtonId_StickR_Up, ProController::kButtonId_StickR_Down, ProController::kButtonId_StickR_Left, ProController::kButtonId_StickR_Right);
		case EmulatedController::Classic:
			return stick == 0 ? pick(ClassicController::kButtonId_StickL_Up, ClassicController::kButtonId_StickL_Down, ClassicController::kButtonId_StickL_Left, ClassicController::kButtonId_StickL_Right)
							  : pick(ClassicController::kButtonId_StickR_Up, ClassicController::kButtonId_StickR_Down, ClassicController::kButtonId_StickR_Left, ClassicController::kButtonId_StickR_Right);
		case EmulatedController::Wiimote:
			return stick == 0 && HasNunchuck(std::static_pointer_cast<WiimoteController>(emulated)->get_device_type()) &&
				   pick(WiimoteController::kButtonId_Nunchuck_Up, WiimoteController::kButtonId_Nunchuck_Down, WiimoteController::kButtonId_Nunchuck_Left, WiimoteController::kButtonId_Nunchuck_Right);
		default: return false;
		}
	}

	int ControllerSettings::Inverted(int player, int stick, int axis)
	{
		auto emulated = InputManager::instance().get_controller(player);
		uint64 first, second;
		if (!StickMappings(emulated, stick, axis, first, second))
			return -1;
		// -1: the button points up or left, 1: down or right, 0: neither (a face button)
		const auto direction = [&](uint64 mapping) {
			uint64 button;
			const auto pad = emulated->get_mapping_controller(mapping);
			if (!pad || !emulated->ps5_mapping_button(mapping, button))
				return 0;
			const bool dualSense = pad->api() == InputAPI::PS5Pad; // its sticks' down is positive, a real Nunchuck's up
			switch (button)
			{
			case kAxisXN: case kRotationXN: return -1;
			case kAxisXP: case kRotationXP: return 1;
			case kAxisYN: case kRotationYN: return dualSense ? -1 : 1;
			case kAxisYP: case kRotationYP: return dualSense ? 1 : -1;
			case ps5::input::kUp: case ps5::input::kLeft: return dualSense ? -1 : 0;
			case ps5::input::kDown: case ps5::input::kRight: return dualSense ? 1 : 0;
			default: return 0;
			}
		};
		const int way = direction(first) ? direction(first) : -direction(second);
		return way == 0 ? -1 : way > 0;
	}

	void ControllerSettings::Invert(int player, int stick, int axis)
	{
		auto emulated = InputManager::instance().get_controller(player);
		uint64 first, second;
		if (StickMappings(emulated, stick, axis, first, second))
			emulated->ps5_swap_mappings(first, second);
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

	// ------------------------------------------------------------------ real Wii Remotes

	bool ControllerSettings::Remotes(ps5::ui::RealRemotes& remotes)
	{
		RealRemotesView(remotes);
		for (int place = 0; place < ps5::input::WiiRemotes::kPlaces; ++place)
		{
			auto& p = remotes.places[place];
			p.player = PlayerOn(kDualSenses + place, -1);
			if (p.player < 0 || !p.connected)
				continue;
			for (int index = 0; index < kPads; ++index)
				if (const auto pad = PadOf(InputManager::instance().get_controller(p.player), index); SlotOf(pad) == kDualSenses + place)
					p.lowBattery = pad->has_low_battery();
		}
		return true;
	}

	void ControllerSettings::PairRemote(bool on) { ps5::input::WiiRemotes::Instance().Search(on); }
	void ControllerSettings::ForgetRemote(int place) { ps5::input::WiiRemotes::Instance().Forget(place); }
	void ControllerSettings::SetConsoleRadio(bool on) { AllowConsoleRadio(on); }

	namespace
	{
		constexpr int kPlayerCount = ps5::ui::IControllerSettings::kPlayers;

		// The player who gets a Remote that came; -1: nobody.
		int PlayerFor(int place, ControllerSettings& settings)
		{
			const int slot = kDualSenses + place;
			if (const int player = PlayerOn(slot, -1); player >= 0)
				return player;
			for (int player = 0; player < kPlayerCount; ++player)
				if (s_remotes.players[player].place == place)
					return player;
			const auto wii = [&](int player) { return settings.Type(player) == 4 && !IsRemote(settings.Pad(player, 0)); };
			for (int player = 0; player < kPlayerCount; ++player)
				if (const int pad = settings.Pad(player, 0); wii(player) && (pad < 0 || !settings.PadConnected(pad) || PlayerOn(pad, player) >= 0))
					return player;
			for (int player = 0; player < kPlayerCount; ++player)
				if (wii(player))
					return player;
			for (int player = 0; player < kPlayerCount; ++player)
				if (settings.Type(player) == 0)
					return player;
			return -1;
		}

		void Came(int place, ControllerSettings& settings)
		{
			const int slot = kDualSenses + place;
			const int player = PlayerFor(place, settings);
			if (player < 0)
			{
				ps5::bootlog::Line("input: real Wii Remote %d is there; every player has a controller", place + 1);
				return;
			}
			if (settings.Pad(player, 0) != slot && settings.Pad(player, 1) != slot)
			{
				RemotePlayer now{place, settings.Pad(player, 0), s_remotes.players[player].made};
				if (settings.Type(player) == 0)
				{
					settings.SetType(player, 4);
					now.dualSense = -1;
					now.made = true;
				}
				settings.SetPad(player, 0, slot);
				s_remotes.players[player] = now;
			}
			if (const auto emulated = InputManager::instance().get_controller(player))
			{
				for (const auto& c : emulated->get_controllers())
					c->connect(); // its player light
				LogPlayer(player, emulated, "a real Wii Remote came, not saved");
			}
		}

		// Gone for some seconds: the player goes on with a DualSense.
		void Went(int place, ControllerSettings& settings)
		{
			const int player = PlayerOn(kDualSenses + place, -1);
			if (player < 0 || settings.Pad(player, 0) != kDualSenses + place)
				return;
			RemotePlayer now = s_remotes.players[player];
			now.place = place;
			if (now.made)
				settings.SetType(player, 0);
			else
			{
				if (settings.Type(player) == 3 && s_remotes.extension[place] == NativeWiimoteController::Classic)
					settings.SetType(player, 4);
				settings.SetPad(player, 0, now.dualSense >= 0 && !IsRemote(now.dualSense) ? now.dualSense : player);
			}
			s_remotes.players[player] = now;
			ps5::bootlog::Line("input: player %d: real Wii Remote %d is not there; %s", player + 1, place + 1, now.made ? "the player waits for it" : "the DualSense plays until it is back");
		}

		// What is plugged into it, once it has been the same for a second.
		void Follow(int place, int player, const std::shared_ptr<NativeWiimoteController>& remote, ControllerSettings& settings)
		{
			if (!remote->ps5_is_settled())
				return;
			const int extension = remote->get_extension();
			if (extension != s_remotes.newer[place])
			{
				s_remotes.newer[place] = extension;
				s_remotes.steady[place] = 0;
			}
			if (++s_remotes.steady[place] < 5 || s_remotes.extension[place] == extension)
				return;
			const int before = std::exchange(s_remotes.extension[place], extension);
			if (before < 0 && extension == NativeWiimoteController::None && settings.Type(player) == 4 && !settings.Extension(player, 1))
				return;
			const RemotePlayer keep = s_remotes.players[player];
			const int type = extension == NativeWiimoteController::Classic ? 3 : 4;
			if (settings.Type(player) != type)
				settings.SetType(player, type);
			if (type == 4 && settings.Extension(player, 1) != (extension == NativeWiimoteController::Nunchuck))
				settings.SetExtension(player, 1, extension == NativeWiimoteController::Nunchuck);
			s_remotes.players[player] = keep;
			for (int index = 0; index < ps5::ui::IControllerSettings::kPads; ++index)
				if (const auto pad = PadOf(InputManager::instance().get_controller(player), index))
					pad->connect();
			ps5::bootlog::Line("input: player %d: real Wii Remote %d has %s", player + 1, place + 1,
							   extension == NativeWiimoteController::Nunchuck ? "a Nunchuck" : extension == NativeWiimoteController::Classic ? "a Classic Controller" : "nothing plugged in");
		}
	}

	void RemotesTick()
	{
		RemotePadsTick();
		const auto now = std::chrono::steady_clock::now();
		if (now < s_remotes.next)
			return;
		s_remotes.next = now + std::chrono::milliseconds(250);
		RealRemotesPower();
		PlayBesideGamePad();
		ControllerSettings settings;
		auto& remotes = ps5::input::WiiRemotes::Instance();
		for (int place = 0; place < ps5::input::WiiRemotes::kPlaces; ++place)
		{
			const uint32_t connection = remotes.Connection(place);
			if (connection != s_remotes.connection[place])
			{
				s_remotes.connection[place] = connection;
				s_remotes.extension[place] = s_remotes.newer[place] = -1;
				if (connection)
					Came(place, settings);
			}
			if (!connection)
			{
				if (++s_remotes.away[place] == 20) // five seconds
					Went(place, settings);
				continue;
			}
			s_remotes.away[place] = 0;
			const int player = PlayerOn(kDualSenses + place, -1);
			if (player < 0)
				continue;
			const auto emulated = InputManager::instance().get_controller(player);
			for (int index = 0; index < ps5::ui::IControllerSettings::kPads; ++index)
			{
				const auto pad = PadOf(emulated, index);
				if (SlotOf(pad) != kDualSenses + place)
					continue;
				const auto remote = std::static_pointer_cast<NativeWiimoteController>(pad);
				SetRemoteRumble(place, remote->get_settings().rumble >= 1.f);
				remote->ps5_want_motion_plus((settings.Type(player) == 4 && settings.Extension(player, 0)) || PointerWantsGyro(place));
				if (index == 0)
					Follow(place, player, remote, settings);
				break;
			}
		}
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

	bool ControllerSettings::GamePad(ps5::ui::RealGamePad& view)
	{
		RealGamePadView(view);
		return true;
	}
	void ControllerSettings::PairGamePad(bool on) { PairRealGamePad(on); }
	void ControllerSettings::ForgetGamePad() { ForgetRealGamePad(); }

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
				emulated->add_controller(MakePad(had && !IsRemote(before) ? before : player));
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
			s_remotes.players[player] = {};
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
