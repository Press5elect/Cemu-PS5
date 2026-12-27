#include <numbers>
#include "input/emulated/WiimoteController.h"

#include "input/api/Controller.h"
#include "input/api/Wiimote/NativeWiimoteController.h"
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
#include "input/api/PS5Pad/PS5PadController.h"
#endif

WiimoteController::WiimoteController(size_t player_index)
	: WPADController(player_index, kDataFormat_CORE_ACC_DPD)
{
}

void WiimoteController::set_device_type(WPADDeviceType device_type)
{
	m_device_type = device_type;
	m_data_format = get_default_data_format();
}

bool WiimoteController::is_mpls_attached()
{
	return m_device_type == kWAPDevMPLS || m_device_type == kWAPDevMPLSClassic || m_device_type == kWAPDevMPLSFreeStyle;
}

uint32 WiimoteController::get_emulated_button_flag(uint32 id) const
{
	return s_get_emulated_button_flag(id);
}

bool WiimoteController::set_default_mapping(const std::shared_ptr<ControllerBase>& controller)
{
	std::vector<std::pair<uint64, uint64>> mapping;
	switch (controller->api())
	{
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	case InputAPI::PS5Pad:
	{
		// PS5: Cemu has a Wiimote default only for a real Wii Remote (below). On the DualSense, after Cemu's
		// SDL layout where it has one: A is Circle (its A) and B is R2 (the trigger under the finger); 1 is
		// Square and 2 Cross (the buttons a sideways Wiimote plays with); + and - the touch pad's right and
		// left halves pressed, as for the GamePad; the Nunchuck's C is L1, its Z L2 and its stick the left
		// stick (up is SDL's negative Y). The D-pad as the Wiimote is held: upright when it points at the TV,
		// turned when it is held sideways (its up is the player's left). R1 shakes it and the right stick points
		// (ps5_before_read, ps5_motion), as long as no button here is mapped to them. Home stays unmapped: the PS button never reaches a title.
		mapping =
		{
			{kButtonId_A, kButton1},
			{kButtonId_B, kTriggerYP},
			{kButtonId_1, kButton2},
			{kButtonId_2, kButton0},

			{kButtonId_Plus, kButton16},
			{kButtonId_Minus, kButton15},

			{kButtonId_Nunchuck_C, kButton4},
			{kButtonId_Nunchuck_Z, kTriggerXP},

			{kButtonId_Nunchuck_Up, kAxisYN},
			{kButtonId_Nunchuck_Down, kAxisYP},
			{kButtonId_Nunchuck_Left, kAxisXN},
			{kButtonId_Nunchuck_Right, kAxisXP},
		};
		const bool upright = !ps5_sideways();
		if (upright)
		{
			mapping.emplace_back(kButtonId_Up, kButton10);
			mapping.emplace_back(kButtonId_Down, kButton11);
			mapping.emplace_back(kButtonId_Left, kButton12);
			mapping.emplace_back(kButtonId_Right, kButton13);
		}
		else
		{
			mapping.emplace_back(kButtonId_Up, kButton12);	  // the pad's left
			mapping.emplace_back(kButtonId_Down, kButton13);  // the pad's right
			mapping.emplace_back(kButtonId_Left, kButton11);  // the pad's down
			mapping.emplace_back(kButtonId_Right, kButton10); // the pad's up
		}
		break;
	}
#endif
	case InputAPI::Wiimote: {
		const auto sdl_controller = std::static_pointer_cast<NativeWiimoteController>(controller);
		mapping =
		{
			{kButtonId_A, kWiimoteButton_A},
			{kButtonId_B, kWiimoteButton_B},
			{kButtonId_1, kWiimoteButton_One},
			{kButtonId_2, kWiimoteButton_Two},

			{kButtonId_Home, kWiimoteButton_Home},

			{kButtonId_Plus, kWiimoteButton_Plus},
			{kButtonId_Minus, kWiimoteButton_Minus},

			{kButtonId_Up, kWiimoteButton_Up},
			{kButtonId_Down, kWiimoteButton_Down},
			{kButtonId_Left, kWiimoteButton_Left},
			{kButtonId_Right, kWiimoteButton_Right},

			{kButtonId_Nunchuck_Z, kWiimoteButton_Z},
			{kButtonId_Nunchuck_C, kWiimoteButton_C},

			{kButtonId_Nunchuck_Up, kAxisYP},
			{kButtonId_Nunchuck_Down, kAxisYN},
			{kButtonId_Nunchuck_Left, kAxisXN},
			{kButtonId_Nunchuck_Right, kAxisXP},
		};
	}
	}

	bool mapping_updated = false;
	std::for_each(mapping.cbegin(), mapping.cend(), [this, &controller, &mapping_updated](const auto& m)
		{
			if (m_mappings.find(m.first) == m_mappings.cend())
			{
				set_mapping(m.first, controller, m.second);
				mapping_updated = true;
			}
		});

	return mapping_updated;
}

glm::vec2 WiimoteController::get_axis() const
{
	const auto left = get_axis_value(kButtonId_Nunchuck_Left);
	const auto right = get_axis_value(kButtonId_Nunchuck_Right);

	const auto up = get_axis_value(kButtonId_Nunchuck_Up);
	const auto down = get_axis_value(kButtonId_Nunchuck_Down);

	glm::vec2 result;
	result.x = (left > right) ? -left : right;
	result.y = (up > down) ? up : -down;
	return result;
}

glm::vec2 WiimoteController::get_rotation() const
{
	return {};
}

glm::vec2 WiimoteController::get_trigger() const
{
	return {};
}

void WiimoteController::load(const pugi::xml_node& node)
{
	base_type::load(node);

	if (const auto value = node.child("device_type"))
		m_device_type = ConvertString<WPADDeviceType>(value.child_value());
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	// PS5: the format of that device. Without it a Nunchuck read from the file has no stick and no C and Z in a
	// game that uses WPADRead, until the game sets a format.
	m_data_format = get_default_data_format();
	if (const auto value = node.child("ps5_sideways"))
		m_ps5_sideways = ConvertString<int>(value.child_value()) != 0;
#endif
}

void WiimoteController::save(pugi::xml_node& node)
{
	base_type::save(node);

	node.append_child("device_type").append_child(pugi::node_pcdata).set_value(fmt::format("{}", (int)m_device_type).c_str());
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	if (m_ps5_sideways >= 0)
		node.append_child("ps5_sideways").append_child(pugi::node_pcdata).set_value(m_ps5_sideways ? "1" : "0");
#endif
}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
bool WiimoteController::ps5_sideways() const
{
	if (m_device_type == kWAPDevFreestyle || m_device_type == kWAPDevMPLSFreeStyle)
		return false;
	return m_ps5_sideways != 0;
}

void WiimoteController::ps5_before_read()
{
	std::shared_lock lock(m_mutex);
	bool stick = true, centre = true, shake = true;
	for (const auto& [id, mapping] : m_mappings)
	{
		stick = stick && mapping.button != kRotationXP && mapping.button != kRotationXN && mapping.button != kRotationYP && mapping.button != kRotationYN;
		centre = centre && mapping.button != kButton9; // R3
		shake = shake && mapping.button != kButton5;   // R1
	}
	m_ps5_shakeFree = shake;
	for (const auto& controller : m_controllers)
		if (controller->api() == InputAPI::PS5Pad)
			std::static_pointer_cast<PS5PadController>(controller)->UseAsPointer(stick, centre);
}

// Cemu takes a gamepad's motion as it is, and a real Wii Remote's turned into KPAD's axes: lying flat a gamepad
// gives +1 G along Y, a Wii Remote -1 (WiimoteControllerProvider.cpp). getVPADAccelerometer turns the first into
// the second. Held sideways, the Wii Remote's own right is away from the player and its back is the player's right.
void WiimoteController::ps5_motion(KPADStatus_t& status)
{
	{
		// A real Wii Remote is a real Wii Remote: KPADRead's own values are right, held sideways as well
		std::shared_lock lock(m_mutex);
		if (std::any_of(m_controllers.begin(), m_controllers.end(), [](const auto& c) { return c->api() == InputAPI::Wiimote; }))
			return;
	}
	glm::vec3 acc(0.f, -1.f, 0.f); // lying still, with Use motion off
	float speed = 0.f;
	bool shaken = false;
	if (has_motion())
	{
		auto sample = get_motion_data();
		sample.getVPADAccelerometer(&acc[0]);
		speed = sample.getVPADAccAcceleration();
		if (ps5_sideways())
			acc = {-acc.z, acc.y, acc.x};
	}
	if (m_ps5_shakeFree)
	{
		std::shared_lock lock(m_mutex);
		for (const auto& controller : m_controllers)
			shaken = shaken || (controller->api() == InputAPI::PS5Pad && controller->get_state().buttons.GetButtonState(kButton5));
	}
	if (shaken)
	{
		// six times a second, to 3 G: past what games ask of a shake, below the 3.4 G a Wii Remote can tell
		const double t = std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
		const float g = 2.f * static_cast<float>(std::sin(std::fmod(t, 1.0) * 6.0 * 2.0 * std::numbers::pi));
		acc += glm::vec3(g, g, g);
		speed = glm::length(acc - m_ps5_acc);
	}
	m_ps5_acc = acc;
	status.acc.x = acc.x;
	status.acc.y = acc.y;
	status.acc.z = acc.z;
	status.acc_value = glm::length(acc);
	status.acc_speed = speed;
	status.accVertical.x = std::min(1.0f, std::abs(acc.x + acc.y));
	status.accVertical.y = std::min(std::max(-1.0f, -acc.z), 1.0f);
}
#endif

uint32 WiimoteController::s_get_emulated_button_flag(uint32 id)
{
	switch (id)
	{
		case kButtonId_A:
			return kWPADButton_A;
		case kButtonId_B:
			return kWPADButton_B;
		case kButtonId_1:
			return kWPADButton_1;
		case kButtonId_2:
			return kWPADButton_2;

		case kButtonId_Plus:
			return kWPADButton_Plus;
		case kButtonId_Minus:
			return kWPADButton_Minus;
		case kButtonId_Home:
			return kWPADButton_Home;

		case kButtonId_Up:
			return kWPADButton_Up;
		case kButtonId_Down:
			return kWPADButton_Down;
		case kButtonId_Left:
			return kWPADButton_Left;
		case kButtonId_Right:
			return kWPADButton_Right;

		case kButtonId_Nunchuck_Z:
			return kWPADButton_Z;
		case kButtonId_Nunchuck_C:
			return kWPADButton_C;
	}

	return 0;
}

std::string_view WiimoteController::get_button_name(ButtonId id)
{
	switch (id)
	{
	case kButtonId_A: return "A";
	case kButtonId_B: return "B";
	case kButtonId_1: return "1";
	case kButtonId_2: return "2";

	case kButtonId_Home: return TR_NOOP("home");
	case kButtonId_Plus: return "+";
	case kButtonId_Minus: return "-";

	case kButtonId_Up: return TR_NOOP("up");
	case kButtonId_Down: return TR_NOOP("down");
	case kButtonId_Left: return TR_NOOP("left");
	case kButtonId_Right: return TR_NOOP("right");

	case kButtonId_Nunchuck_Z: return "Z";
	case kButtonId_Nunchuck_C: return "C";

	case kButtonId_Nunchuck_Up: return TR_NOOP("up");
	case kButtonId_Nunchuck_Down: return TR_NOOP("down");
	case kButtonId_Nunchuck_Left: return TR_NOOP("left");
	case kButtonId_Nunchuck_Right: return TR_NOOP("right");

	default:
		return "";
	}
}


