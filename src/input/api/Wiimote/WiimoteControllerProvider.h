#pragma once

#include "input/motion/MotionHandler.h"
#include "input/api/Wiimote/WiimoteDevice.h"
#include "input/api/Wiimote/WiimoteMessages.h"

#include "input/api/ControllerProvider.h"
#include "input/api/ControllerState.h"

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
#include "platform/ps5/input/WiiMotionPlus.h" // PS5: Cemu detects a MotionPlus and does not read it
#endif

#include <list>
#include <variant>
#include <boost/ptr_container/ptr_vector.hpp>

#define WIIMOTE_DEBUG 1

class WiimoteControllerProvider : public ControllerProviderBase
{
	friend class WiimoteController;
public:
	constexpr static uint32 kDefaultPacketDelay = 25;

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	WiimoteControllerProvider(); // PS5: no thread runs until there is a Remote
	// PS5: whether the game's controller has a MotionPlus: only then the real one is turned on.
	void ps5_want_motion_plus(size_t index, bool want);
#else
	WiimoteControllerProvider() = default;
#endif
	~WiimoteControllerProvider();

	inline static InputAPI::Type kAPIType = InputAPI::Wiimote;
	InputAPI::Type api() const override { return kAPIType; }

	std::vector<std::shared_ptr<ControllerBase>> get_controllers() override;

	bool is_connected(size_t index);
	bool is_registered_device(size_t index);
	void set_rumble(size_t index, bool state);
	void request_status(size_t index);
	void set_led(size_t index, size_t player_index);

	uint32 get_packet_delay(size_t index);
	void set_packet_delay(size_t index, uint32 delay);

	struct WiimoteState
	{
		uint16 buttons = 0;
		uint8 flags = 0;
		uint8 battery_level = 0;

		glm::vec3 m_acceleration{}, m_prev_acceleration{};
		float m_roll = 0;

		std::chrono::high_resolution_clock::time_point m_last_motion_timestamp{};
		MotionSample motion_sample{};
		WiiUMotionHandler motion_handler{};

		bool m_calibrated = false;
		Calibration m_calib_acceleration{};

		struct IRCamera
		{
			IRMode mode = kIRDisabled;
			std::array<IRDot, 4> dots{}, prev_dots{};

			glm::vec2 position{}, m_prev_position{};
			PositionVisibility m_positionVisibility;
			glm::vec2 middle {};
			float distance = 0;
			std::pair<sint32, sint32> indices{ 0,1 };
		}ir_camera{};

		std::optional<MotionPlusData> m_motion_plus;
		std::variant<std::monostate, NunchuckData, ClassicData> m_extension{};
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)

		// PS5: the MotionPlus: how far it is, what it was turned on as, and its last speed
		struct
		{
			ps5::input::motionplus::Phase phase{};
			std::chrono::steady_clock::time_point since{}, measured{};
			std::array<float, 3> speed{};
			int tries = 0, differs = 0;
			bool asked = false, fresh = false, said = false, touched = false;
			bool runs() const { return phase == ps5::input::motionplus::Phase::On; }
			bool switching() const { return phase == ps5::input::motionplus::Phase::Starting || phase == ps5::input::motionplus::Phase::Stopping; }
		} ps5_mp;
		int ps5_calibration_tries = 0; // the Nunchuck's, asked for again when it did not come
#endif
	};
	WiimoteState get_state(size_t index);
	

private:
	std::atomic_bool m_threadsRunning{false};
	std::thread m_reader_thread, m_writer_thread;
	std::shared_mutex m_device_mutex;

	std::thread m_connectionThread;
	std::mutex m_connectionMutex;
    std::condition_variable m_connectionCond;
	std::vector<WiimoteDevicePtr> m_connectedDevices;
	std::mutex m_connectedDeviceMutex;
	struct Wiimote
	{
		Wiimote(WiimoteDevicePtr device)
			: device(std::move(device)) {}

		WiimoteDevicePtr device;
		std::atomic_bool rumble = false;

		std::shared_mutex mutex;
		WiimoteState state{};

		std::atomic_uint32_t data_delay = kDefaultPacketDelay;
		std::chrono::high_resolution_clock::time_point data_ts{};
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)

		std::atomic_bool ps5_want_mp = false;
		std::chrono::steady_clock::time_point ps5_asked{}; // PS5: the reader's last question for its status
		// PS5: the command whose answer is waited for before the next is sent (0: none), and what came of them, for the log
		std::atomic<uint8> ps5_waits = 0;
		std::chrono::steady_clock::time_point ps5_sent{};
		std::atomic<uint32> ps5_answered = 0, ps5_refused = 0, ps5_unanswered = 0, ps5_slowest = 0;
		std::atomic<uint32> ps5_silent = 0; // how many in a row were not answered
		std::atomic<uint8> ps5_type = kDataCore; // the reports it was last set to send
		std::atomic_bool ps5_seen = false; // a light of a sensor bar
		int ps5_reports = 0;
#endif
	};
	boost::ptr_vector<Wiimote> m_wiimotes;

	std::list<std::pair<size_t,std::vector<uint8>>> m_write_queue;
	std::mutex m_writer_mutex;
	std::condition_variable m_writer_cond;

	void StartThreads();
	void StopThreads();
	void FindDevices();
	void RefreshControllers();

	void reader_thread();
	void writer_thread();
	void connectionThread();

	void calibrate(size_t index);
	IRMode set_ir_camera(size_t index, bool state);

	void send_packet(size_t index, std::vector<uint8> data);
	void send_read_packet(size_t index, MemoryType type, RegisterAddress address, uint16 size);
	void send_write_packet(size_t index, MemoryType type, RegisterAddress address, const std::vector<uint8>& data);

	void parse_acceleration(WiimoteState& wiimote_state, const uint8*& data);

	void rotate_ir(WiimoteState& wiimote_state);
	void calculate_ir_position(WiimoteState& wiimote_state);
	int parse_ir(WiimoteState& wiimote_state, const uint8* data);

	void request_extension(size_t index);
	void detect_motion_plus(size_t index);
	void set_motion_plus(size_t index, bool state);

	void update_report_type(size_t index);

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	// PS5: Cemu's index is the Remote's place (platform/ps5/input/WiiRemotes.h), so paired Remotes keep their players when they come back
	void ps5_place_devices(const std::vector<WiimoteDevicePtr>& devices);
	void ps5_answer(size_t index, uint8 command, bool refused);
	void ps5_ask_again();
	bool ps5_motion_plus_read(size_t index, WiimoteState& state, bool failed, const uint8* address, bool& update_report);
	void ps5_motion_plus_step(size_t index, WiimoteState& state, bool& update_report);
	void ps5_motion_plus_begin(size_t index, WiimoteState& state);
	void ps5_motion_plus_end(size_t index, WiimoteState& state);
	std::array<std::atomic<uint8>, 4> m_ps5_led{};
	std::array<std::atomic_bool, 4> m_ps5_without_mp{}; // the Remote there did not take its MotionPlus being used
	uint32 m_ps5_changes = 0; // the reader's: the changes of the places it has seen
#endif
};



