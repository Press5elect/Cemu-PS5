#include "input/emulated/ClassicController.h"

#include "input/api/Controller.h"
#ifdef HAS_SDL
#include "input/api/SDL/SDLController.h"
#endif
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
#include "input/api/Wiimote/WiimoteMessages.h" // PS5: a real Classic Controller's buttons
#endif

ClassicController::ClassicController(size_t player_index)
	: WPADController(player_index, kDataFormat_CLASSIC)
{
}

uint32 ClassicController::get_emulated_button_flag(uint32 id) const
{
	return s_get_emulated_button_flag(id);
}

uint32 ClassicController::s_get_emulated_button_flag(uint32 id)
{
	switch (id)
	{
	case kButtonId_A:
		return kCLButton_A;
	case kButtonId_B:
		return kCLButton_B;
	case kButtonId_X:
		return kCLButton_X;
	case kButtonId_Y:
		return kCLButton_Y;

	case kButtonId_Plus:
		return kCLButton_Plus;
	case kButtonId_Minus:
		return kCLButton_Minus;

	case kButtonId_Up:
		return kCLButton_Up;
	case kButtonId_Down:
		return kCLButton_Down;
	case kButtonId_Left:
		return kCLButton_Left;
	case kButtonId_Right:
		return kCLButton_Right;

	case kButtonId_L:
		return kCLButton_L;
	case kButtonId_ZL:
		return kCLButton_ZL;
	case kButtonId_R:
		return kCLButton_R;
	case kButtonId_ZR:
		return kCLButton_ZR;
	}

	return 0;
}

std::string_view ClassicController::get_button_name(ButtonId id)
{
	switch (id)
	{
	case kButtonId_A: return "A";
	case kButtonId_B: return "B";
	case kButtonId_X: return "X";
	case kButtonId_Y: return "Y";
	case kButtonId_L: return "L";
	case kButtonId_R: return "R";
	case kButtonId_ZL: return "ZL";
	case kButtonId_ZR: return "ZR";

	case kButtonId_Plus: return "+";
	case kButtonId_Minus: return "-";
	case kButtonId_Home: return TR_NOOP("home");

	case kButtonId_Up: return TR_NOOP("up");
	case kButtonId_Down: return TR_NOOP("down");
	case kButtonId_Left: return TR_NOOP("left");
	case kButtonId_Right: return TR_NOOP("right");

	case kButtonId_StickL_Up: return TR_NOOP("up");
	case kButtonId_StickL_Down: return TR_NOOP("down");
	case kButtonId_StickL_Left: return TR_NOOP("left");
	case kButtonId_StickL_Right: return TR_NOOP("right");

	case kButtonId_StickR_Up: return TR_NOOP("up");
	case kButtonId_StickR_Down: return TR_NOOP("down");
	case kButtonId_StickR_Left: return TR_NOOP("left");
	case kButtonId_StickR_Right: return TR_NOOP("right");

	default:
		return "";
	}
}

glm::vec2 ClassicController::get_axis() const
{
	const auto left = get_axis_value(kButtonId_StickL_Left);
	const auto right = get_axis_value(kButtonId_StickL_Right);

	const auto up = get_axis_value(kButtonId_StickL_Up);
	const auto down = get_axis_value(kButtonId_StickL_Down);

	glm::vec2 result;
	result.x = (left > right) ? -left : right;
	result.y = (up > down) ? up : -down;
	return length(result) > 1.0f ? normalize(result) : result;
}

glm::vec2 ClassicController::get_rotation() const
{
	const auto left = get_axis_value(kButtonId_StickR_Left);
	const auto right = get_axis_value(kButtonId_StickR_Right);

	const auto up = get_axis_value(kButtonId_StickR_Up);
	const auto down = get_axis_value(kButtonId_StickR_Down);

	glm::vec2 result;
	result.x = (left > right) ? -left : right;
	result.y = (up > down) ? up : -down;
	return length(result) > 1.0f ? normalize(result) : result;
}

glm::vec2 ClassicController::get_trigger() const
{
	const auto left = get_axis_value(kButtonId_ZL);
	const auto right = get_axis_value(kButtonId_ZR);
	return { left, right };
}

bool ClassicController::set_default_mapping(const std::shared_ptr<ControllerBase>& controller)
{
	std::vector<std::pair<uint64, uint64>> mapping;
	switch (controller->api())
	{
#ifdef HAS_SDL
	case InputAPI::SDLController: {
		const auto sdl_controller = std::static_pointer_cast<SDLController>(controller);
		if (sdl_controller->get_guid() == SDLController::kLeftJoyCon)
		{
			mapping =
			{
				{kButtonId_L, kButton9},
				{kButtonId_ZL, kTriggerXP},

				{kButtonId_Minus, kButton4},

				{kButtonId_Up, kButton11},
				{kButtonId_Down, kButton12},
				{kButtonId_Left, kButton13},
				{kButtonId_Right, kButton14},

				{kButtonId_StickL_Up, kAxisYN},
				{kButtonId_StickL_Down, kAxisYP},
				{kButtonId_StickL_Left, kAxisXN},
				{kButtonId_StickL_Right, kAxisXP},
			};
		}
		else if (sdl_controller->get_guid() == SDLController::kRightJoyCon)
		{
			mapping =
			{
				{kButtonId_A, kButton0},
				{kButtonId_B, kButton1},
				{kButtonId_X, kButton2},
				{kButtonId_Y, kButton3},

				{kButtonId_R, kButton10},
				{kButtonId_ZR, kTriggerYP},

				{kButtonId_Plus, kButton6},

				{kButtonId_StickR_Up, kRotationYN},
				{kButtonId_StickR_Down, kRotationYP},
				{kButtonId_StickR_Left, kRotationXN},
				{kButtonId_StickR_Right, kRotationXP},
			};
		}
		else
		{
			mapping =
			{
				{kButtonId_A, kButton1},
				{kButtonId_B, kButton0},
				{kButtonId_X, kButton3},
				{kButtonId_Y, kButton2},

				{kButtonId_L, kButton9},
				{kButtonId_R, kButton10},
				{kButtonId_ZL, kTriggerXP},
				{kButtonId_ZR, kTriggerYP},

				{kButtonId_Plus, kButton6},
				{kButtonId_Minus, kButton4},

				{kButtonId_Up, kButton11},
				{kButtonId_Down, kButton12},
				{kButtonId_Left, kButton13},
				{kButtonId_Right, kButton14},

				{kButtonId_StickL_Up, kAxisYN},
				{kButtonId_StickL_Down, kAxisYP},
				{kButtonId_StickL_Left, kAxisXN},
				{kButtonId_StickL_Right, kAxisXP},

				{kButtonId_StickR_Up, kRotationYN},
				{kButtonId_StickR_Down, kRotationYP},
				{kButtonId_StickR_Left, kRotationXN},
				{kButtonId_StickR_Right, kRotationXP},
			};
		}
		break;
	}
#endif
	case InputAPI::XInput:
	{
		mapping =
		{
			{kButtonId_A, kButton13},
			{kButtonId_B, kButton12},
			{kButtonId_X, kButton15},
			{kButtonId_Y, kButton14},

			{kButtonId_L, kButton8},
			{kButtonId_R, kButton9},
			{kButtonId_ZL, kTriggerXP},
			{kButtonId_ZR, kTriggerYP},

			{kButtonId_Plus, kButton4},
			{kButtonId_Minus, kButton5},

			{kButtonId_Up, kButton0},
			{kButtonId_Down, kButton1},
			{kButtonId_Left, kButton2},
			{kButtonId_Right, kButton3},

			{kButtonId_StickL_Up, kAxisYP},
			{kButtonId_StickL_Down, kAxisYN},
			{kButtonId_StickL_Left, kAxisXN},
			{kButtonId_StickL_Right, kAxisXP},

			{kButtonId_StickR_Up, kRotationYP},
			{kButtonId_StickR_Down, kRotationYN},
			{kButtonId_StickR_Left, kRotationXN},
			{kButtonId_StickR_Right, kRotationXP},
		};
		
		break;
	}
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	case InputAPI::Wiimote: // PS5: a Classic Controller plugged into a real Wii Remote, button for button
	{
		const auto button = [](uint64 id) { return static_cast<uint64>(kHighestWiimote) + id; };
		mapping =
		{
			{kButtonId_A, button(kClassicButton_A)},
			{kButtonId_B, button(kClassicButton_B)},
			{kButtonId_X, button(kClassicButton_X)},
			{kButtonId_Y, button(kClassicButton_Y)},

			{kButtonId_L, button(kClassicButton_L)},
			{kButtonId_R, button(kClassicButton_R)},
			{kButtonId_ZL, button(kClassicButton_ZL)},
			{kButtonId_ZR, button(kClassicButton_ZR)},

			{kButtonId_Plus, button(kClassicButton_Plus)},
			{kButtonId_Minus, button(kClassicButton_Minus)},
			{kButtonId_Home, button(kClassicButton_Home)},

			{kButtonId_Up, button(kClassicButton_Up)},
			{kButtonId_Down, button(kClassicButton_Down)},
			{kButtonId_Left, button(kClassicButton_Left)},
			{kButtonId_Right, button(kClassicButton_Right)},

			{kButtonId_StickL_Up, kAxisYP},
			{kButtonId_StickL_Down, kAxisYN},
			{kButtonId_StickL_Left, kAxisXN},
			{kButtonId_StickL_Right, kAxisXP},

			{kButtonId_StickR_Up, kRotationYP},
			{kButtonId_StickR_Down, kRotationYN},
			{kButtonId_StickR_Left, kRotationXN},
			{kButtonId_StickR_Right, kRotationXP},
		};
		break;
	}
	case InputAPI::PS5Pad:
	{
		// PS5: Cemu's SDL layout for the Classic Controller on the DualSense (the SDL case above, as the Pro
		// Controller's PS5Pad case: Circle is A, Cross is B, Triangle is X, Square is Y; + and - the touch
		// pad's right and left halves pressed; ps5::input::PadButton's numbers)
		mapping =
		{
			{kButtonId_A, kButton1},
			{kButtonId_B, kButton0},
			{kButtonId_X, kButton3},
			{kButtonId_Y, kButton2},

			{kButtonId_L, kButton4},
			{kButtonId_R, kButton5},
			{kButtonId_ZL, kTriggerXP},
			{kButtonId_ZR, kTriggerYP},

			{kButtonId_Plus, kButton16},
			{kButtonId_Minus, kButton15},

			{kButtonId_Up, kButton10},
			{kButtonId_Down, kButton11},
			{kButtonId_Left, kButton12},
			{kButtonId_Right, kButton13},

			{kButtonId_StickL_Up, kAxisYN},
			{kButtonId_StickL_Down, kAxisYP},
			{kButtonId_StickL_Left, kAxisXN},
			{kButtonId_StickL_Right, kAxisXP},

			{kButtonId_StickR_Up, kRotationYN},
			{kButtonId_StickR_Down, kRotationYP},
			{kButtonId_StickR_Left, kRotationXN},
			{kButtonId_StickR_Right, kRotationXP},
		};
		break;
	}
#endif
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