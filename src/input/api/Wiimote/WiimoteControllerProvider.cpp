#include "input/api/Wiimote/WiimoteControllerProvider.h"
#include "input/api/Wiimote/NativeWiimoteController.h"
#include "input/api/Wiimote/WiimoteMessages.h"

#ifdef HAS_HIDAPI
#include "input/api/Wiimote/hidapi/HidapiWiimote.h"
#endif
#ifdef HAS_BLUEZ
#include "input/api/Wiimote/l2cap/L2CapWiimote.h"
#endif

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
#include "input/api/Wiimote/ps5/PS5Wiimote.h"
namespace ps5::bootlog
{
	void Line(const char* format, ...); // platform/ps5/diag/bootlog.h
}
#endif

#include <numbers>
#include <queue>

void WiimoteControllerProvider::StartThreads()
{
	if (!m_threadsRunning.exchange(true))
	{
		FindDevices(); // get controller list immediately so it's available when StartThreads() returns (as it is called by get_controllers initially)
		m_reader_thread = std::thread(&WiimoteControllerProvider::reader_thread, this);
		m_writer_thread = std::thread(&WiimoteControllerProvider::writer_thread, this);
#if !defined(__PROSPERO__) && !defined(CEMU_GUEST_TEST_HOST)
		m_connectionThread = std::thread(&WiimoteControllerProvider::connectionThread, this);
#endif // PS5: the places say when a Remote comes or goes
	}
}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
WiimoteControllerProvider::WiimoteControllerProvider()
{
	ps5::input::WiiRemotes::Instance().OnRemote([this] { StartThreads(); });
}
#endif

WiimoteControllerProvider::~WiimoteControllerProvider()
{
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	ps5::input::WiiRemotes::Instance().OnRemote({});
#endif
	StopThreads();
}

void WiimoteControllerProvider::StopThreads()
{
	if (m_threadsRunning.exchange(false))
	{
		{
			std::scoped_lock lock(m_writer_mutex); 
			m_writer_cond.notify_all();
		}

		{
			std::scoped_lock lock(m_connectionMutex);
			m_connectionCond.notify_all();
		}
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		ps5::input::WiiRemotes::Instance().Wake(); // PS5: the reader waits there
#endif

		if (m_writer_thread.joinable())
		{
			m_writer_thread.join();
		}

		if (m_reader_thread.joinable())
		{
			m_reader_thread.join();
		}

		if (m_connectionThread.joinable())
		{
			m_connectionThread.join();
		}
	}
}

std::vector<std::shared_ptr<ControllerBase>> WiimoteControllerProvider::get_controllers()
{
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	if (!m_threadsRunning && PS5Wiimote::get_devices().empty())
		return {}; // PS5: OnRemote starts them
#endif
	StartThreads();
	RefreshControllers();

	std::scoped_lock lock(m_device_mutex);
	std::vector<std::shared_ptr<ControllerBase>> result;
	result.reserve(m_wiimotes.size());
	for (size_t i = 0; i < m_wiimotes.size(); ++i)
	{
		result.emplace_back(std::make_shared<NativeWiimoteController>(i));
	}

	return result;
}

void WiimoteControllerProvider::RefreshControllers()
{
	m_connectedDeviceMutex.lock();
	auto devices = m_connectedDevices;
	m_connectedDeviceMutex.unlock();
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	ps5_place_devices(devices);
	return;
#endif

	std::scoped_lock lock(m_device_mutex);

	for (auto& device : devices)
	{
		const auto writeable = device->write_data({kStatusRequest, 0x00});
        if (!writeable)
            continue;

		bool isDuplicate = false;
		ssize_t lowestReplaceableIndex = -1;
		for (ssize_t i = m_wiimotes.size() - 1; i >= 0; --i)
		{
			const auto& wiimoteDevice = m_wiimotes[i].device;
			if (wiimoteDevice)
			{
				if (*wiimoteDevice == *device)
				{
					isDuplicate = true;
					break;
				}
				continue;
			}

			lowestReplaceableIndex = i;
		}
		if (isDuplicate)
			continue;
		if (lowestReplaceableIndex != -1)
			m_wiimotes.replace(lowestReplaceableIndex, std::make_unique<Wiimote>(device));
		else
			m_wiimotes.push_back(std::make_unique<Wiimote>(device));
	}
}

bool WiimoteControllerProvider::is_connected(size_t index)
{
	std::shared_lock lock(m_device_mutex);
	return index < m_wiimotes.size() && m_wiimotes[index].device;
}

bool WiimoteControllerProvider::is_registered_device(size_t index)
{
	std::shared_lock lock(m_device_mutex);
	return index < m_wiimotes.size();
}

void WiimoteControllerProvider::set_rumble(size_t index, bool state)
{
	std::shared_lock lock(m_device_mutex);
	if (index >= m_wiimotes.size())
		return;
	
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	// PS5: only a change is sent, as the motor's own report: a status request's answer sets the whole Remote up again
	if (m_wiimotes[index].rumble.exchange(state) != state)
	{
		lock.unlock();
		// The motor is for this moment: ahead of what waits, and one report of it at most.
		std::unique_lock writer_lock(m_writer_mutex);
		std::erase_if(m_write_queue, [index](const auto& packet) { return packet.first == index && packet.second[0] == kRumble; });
		m_write_queue.emplace_front(index, std::vector<uint8>{kRumble, 0x00});
		m_writer_cond.notify_one();
	}
	return;
#endif
	m_wiimotes[index].rumble = state;
	lock.unlock();

	send_packet(index, { kStatusRequest, 0x00 });
}

void WiimoteControllerProvider::request_status(size_t index)
{
	send_packet(index, {kStatusRequest, 0x00});
}

void WiimoteControllerProvider::set_led(size_t index, size_t player_index)
{
	uint8 mask = 0;
	mask |= 1 << (4 + (player_index % 4));
	if (player_index >= 4)
		mask |= 1 << (4 + ((player_index - 3) % 4));
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	if (index < m_ps5_led.size())
		m_ps5_led[index] = mask; // PS5: for when it comes, or comes back
#endif
	send_packet(index, {kLED, mask});
}

uint32 WiimoteControllerProvider::get_packet_delay(size_t index)
{
	std::shared_lock lock(m_device_mutex);
	if (index < m_wiimotes.size())
	{
		return m_wiimotes[index].data_delay;
	}

	return kDefaultPacketDelay;
}

void WiimoteControllerProvider::set_packet_delay(size_t index, uint32 delay)
{
	std::shared_lock lock(m_device_mutex);
	if (index < m_wiimotes.size())
	{
		m_wiimotes[index].data_delay = delay;
	}
}

WiimoteControllerProvider::WiimoteState WiimoteControllerProvider::get_state(size_t index)
{
	std::shared_lock lock(m_device_mutex);
	if (index < m_wiimotes.size())
	{
		std::shared_lock data_lock(m_wiimotes[index].mutex);
		return m_wiimotes[index].state;
	}

	return {};
}

void WiimoteControllerProvider::FindDevices()
{
	std::vector<WiimoteDevicePtr> devices;
#ifdef HAS_HIDAPI
	const auto& hidDevices = HidapiWiimote::get_devices();
	std::ranges::move(hidDevices, std::back_inserter(devices));
#endif
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	devices = PS5Wiimote::get_devices();
#endif
#ifdef HAS_BLUEZ
	const auto& l2capDevices = L2CapWiimote::get_devices();
	std::ranges::move(l2capDevices, std::back_inserter(devices));
#endif
	std::scoped_lock lock(m_connectedDeviceMutex);
	m_connectedDevices = std::move(devices);
}

void WiimoteControllerProvider::connectionThread()
{
	SetThreadName("Wiimote-connect");
	while (m_threadsRunning.load(std::memory_order_relaxed))
	{
		std::unique_lock<std::mutex> lock(m_connectionMutex);
		if (m_connectionCond.wait_for(lock, std::chrono::seconds(2), [this]() { return !m_threadsRunning.load(std::memory_order_relaxed); }))
			return;
		lock.unlock();
		FindDevices();
	}
}


void WiimoteControllerProvider::reader_thread()
{
	SetThreadName("Wiimote-reader");
	std::chrono::steady_clock::time_point lastCheck = {};
	while (m_threadsRunning.load(std::memory_order_relaxed))
	{
		const auto now = std::chrono::steady_clock::now();
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		// PS5: the places say when something changed, and once a second what has not come yet is asked for again
		if (const uint32 changes = ps5::input::WiiRemotes::Instance().Changes(); changes != m_ps5_changes)
		{
			m_ps5_changes = changes;
			FindDevices();
			RefreshControllers();
		}
		if (now - lastCheck >= std::chrono::seconds(1))
		{
			ps5_ask_again();
			lastCheck = now;
		}
		if (false)
#else
		if (std::chrono::duration_cast<std::chrono::seconds>(now - lastCheck) > std::chrono::milliseconds(500))
#endif
		{
			// check for new connected wiimotes
			RefreshControllers();
			lastCheck = std::chrono::steady_clock::now();
		}

		bool receivedAnyPacket = false;
		std::shared_lock lock(m_device_mutex);
		for (size_t index = 0; index < m_wiimotes.size(); ++index)
		{
			auto& wiimote = m_wiimotes[index];
			if (!wiimote.device)
				continue;

			const auto read_data = wiimote.device->read_data();
			if (!read_data)
			{
				wiimote.device.reset();
				continue;
			}
			if (read_data->empty())
				continue;
			receivedAnyPacket = true;

			std::shared_lock read_lock(wiimote.mutex);
			WiimoteState new_state = wiimote.state;
			read_lock.unlock();

			bool update_report = false;

			const uint8* data = read_data->data();
			const auto id = (InputReportId)*data;
			++data;
			switch (id)
			{
			case kStatus:
				{
                    cemuLog_logDebug(LogType::Force,"WiimoteControllerProvider::read_thread: kStatus");
					new_state.buttons = (*(uint16*)data) & (~0x60E0);
					data += 2;
					new_state.flags = *data;
					++data;
					data += 2; // skip zeroes
					new_state.battery_level = *data;
					++data;

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
					// PS5: its MotionPlus is being turned on or off, and this is the news of it. After a status no reports come until
					// their type is set again; everything else has to wait until it is done.
					if (new_state.ps5_mp.switching())
					{
						send_packet(index, {kType, 0x04, wiimote.ps5_type.load()});
						break;
					}
#endif
					new_state.ir_camera.mode = set_ir_camera(index, true);
					if(!new_state.m_calibrated)
						calibrate(index);

#if !defined(__PROSPERO__) && !defined(CEMU_GUEST_TEST_HOST)
					if(!new_state.m_motion_plus)
						detect_motion_plus(index);
#else
					// PS5: turned on only when a game's controller has one (ps5_motion_plus_step). While it runs, the
					// flag is its own, not that of what is plugged into it.
					if (new_state.ps5_mp.runs())
					{
						if (!HAS_FLAG(new_state.flags, kExtensionConnected))
							ps5_motion_plus_end(index, new_state);
					}
					else
#endif
					if (HAS_FLAG(new_state.flags, kExtensionConnected))
					{
                        cemuLog_logDebug(LogType::Force,"Extension flag is set");
						if(new_state.m_extension.index() == 0)
							request_extension(index);
					}
					else
					{
						new_state.m_extension = {};
					}

					update_report = true;
				}
				break;
			case kRead:
				{
                    cemuLog_logDebug(LogType::Force,"WiimoteControllerProvider::read_thread: kRead");
					new_state.buttons = (*(uint16*)data) & (~0x60E0);
					data += 2;
					const uint8 error_flag = *data & 0xF, size = (*data >> 4) + 1;
					++data;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
					ps5_answer(index, kReadMemory, false); // PS5 (that nothing is there is an answer, too)
#endif

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
					if (ps5_motion_plus_read(index, new_state, error_flag != 0, data, update_report))
						break;
#endif
					if (error_flag)
					{

						// 7 means that wiimote is already enabled or not available
                        cemuLog_logDebug(LogType::Force,"Received error on data read {:#x}", error_flag);
						continue;
					}

					auto address = *(betype<uint16>*)data;
					data += 2;
					if (address == (kRegisterCalibration & 0xFFFF))
					{
                        cemuLog_logDebug(LogType::Force,"Calibration received");

						cemu_assert(size == 8);

						new_state.m_calib_acceleration.zero.x = (uint16)*data << 2;
						++data;
						new_state.m_calib_acceleration.zero.y = (uint16)*data << 2;
						++data;
						new_state.m_calib_acceleration.zero.z = (uint16)*data << 2;
						++data;
						// --XXYYZZ
						new_state.m_calib_acceleration.zero.x |= (*data >> 4) & 0x3; // 5|4 -> 1|0
						new_state.m_calib_acceleration.zero.y |= (*data >> 2) & 0x3; // 3|4 -> 1|0
						new_state.m_calib_acceleration.zero.z |= *data & 0x3;
						++data;

						new_state.m_calib_acceleration.gravity.x = (uint16)*data << 2;
						++data;
						new_state.m_calib_acceleration.gravity.y = (uint16)*data << 2;
						++data;
						new_state.m_calib_acceleration.gravity.z = (uint16)*data << 2;
						++data;
						new_state.m_calib_acceleration.gravity.x |= (*data >> 4) & 0x3; // 5|4 -> 1|0
						new_state.m_calib_acceleration.gravity.y |= (*data >> 2) & 0x3; // 3|4 -> 1|0
						new_state.m_calib_acceleration.gravity.z |= *data & 0x3;
						++data;

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
						if (!new_state.m_calibrated)
							ps5::bootlog::Line("input: real Wii Remote %zu answers: battery %u %%, %s", index + 1, static_cast<unsigned>(new_state.battery_level) * 100 / 0xC8,
											   HAS_FLAG(new_state.flags, kExtensionConnected) ? "something is plugged into it" : "nothing is plugged into it");
#endif
						new_state.m_calibrated = true;
					}
					else if (address == (kRegisterExtensionType & 0xFFFF))
					{
						if (size == 0xf)
						{
							cemuLog_logDebug(LogType::Force,"Extension type received but no extension connected");
							continue;
						}

						cemu_assert(size == 6);
						auto be_type = *(betype<uint64>*)data;
						data += 6; // 48
						be_type >>= 16;
						be_type &= 0xFFFFFFFFFFFF;
						switch (be_type.value())
						{
						case kExtensionNunchuck:
                            cemuLog_logDebug(LogType::Force,"Extension Type Received: Nunchuck");
							new_state.m_extension = NunchuckData{};
							break;
						case kExtensionClassic:
                            cemuLog_logDebug(LogType::Force,"Extension Type Received: Classic");
							new_state.m_extension = ClassicData{};
							break;
						case kExtensionClassicPro:
                            cemuLog_logDebug(LogType::Force,"Extension Type Received: Classic Pro");
							new_state.m_extension = ClassicData{};
                            break;
						case kExtensionGuitar:
                            cemuLog_logDebug(LogType::Force,"Extension Type Received: Guitar");
                            break;
						case kExtensionDrums:
                            cemuLog_logDebug(LogType::Force,"Extension Type Received: Drums");
                            break;
						case kExtensionBalanceBoard:
                            cemuLog_logDebug(LogType::Force,"Extension Type Received: Balance Board");
                            break;
						case kExtensionMotionPlus:
                            cemuLog_logDebug(LogType::Force,"Extension Type Received: MotionPlus");
							set_motion_plus(index, true);
							new_state.m_motion_plus = MotionPlusData{};
							break;
						case kExtensionPartialyInserted:
                            cemuLog_logDebug(LogType::Force,"Extension only partially inserted");
							new_state.m_extension = {};
							request_status(index);
							break;
						case kExtensionMotionPlusInactive:
                            cemuLog_logDebug(LogType::Force,"Extension Type Received: Inactive MotionPlus");
							break;
						default:
                            cemuLog_logDebug(LogType::Force,"Unknown extension: {:#x}", be_type.value());
                            new_state.m_extension = {};
							break;
						}

						if (new_state.m_extension.index() != 0)
							send_read_packet(index, kRegisterMemory, kRegisterExtensionCalibration, 0x10);
					}
					else if (address == (kRegisterExtensionCalibration & 0xFFFF))
					{
						cemu_assert(size == 0x10);
                        cemuLog_logDebug(LogType::Force,"Extension calibration received");
						std::visit(
							overloaded
							{
								[](auto)
								{
								},
								[data](MotionPlusData& mp)
								{
									// TODO fix
								},
								[data](NunchuckData& nunchuck)
								{
									std::array<uint8, 14> zero{};
									if (memcmp(zero.data(), data, zero.size()) == 0)
									{
                                        cemuLog_logDebug(LogType::Force,"Extension calibration data is zero");
										return;
									}

									nunchuck.calibration.zero.x = (uint16)data[0] << 2;
									nunchuck.calibration.zero.y = (uint16)data[1] << 2;
									nunchuck.calibration.zero.z = (uint16)data[2] << 2;
									// --XXYYZZ
									nunchuck.calibration.zero.x |= (data[3] >> 4) & 0x3; // 5|4 -> 1|0
									nunchuck.calibration.zero.y |= (data[3] >> 2) & 0x3; // 3|4 -> 1|0
									nunchuck.calibration.zero.z |= data[3] & 0x3;

									nunchuck.calibration.gravity.x = (uint16)data[4] << 2;;
									nunchuck.calibration.gravity.y = (uint16)data[5] << 2;;
									nunchuck.calibration.gravity.z = (uint16)data[6] << 2;;
									// --XXYYZZ
									nunchuck.calibration.gravity.x |= (data[7] >> 4) & 0x3; // 5|4 -> 1|0
									nunchuck.calibration.gravity.y |= (data[7] >> 2) & 0x3; // 3|4 -> 1|0
									nunchuck.calibration.gravity.z |= data[7] & 0x3;

									nunchuck.calibration.max.x = data[8];
									nunchuck.calibration.max.y = data[11];

									nunchuck.calibration.min.x = data[9];
									nunchuck.calibration.min.y = data[12];

									nunchuck.calibration.center.x = data[10];
									nunchuck.calibration.center.y = data[13];
								}
							}, new_state.m_extension);
					}
					else
					{
                        cemuLog_logDebug(LogType::Force,"Unhandled read data received");
                        continue;
					}

					update_report = true;
				}
				break;
            case kAcknowledge:
                {
                    new_state.buttons = *(uint16*)data & (~0x60E0);
                    data += 2;
                    const auto report_id = *data++;
                    const auto error = *data++;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
					ps5_answer(index, report_id, error != 0); // PS5
#endif
                    if (error)
                        cemuLog_logDebug(LogType::Force, "Error {:#x} from output report {:#x}", error, report_id);
                    break;
                }
			case kDataCore:
				{
					// 30 BB BB
					new_state.buttons = *(uint16*)data & (~0x60E0);
					data += 2;
					break;
				}
			case kDataCoreAcc:
				{
					// 31 BB BB AA AA AA
					new_state.buttons = *(uint16*)data & (~0x60E0);
					parse_acceleration(new_state, data);
					break;
				}
			case kDataCoreExt8:
				{
					// 32 BB BB EE EE EE EE EE EE EE EE
					new_state.buttons = *(uint16*)data & (~0x60E0);
					data += 2;
					break;
				}
			case kDataCoreAccIR:
				{
					// 33 BB BB AA AA AA II II II II II II II II II II II II 
					new_state.buttons = *(uint16*)data & (~0x60E0);
					parse_acceleration(new_state, data);
					data += parse_ir(new_state, data);
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
					if (!wiimote.ps5_seen && std::any_of(new_state.ir_camera.dots.cbegin(), new_state.ir_camera.dots.cend(), [](const IRDot& dot) { return dot.visible; }))
						wiimote.ps5_seen = true; // PS5
#endif
					break;
				}
			case kDataCoreExt19:
				{
					// 34 BB BB EE EE EE EE EE EE EE EE EE EE EE EE EE EE EE EE EE EE EE 
					new_state.buttons = *(uint16*)data & (~0x60E0);
					data += 2;
					break;
				}
			case kDataCoreAccExt:
				{
					// 35 BB BB AA AA AA EE EE EE EE EE EE EE EE EE EE EE EE EE EE EE EE
					new_state.buttons = *(uint16*)data & (~0x60E0);
					parse_acceleration(new_state, data);
					break;
				}
			case kDataCoreIRExt:
				{
					// 36 BB BB II II II II II II II II II II EE EE EE EE EE EE EE EE EE
					new_state.buttons = *(uint16*)data & (~0x60E0);
					data += 2;
					break;
				}
			case kDataCoreAccIRExt:
				{
					// 37 BB BB AA AA AA II II II II II II II II II II EE EE EE EE EE EE
					new_state.buttons = *(uint16*)data & (~0x60E0);
					parse_acceleration(new_state, data);
					data += parse_ir(new_state, data); // 10

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
					// PS5: with a MotionPlus these are its bytes, or the Nunchuck's as they come through it
					std::array<uint8, 6> through;
					if (new_state.ps5_mp.switching())
						break;
					if (auto& mp = new_state.ps5_mp; mp.runs())
					{
						const auto reading = ps5::input::motionplus::Read(data);
						if (!reading.valid)
							break;
						mp.differs = reading.extension != (new_state.m_extension.index() != 0) ? mp.differs + 1 : 0;
						if (mp.differs >= 20) // a fifth of a second: something was plugged into it, or out
						{
							if (!reading.extension)
								new_state.m_extension = {};
							ps5_motion_plus_end(index, new_state);
							break;
						}
						if (reading.gyro)
						{
							mp.speed = reading.speed;
							mp.fresh = true;
							break;
						}
						through = ps5::input::motionplus::Nunchuck(data);
						data = through.data();
					}
#endif
					std::visit(
						overloaded
						{
							[](auto)
							{
							},
							[data](MotionPlusData& mp) mutable
							{
								glm::vec<3, uint16> raw;
								raw.x = *data;
								++data;
								raw.y = *data;
								++data;
								raw.z = *data;
								++data;

								raw.x |= (uint16)*data << 6; // 7|2 -> 13|8
								mp.slow_yaw = *data & 2;
								mp.slow_pitch = *data & 1;
								++data;

								raw.y |= (uint16)*data << 6; // 7|2 -> 13|8
								mp.slow_roll = *data & 2;
								mp.extension_connected = *data & 1;
								++data;

								raw.z |= (uint16)*data << 6; // 7|2 -> 13|8

								auto& calib = mp.calibration;

								glm::vec3 orientation = raw;
								/*orientation -= calib.zero;
	
								Vector3<float> tmp = calib.gravity;
								tmp -= calib.zero;
								orientation /= tmp;*/

								mp.orientation = orientation;
                                cemuLog_logDebug(LogType::Force,"MotionPlus: {:.2f}, {:.2f} {:.2f}", mp.orientation.x, mp.orientation.y, mp.orientation.z);
							},
							[data](NunchuckData& nunchuck) mutable
							{
								nunchuck.raw_axis.x = *data;
								++data;
								nunchuck.raw_axis.y = *data;
								++data;

								glm::vec<3, uint16> raw_acc;
								raw_acc.x = (uint16)*data << 2;
								++data;
								raw_acc.y = (uint16)*data << 2;
								++data;
								raw_acc.z = (uint16)*data << 2;
								++data;
								nunchuck.z = (*data & 1) == 0;
								nunchuck.c = (*data & 2) == 0;

								raw_acc.x |= (*data >> 2) & 0x3; // 3|2 -> 1|0
								raw_acc.y |= (*data >> 4) & 0x3; // 5|4 -> 1|0
								raw_acc.z |= (*data >> 6) & 0x3; // 7|6 -> 1|0

								auto& calib = nunchuck.calibration;

								if (nunchuck.raw_axis.x < nunchuck.calibration.center.x) // [-1, 0]
									nunchuck.axis.x = ((float)nunchuck.raw_axis.x - calib.min.x) / ((float)nunchuck.
										calibration.center.x - calib.min.x + 0.012f) - 1.0f;
								else // [0, 1]
									nunchuck.axis.x = (float)(nunchuck.raw_axis.x - nunchuck.calibration.center.x) / (
										nunchuck.calibration.max.x - nunchuck.calibration.center.x + 0.012f);

								if (nunchuck.raw_axis.y <= nunchuck.calibration.center.y) // [-1, 0]
									nunchuck.axis.y = ((float)nunchuck.raw_axis.y - calib.min.y) / ((float)nunchuck.
										calibration.center.y - calib.min.y + 0.012f) - 1.0f;
								else // [0, 1]
									nunchuck.axis.y = (float)(nunchuck.raw_axis.y - nunchuck.calibration.center.y) / (
										nunchuck.calibration.max.y - nunchuck.calibration.center.y);

								glm::vec3 acceleration = raw_acc;
								nunchuck.prev_acceleration = nunchuck.acceleration;
								nunchuck.acceleration = acceleration - glm::vec3(calib.zero);

								float acc[3]{ -nunchuck.acceleration.x, -nunchuck.acceleration.z, nunchuck.acceleration.y };
								const auto grav = nunchuck.calibration.gravity - nunchuck.calibration.zero;

								auto tacc = nunchuck.acceleration;
								auto pacc = nunchuck.prev_acceleration;
								if (grav != glm::vec<3, uint16>{})
								{
									acc[0] /= (float)grav.x;
									acc[1] /= (float)grav.y;
									acc[2] /= (float)grav.z;

									tacc.x /= (float)grav.x;
									pacc.x /= (float)grav.x;

									tacc.y /= (float)grav.y;
									pacc.y /= (float)grav.y;

									tacc.z /= (float)grav.z;
									pacc.z /= (float)grav.z;
								}
								float zero3[3]{};
								float zero4[4]{};


								nunchuck.motion_sample = MotionSample(
									acc,
									glm::length(tacc - pacc),
									zero3,
									zero3,
									zero4
								);
                                cemuLog_logDebug(LogType::Force,"Nunchuck: Z={}, C={} | {}, {} | {:.2f}, {:.2f}, {:.2f}",
                                                 nunchuck.z, nunchuck.c,
                                                 nunchuck.axis.x, nunchuck.axis.y,
                                                 RadToDeg(nunchuck.acceleration.x), RadToDeg(nunchuck.acceleration.y),
                                                 RadToDeg(nunchuck.acceleration.z));
							},
							[data](ClassicData& classic) mutable
							{
								classic.left_raw_axis.x = *data & 0x3F;
								classic.right_raw_axis.x = (*data & 0xC0) >> 3; // 7|6 -> 4|3
								++data;

								classic.left_raw_axis.y = *data & 0x3F;
								classic.right_raw_axis.x |= (*data & 0xC0) >> 5; // 7|6 -> 2|1
								++data;

								classic.right_raw_axis.y = *data & 0x1F;
								classic.raw_trigger.x = (*data & 0x60) >> 2; // 6|5 -> 4|3
								classic.right_raw_axis.x |= (*data & 0x80) >> 7; // 7 -> 0
								++data;

								classic.raw_trigger.x |= (*data & 0xE0) >> 5; // 7|5 -> 2|0
								classic.raw_trigger.y = (*data & 0x1F);
								++data;

								classic.buttons = ~(*(uint16*)data);
								data += 2;

								classic.left_axis = classic.left_raw_axis;
								classic.left_axis /= 63.0f;
								classic.left_axis = classic.left_axis * 2.0f - 1.0f;

								classic.right_axis = classic.right_raw_axis;
								classic.right_axis /= 31.0f;
								classic.right_axis = classic.right_axis * 2.0f - 1.0f;

								classic.trigger = classic.raw_trigger;
								classic.trigger /= 31.0f;
                                cemuLog_logDebug(LogType::Force,"Classic Controller: Buttons={:b} | {}, {} | {}, {} | {}, {}",
                                                 classic.buttons, classic.left_axis.x, classic.left_axis.y,
                                                 classic.right_axis.x, classic.right_axis.y, classic.trigger.x,
                                                 classic.trigger.y);

							}
						}, new_state.m_extension);


					break;
				}
			case kDataExt:
				{
					// 3d EE EE EE EE EE EE EE EE EE EE EE EE EE EE EE EE EE EE EE EE EE
					break;
				}
			default:
                cemuLog_logDebug(LogType::Force,"unhandled input packet id {} for wiimote {}", id, index);
			}

			// update motion data
			//const auto motionnow = std::chrono::high_resolution_clock::now();
			//const auto delta_time = (float)std::chrono::duration_cast<std::chrono::milliseconds>(motionnow - new_state.m_last_motion_timestamp).count() / 1000.0f;
			//new_state.m_last_motion_timestamp = motionnow;

			float acc[3]{-new_state.m_acceleration.x, -new_state.m_acceleration.z, new_state.m_acceleration.y};
			const auto grav = new_state.m_calib_acceleration.gravity - new_state.m_calib_acceleration.zero;

			auto tacc = new_state.m_acceleration;
			auto pacc = new_state.m_prev_acceleration;
			if (grav != glm::vec<3, uint16>{})
			{
				acc[0] /= (float)grav.x;
				acc[1] /= (float)grav.y;
				acc[2] /= (float)grav.z;

				tacc.x /= (float)grav.x;
				pacc.x /= (float)grav.x;

				tacc.y /= (float)grav.y;
				pacc.y /= (float)grav.y;

				tacc.z /= (float)grav.z;
				pacc.z /= (float)grav.z;
			}
			float zero3[3]{};
			float zero4[4]{};


			new_state.motion_sample = MotionSample(
				acc,
				glm::length(tacc - pacc),
				zero3,
				zero3,
				zero4
			);

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			// PS5: the turning speed through Cemu's motion handler, as a DualSense's (PS5PadController.cpp: SDL's axes)
			if (auto& mp = new_state.ps5_mp; mp.phase == ps5::input::motionplus::Phase::On)
			{
				if (mp.fresh)
				{
					const auto at = std::chrono::steady_clock::now();
					const float dt = std::min(0.1f, std::chrono::duration<float>(at - mp.measured).count());
					mp.measured = at;
					mp.fresh = false;
					new_state.motion_handler.processMotionSample(dt, DegToRad(mp.speed[0]), -DegToRad(mp.speed[1]), -DegToRad(mp.speed[2]), tacc.x, tacc.z, tacc.y);
				}
				const float speed = new_state.motion_sample.getVPADAccAcceleration();
				new_state.motion_sample = new_state.motion_handler.getMotionSample();
				new_state.motion_sample.ps5_set_accelerometer(acc, speed); // in a real Wii Remote's axes, as above
			}
			ps5_motion_plus_step(index, new_state, update_report);
#endif

			std::unique_lock data_lock(wiimote.mutex);
			wiimote.state = new_state;
			data_lock.unlock();

			if (update_report)
				update_report_type(index);
		}

		lock.unlock();
		if (!receivedAnyPacket)
		{
#if !defined(__PROSPERO__) && !defined(CEMU_GUEST_TEST_HOST)
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
#else
			ps5::input::WiiRemotes::Instance().WaitForReport(1000); // PS5: asleep until one comes
#endif
		}
	}
}

void WiimoteControllerProvider::parse_acceleration(WiimoteState& wiimote_state, const uint8*& data)
{
	glm::vec<3, uint16> raw_acc;
	// acc encoded in BB BB
	raw_acc.x = (*data >> 5) & 3; // 6|5 -> 1|0
	++data;
	raw_acc.y = (*data >> 4) & 2; // 5 -> 1
	raw_acc.z = (*data >> 5) & 2; // 6 -> 1
	++data;

	raw_acc.x |= (uint16)*data << 2;
	++data;
	raw_acc.y |= (uint16)*data << 2;
	++data;
	raw_acc.z |= (uint16)*data << 2;
	++data;

	wiimote_state.m_prev_acceleration = wiimote_state.m_acceleration;
	glm::vec3 acceleration = raw_acc;

	const auto& calib = wiimote_state.m_calib_acceleration;
	wiimote_state.m_acceleration = acceleration - glm::vec3(calib.zero);

	glm::vec3 tmp = calib.gravity;
	tmp -= calib.zero;
	acceleration = (wiimote_state.m_acceleration / tmp);

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	// PS5: +X is the Remote's left side, so this is its turn to the right, which rotate_ir undoes. The other sign turned the
	// dots further away: a Remote rolled in the hand pointed somewhere else.
	wiimote_state.m_roll = std::atan2(acceleration.x, acceleration.z);
#else
	const float pi_2 = (float)std::numbers::pi / 2.0f;
	wiimote_state.m_roll = std::atan2(acceleration.z, acceleration.x) - pi_2;
#endif
}

void WiimoteControllerProvider::rotate_ir(WiimoteState& wiimote_state)
{
	const float rot = wiimote_state.m_roll;
	if (rot == 0.0f)
		return;

	const float sin = std::sin(rot);
	const float cos = std::cos(rot);
	int i = -1;
	for (auto& dot : wiimote_state.ir_camera.dots)
	{
		i++;
		if (!dot.visible)
			continue;
		// move to center, rotate and move back
		dot.pos -= 0.5f;
		auto tmp = dot.pos;
		dot.pos.x = (tmp.x * cos) + (tmp.y * (-sin));
		dot.pos.y = (tmp.x * sin) + (tmp.y * cos);
		dot.pos += 0.5f;
	}
}

void WiimoteControllerProvider::calculate_ir_position(WiimoteState& wiimote_state)
{
	auto& ir = wiimote_state.ir_camera;
	ir.m_prev_position = ir.position;

	std::pair indices = ir.indices;
	if (ir.middle.x != 0)
	{
		const float last_angle = std::atan(ir.middle.y / ir.middle.x);
		float best_distance = std::numeric_limits<float>::max();
		for (size_t i = 0; i < ir.dots.size(); ++i)
		{
			if (!ir.dots[i].visible)
				continue;

			for (size_t j = i + 1; j < ir.dots.size(); ++j)
			{
				if (!ir.dots[j].visible)
					continue;

				const auto mid = (ir.dots[i].pos + ir.dots[j].pos) / 2.0f;
				if (mid.x == 0)
					continue;

				// check if angle is close enough to the last known one
				float angle = std::atan(mid.y / mid.x);
				if (std::abs(last_angle - angle) > DegToRad(10.0f))
					continue;

				// check if distance between points is similar to last known distance
				const float distance = std::abs(ir.distance - glm::length(ir.dots[i].pos - ir.dots[j].pos));
				if (distance > 0.1f && distance > best_distance)
					continue;

				// found a new pair
				best_distance = distance;
				indices = {(sint32)i, (sint32)j};
			}
		}
	}

	if (ir.dots[indices.first].visible && ir.dots[indices.second].visible)
	{
		ir.prev_dots[indices.first] = ir.dots[indices.first];
		ir.prev_dots[indices.second] = ir.dots[indices.second];
		ir.position = (ir.dots[indices.first].pos + ir.dots[indices.second].pos) / 2.0f;

		ir.middle = ir.position;
		ir.distance = glm::length(ir.dots[indices.first].pos - ir.dots[indices.second].pos);
		ir.indices = indices;
		ir.m_positionVisibility = PositionVisibility::FULL;
	}
	else if (ir.dots[indices.first].visible)
	{
		ir.position = ir.middle + (ir.dots[indices.first].pos - ir.prev_dots[indices.first].pos);
		ir.m_positionVisibility = PositionVisibility::PARTIAL;
	}
	else if (ir.dots[indices.second].visible)
	{
		ir.position = ir.middle + (ir.dots[indices.second].pos - ir.prev_dots[indices.second].pos);
		ir.m_positionVisibility = PositionVisibility::PARTIAL;
	}
	else {
		ir.m_positionVisibility = PositionVisibility::NONE;
	}
}


sint32 WiimoteControllerProvider::parse_ir(WiimoteState& wiimote_state, const uint8* data)
{
	switch (wiimote_state.ir_camera.mode)
	{
	case kIRDisabled:
		wiimote_state.ir_camera.dots = {};
		return 0;
	case kBasicIR:
		{
			const auto ir = (BasicIR*)data;
			for (int i = 0; i < 2; ++i)
			{
				auto& dot1 = wiimote_state.ir_camera.dots[i * 2];
				auto& dot2 = wiimote_state.ir_camera.dots[i * 2 + 1];

				dot1.raw.x = ir[i].x1 | (ir[i].bits.x1 << 8); // 9|8
				dot1.raw.y = ir[i].y1 | (ir[i].bits.y1 << 8);
				dot1.size = 0;

				dot2.raw.x = ir[i].x2 | (ir[i].bits.x2 << 8);
				dot2.raw.y = ir[i].y2 | (ir[i].bits.y2 << 8);
				dot2.size = 0;

				dot1.visible = dot1.raw != glm::vec<2, uint16>(0x3ff, 0x3ff);
				if (dot1.visible)
					dot1.pos = glm::vec2(1.0f - dot1.raw.x / 1023.0f, (float)dot1.raw.y / 768.0f);
				else
					dot1.pos = {};

				dot2.visible = dot2.raw != glm::vec<2, uint16>(0x3ff, 0x3ff);
				if (dot2.visible)
					dot2.pos = glm::vec2(1.0f - dot2.raw.x / 1023.0f, (float)dot2.raw.y / 768.0f);
				else
					dot2.pos = {};
			}

			rotate_ir(wiimote_state);
			calculate_ir_position(wiimote_state);
			return sizeof(BasicIR) * 2;
		}
	case kExtendedIR:
		{
			const auto ir = (ExtendedIR*)data;
			for (int i = 0; i < 4; ++i)
			{
				auto& dot = wiimote_state.ir_camera.dots[i];
				dot.raw.x = ir[i].x;
				dot.raw.y = ir[i].y;

				dot.raw.x |= (uint16)ir[i].bits.x << 8; // 9|8
				dot.raw.y |= (uint16)ir[i].bits.y << 8; // 9|8

				dot.size = ir[i].bits.size;

				dot.visible = dot.raw != glm::vec<2, uint16>(0x3ff, 0x3ff);
				if (dot.visible)
					dot.pos = glm::vec2(1.0f - dot.raw.x / 1023.0f, (float)dot.raw.y / 768.0f);
				else
					dot.pos = {};
			}

			rotate_ir(wiimote_state);
			calculate_ir_position(wiimote_state);
			return sizeof(ExtendedIR) * 4;
		}
	default:
		cemu_assert(false);
		break;
	}
	return 0;
}

void WiimoteControllerProvider::request_extension(size_t index)
{
	// send_write_packet(index, kRegisterMemory, kRegisterExtensionEncrypted, { 0x00 });
	send_write_packet(index, kRegisterMemory, kRegisterExtension1, {0x55});
	send_write_packet(index, kRegisterMemory, kRegisterExtension2, {0x00});
	send_read_packet(index, kRegisterMemory, kRegisterExtensionType, 6);
}

void WiimoteControllerProvider::detect_motion_plus(size_t index)
{
	send_read_packet(index, kRegisterMemory, kRegisterMotionPlusDetect, 6);
}

void WiimoteControllerProvider::set_motion_plus(size_t index, bool state)
{
	if (state) {
		send_write_packet(index, kRegisterMemory, kRegisterMotionPlusInit, { 0x55 });
		send_write_packet(index, kRegisterMemory, kRegisterMotionPlusEnable, { 0x04 });
	}
	else
	{
		send_write_packet(index, kRegisterMemory, kRegisterExtension1, { 0x55 });
	}
}


void WiimoteControllerProvider::writer_thread()
{
	SetThreadName("Wiimote-writer");
	while (m_threadsRunning.load(std::memory_order_relaxed))
	{
		std::unique_lock writer_lock(m_writer_mutex);
		while (m_write_queue.empty())
		{
			if (m_writer_cond.wait_for(writer_lock, std::chrono::milliseconds(250)) == std::cv_status::timeout)
			{
				if (!m_threadsRunning.load(std::memory_order_relaxed))
					return;
			}
		}

		auto index = (size_t)-1;
		std::vector<uint8> data;
		std::shared_lock device_lock(m_device_mutex);

		// get first packet of device which is ready to be sent
		const auto now = std::chrono::high_resolution_clock::now();
		for (auto it = m_write_queue.begin(); it != m_write_queue.end(); ++it)
		{
			if (it->first >= m_wiimotes.size())
				continue;

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			// PS5: one command at a time, as the Wii and Linux do it. A Remote needs 30 to 100 ms for one; what comes meanwhile can
			// be lost, and its camera then takes no picture. The motor's report has no answer and is not kept waiting.
			if (auto& wiimote = m_wiimotes[it->first]; wiimote.ps5_waits && it->second[0] != kRumble)
			{
				if (std::chrono::steady_clock::now() - wiimote.ps5_sent < std::chrono::milliseconds(500))
					continue;
				wiimote.ps5_waits = 0;
				++wiimote.ps5_unanswered;
				++wiimote.ps5_silent;
			}
#endif
			const auto delay = m_wiimotes[it->first].data_delay.load(std::memory_order_relaxed);
			if (now >= m_wiimotes[it->first].data_ts + std::chrono::milliseconds(delay))
			{
				index = it->first;
				data = it->second;
				m_write_queue.erase(it);
				break;
			}
		}
		writer_lock.unlock();

		if (index != (size_t)-1 && !data.empty())
		{
			auto& wiimote = m_wiimotes[index];
			if (!wiimote.device)
				continue;
			if (wiimote.rumble)
				data[1] |= 1;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			if (const uint8 id = data[0]; id == kWriteMemory || id == kReadMemory || ((id == kIR || id == kIR2) && (data[1] & 2)))
			{
				wiimote.ps5_sent = std::chrono::steady_clock::now(); // before it goes: its answer can be quick
				wiimote.ps5_waits = id;
			}
#endif
			if (!wiimote.device->write_data(data))
			{
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
				wiimote.ps5_waits = 0;
#endif
#if !defined(__PROSPERO__) && !defined(CEMU_GUEST_TEST_HOST)
				wiimote.device.reset();
#endif // PS5: the reader finds it gone too; two threads must not both let go of it
				wiimote.rumble = false;
			}
			else
				wiimote.data_ts = std::chrono::high_resolution_clock::now();
		}
		device_lock.unlock();

		std::this_thread::sleep_for(std::chrono::milliseconds(1));
		std::this_thread::yield();
	}
}

void WiimoteControllerProvider::calibrate(size_t index)
{
	send_read_packet(index, kEEPROMMemory, kRegisterCalibration, 8);
}

void WiimoteControllerProvider::update_report_type(size_t index)
{
	std::shared_lock read_lock(m_wiimotes[index].mutex);
	auto& state = m_wiimotes[index].state;

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	const bool extension = state.m_extension.index() != 0 || state.ps5_mp.runs(); // PS5
#else
	const bool extension = state.m_extension.index() != 0; // TODO || HasMotionPlus();
#endif
	const bool ir = state.ir_camera.mode != kIRDisabled;
	const bool motion = true; // UseMotion();

	InputReportId report_type;
	if (extension && ir && motion)
		report_type = kDataCoreAccIRExt;
	else if (extension && ir)
		report_type = kDataCoreIRExt;
	else if (extension && motion)
		report_type = kDataCoreAccExt;
	else if (ir && motion)
		report_type = kDataCoreAccIR;
	else if (extension)
		report_type = kDataCoreExt19;
	else if (ir)
		report_type = kDataCoreAccIR;
	else if (motion)
		report_type = kDataCoreAcc;
	else
		report_type = kDataCore;

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	m_wiimotes[index].ps5_type = report_type;
#endif
    cemuLog_logDebug(LogType::Force,"Setting report type to {}", report_type);
	send_packet(index, {kType, 0x04, report_type});

	state.ir_camera.mode = set_ir_camera(index, true);
}

IRMode WiimoteControllerProvider::set_ir_camera(size_t index, bool state)
{
	std::shared_lock read_lock(m_wiimotes[index].mutex);
	auto& wiimote_state = m_wiimotes[index].state;

	IRMode mode;
	if (!state)
		mode = kIRDisabled;
	else
	{
		mode = wiimote_state.m_extension.index() == 0 ? kExtendedIR : kBasicIR;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		if (wiimote_state.ps5_mp.runs())
			mode = kBasicIR; // PS5: the report with a MotionPlus's bytes has room for that one
#endif
	}

	if (wiimote_state.ir_camera.mode == mode)
		return mode;

	wiimote_state.ir_camera.mode = mode;

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	// PS5: the Wii's own order: both with an answer asked for (2), and 1 before the settings
	const uint8_t data = state ? 0x06 : 0x02;
	constexpr uint8 first = 0x01;
#else
	const uint8_t data = state ? 0x04 : 0x00;
	constexpr uint8 first = 0x08;
#endif
	send_packet(index, {kIR, data});
	send_packet(index, {kIR2, data});
	if (state)
	{
		send_write_packet(index, kRegisterMemory, kRegisterIR, {first});
		send_write_packet(index, kRegisterMemory, kRegisterIRSensitivity1,
		                  {0x02, 0x00, 0x00, 0x71, 0x01, 0x00, 0xaa, 0x00, 0x64});
		send_write_packet(index, kRegisterMemory, kRegisterIRSensitivity2, {0x63, 0x03});
		send_write_packet(index, kRegisterMemory, kRegisterIRMode, {(uint8)mode});
		send_write_packet(index, kRegisterMemory, kRegisterIR, {0x08});
	}

	update_report_type(index);
	return mode;
}

void WiimoteControllerProvider::send_packet(size_t index, std::vector<uint8> data)
{
	cemu_assert(data.size() > 1);

	std::shared_lock device_lock(m_device_mutex);
	if (index >= m_wiimotes.size())
		return;

	device_lock.unlock();

	std::unique_lock lock(m_writer_mutex);
	m_write_queue.emplace_back(index, data);
	m_writer_cond.notify_one();
}

void WiimoteControllerProvider::send_read_packet(size_t index, MemoryType type, RegisterAddress address, uint16 size)
{
	std::vector<uint8> data(7);
	data[0] = kReadMemory;
	data[1] = type;
	*(betype<uint32>*)(data.data() + 2) = (address & 0xFFFFFF) << 8; // only uint24
	*(betype<uint16>*)(data.data() + 2 + 3) = size;

	send_packet(index, std::move(data));
}

void WiimoteControllerProvider::send_write_packet(size_t index, MemoryType type, RegisterAddress address,
                                                  const std::vector<uint8>& data)
{
	cemu_assert(data.size() <= 16);
	std::vector<uint8> packet(6 + 16);
	packet[0] = kWriteMemory;
	packet[1] = type;
	*(betype<uint32>*)(packet.data() + 2) = (address & 0xFFFFFF) << 8; // only uint24
	*(packet.data() + 2 + 3) = (uint8)data.size();
	std::copy(data.begin(), data.end(), packet.data() + 2 + 3 + 1);
	send_packet(index, std::move(packet));
}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// ------------------------------------------------------------------ PS5: real Wii Remotes

using ps5::input::motionplus::Phase;

void WiimoteControllerProvider::ps5_want_motion_plus(size_t index, bool want)
{
	std::shared_lock lock(m_device_mutex);
	if (index < m_wiimotes.size())
		m_wiimotes[index].ps5_want_mp.store(want, std::memory_order_relaxed);
}

void WiimoteControllerProvider::ps5_place_devices(const std::vector<WiimoteDevicePtr>& devices)
{
	std::vector<size_t> came;
	{
		std::scoped_lock lock(m_device_mutex);
		for (const auto& device : devices)
		{
			const auto place = static_cast<size_t>(static_cast<const PS5Wiimote&>(*device).place());
			while (m_wiimotes.size() <= place)
				m_wiimotes.push_back(std::make_unique<Wiimote>(WiimoteDevicePtr{}));
			auto& wiimote = m_wiimotes[place];
			if (wiimote.device && *wiimote.device == *device)
				continue;
			wiimote.device = device;
			wiimote.state = {}; // everything about it is asked for anew
			wiimote.rumble = false;
			wiimote.ps5_asked = std::chrono::steady_clock::now();
			wiimote.ps5_waits = 0;
			wiimote.ps5_silent = 0;
			wiimote.ps5_type = kDataCore;
			wiimote.ps5_answered = wiimote.ps5_refused = wiimote.ps5_unanswered = wiimote.ps5_slowest = 0;
			wiimote.ps5_seen = false;
			wiimote.ps5_reports = 0;
			came.push_back(place);
		}
	}
	for (const size_t index : came)
	{
		const uint8 led = m_ps5_led[index];
		send_packet(index, {kLED, led ? led : static_cast<uint8>(0x10 << index)}); // without a player: its place
		request_status(index); // Cemu's code sets the Remote up on the answer
	}
}

void WiimoteControllerProvider::ps5_answer(size_t index, uint8 command, bool refused)
{
	auto& wiimote = m_wiimotes[index]; // the reader has the devices' lock
	if (wiimote.ps5_waits != command)
		return;
	const auto took = static_cast<uint32>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - wiimote.ps5_sent).count());
	wiimote.ps5_slowest = std::max(wiimote.ps5_slowest.load(), took);
	++(refused ? wiimote.ps5_refused : wiimote.ps5_answered);
	wiimote.ps5_waits = 0;
	wiimote.ps5_silent = 0;
}

// Once a second. An answer can be lost on the way (on the console's own chip the system's driver takes some): the status is
// asked for again until the accelerometer's calibration and the extension are known, then every ten seconds (the battery).
void WiimoteControllerProvider::ps5_ask_again()
{
	const auto now = std::chrono::steady_clock::now();
	std::vector<size_t> status, calibration;
	{
		std::shared_lock lock(m_device_mutex);
		for (size_t index = 0; index < m_wiimotes.size(); ++index)
		{
			auto& wiimote = m_wiimotes[index];
			if (!wiimote.device)
				continue;
			std::scoped_lock state_lock(wiimote.mutex);
			auto& state = wiimote.state;
			if (state.ps5_mp.switching())
				continue;
			const bool known = state.m_calibrated && (!HAS_FLAG(state.flags, kExtensionConnected) || state.m_extension.index() != 0 || state.ps5_mp.runs());
			if (now - wiimote.ps5_asked >= (known ? std::chrono::seconds(10) : std::chrono::seconds(1)))
			{
				wiimote.ps5_asked = now;
				status.push_back(index);
				if (known && ++wiimote.ps5_reports <= 3) // the first half minute tells how it was set up
					ps5::bootlog::Line("input: real Wii Remote %zu: %u commands answered (the slowest after %u ms), %u refused, %u without an answer; its camera %s", index + 1,
									   wiimote.ps5_answered.load(), wiimote.ps5_slowest.load(), wiimote.ps5_refused.load(), wiimote.ps5_unanswered.load(),
									   wiimote.ps5_seen ? "has seen a sensor bar" : "has seen no light");
			}
			if (const auto* nunchuck = std::get_if<NunchuckData>(&state.m_extension); nunchuck && !state.ps5_mp.runs() && state.ps5_calibration_tries < 5 &&
				nunchuck->calibration.max == NunchuchCalibration{}.max && nunchuck->calibration.min == NunchuchCalibration{}.min)
			{
				++state.ps5_calibration_tries;
				calibration.push_back(index);
			}
		}
	}
	for (const size_t index : status)
		request_status(index);
	for (const size_t index : calibration)
		send_read_packet(index, kRegisterMemory, kRegisterExtensionCalibration, 0x10);
}

// The answer to a read of a register, from its address on. True when it was asked for here.
bool WiimoteControllerProvider::ps5_motion_plus_read(size_t index, WiimoteState& state, bool failed, const uint8* address, bool& update_report)
{
	auto& mp = state.ps5_mp;
	const uint32 from = address[0] << 8 | address[1];
	const uint8* bytes = address + 2;
	const auto now = std::chrono::steady_clock::now();
	switch (mp.phase)
	{
	case Phase::Asked: // 0xA600FA: 00 00 A6 20 xx 05
		if (from != 0x00FA || (!failed && bytes[2] != 0xA6))
			return false; // the extension's own
		mp.since = now;
		if (failed)
		{
			if (!std::exchange(mp.said, true))
				ps5::bootlog::Line("input: real Wii Remote %zu has no MotionPlus", index + 1);
			mp.phase = Phase::None;
			return true;
		}
		ps5_motion_plus_begin(index, state);
		return true;
	case Phase::Starting: // 0xA400FA, where it is once it runs: 00 00 A4 20 04 05 (or 05, 07: with something behind it)
		if (from != 0x00FA)
			return false;
		if (!failed && bytes[2] == 0xA4 && bytes[4] >= 0x04 && bytes[4] <= 0x07 && bytes[5] == 0x05)
		{
			if (!std::exchange(mp.said, true))
				ps5::bootlog::Line("input: real Wii Remote %zu: its MotionPlus runs", index + 1);
			mp.phase = Phase::On;
			mp.since = mp.measured = now;
			mp.tries = mp.differs = 0;
			mp.speed = {};
			mp.fresh = false;
			state.m_motion_plus = MotionPlusData{};
			state.motion_handler = {};
			update_report = true;
		}
		else
			mp.asked = false; // not yet: asked again
		return true;
	default:
		return false;
	}
}

// Turned on right after it was found, and nothing else is asked of the Remote until it runs: the camera and the reports are
// set for it then. Its calibration (0xA60020) is not read: a real Remote, asked for it, took no command any more, and its
// motor stayed as it was. What it lies at rest with is learnt from its reports.
void WiimoteControllerProvider::ps5_motion_plus_begin(size_t index, WiimoteState& state)
{
	auto& mp = state.ps5_mp;
	send_write_packet(index, kRegisterMemory, kRegisterMotionPlusInit, {0x55});
	send_write_packet(index, kRegisterMemory, kRegisterMotionPlusEnable, {static_cast<uint8>(state.m_extension.index() != 0 ? 0x05 : 0x04)});
	mp.phase = Phase::Starting;
	mp.since = std::chrono::steady_clock::now();
	mp.asked = false;
}

void WiimoteControllerProvider::ps5_motion_plus_end(size_t index, WiimoteState& state)
{
	auto& mp = state.ps5_mp;
	send_write_packet(index, kRegisterMemory, kRegisterExtension1, {0x55}); // what is behind it is the extension again
	mp.phase = Phase::Stopping;
	mp.since = std::chrono::steady_clock::now();
	mp.differs = 0;
	state.m_motion_plus.reset();
}

// With every report: turned on when it is wanted and what is plugged in is known, and off when it is not wanted any more.
void WiimoteControllerProvider::ps5_motion_plus_step(size_t index, WiimoteState& state, bool& update_report)
{
	using namespace std::chrono_literals;
	auto& mp = state.ps5_mp;
	auto& wiimote = m_wiimotes[index];
	const auto now = std::chrono::steady_clock::now();
	if (mp.touched && wiimote.ps5_silent >= 4 && !m_ps5_without_mp[index].exchange(true))
	{
		ps5::bootlog::Line("input: real Wii Remote %zu answers nothing since its MotionPlus was asked for (step %d): until it is switched off and on it cannot vibrate; "
						   "its MotionPlus is left alone from now on", index + 1, static_cast<int>(mp.phase));
		mp.phase = Phase::None;
		mp.since = now;
		mp.said = true;
		return;
	}
	const bool wanted = wiimote.ps5_want_mp.load(std::memory_order_relaxed) && !m_ps5_without_mp[index];
	const auto passed = now - mp.since;
	const auto failed = [&] {
		if (mp.tries == 2 && !std::exchange(mp.said, true))
			ps5::bootlog::Line("input: real Wii Remote %zu: its MotionPlus does not start or does not answer (step %d)", index + 1, static_cast<int>(mp.phase));
		mp.phase = ++mp.tries >= 3 ? Phase::None : Phase::Off;
		mp.since = now;
		update_report = true;
	};
	switch (mp.phase)
	{
	case Phase::Off:
	case Phase::None:
	{
		if (!wanted || !state.m_calibrated || passed < (mp.phase == Phase::None ? 8s : 1s))
			return;
		// what is plugged in first; behind a MotionPlus only a Nunchuck is read
		const auto* nunchuck = std::get_if<NunchuckData>(&state.m_extension);
		if (HAS_FLAG(state.flags, kExtensionConnected) ? !nunchuck : state.m_extension.index() != 0)
			return;
		if (nunchuck && nunchuck->calibration.max == NunchuchCalibration{}.max && nunchuck->calibration.min == NunchuchCalibration{}.min && state.ps5_calibration_tries < 5)
			return;
		send_read_packet(index, kRegisterMemory, kRegisterMotionPlusDetect, 6);
		mp.phase = Phase::Asked;
		mp.since = now;
		mp.touched = true;
		return;
	}
	case Phase::Asked: // (a question can wait behind a dozen commands, up to 100 ms each)
		if (passed > 3s)
			failed();
		return;
	case Phase::Starting:
		if (passed > 5s)
			failed();
		else if (passed > 300ms && now - mp.measured > (mp.asked ? 600ms : 100ms)) // (again when nothing came at all)
		{
			mp.asked = true;
			mp.measured = now;
			send_read_packet(index, kRegisterMemory, kRegisterExtensionType, 6);
		}
		return;
	case Phase::On:
		if (!wanted)
			ps5_motion_plus_end(index, state);
		return;
	case Phase::Stopping: // it goes and what is behind it comes: the Remote is left to it for a moment
		if (passed < 500ms)
			return;
		mp.phase = Phase::Off;
		mp.since = now;
		request_status(index);
		update_report = true;
		return;
	}
}
#endif
