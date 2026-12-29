#pragma once

#include "input/api/Controller.h"
#include "input/api/Wiimote/WiimoteControllerProvider.h"

// todo: find better name because of emulated nameclash
class NativeWiimoteController : public Controller<WiimoteControllerProvider>
{
public:
	NativeWiimoteController(size_t index);

	enum Extension
	{
		None,
		Nunchuck,
		Classic,
		MotionPlus,
	};
	
	std::string_view api_name() const override
	{
		static_assert(to_string(InputAPI::Wiimote) == "Wiimote");
		return to_string(InputAPI::Wiimote);
	}
	InputAPI::Type api() const override { return InputAPI::Wiimote; }

	void save(pugi::xml_node& node) override;
	void load(const pugi::xml_node& node) override;

	bool connect() override;
	bool is_connected() override;

	void set_player_index(size_t player_index);

	Extension get_extension() const;
	bool is_mpls_attached() const;

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	void ps5_want_motion_plus(bool want) { m_provider->ps5_want_motion_plus(m_index, want); } // PS5
	bool ps5_is_settled() const; // PS5: what is plugged into it is known
	// PS5: what the frontend's cursor needs (frontend/RemotePads.cpp). False: the Remote is not there.
	struct PS5Sample
	{
		uint16 buttons = 0; // a bit for each kWiimoteButton_
		bool seen = false;	// the sensor bar
		glm::vec2 position{};
		bool gyro = false;
		std::array<float, 3> speed{}; // as motionplus::Reading's
		float roll = 0.f;
		bool tilt = false; // the accelerometer's calibration is known
		float pitch = 0.f;
	};
	bool ps5_sample(PS5Sample& sample);
	void ps5_rumble(bool on) { m_provider->set_rumble(m_index, on); }
	// While a menu or keyboard of the frontend's is over the game, the game sees no button; after it, none that is still
	// held from there. HOME is the In-Game Menu's while a game runs.
	static void ps5_game(bool runs, bool menu);
#endif

	ControllerState raw_state() override;

	bool has_position() override;
	glm::vec2 get_position() override;
	glm::vec2 get_prev_position() override;
	PositionVisibility GetPositionVisibility() override;
	
	bool has_motion() override { return true; }
	bool has_rumble() override { return true; }

	bool has_battery() override { return true; }
	bool has_low_battery() override;
	
	void start_rumble() override;
	void stop_rumble() override;

	MotionSample get_motion_sample() override;
	MotionSample get_nunchuck_motion_sample() const;

	std::string get_button_name(uint64 button) const override;

	uint32 get_packet_delay();
	void set_packet_delay(uint32 delay);

private:
	size_t m_index;
	size_t m_player_index = 0;
	uint32 m_packet_delay = WiimoteControllerProvider::kDefaultPacketDelay;
};

