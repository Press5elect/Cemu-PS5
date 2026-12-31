// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the RTL8811AU/RTL8821AU as an access point at 5 GHz and 20 MHz, driven from here over plain USB transfers.
//
// What the chip wants, in which order, was learned from Linux's rtw88 driver (rtw88xxa.c, rtw8821a.c, mac.c, phy.c, usb.c, tx.c, rx.c,
// fw.c, mac80211.c; Copyright(c) 2018-2024 Realtek Corporation, GPL-2.0 OR BSD-3-Clause, used under BSD-3-Clause); the tables are in
// Rtl8821auTables.h. Two bits of the transmit descriptor that rtw88 has no name for, the retry limit of a single frame and the rate of a
// beacon, are as in Realtek's own driver. The code is the port's, for one chip, one band and one use:
//   - registers are read and written with vendor requests on the control pipe, frames go through the bulk pipes with a descriptor
//     in front of each;
//   - the adapter acknowledges what is sent to its address, repeats what was not acknowledged, and sends the beacon it was given at
//     every interval by itself. It knows no keys: what is encrypted passes as it is (gamepad/Link.h does the rest);
//   - two threads: one for the bulk pipes (it calls Setup::received), one for the registers once it runs: the clock, the beacon,
//     and every two seconds what Linux does as often: how sensitive the receiver is, by false alarms and the peer's strength, and
//     the transmitter's power, by the chip's temperature.
// Not here, on purpose: 2.4 GHz, 40 and 80 MHz, power saving, aggregates (A-MPDU), Bluetooth of the combined chips beyond the antenna.
#include "gamepad/Rtl8821au.h"

#include "gamepad/Rtl8821auTables.h"

#include <algorithm>
#include <atomic>
#include <bit>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <random>
#include <thread>

namespace ps5::gamepad
{
	namespace
	{
		using namespace rtl8821a;
		using ps5::usb::Log;
		using Clock = std::chrono::steady_clock;
		using std::chrono::microseconds;
		using std::chrono::milliseconds;

		std::mutex s_firmwareLock;
		std::function<FirmwareAnswer(std::vector<uint8_t>&)> s_firmware;

		constexpr uint32_t Bit(unsigned n) { return 1u << n; }

		struct Id { uint16_t vendor, product; };
		constexpr Id kIds[] = {
			{0x0bda, 0x0811}, {0x0bda, 0x0820}, {0x0bda, 0x0821}, {0x0bda, 0x8822}, {0x0bda, 0x0823}, {0x0bda, 0xa811}, {0x0411, 0x0242}, {0x0411, 0x029b},
			{0x04bb, 0x0953}, {0x056e, 0x4007}, {0x056e, 0x400e}, {0x056e, 0x400f}, {0x0846, 0x9052}, {0x0e66, 0x0023}, {0x2001, 0x3314}, {0x2001, 0x3318},
			{0x2019, 0xab32}, {0x20f4, 0x804b}, {0x2357, 0x011e}, {0x2357, 0x011f}, {0x2357, 0x0120}, {0x3823, 0x6249}, {0x7392, 0xa811}, {0x7392, 0xa812},
			{0x7392, 0xa813}, {0x7392, 0xb611},
		};

		// The registers with a name; those met once stand as numbers next to what they do.
		enum Register : uint16_t
		{
			kSysFunctions = 0x0002, kPowerState = 0x0004, kSysClock = 0x0008, kLock = 0x001c, kRfControl = 0x001f, kCrystal = 0x002c,
			kEfuse = 0x0030, kEfuseBank = 0x0034, kGpio = 0x0040, kLedConfig = 0x004c, kBluetooth = 0x0068, kRfControlB = 0x0076,
			kRegulator = 0x007c, kFirmwareControl = 0x0080, kEfuseAccess = 0x00cf, kSysConfig = 0x00f0, kSysStatus = 0x00f4,
			kCommand = 0x0100, kQueueMap = 0x010c, kFifoBoundary = 0x0114, kPages = 0x0200, kBeaconHead = 0x0204, kBeaconPage = 0x0208,
			kTxDmaCheck = 0x020c, kPagesNormal = 0x0214, kRxAggregation = 0x0280, kTxQueueControl = 0x0420, kSequenceControl = 0x0423,
			kRetryLimit = 0x042a, kResponseRates = 0x0440, kBand = 0x0454, kTxPause = 0x0522, kBeaconControl = 0x0550, kBeaconInterval = 0x0554,
			kAtimWindow = 0x055a, kTsf = 0x0560, kDtim = 0x05a8, kTxControl = 0x0604, kRxFilter = 0x0608, kAddress = 0x0610, kBssid = 0x0618,
			kSecurity = 0x0680, kWidth = 0x0668,
			// the baseband
			kRxPath = 0x0808, kTxPath = 0x080c, kPageSelect = 0x082c, kCca = 0x0838, kClockTrack = 0x0860, kAdcClock = 0x08ac, kAdc160 = 0x08c4,
			kCckRx = 0x0a04, kThreeWire = 0x0c00, kRxIq = 0x0c10, kTxScale = 0x0c1c, kInitialGain = 0x0c50, kTraining = 0x0c54,
			kRfWrite = 0x0c90, kRfePins = 0x0cb0, kRfeInvert = 0x0cb4, kIqkSelect = 0x0cb8, kIqkResult = 0x0d00,
		};

		constexpr uint32_t kPagesForQueues = 248; // of 256 pages of 256 bytes; the last 8 hold the beacon
		constexpr size_t kDescriptor = 40;
		constexpr size_t kRxDescriptor = 24;
		constexpr size_t kLongestReceived = 11454;
		constexpr size_t kLongestSent = 2400;
		constexpr size_t kLongestBeacon = 1500;
		constexpr uint32_t kReadSize = 32768;
		constexpr uint32_t kWriteSize = 20 * 1024;
		constexpr int kReads = 4;			// reads waiting on the bulk pipe at the same time
		constexpr int kWritesEach = 3;		// writes under way on each of the others
		constexpr size_t kFramesQueued = 256; // on each pipe, before Send refuses
		constexpr int kFramesTogether = 6;	// in one write; the chip is told so (0x208, 0x228)

		uint32_t Little32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<uint32_t>(p[3]) << 24; }
		void PutLittle32(uint8_t* p, uint32_t v)
		{
			for (int i = 0; i < 4; ++i)
				p[i] = static_cast<uint8_t>(v >> 8 * i);
		}

		// The system's sleeps are a millisecond at least; what is shorter is waited out.
		void Pause(microseconds time)
		{
			if (time >= milliseconds(1))
				return std::this_thread::sleep_for(time);
			const auto until = Clock::now() + time;
			while (Clock::now() < until) {}
		}

		// The chip's registers. One thread at a time. After a request that failed for good nothing more is sent: every read is 0.
		class Registers
		{
		public:
			explicit Registers(ps5::usb::Device& device) : m_device(device) {}
			bool Works() const { return !m_broken.load(std::memory_order_relaxed); }
			int Error() const { return m_error; }
			uint64_t Failures() const { return m_failures.load(std::memory_order_relaxed); }

			uint32_t Read(uint16_t address, uint16_t bytes)
			{
				uint8_t data[4]{};
				Ask([&] {
					uint16_t got = 0;
					const int error = m_device.ControlIn(0xc0, 5, address, 0, data, bytes, got);
					return error ? error : got == bytes ? 0 : EIO;
				});
				return Works() ? Little32(data) : 0;
			}
			uint8_t Read8(uint16_t address) { return static_cast<uint8_t>(Read(address, 1)); }
			uint16_t Read16(uint16_t address) { return static_cast<uint16_t>(Read(address, 2)); }
			uint32_t Read32(uint16_t address) { return Read(address, 4); }

			void WriteBytes(uint16_t address, const uint8_t* data, uint16_t bytes)
			{
				Ask([&] { return m_device.Control(0x40, 5, address, 0, data, bytes); });
			}
			void Write(uint16_t address, uint32_t value, uint16_t bytes)
			{
				uint8_t data[4];
				PutLittle32(data, value);
				WriteBytes(address, data, bytes);
			}
			void Write8(uint16_t address, uint32_t value) { Write(address, value, 1); }
			void Write16(uint16_t address, uint32_t value) { Write(address, value, 2); }
			void Write32(uint16_t address, uint32_t value) { Write(address, value, 4); }

			void Change8(uint16_t address, uint8_t clear, uint8_t set) { Write8(address, (Read8(address) & ~clear) | set); }
			void Change16(uint16_t address, uint16_t clear, uint16_t set) { Write16(address, (Read16(address) & ~clear) | set); }
			void Change32(uint16_t address, uint32_t clear, uint32_t set) { Write32(address, (Read32(address) & ~clear) | set); }
			// A field of a 32-bit register.
			void Field(uint16_t address, uint32_t mask, uint32_t value) { Change32(address, mask, (value << std::countr_zero(mask)) & mask); }
			uint32_t Get(uint16_t address, uint32_t mask) { return (Read32(address) & mask) >> std::countr_zero(mask); }

			// The RF chip behind the baseband: 20-bit registers.
			static constexpr uint32_t kWhole = 0xfffff;
			uint32_t RfRead(uint8_t address, uint32_t mask = kWhole)
			{
				const bool parallel = Get(kThreeWire, Bit(2)) != 0;
				Field(0x08b0, 0xff, address);
				Pause(microseconds(20));
				return Get(parallel ? 0x0d04 : 0x0d08, mask);
			}
			void RfWrite(uint8_t address, uint32_t mask, uint32_t value)
			{
				if (mask != kWhole)
					value = (RfRead(address) & ~mask) | value << std::countr_zero(mask);
				Write32(kRfWrite, static_cast<uint32_t>(address) << 20 | (value & kWhole));
				Pause(microseconds(13));
			}

			template <typename Done>
			bool Until(milliseconds longest, microseconds between, Done&& done)
			{
				for (const auto end = Clock::now() + longest;;)
				{
					if (done())
						return Works();
					if (!Works() || Clock::now() >= end)
						return false;
					Pause(between);
				}
			}

		private:
			template <typename Request>
			void Ask(Request&& request)
			{
				for (int tries = 0; Works(); ++tries)
				{
					const auto begun = Clock::now();
					const int error = request();
					if (!error)
						return;
					m_failures.fetch_add(1, std::memory_order_relaxed);
					m_error = error;
					// a request the device never answered took five seconds: it is not asked again
					if (ps5::usb::MeansGone(error) || tries == 2 || Clock::now() - begun > milliseconds(500))
						m_broken.store(true, std::memory_order_relaxed);
				}
			}
			ps5::usb::Device& m_device;
			std::atomic<bool> m_broken{false};
			std::atomic<uint64_t> m_failures{0};
			int m_error = 0;
		};

		// What the maker wrote into the adapter about itself.
		struct Board
		{
			uint8_t cut = 0;
			bool bluetooth = false, sharedAntenna = false;
			bool amplifier2 = false, amplifier5 = false, receiver2 = false, receiver5 = false; // external ones, 2.4 and 5 GHz
			uint8_t crystal = 0x20;
			uint8_t thermal = 0xff;
			uint8_t swing2 = 0, swing5 = 0;
			std::array<uint8_t, 14> power{}; // 5 GHz, by group of channels
			int8_t ofdmMore = 0, htMore = 0;
			Mac address{};
		};

		// Which of Rate's rates is which number of the chip's.
		constexpr uint8_t kRates[] = {4, 6, 8, 12, 13, 14, 15, 16, 17, 18, 19};

		// Where a pipe's frames wait. Fixed, so that a frame that is sent costs a copy and no memory.
		struct Queued
		{
			uint16_t length = 0;
			std::array<uint8_t, kDescriptor + kLongestSent> bytes;
		};
		struct Pipe
		{
			uint8_t endpoint = 0;
			std::vector<Queued> ring;
			size_t first = 0, count = 0;
			std::vector<uint8_t> beacon; // goes before all others, alone
		};
		struct Channel
		{
			int pipe = -1; // -1: a read
			bool running = false, stalled = false, beacon = false;
			int frames = 0;
			int failures = 0;
			Clock::time_point again{};
		};

		void Checksum(uint8_t* descriptor)
		{
			descriptor[28] = descriptor[29] = 0;
			uint8_t low = 0, high = 0;
			for (int i = 0; i < 32; i += 2)
				low ^= descriptor[i], high ^= descriptor[i + 1];
			descriptor[28] = low;
			descriptor[29] = high;
		}

		class Rtl8821au final : public Radio
		{
		public:
			Rtl8821au(std::shared_ptr<ps5::usb::Device> device, std::vector<uint8_t> firmware)
				: m_device(std::move(device)), m_registers(*m_device), m_firmware(std::move(firmware)) {}
			~Rtl8821au() override;

			// The pipes and what the adapter says of itself.
			bool Open(const ps5::usb::Interface& interface, std::string& why);

			bool Start(const Setup& setup, std::string& error) override;
			Mac BurntAddress() const override { return m_board.address; }
			bool SetBeacon(std::span<const uint8_t> frame, size_t timOffset, uint16_t interval) override;
			bool Send(const Transmit& transmit) override;
			uint64_t Tsf(bool& valid) const override;
			Counts Counted() const override;

		private:
			struct Beacon
			{
				std::vector<uint8_t> frame;
				size_t tim = 0;
				uint16_t interval = 100;
			};

			// bring-up, in the order it happens
			bool Steps(std::span<const PowerStep> steps);
			bool PowerForReading();
			bool ReadBoard();
			bool PowerUp(std::string& error);
			void PowerDown();
			void StopProcessor();
			bool GiveFirmware();
			void SetUpMac();
			void LoadTable(std::span<const Pair> table, void (Rtl8821au::*put)(uint32_t, uint32_t));
			bool Matches(uint32_t condition) const;
			void PutBaseband(uint32_t address, uint32_t value);
			void PutGain(uint32_t address, uint32_t value) { m_registers.Write32(static_cast<uint16_t>(address), value); }
			void PutRadio(uint32_t address, uint32_t value);
			void SwitchBand(bool five);
			void SetChannel(uint8_t channel);
			void SetPower();
			void Calibrate();
			void BecomeAccessPoint(const Mac& address);

			// the registers' thread
			void Tend();
			void ReadClock();
			bool PutBeacon(const Beacon& beacon);
			void Watch();
			void WatchSensitivity();
			void WatchTemperature();

			// the pipes' thread
			void Carry();
			void TakeEnded(const ps5::usb::Ended& ended);
			void Parse(const uint8_t* data, size_t length);
			void Pump(int pipe); // m_pipeLock held
			void SubmitRead(int channel); // m_pipeLock held
			void Lose(const char* why);

			std::shared_ptr<ps5::usb::Device> m_device;
			Registers m_registers;
			std::vector<uint8_t> m_firmware;
			Board m_board;
			uint8_t m_readEndpoint = 0;
			uint16_t m_packetSize = 512;
			std::array<int, 4> m_pipeOf{}; // by Queue
			int m_beaconPipe = 0;
			uint8_t m_channel = 36;
			bool m_powered = false;
			Setup m_setup;

			std::thread m_carrier, m_tender;
			std::atomic<bool> m_stop{false}, m_dead{false}, m_running{false};
			std::once_flag m_lost;

			mutable std::mutex m_pipeLock; // the channels, the pipes
			std::vector<Pipe> m_pipes;
			std::vector<Channel> m_channels;
			std::condition_variable m_beaconGone; // with m_pipeLock
			enum class BeaconState : uint8_t { None, Waiting, Sent, Failed } m_beaconState = BeaconState::None;
			int m_writesFailed = 0; // in a row

			std::mutex m_tendLock;
			std::condition_variable m_tend;
			bool m_beaconNew = false;
			Beacon m_beacon;
			uint16_t m_intervalSet = 0; // the registers' thread only, as what follows
			bool m_beaconOn = false;

			mutable std::mutex m_clockLock;
			uint64_t m_clock = 0;
			Clock::time_point m_clockRead{};
			bool m_clockKnown = false;

			std::atomic<uint64_t> m_sent{0}, m_received{0}, m_refused{0}, m_badFcs{0}, m_usbErrors{0}, m_receivedBytes{0};
			std::atomic<int> m_strength{0};	 // of what comes for us, 0 to 100 (dBm + 100), 16 times
			std::atomic<uint32_t> m_forUs{0}; // frames
			std::atomic<uint8_t> m_lastRate{8};

			// sensitivity
			uint8_t m_gains[4]{};
			uint16_t m_alarms[4]{};
			uint8_t m_gainTrend = 0;
			bool m_damping = false;
			uint8_t m_dampingStrength = 0, m_dampingCount = 0, m_weakest = 255, m_weakestBefore = 255;
			uint32_t m_forUsBefore = 0;
			int m_quietRounds = 100;
			uint64_t m_receivedBytesBefore = 0;
			bool m_together = false;
			// temperature
			bool m_thermalAsked = false, m_thermalFirst = true;
			uint32_t m_thermalAverage = 0; // 1024 times
			uint8_t m_thermalCalibrated = 0;
			int m_swingBase = 24, m_swingMore = 0, m_powerMore = 0;
		};

		// ---- the pipes ----

		bool Rtl8821au::Open(const ps5::usb::Interface& interface, std::string& why)
		{
			for (const ps5::usb::Endpoint& endpoint : interface.endpoints)
			{
				if (endpoint.type != 2)
					continue;
				if (endpoint.In())
					m_readEndpoint = endpoint.address;
				else if (m_pipes.size() < 4)
				{
					m_pipes.emplace_back().endpoint = endpoint.address;
					m_packetSize = endpoint.size;
				}
			}
			if (!m_readEndpoint || m_pipes.size() < 2)
			{
				why = "The Wi-Fi adapter does not have the USB pipes its chip should have.";
				return false;
			}
			// Which pipe is which of the chip's queues: high, normal, low, extra in the order of the descriptors.
			//                                       Management BestEffort Video Voice    beacon: always high
			static constexpr int kPipes[3][4] = {{0, 1, 0, 0}, {0, 2, 1, 0}, {3, 2, 1, 1}};
			std::copy_n(kPipes[m_pipes.size() - 2], 4, m_pipeOf.begin());

			const int count = kReads + kWritesEach * static_cast<int>(m_pipes.size());
			m_channels.resize(static_cast<size_t>(count));
			int error = m_device->Channels(count);
			for (int i = 0; i < count && !error; ++i)
			{
				Channel& channel = m_channels[static_cast<size_t>(i)];
				channel.stalled = true; // both ends start counting packets anew
				if (i >= kReads)
					channel.pipe = (i - kReads) / kWritesEach;
				error = m_device->OpenChannel(i, channel.pipe < 0 ? m_readEndpoint : m_pipes[static_cast<size_t>(channel.pipe)].endpoint,
					channel.pipe < 0 ? kReadSize : kWriteSize);
			}
			if (error)
			{
				why = error == EBUSY || error == EACCES || error == EPERM
						  ? "The Wi-Fi adapter is there, but the console's system or another program holds it (error " + std::to_string(error) + ")."
						  : "The Wi-Fi adapter's USB pipes could not be opened (error " + std::to_string(error) + ").";
				return false;
			}

			const bool read = PowerForReading() && ReadBoard();
			if (m_registers.Works())
				Steps(kPowerOff);
			if (!read)
			{
				why = m_registers.Works() ? "The Wi-Fi adapter's chip did not wake up."
										  : "The Wi-Fi adapter does not answer (error " + std::to_string(m_registers.Error()) + ").";
				return false;
			}
			for (Pipe& pipe : m_pipes)
				pipe.ring.resize(kFramesQueued);
			return true;
		}

		Rtl8821au::~Rtl8821au()
		{
			m_running = false;
			{
				std::scoped_lock lock(m_tendLock);
				m_stop = true;
			}
			m_tend.notify_all();
			if (m_tender.joinable())
				m_tender.join(); // before the other: it may wait for a beacon to be carried
			if (m_carrier.joinable())
				m_carrier.join();
			if (m_powered)
				PowerDown();
		}

		void Rtl8821au::Lose(const char* why)
		{
			m_dead = true;
			m_running = false;
			m_tend.notify_all();
			std::call_once(m_lost, [&] {
				Log("gamepad: the Wi-Fi adapter: %s", why);
				if (m_setup.lost)
					m_setup.lost(why);
			});
		}

		void Rtl8821au::SubmitRead(int index)
		{
			Channel& channel = m_channels[static_cast<size_t>(index)];
			const int error = m_device->Submit(index, kReadSize, channel.stalled);
			channel.running = error == 0;
			channel.stalled = false;
			if (!error)
				return;
			m_usbErrors.fetch_add(1, std::memory_order_relaxed);
			channel.stalled = true;
			channel.again = Clock::now() + milliseconds(std::min(20 * ++channel.failures, 1000));
		}

		// Whatever waits for this pipe goes onto its free channels.
		void Rtl8821au::Pump(int index)
		{
			Pipe& pipe = m_pipes[static_cast<size_t>(index)];
			for (int i = kReads + index * kWritesEach; i < kReads + (index + 1) * kWritesEach && (pipe.count || !pipe.beacon.empty()); ++i)
			{
				Channel& channel = m_channels[static_cast<size_t>(i)];
				if (channel.running)
					continue;
				uint8_t* const data = m_device->Data(i);
				size_t length = 0;
				channel.frames = 0;
				channel.beacon = !pipe.beacon.empty();
				if (channel.beacon)
				{
					length = pipe.beacon.size();
					std::memcpy(data, pipe.beacon.data(), length);
					pipe.beacon.clear();
				}
				while (!channel.beacon && pipe.count && channel.frames < kFramesTogether)
				{
					const Queued& next = pipe.ring[pipe.first];
					const size_t place = (length + 7) & ~size_t{7};
					if (place + next.length > kWriteSize)
						break;
					std::memset(data + length, 0, place - length);
					std::memcpy(data + place, next.bytes.data(), next.length);
					length = place + next.length;
					pipe.first = (pipe.first + 1) % pipe.ring.size();
					--pipe.count;
					++channel.frames;
				}
				if (channel.frames > 1)
				{
					data[31] = static_cast<uint8_t>(channel.frames); // how many there are, in the first one's
					Checksum(data);
				}
				const int error = m_device->Submit(i, static_cast<uint32_t>(length), channel.stalled);
				channel.running = error == 0;
				channel.stalled = error != 0;
				if (error)
				{
					m_usbErrors.fetch_add(1, std::memory_order_relaxed);
					m_refused.fetch_add(static_cast<uint64_t>(channel.frames), std::memory_order_relaxed);
					if (channel.beacon)
					{
						m_beaconState = BeaconState::Failed;
						m_beaconGone.notify_all();
					}
				}
			}
		}

		void Rtl8821au::TakeEnded(const ps5::usb::Ended& ended)
		{
			if (ended.channel < 0 || static_cast<size_t>(ended.channel) >= m_channels.size())
				return;
			Channel& channel = m_channels[static_cast<size_t>(ended.channel)];
			if (channel.pipe < 0)
			{
				if (ended.ok) // its bytes are this thread's until it is submitted again
					Parse(m_device->Data(ended.channel), ended.length);
				std::scoped_lock lock(m_pipeLock);
				channel.running = false;
				if (ended.ok)
				{
					channel.failures = 0;
					SubmitRead(ended.channel);
					return;
				}
				m_usbErrors.fetch_add(1, std::memory_order_relaxed);
				channel.stalled = true;
				channel.again = Clock::now() + milliseconds(std::min(20 * ++channel.failures, 1000));
				return;
			}
			bool stuck = false;
			{
				std::scoped_lock lock(m_pipeLock);
				channel.running = false;
				channel.stalled = !ended.ok;
				if (ended.ok)
				{
					m_sent.fetch_add(static_cast<uint64_t>(channel.frames), std::memory_order_relaxed);
					m_writesFailed = 0;
				}
				else
				{
					m_usbErrors.fetch_add(1, std::memory_order_relaxed);
					m_refused.fetch_add(static_cast<uint64_t>(channel.frames), std::memory_order_relaxed);
					stuck = ++m_writesFailed >= 10; // each took a second
				}
				if (channel.beacon)
				{
					m_beaconState = ended.ok ? BeaconState::Sent : BeaconState::Failed;
					m_beaconGone.notify_all();
				}
				if (!stuck)
					Pump(channel.pipe);
			}
			if (stuck)
				Lose("it no longer takes what is to be sent");
		}

		void Rtl8821au::Carry()
		{
			ps5::usb::NameThread("PadRadio");
			{
				std::scoped_lock lock(m_pipeLock);
				for (int i = 0; i < kReads; ++i)
					SubmitRead(i);
			}
			while (!m_stop && !m_dead)
			{
				for (;;)
				{
					ps5::usb::Ended ended;
					ps5::usb::Device::Next next;
					{
						std::scoped_lock lock(m_pipeLock);
						next = m_device->Collect(ended);
					}
					if (next == ps5::usb::Device::Next::Gone)
						return Lose("unplugged");
					if (next == ps5::usb::Device::Next::None || m_stop || m_dead)
						break;
					TakeEnded(ended);
				}
				bool waiting = false;
				{
					std::scoped_lock lock(m_pipeLock);
					const auto now = Clock::now();
					for (int i = 0; i < kReads; ++i)
						if (!m_channels[static_cast<size_t>(i)].running)
						{
							if (now >= m_channels[static_cast<size_t>(i)].again)
								SubmitRead(i);
							waiting |= !m_channels[static_cast<size_t>(i)].running;
						}
				}
				m_device->Wait(waiting ? 10 : 50);
			}
		}

		// One read of the bulk pipe: frames, each with a descriptor and the receiver's report in front, at multiples of 8.
		void Rtl8821au::Parse(const uint8_t* data, size_t length)
		{
			for (size_t at = 0; at + kRxDescriptor < length;)
			{
				const uint8_t* const descriptor = data + at;
				const uint32_t word0 = Little32(descriptor);
				const size_t bytes = word0 & 0x3fff;
				const size_t report = (word0 >> 16 & 15) * 8;
				const size_t offset = kRxDescriptor + report + (word0 >> 24 & 3);
				const bool strength = (word0 & Bit(26)) != 0;
				const bool message = (Little32(descriptor + 8) & Bit(28)) != 0; // the firmware's, not a frame
				const uint8_t rate = Little32(descriptor + 12) & 0x7f;
				// What cannot be: the rest of this read is not looked at.
				if (rate >= 84 || (report != 0 && report != 32) || (strength && !report) || bytes > kLongestReceived || (!message && bytes <= 4) || at + offset + bytes > length)
				{
					m_usbErrors.fetch_add(1, std::memory_order_relaxed);
					return;
				}
				at += (offset + bytes + 7) & ~size_t{7};
				if (message)
					continue;
				if (word0 & Bit(14))
				{
					m_badFcs.fetch_add(1, std::memory_order_relaxed);
					continue;
				}
				Received received;
				received.frame = {descriptor + offset, bytes - 4};
				received.tsf = Little32(descriptor + 20);
				if (strength && rate >= 4)
					received.signal = static_cast<int8_t>(std::max(static_cast<int>(descriptor[offset - report] & 0x7f) - 110, -120));
				if (received.frame.size() < 10)
					continue;
				m_received.fetch_add(1, std::memory_order_relaxed);
				m_receivedBytes.fetch_add(bytes, std::memory_order_relaxed);
				if (strength && std::equal(m_setup.address.begin(), m_setup.address.end(), received.frame.begin() + 4) && (received.frame[0] & 0x0c) != 4)
				{
					const int now = std::clamp(received.signal + 100, 0, 100) * 16;
					const int before = m_strength.load(std::memory_order_relaxed);
					m_strength.store(m_forUs.load(std::memory_order_relaxed) ? (before * 15 + now) / 16 : now, std::memory_order_relaxed);
					m_forUs.fetch_add(1, std::memory_order_relaxed);
				}
				if (m_setup.received)
					m_setup.received(received);
			}
		}

		bool Rtl8821au::Send(const Transmit& transmit)
		{
			const std::span<const uint8_t> frame = transmit.frame;
			if (!m_running || frame.size() < 24 || frame.size() > kLongestSent || static_cast<size_t>(transmit.rate) >= std::size(kRates) ||
				static_cast<size_t>(transmit.queue) >= m_pipeOf.size())
			{
				m_refused.fetch_add(1, std::memory_order_relaxed);
				return false;
			}
			static constexpr uint8_t kSelect[] = {18, 0, 5, 6};
			const uint8_t rate = kRates[static_cast<size_t>(transmit.rate)];
			const bool group = (frame[4] & 1) != 0;
			// Management frames, and data frames without data, are numbered by the adapter, as under Linux; the others have their number.
			const bool numbered = (frame[0] & 0x0c) == 0 || (frame[0] & 0x4c) == 0x48;
			uint32_t words[10]{};
			words[0] = static_cast<uint32_t>(frame.size()) | kDescriptor << 16 | (group ? Bit(24) : 0) | Bit(26) | (numbered ? Bit(31) : 0);
			words[1] = static_cast<uint32_t>(kSelect[static_cast<size_t>(transmit.queue)]) << 8 | (rate < 12 ? 7u : 5u) << 16;
			words[3] = Bit(8) | Bit(10) | (transmit.rts ? Bit(12) : 0); // this rate and no other
			words[4] = rate | 0x1fu << 8 | Bit(17) | std::min<uint32_t>(transmit.retries, 63) << 18 | (transmit.rts ? 8u << 24 : 0); // RTS at 24 Mb/s
			words[5] = transmit.rts ? Bit(12) : 0;
			if (numbered)
				words[8] = Bit(15);
			else
				words[9] = static_cast<uint32_t>((frame[22] | frame[23] << 8) >> 4) << 12;

			const int index = m_pipeOf[static_cast<size_t>(transmit.queue)];
			std::scoped_lock lock(m_pipeLock);
			Pipe& pipe = m_pipes[static_cast<size_t>(index)];
			if (pipe.count == pipe.ring.size())
			{
				m_refused.fetch_add(1, std::memory_order_relaxed);
				return false;
			}
			Queued& place = pipe.ring[(pipe.first + pipe.count) % pipe.ring.size()];
			for (size_t i = 0; i < 10; ++i)
				PutLittle32(place.bytes.data() + 4 * i, words[i]);
			Checksum(place.bytes.data());
			std::memcpy(place.bytes.data() + kDescriptor, frame.data(), frame.size());
			place.length = static_cast<uint16_t>(kDescriptor + frame.size());
			++pipe.count;
			m_lastRate.store(rate, std::memory_order_relaxed);
			Pump(index);
			return true;
		}

		Radio::Counts Rtl8821au::Counted() const
		{
			Counts counts;
			counts.sent = m_sent.load(std::memory_order_relaxed);
			counts.received = m_received.load(std::memory_order_relaxed);
			counts.refused = m_refused.load(std::memory_order_relaxed);
			counts.badFcs = m_badFcs.load(std::memory_order_relaxed);
			counts.usbErrors = m_usbErrors.load(std::memory_order_relaxed) + m_registers.Failures();
			return counts;
		}

		// ---- waking the chip ----

		bool Rtl8821au::Steps(std::span<const PowerStep> steps)
		{
			for (const PowerStep& step : steps)
				switch (step.kind)
				{
				case PowerStep::Write: m_registers.Change8(step.address, step.mask, step.value & step.mask); break;
				case PowerStep::Microseconds: Pause(microseconds(step.value)); break;
				case PowerStep::Milliseconds: Pause(milliseconds(step.value)); break;
				case PowerStep::Poll:
					if (!m_registers.Until(milliseconds(1000), microseconds(50), [&] { return (m_registers.Read8(step.address) & step.mask) == step.value; }))
					{
						Log("gamepad: the Wi-Fi chip's register %x did not become %x", step.address, step.value);
						return false;
					}
					break;
				}
			return m_registers.Works();
		}

		// Enough of the chip to read what it says of itself.
		bool Rtl8821au::PowerForReading()
		{
			Registers& r = m_registers;
			m_board.cut = r.Read32(kSysConfig) >> 12 & 15;
			const auto prepare = [&] {
				r.Write8(kLock, 0);
				r.Write8(kRegulator, r.Read32(kSysConfig) & Bit(24) ? 0xc3 : 0x83);
			};
			prepare();
			const bool on = r.Read8(kCommand) != 0xea && !(r.Read8(kSysStatus + 1) & 1);
			if (on) // from an earlier program: off first
			{
				Steps(kPowerOff);
				prepare();
			}
			if (!Steps(kPowerOn))
				return false;
			r.Write8(kCommand, 0xff);
			Pause(milliseconds(2));
			r.Write8(kSequenceControl, 0x7f);
			Pause(milliseconds(2));
			r.Change8(kSysClock, 0, Bit(3));
			r.Change16(kGpio, Bit(12), 0);
			r.Write16(kCommand, 0x2ff);
			r.Write8(0x01a0, 0xfd);
			return r.Works();
		}

		bool Rtl8821au::ReadBoard()
		{
			Registers& r = m_registers;
			r.Write8(kEfuseAccess, 0x69);
			r.Change16(kSysFunctions, 0, Bit(12));
			r.Change16(kSysClock, 0, Bit(5) | Bit(1));
			r.Change32(kEfuseBank, Bit(8) | Bit(9), 0);
			uint32_t control = r.Read32(kEfuse);
			const auto cell = [&](uint32_t address) -> uint8_t {
				r.Write32(kEfuse, (control & ~(0xffu | 0x3ffu << 8 | Bit(31))) | address << 8);
				if (!r.Until(milliseconds(200), microseconds(1), [&] { return ((control = r.Read32(kEfuse)) & Bit(31)) != 0; }))
					return 0xff; // as if nothing were written there
				return static_cast<uint8_t>(control);
			};
			// 512 bytes that can be written once, as a log: a header (which 8 bytes, which of their four words), then these words. The last
			// one written counts.
			constexpr uint32_t kCells = 512;
			std::array<uint8_t, 512> map;
			map.fill(0xff);
			for (uint32_t at = 0; at < kCells;)
			{
				const uint8_t header = cell(at++);
				uint32_t block = header >> 4;
				uint8_t absent = header & 15;
				if (header == 0xff)
					break;
				if ((header & 0x1f) == 0x0f)
				{
					const uint8_t second = at < kCells ? cell(at++) : 0xff;
					if (second == 0xff)
						break;
					block = (second & 0xf0u) >> 1 | header >> 5;
					absent = second & 15;
				}
				for (uint32_t word = 0; word < 4; ++word)
				{
					if (absent & Bit(word))
						continue;
					const uint32_t place = block * 8 + word * 2;
					if (at + 2 > kCells || place + 2 > map.size())
					{
						Log("gamepad: the Wi-Fi adapter's description of itself is damaged");
						at = kCells;
						break;
					}
					map[place] = cell(at++);
					map[place + 1] = cell(at++);
				}
			}
			r.Write8(kEfuseAccess, 0);

			const auto orZero = [&](size_t place) { return map[place] == 0xff ? uint8_t{0} : map[place]; };
			Board& b = m_board;
			b.crystal = map[0xb9] == 0xff ? 0x20 : map[0xb9] & 0x3f;
			b.thermal = map[0xba];
			b.amplifier2 = (orZero(0xbc) & Bit(4)) != 0;
			b.amplifier5 = (orZero(0xbc) & Bit(0)) != 0;
			b.receiver2 = (orZero(0xbd) & Bit(3)) != 0;
			b.receiver5 = (orZero(0xbf) & Bit(3)) != 0;
			b.sharedAntenna = (map[0xc3] & 1) != 0;
			b.swing2 = orZero(0xc6) & 3;
			b.swing5 = orZero(0xc7) & 3;
			std::copy_n(map.begin() + 0x22, b.power.size(), b.power.begin());
			for (uint8_t& power : b.power)
				if (power > 0x3f)
					power = 0x20; // never written: something modest
			const auto nibble = [](uint8_t value) { return static_cast<int8_t>(value > 7 ? value - 16 : value); };
			b.ofdmMore = nibble(map[0x30] & 15);
			b.htMore = nibble(map[0x30] >> 4);
			std::copy_n(map.begin() + 0x107, 6, b.address.begin());
			const bool none = std::all_of(b.address.begin(), b.address.end(), [](uint8_t byte) { return byte == 0; });
			if (none || (b.address[0] & 1))
			{
				std::random_device dice;
				for (uint8_t& byte : b.address)
					byte = static_cast<uint8_t>(dice());
				b.address[0] = static_cast<uint8_t>((b.address[0] & 0xfe) | 2);
				Log("gamepad: the Wi-Fi adapter has no address of its own; it got a made-up one");
			}
			b.bluetooth = (r.Read32(kBluetooth) & Bit(18)) != 0;
			return r.Works();
		}

		void Rtl8821au::StopProcessor()
		{
			Registers& r = m_registers;
			r.Change8(kLock, Bit(1), 0);
			r.Change8(kLock + 1, Bit(0), 0);
			const uint8_t functions = r.Read8(kSysFunctions + 1);
			r.Write8(kSysFunctions + 1, functions & ~Bit(2));
			r.Change8(kLock, Bit(1), 0);
			r.Change8(kLock + 1, 0, Bit(0));
			r.Write8(kSysFunctions + 1, functions | Bit(2));
		}

		bool Rtl8821au::GiveFirmware()
		{
			Registers& r = m_registers;
			const auto restart = [&] {
				r.Change8(kSysFunctions + 1, Bit(2), 0);
				r.Change8(kLock + 1, Bit(0), 0);
				r.Change8(kLock + 1, 0, Bit(0));
				r.Change8(kSysFunctions + 1, 0, Bit(2));
			};
			restart();
			r.Change8(kFirmwareControl, 0, Bit(0));
			if (!r.Until(milliseconds(200), milliseconds(20), [&] {
					const bool open = r.Read8(kFirmwareControl) & 1;
					if (!open)
						r.Change8(kFirmwareControl, 0, Bit(0));
					return open;
				}))
				return false;
			r.Change32(kFirmwareControl, Bit(19), 0);

			r.Change8(kFirmwareControl, 0, Bit(2)); // the sum starts anew
			const std::span<const uint8_t> program = std::span(m_firmware).subspan(32); // after its header
			for (size_t at = 0; at < program.size() && r.Works();)
			{
				const std::span<const uint8_t> page = program.subspan(at, std::min<size_t>(program.size() - at, 4096));
				r.Field(kFirmwareControl, 7u << 16, static_cast<uint32_t>(at / 4096));
				for (size_t in = 0; in < page.size();)
				{
					const size_t left = page.size() - in;
					const size_t now = left >= 196 ? 196 : left >= 8 ? 8 : 1;
					r.WriteBytes(static_cast<uint16_t>(0x1000 + in), page.data() + in, static_cast<uint16_t>(now));
					in += now;
				}
				at += page.size();
			}
			const bool whole = r.Until(milliseconds(50), microseconds(10), [&] { return (r.Read8(kFirmwareControl) & Bit(2)) != 0; });
			r.Change8(kFirmwareControl, Bit(0), 0);
			if (!whole)
				return false;

			r.Change32(kFirmwareControl, Bit(6), Bit(1)); // it may start
			restart();
			constexpr uint32_t kReady = Bit(1) | Bit(2) | Bit(6) | Bit(7);
			return r.Until(milliseconds(400), milliseconds(20), [&] { return (r.Read32(kFirmwareControl) & kReady) == kReady; });
		}

		bool Rtl8821au::Matches(uint32_t condition) const
		{
			const uint32_t cut = condition >> 24 & 15, bus = condition >> 8 & 15, package = condition >> 12 & 15, board = condition & 0xff;
			const uint32_t ours = static_cast<uint32_t>(m_board.receiver2) | static_cast<uint32_t>(m_board.amplifier2) << 1 |
								  static_cast<uint32_t>(m_board.receiver5) << 2 | static_cast<uint32_t>(m_board.amplifier5) << 3 |
								  static_cast<uint32_t>(m_board.bluetooth) << 4;
			if ((cut && cut != (m_board.cut ? m_board.cut : 15u)) || (package && package != 15) || (bus && bus != 2))
				return false;
			return !(board & 15) || (board & ours) == board;
		}

		// "if A then ... or if B then ... else ... end": the first that holds.
		void Rtl8821au::LoadTable(std::span<const Pair> table, void (Rtl8821au::*put)(uint32_t, uint32_t))
		{
			bool taken = false, applies = true;
			uint32_t condition = 0; // the second word would tell kinds of amplifiers apart; this chip's tables never ask
			for (const Pair& pair : table)
			{
				if (pair.address & Bit(31))
				{
					const uint32_t branch = pair.address >> 28 & 3;
					if (branch == 3)
						applies = true, taken = false;
					else if (branch == 2)
						applies = !taken;
					else
						condition = pair.address;
				}
				else if (pair.address & Bit(30))
				{
					applies = !taken && Matches(condition);
					taken |= applies;
				}
				else if (applies)
					(this->*put)(pair.address, pair.value);
			}
		}

		void Rtl8821au::PutBaseband(uint32_t address, uint32_t value)
		{
			switch (address)
			{
			case 0xfe: return Pause(milliseconds(50));
			case 0xfd: return Pause(milliseconds(5));
			case 0xfc: return Pause(milliseconds(1));
			case 0xfb: return Pause(microseconds(50));
			case 0xfa: return Pause(microseconds(5));
			case 0xf9: return Pause(microseconds(1));
			default: return m_registers.Write32(static_cast<uint16_t>(address), value);
			}
		}

		void Rtl8821au::PutRadio(uint32_t address, uint32_t value)
		{
			if (address == 0xffe)
				return Pause(milliseconds(50));
			if (address == 0xfe)
				return Pause(microseconds(100));
			m_registers.RfWrite(static_cast<uint8_t>(address), Registers::kWhole, value);
		}

		bool Rtl8821au::PowerUp(std::string& error)
		{
			Registers& r = m_registers;
			const auto fail = [&](const char* what) {
				error = r.Works() ? std::string("The Wi-Fi adapter's chip ") + what
								  : "The Wi-Fi adapter stopped answering (error " + std::to_string(r.Error()) + ").";
				return false;
			};
			m_board.bluetooth = (r.Read32(kBluetooth) & Bit(18)) != 0;
			m_powered = true;
			if (r.Read8(kFirmwareControl) & Bit(7)) // a program still runs in it, from a start that was not ended
			{
				StopProcessor();
				r.Write8(kFirmwareControl, 0);
				r.Change32(0x08b4, 0, Bit(6));
				r.Change8(kSysFunctions, 3, 0);
				r.Write8(kRfControl, 0);
				r.Write16(kCommand, 0);
				r.Change8(kPowerState + 1, 0, Bit(1));
				r.Until(milliseconds(10), microseconds(1), [&] { return !(r.Read8(kPowerState + 1) & Bit(1)); });
				r.Change8(kPowerState + 1, 0, Bit(0));
				r.Change8(kSysFunctions + 1, Bit(4) | Bit(7), 0);
				r.Change8(kSysFunctions + 1, 0, Bit(4) | Bit(7));
			}
			if (!Steps(kPowerOn))
				return fail("did not wake up.");
			r.Write16(kCommand, 0);
			r.Change16(kCommand, 0, 0x063f); // the DMA engines, the protocol and schedule units, the security unit, the 32 kHz timer
			if (r.Read8(kSysConfig + 3) & 1)
				r.Change8(kRegulator, 0, Bit(6));

			// The transmit memory as a list of pages: one for the queues, and the last ones in a ring for the beacon.
			for (uint32_t page = 0; page < 256; ++page)
			{
				const uint32_t next = page == kPagesForQueues - 1 ? 0xff : page == 255 ? kPagesForQueues : page + 1;
				r.Write32(0x01e0, Bit(30) | page << 8 | next);
				if (!r.Until(milliseconds(20), microseconds(1), [&] { return !(r.Read32(0x01e0) & (Bit(30) | Bit(31))); }))
					return fail("does not take its memory's layout.");
			}
			r.Change32(kTxDmaCheck, 0, Bit(9));
			if (!GiveFirmware())
				return fail("did not start its firmware.");
			r.Write8(0x01cc, 0x0f);
			SetUpMac();

			// baseband and RF chip
			r.Change8(kSysFunctions, 0, Bit(2));
			r.Change8(kSysFunctions, 0, Bit(0) | Bit(1));
			r.Write8(kRfControl, 7);
			r.Write8(kRfControlB, 7);
			LoadTable(kBasebandTable, &Rtl8821au::PutBaseband);
			LoadTable(kGainTable, &Rtl8821au::PutGain);
			r.Field(kCrystal, 0x00fff000, m_board.crystal | static_cast<uint32_t>(m_board.crystal) << 6);
			LoadTable(kRadioTable, &Rtl8821au::PutRadio);
			SwitchBand(false); // the tables are made for this start; SetChannel goes on from it
			r.Write32(0x0670, Bit(31) | Bit(30)); // no keys
			r.Write8(kSequenceControl, 0xff);
			r.Write32(0x04cc, 0x0201ffff);
			r.Write8(0x0652, 0);
			r.Change8(kGpio, Bit(5), 0);
			m_gains[0] = static_cast<uint8_t>(r.Get(kInitialGain, 0x7f));

			r.Change8(0x04c6, Bit(3), 0);
			r.Write8(kTxQueueControl + 1, 0x0f);
			r.Write8(0x02bf, 1);
			r.Write16(0x04f0, 0x3df0);
			r.Write8(0x0070, 0);
			r.Write8(0x003e, 0);
			r.Write8(0xfe58, 0);
			r.Change32(kTxQueueControl, 0, Bit(12)); // management frames are acknowledged too
			if (m_board.bluetooth) // a chip with Bluetooth inside: who has the antenna is the chip's to arrange
			{
				r.Change8(0x0790, 0x3f, 5);
				r.Write8(0x076e, Bit(2) | (m_board.sharedAntenna ? Bit(3) : 0));
				r.Write8(0x0778, 3);
				r.Change32(kGpio, 0, Bit(5));
			}
			// Nothing is encrypted or decrypted in the chip: what comes and goes is what was sent.
			r.Write16(kSecurity, 0);
			// Taken: what is for our address, and what is for everyone. With the FCS (and what an unknown key's check values are) left in.
			r.Write32(kRxFilter, Bit(31) | Bit(30) | Bit(29) | Bit(28) | Bit(26) | Bit(20) | Bit(14) | Bit(3) | Bit(2) | Bit(1));
			return r.Works() || fail("");
		}

		void Rtl8821au::SetUpMac()
		{
			Registers& r = m_registers;
			for (const Pair& pair : kMacTable)
				r.Write8(static_cast<uint16_t>(pair.address), pair.value);

			// how many pages each queue has for itself, and which queue goes to which pipe
			const size_t pipes = m_pipes.size();
			const uint32_t high = 8, low = pipes > 2 ? 8 : 0, extra = pipes > 3 ? 4 : 0, shared = kPagesForQueues - high - low - extra - 1;
			r.Write32(kPagesNormal, extra << 16);
			r.Write32(kPages, Bit(31) | high | low << 8 | shared << 16);
			for (const uint16_t boundary : {0x0424, 0x0425, 0x045d, 0x0114, 0x0209})
				r.Write8(boundary, kPagesForQueues);
			// extra 0, low 1, normal 2, high 3: voice, video, best effort, background, management, high from bit 4 on, two bits each
			static constexpr uint16_t kMaps[] = {
				3 << 4 | 3 << 6 | 2 << 8 | 2 << 10 | 3 << 12 | 3 << 14, 3 << 4 | 2 << 6 | 1 << 8 | 1 << 10 | 3 << 12 | 3 << 14,
				2 << 4 | 2 << 6 | 1 << 8 | 1 << 10 | 0 << 12 | 3 << 14};
			r.Write16(kQueueMap, (r.Read16(kQueueMap) & 7) | kMaps[pipes - 2]);
			if (pipes == 4)
				r.Write8(0x05a7, 0xff);
			r.Write16(kFifoBoundary + 2, 16128 - 128 - 1);
			r.Write8(0x060f, 4); // a report of 4 times 8 bytes before each frame
			r.Write32(0x00b0, 0);
			r.Write32(0x00b8, 0);
			r.Field(kCommand, 0x30000, 2);

			// what is received: every kind of management and data frame; of the control frames, PS-Poll
			r.Write16(0x06a0, 0xffff);
			r.Write16(0x06a2, 0x0400);
			r.Write16(0x06a4, 0xffff);
			r.Write32(0x0620, 0xffffffff);
			r.Write32(0x0624, 0xffffffff);
			r.Field(kResponseRates, 0xfffff, 0xffff1);
			r.Write16(kRetryLimit, 0x3030);
			// spaces between frames, and the queues' chances (BecomeAccessPoint has the last word on these)
			for (const uint16_t space : {0x0428, 0x063a, 0x0514, 0x0516})
				r.Write16(space, 0x100a);
			r.Write32(0x0508, 0x005ea42b);
			r.Write32(0x050c, 0x0000a44f);
			r.Write32(0x0504, 0x005ea324);
			r.Write32(0x0500, 0x002fa226);
			r.Write8(0x055c, 0x50);
			r.Write8(0x0638, 0x50);
			r.Change8(kTxQueueControl, 0, Bit(7));
			r.Write8(0x0640, 0x80);
			r.Field(kBeaconPage, 0xf0, kFramesTogether);
			r.Write8(0x0228, kFramesTogether << 1);
			// the beacon's times
			r.Write16(kBeaconControl, 0x1010 | (m_board.bluetooth ? Bit(3) : 0));
			r.Field(0x0540, 0xfffff, 0x6404);
			r.Write8(0x0558, 5);
			r.Write8(0x0559, 2);
			r.Write16(0x0510, 0x4413);
			r.Write8(0x055d, 0xff);
			// the bulk pipes' bursts, by the size of their packets
			r.Write8(0x0290, Bit(1) | 3u << 2 | (m_packetSize >= 1024 ? 0u : m_packetSize >= 512 ? 1u : 2u) << 4);
			r.Change16(kTxDmaCheck, 0, Bit(9));
			r.Write8(0xf050, 1);
			r.Write16(0x0288, 0x7400);
			r.Write8(0x0289, 0xf5);
			r.Write8(0x0456, 0x5e);
			r.Write32(0x0458, 0xffffffff);
			r.Write8(0x055c, 0x50);
			r.Write8(0x0638, 0x50);
			r.Change8(0x04c7, 0, Bit(7));
			r.Write8(0x060c, 0x18);
			r.Write8(0x0512, 0);
			r.Write16(0x04ca, 0x1f1f);
			r.Write8(kTxQueueControl, 0x80);
			r.Write32(0x0460, 0x03087777);
			r.Change8(kLock, 0, Bit(5) | Bit(6));
			static constexpr Pair kFallback[] = {{0x0444, 0x10}, {0x0448, 0xfffff000}, {0x044c, 0x10}, {0x0450, 0x003ff000},
				{0x048c, 0x15}, {0x0490, 0x003ff000}, {0x0494, 0x15}, {0x0498, 0xffcff000}};
			for (const Pair& pair : kFallback)
				r.Write32(static_cast<uint16_t>(pair.address), pair.value);
			r.Change8(kCommand, 0, Bit(6) | Bit(7));
		}

		void Rtl8821au::PowerDown()
		{
			Registers& r = m_registers;
			m_powered = false;
			const uint8_t command = r.Read8(kCommand);
			if (!r.Works() || command == 0 || command == 0xea)
				return;
			if (!m_board.bluetooth)
				r.Change16(kGpio, Bit(12), 0);
			r.Write32(0x00b4, 0xffffffff);
			r.Write32(0x00bc, 0xffffffff);
			r.Write32(0x00b0, 0);
			r.Write32(0x00b8, 0);
			const uint16_t state = r.Read16(kPowerState);
			r.Write16(kPowerState, state & ~Bit(15));
			r.Change8(0x04ec, Bit(1), 0);
			r.Write8(kCommand, 0);
			Steps(kQuiet);
			if (r.Read8(kFirmwareControl) & Bit(7))
				StopProcessor();
			r.Change8(kSysFunctions + 1, Bit(2), 0);
			r.Write8(kFirmwareControl, 0);
			Steps(kPowerOff);
			if (state & Bit(15))
				r.Change16(kPowerState, 0, Bit(15));
		}

		// ---- band, channel, power ----

		constexpr uint16_t kSwings[] = {
			0x081, 0x088, 0x090, 0x099, 0x0a2, 0x0ac, 0x0b6, 0x0c0, 0x0cc, 0x0d8, 0x0e5, 0x0f2, 0x101, 0x110, 0x120, 0x131, 0x143, 0x156, 0x16a, 0x180,
			0x197, 0x1af, 0x1c8, 0x1e3, 0x200, 0x21e, 0x23e, 0x261, 0x285, 0x2ab, 0x2d3, 0x2fe, 0x32b, 0x35c, 0x38e, 0x3c4, 0x3fe};

		void Rtl8821au::SwitchBand(bool five)
		{
			Registers& r = m_registers;
			if (!m_board.bluetooth) // the switch between the antenna's two bands is the driver's
			{
				r.Field(kLedConfig, Bit(23), 0);
				r.Field(kLedConfig, Bit(24), 1);
				r.Field(kRfeInvert, 0x0f, 7);
				r.Field(kRfeInvert, 0xf0, 7);
				r.Field(kRfeInvert, Bit(28) | Bit(29), five ? 2 : 1);
			}
			const auto amplifiers = [&](uint32_t receiver, uint32_t transmitter, bool external) {
				r.Field(kRfePins, 0xf000, receiver);
				r.Field(kRfePins, 0x00f0, transmitter);
				r.Field(kRfeInvert, Bit(20), external);
				r.Field(kRfeInvert, Bit(22), 0);
				r.Field(kRfePins, 0x0007, external ? 2 : 7);
				r.Field(kRfePins, 0x0700, external ? 2 : 7);
			};
			if (five)
			{
				amplifiers(5, 4, false);
				r.Change8(kBand, 0, Bit(7));
				r.Until(milliseconds(5), microseconds(50), [&] { return (r.Read16(0x041a) & 0x30) == 0x30; });
				r.Change32(kRxPath, 0, Bit(28) | Bit(29));
				r.Field(kTxScale, 0x0f00, 1);
				r.Field(kTxPath, 0x00f0, 0);
				r.Field(kCckRx, 0x0f000000, 15);
				r.Field(kResponseRates, 0xfffff, 0x150); // 6, 12, 24 Mb/s
			}
			else
			{
				r.Change32(kRxPath, 0, Bit(28) | Bit(29));
				amplifiers(7, 7, m_board.receiver2);
				r.Field(kTxScale, 0x0f00, 0);
				r.Field(kTxPath, 0x00f0, 1);
				r.Field(kCckRx, 0x0f000000, 1);
				r.Field(kResponseRates, 0xfffff, 0x15f);
				r.Change8(kBand, Bit(7), 0);
			}
			static constexpr uint16_t kSettings[] = {0x200, 0x16a, 0x101, 0x0b6};
			const uint8_t swing = five ? m_board.swing5 : m_board.swing2;
			r.Field(kTxScale, 0xffe00000, kSettings[swing]);
			r.Field(0x0e1c, 0xffe00000, kSettings[0]); // the second transmitter, which this chip does not have
			m_swingBase = static_cast<int>(std::find(std::begin(kSwings), std::end(kSwings), kSettings[swing]) - std::begin(kSwings));
			m_swingMore = 0;
			m_powerMore = 0;
			m_thermalAverage = 0;
			m_thermalAsked = false;
			m_thermalFirst = true;
			m_thermalCalibrated = m_board.thermal;
		}

		void Rtl8821au::SetChannel(uint8_t channel)
		{
			Registers& r = m_registers;
			m_channel = channel;
			if (!(r.Read8(kBand) & Bit(7)))
				SwitchBand(true);
			r.Field(kClockTrack, 0x1ffe0000, channel <= 48 ? 0x494 : channel <= 64 ? 0x453 : channel <= 116 ? 0x452 : 0x412);
			r.RfWrite(0x18, 0x70300, channel <= 64 ? 0x101 : channel <= 140 ? 0x301 : 0x501);
			r.RfWrite(0x18, 0x000ff, channel);
			r.Change16(kWidth, Bit(7) | Bit(8), 0);
			r.Write8(0x0483, 0);
			(void)r.Read8(0x0837);
			r.Field(kAdcClock, 0x003003c3, 0x00300200);
			r.Field(kAdc160, Bit(30), 0);
			r.Field(0x0848, 0x03c00000, 8);
			r.RfWrite(0x18, 0x00c00, 3);
			if (m_board.bluetooth) // the antenna is ours at 5 GHz
			{
				r.Change32(kLedConfig, Bit(23), 0);
				r.Change32(kLedConfig, 0, Bit(24));
				r.Change8(0x0765, 0, 0x18);
				r.Write8(kRfeInvert, 0x77);
				r.Field(kRfeInvert, 0x30000000, m_board.sharedAntenna ? 2 : 1);
			}
			SetPower();
		}

		void Rtl8821au::SetPower()
		{
			Registers& r = m_registers;
			// the channels' groups, by their last one
			static constexpr uint8_t kGroupEnds[] = {42, 50, 58, 64, 106, 114, 122, 130, 138, 144, 155, 161, 171, 177};
			const size_t group = std::min<size_t>(static_cast<size_t>(std::lower_bound(std::begin(kGroupEnds), std::end(kGroupEnds), m_channel) - std::begin(kGroupEnds)), 13);
			PowerLimit limit{m_channel, 30, 30};
			for (const PowerLimit& l : kPowerLimits)
				if (l.channel == m_channel)
					limit = l;
			const auto digits = [](uint32_t value, unsigned i) { return static_cast<int>((value >> (8 * i + 4) & 15) * 10 + (value >> 8 * i & 15)); };
			// Each kind of rates has a base, the power of its fastest one (of 802.11ac's, the eighth): the adapter's own numbers are for it.
			int base = 0, last = 0;
			for (size_t row = 0; row < std::size(kPowerByRate); ++row)
			{
				const auto [address, powers] = kPowerByRate[row];
				const bool ofdm = address < 0x0c2c;
				if (address == 0x0c24 || address == 0x0c2c || address == 0x0c3c)
					base = digits(kPowerByRate[row + 1].value, 3);
				uint32_t value = 0;
				const unsigned rates = address == 0x0c44 ? 2 : 4;
				for (unsigned i = 0; i < rates; ++i)
				{
					const int more = std::min(digits(powers, i), static_cast<int>(ofdm ? limit.ofdm : limit.ht)) - base;
					const int power = std::clamp(m_board.power[group] + (ofdm ? m_board.ofdmMore : m_board.htMore) + more + m_powerMore, 0, 0x3f);
					value |= static_cast<uint32_t>(power) << 8 * i;
					if (address == 0x0c30 && i == 3)
						last = power;
				}
				if (rates == 4)
					r.Write32(static_cast<uint16_t>(address), value);
				else
					r.Field(static_cast<uint16_t>(address), 0xffff, value);
			}
			// the three steps of the power with which a transmission's start is sent, from the fastest 802.11n rate's
			const uint32_t steps = static_cast<uint32_t>(std::max(last - 10, 2)) | static_cast<uint32_t>(std::max(last - 18, 2)) << 8 |
								   static_cast<uint32_t>(std::max(last - 24, 2)) << 16;
			r.Field(kTraining, 0xffffff, steps);
		}

		// The two halves (I and Q) of the transmitter's and the receiver's signal made equal: the chip sends itself tones and
		// measures, three times; two results that agree are taken. Everything it needed for that is put back.
		void Rtl8821au::Calibrate()
		{
			Registers& r = m_registers;
			const auto second = [&](bool on) { r.Field(kPageSelect, Bit(31), on); }; // the baseband's second page of 0xc00 to 0xeff
			static constexpr uint16_t kKept[] = {0x520, 0x550, 0x808, 0xa04, 0x90c, 0xc00, 0x838, 0x82c}, kKeptAnalog[] = {0xc5c, 0xc60, 0xc64, 0xc68};
			static constexpr uint8_t kKeptRadio[] = {0x65, 0x8f, 0x00};
			uint32_t kept[8], keptAnalog[4], keptRadio[3];
			second(false);
			for (size_t i = 0; i < 8; ++i)
				kept[i] = r.Read32(kKept[i]);
			second(false);
			for (size_t i = 0; i < 4; ++i)
				keptAnalog[i] = r.Read32(kKeptAnalog[i]);
			second(false);
			for (size_t i = 0; i < 3; ++i)
				keptRadio[i] = r.RfRead(kKeptRadio[i]);

			second(false);
			r.Write8(kTxPause, 0x3f);
			r.Field(kBeaconControl, Bit(11) | Bit(3), 0);
			r.Write8(kRxPath, 0);
			r.Field(kCca, 0x0f, 0x0c);
			r.Write8(kCckRx + 3, 0x0f);

			struct Point { int x, y; };
			const auto result = [&](uint32_t selectX, uint32_t selectY) {
				const auto value = [&](uint32_t select) {
					r.Write32(kIqkSelect, select);
					const int raw = static_cast<int>(r.Get(kIqkResult, 0x07ff0000));
					return raw & 0x400 ? raw - 0x800 : raw;
				};
				Point point;
				point.x = value(selectX);
				point.y = value(selectY);
				return point;
			};
			const auto shoot = [&] {
				r.Write32(0x0980, 0xfa000000);
				r.Write32(0x0980, 0xf8000000);
				Pause(milliseconds(10));
				r.Write32(kIqkSelect, 0);
			};
			const auto radio = [&](uint8_t address, uint32_t value) { r.RfWrite(address, Registers::kWhole, value); };
			const auto agreed = [](const std::vector<Point>& points, int near, Point& out) {
				for (size_t a = 0; a < points.size(); ++a)
					for (size_t b = a + 1; b < points.size(); ++b)
						if (std::abs(points[a].x - points[b].x) < near && std::abs(points[a].y - points[b].y) < near)
						{
							out = {(points[a].x + points[b].x) / 2, (points[a].y + points[b].y) / 2};
							return true;
						}
				return false;
			};

			std::vector<Point> sent, heard;
			for (int round = 0; round < 3 && r.Works(); ++round)
			{
				// the carrier's leak first
				second(false);
				r.Write32(0x0c60, 0x77777777);
				r.Write32(0x0c64, 0x77777777);
				r.Write32(0x0c68, 0x19791979);
				r.Field(kThreeWire, 0x0f, 4);
				r.Field(0x0c5c, 7u << 24, 7);
				radio(0xef, 0x80002);
				r.RfWrite(0x18, 0x00c00, 3);
				radio(0x30, 0x20000);
				radio(0x31, 0x0003f);
				radio(0x32, 0xf3fc3);
				radio(0x65, 0x931d5);
				radio(0x8f, 0x8a001);
				r.Write32(0x090c, 0x00008000);
				r.Field(0x0c94, 1, 1);
				r.Write32(0x0978, 0x29002000);
				r.Write32(0x097c, 0xa9002000);
				r.Write32(0x0984, 0x00462910);
				second(true);
				r.Write32(0x0c88, m_board.amplifier5 ? 0x821403f7 : 0x821403f4);
				r.Write32(0x0c8c, 0x68163e96);
				r.Write32(0x0c80, 0x18008c10);
				r.Write32(0x0c84, 0x38008c10);
				r.Write32(kIqkSelect, 0x00100000);
				shoot();
				second(false);
				r.RfWrite(0x58, 0x7fe00, r.RfRead(0x08, 0xffc00));
				second(true);

				// the transmitter
				second(false);
				radio(0xef, 0x80000);
				radio(0x30, 0x20000);
				radio(0x31, 0x0003f);
				radio(0x32, 0xf3fc3);
				radio(0x65, 0x931d5);
				radio(0x8f, 0x8a001);
				radio(0xef, 0x00000);
				r.Write32(0x090c, 0x00008000);
				r.Field(0x0c94, 1, 1);
				r.Write32(0x0978, 0x29002000);
				r.Write32(0x097c, 0xa9002000);
				r.Write32(0x0984, 0x0046a910);
				second(true);
				r.Write32(0x0c88, m_board.amplifier5 ? 0x821403f7 : 0x821403e3);
				r.Write32(0x0c8c, 0x40163e96);
				r.Write32(0x0c80, 0x18008c10);
				r.Write32(0x0c84, 0x38008c10);
				r.Write32(kIqkSelect, 0x00100000);
				shoot();
				(void)r.Read32(kIqkResult);
				(void)r.Read32(kIqkResult);
				const Point out = result(0x02000000, 0x04000000);
				sent.push_back(out);

				// the receiver, with the transmitter as it was just found
				second(false);
				radio(0xef, 0x80000);
				radio(0x30, 0x30000);
				radio(0x31, 0x0002f);
				radio(0x32, 0xfffbb);
				radio(0x8f, 0x88001);
				radio(0x65, 0x931d8);
				radio(0xef, 0x00000);
				r.Field(0x0978, 0x03ff8000, static_cast<uint32_t>(out.x) & 0x7ff);
				r.Field(0x0978, 0x000007ff, static_cast<uint32_t>(out.y) & 0x7ff);
				r.Field(0x0978, Bit(31), 1);
				r.Field(0x0978, Bit(31), 0);
				r.Write32(0x090c, 0x00008000);
				r.Write32(0x0984, 0x0046a911);
				second(true);
				r.Write32(0x0c80, 0x38008c10);
				r.Write32(0x0c84, 0x18008c10);
				r.Write32(0x0c88, 0x02140119);
				r.Write32(0x0c8c, 0x28160d00);
				r.Write32(kIqkSelect, 0x00100000);
				for (int tries = 0; tries < 10 && r.Works(); ++tries)
				{
					shoot();
					(void)r.Read32(kIqkResult);
					if (!r.Get(kIqkResult, Bit(11)))
					{
						heard.push_back(result(0x06000000, 0x08000000));
						break;
					}
					r.Field(kRxIq, 0x000003ff, 0x100);
					r.Field(kRxIq, 0x03ff0000, 0);
				}
			}

			Point take{0x200, 0};
			const bool transmitter = agreed(sent, 3, take);
			second(true);
			r.Write32(kRfWrite, 0x00000080);
			r.Write32(0x0cc4, 0x20040000);
			r.Write32(0x0cc8, 0x20000000);
			r.Field(0x0ccc, 0x7ff, static_cast<uint32_t>(take.y));
			r.Field(0x0cd4, 0x7ff, static_cast<uint32_t>(take.x));
			take = {0x200, 0};
			const bool receiver = agreed(heard, 4, take);
			if (!heard.empty())
			{
				second(false);
				r.Field(kRxIq, 0x000003ff, static_cast<uint32_t>(take.x) >> 1);
				r.Field(kRxIq, 0x03ff0000, static_cast<uint32_t>(take.y) >> 1 & 0x3ff);
			}
			if (!transmitter || !receiver)
				Log("gamepad: the Wi-Fi chip's calibration found nothing certain (%s)", transmitter ? "receiver" : receiver ? "transmitter" : "both");

			second(false);
			for (size_t i = 0; i < 3; ++i)
				radio(kKeptRadio[i], keptRadio[i]);
			second(false);
			for (size_t i = 0; i < 4; ++i)
				r.Write32(kKeptAnalog[i], keptAnalog[i]);
			second(true);
			r.Write32(0x0c80, 0);
			r.Write32(0x0c84, 0);
			r.Write32(0x0c88, 0);
			r.Write32(0x0c8c, 0x3c000000);
			r.Write32(kRfWrite, 0x00000080);
			r.Write32(0x0c94, 0);
			r.Write32(0x0cc4, 0x20040000);
			r.Write32(0x0cc8, 0x20000000);
			r.Write32(kIqkSelect, 0);
			second(false);
			for (size_t i = 0; i < 8; ++i)
				r.Write32(kKept[i], kept[i]);
		}

		// ---- the access point ----

		void Rtl8821au::BecomeAccessPoint(const Mac& address)
		{
			Registers& r = m_registers;
			for (uint16_t i = 0; i < 6; ++i)
				r.Write8(static_cast<uint16_t>(kAddress + i), address[i]);
			r.Field(kCommand, 0x30000, 3);
			r.Write8(kBeaconControl, Bit(3) | Bit(4)); // the clock runs, and follows nobody's beacons
			SetChannel(m_setup.channel);
			r.Change32(kTxControl, 0, Bit(4));
			r.Write16(kAtimWindow, 0x0a);
			Calibrate();
			for (uint16_t i = 0; i < 6; ++i)
				r.Write8(static_cast<uint16_t>(kBssid + i), address[i]);
			// How long each queue waits for the air, as access points do it (hostapd's defaults): the longest turn in 32 us, the most and the
			// fewest slots to choose from (2^n - 1), and the slots of 9 us that come before.
			struct Chance { uint16_t address, turn; uint8_t most, fewest, before; };
			static constexpr Chance kChances[] = {{0x0500, 47, 3, 2, 1}, {0x0504, 94, 4, 3, 1}, {0x0508, 0, 6, 4, 3}, {0x050c, 0, 10, 4, 7}};
			for (const Chance& chance : kChances)
			{
				r.Field(chance.address, 0x07ff0000, chance.turn);
				r.Field(chance.address, 0x0000f000, chance.most);
				r.Field(chance.address, 0x00000f00, chance.fewest);
				r.Field(chance.address, 0x000000ff, chance.before * 9u + 16);
			}
		}

		bool Rtl8821au::Start(const Setup& setup, std::string& error)
		{
			if (m_carrier.joinable() || m_dead)
			{
				error = "The Wi-Fi adapter was started already.";
				return false;
			}
			if (std::none_of(std::begin(kPowerLimits), std::end(kPowerLimits), [&](const PowerLimit& l) { return l.channel == setup.channel; }))
			{
				error = "The Wi-Fi adapter cannot use channel " + std::to_string(setup.channel) + " at 5 GHz.";
				return false;
			}
			m_setup = setup;
			const auto begun = Clock::now();
			if (!PowerUp(error))
			{
				PowerDown();
				return false;
			}
			BecomeAccessPoint(setup.address);
			ReadClock();
			if (!m_registers.Works())
			{
				error = "The Wi-Fi adapter stopped answering (error " + std::to_string(m_registers.Error()) + ").";
				return false;
			}
			Log("gamepad: the Wi-Fi adapter is an access point on channel %u: chip version %c, %zu pipes, %lld ms", setup.channel,
				'A' + m_board.cut, m_pipes.size(), static_cast<long long>(std::chrono::duration_cast<milliseconds>(Clock::now() - begun).count()));
			m_running = true;
			m_carrier = std::thread([this] { Carry(); });
			m_tender = std::thread([this] { Tend(); });
			return true;
		}

		bool Rtl8821au::SetBeacon(std::span<const uint8_t> frame, size_t timOffset, uint16_t interval)
		{
			if (!m_running || frame.size() < 36 || frame.size() > kLongestBeacon || !interval)
				return false;
			{
				std::scoped_lock lock(m_tendLock);
				m_beacon.frame.assign(frame.begin(), frame.end());
				m_beacon.tim = timOffset;
				m_beacon.interval = interval;
				m_beaconNew = true;
			}
			m_tend.notify_all();
			return true;
		}

		uint64_t Rtl8821au::Tsf(bool& valid) const
		{
			const auto now = Clock::now();
			std::scoped_lock lock(m_clockLock);
			const auto since = now - m_clockRead;
			valid = m_clockKnown && !m_dead && since < std::chrono::seconds(1);
			return m_clock + static_cast<uint64_t>(std::max<int64_t>(std::chrono::duration_cast<microseconds>(since).count(), 0));
		}

		void Rtl8821au::ReadClock()
		{
			Registers& r = m_registers;
			for (int tries = 0; tries < 3 && r.Works(); ++tries)
			{
				const uint32_t high = r.Read32(kTsf + 4);
				const auto before = Clock::now();
				const uint32_t low = r.Read32(kTsf);
				const auto after = Clock::now();
				if (r.Read32(kTsf + 4) != high || !r.Works())
					continue; // the low half went round meanwhile
				std::scoped_lock lock(m_clockLock);
				// A request the console was slow with says little: the last one is better for a while.
				if (after - before > milliseconds(1) && tries < 2 && m_clockKnown && after - m_clockRead < milliseconds(600))
					continue;
				m_clock = static_cast<uint64_t>(high) << 32 | low;
				m_clockRead = before + (after - before) / 2;
				m_clockKnown = true;
				return;
			}
		}

		// The chip keeps the beacon in the last pages of its transmit memory. It goes there like a frame, by the beacon's queue.
		bool Rtl8821au::PutBeacon(const Beacon& beacon)
		{
			Registers& r = m_registers;
			if (m_intervalSet != beacon.interval)
				r.Write16(kBeaconInterval, m_intervalSet = beacon.interval);
			if (!m_beaconOn)
			{
				// the TIM's third byte is its period
				const uint8_t period = beacon.tim && beacon.tim + 4 <= beacon.frame.size() && beacon.frame[beacon.tim] == 5 ? beacon.frame[beacon.tim + 3] : 1;
				r.Change32(kTxControl, 0, Bit(5));
				r.Write8(kDtim, period ? period - 1u : 0u);
			}

			std::vector<uint8_t> bytes(kDescriptor + beacon.frame.size());
			uint32_t words[10]{};
			words[0] = static_cast<uint32_t>(beacon.frame.size()) | kDescriptor << 16 | Bit(26);
			words[1] = 16u << 8;
			words[3] = Bit(8) | Bit(10);
			words[4] = kRates[0] | 0x1fu << 8;
			for (size_t i = 0; i < 10; ++i)
				PutLittle32(bytes.data() + 4 * i, words[i]);
			Checksum(bytes.data());
			std::copy(beacon.frame.begin(), beacon.frame.end(), bytes.begin() + kDescriptor);

			const uint8_t control = r.Read8(kBeaconControl);
			r.Change32(kBeaconPage, 0, Bit(16)); // cleared by writing it
			const uint8_t command = r.Read8(kCommand + 1);
			r.Write8(kCommand + 1, command | 1);
			r.Write8(kBeaconControl, (control & ~Bit(3)) | Bit(4));
			bool there = false;
			{
				std::unique_lock lock(m_pipeLock);
				m_beaconState = BeaconState::Waiting;
				m_pipes[static_cast<size_t>(m_beaconPipe)].beacon = std::move(bytes);
				Pump(m_beaconPipe);
				m_beaconGone.wait_for(lock, milliseconds(1500), [&] { return m_beaconState != BeaconState::Waiting || m_dead; });
				there = m_beaconState == BeaconState::Sent;
				m_beaconState = BeaconState::None;
				m_pipes[static_cast<size_t>(m_beaconPipe)].beacon.clear();
			}
			there = there && r.Until(milliseconds(20), microseconds(10), [&] { return (r.Read32(kBeaconPage) & Bit(16)) != 0; });
			r.Write16(kBeaconHead, kPagesForQueues | Bit(15));
			r.Write8(kBeaconControl, control);
			r.Write8(kCommand + 1, command);
			if (there && !m_beaconOn)
			{
				r.Change32(kTxQueueControl, 0, Bit(22));
				m_beaconOn = true;
			}
			return there && r.Works();
		}

		// ---- while it runs ----

		void Rtl8821au::Tend()
		{
			ps5::usb::NameThread("PadRadioCare");
			auto clockNext = Clock::now() + milliseconds(250);
			auto watchNext = Clock::now() + std::chrono::seconds(2);
			auto beaconNext = Clock::now();
			int beaconFailed = 0;
			Beacon beacon;
			for (;;)
			{
				bool put = false;
				{
					std::unique_lock lock(m_tendLock);
					const auto due = [&] { return m_stop || m_dead || (m_beaconNew && Clock::now() >= beaconNext); };
					if (!due())
						m_tend.wait_until(lock, m_beaconNew ? std::min(clockNext, beaconNext) : clockNext, due);
					if (m_stop || m_dead)
						return;
					put = m_beaconNew && Clock::now() >= beaconNext;
					if (put)
					{
						beacon = m_beacon;
						m_beaconNew = false;
					}
				}
				if (put)
				{
					if (PutBeacon(beacon))
					{
						if (beaconFailed)
							Log("gamepad: the Wi-Fi adapter took the beacon after %d more %s", beaconFailed, beaconFailed == 1 ? "try" : "tries");
						beaconFailed = 0;
					}
					else if (++beaconFailed <= 50)
					{
						if (beaconFailed == 1 || beaconFailed == 50)
							Log("gamepad: the Wi-Fi adapter did not take the beacon%s", beaconFailed == 50 ? ", fifty times" : "");
						std::scoped_lock lock(m_tendLock);
						m_beaconNew = true; // this one, or a newer one that came meanwhile
						beaconNext = Clock::now() + milliseconds(100);
					}
					clockNext = Clock::now(); // it stood still meanwhile
				}
				if (Clock::now() >= clockNext)
				{
					ReadClock();
					clockNext = Clock::now() + milliseconds(250);
				}
				if (Clock::now() >= watchNext && m_registers.Works())
				{
					Watch();
					watchNext = Clock::now() + std::chrono::seconds(2);
				}
				if (!m_registers.Works())
					return Lose(ps5::usb::MeansGone(m_registers.Error()) ? "unplugged" : "it no longer answers");
			}
		}

		void Rtl8821au::Watch()
		{
			Registers& r = m_registers;
			WatchSensitivity();
			WatchTemperature();
			// Several received frames in one read: worth its millisecond only when many come.
			const uint64_t bytes = m_receivedBytes.load(std::memory_order_relaxed);
			const bool together = (bytes - m_receivedBytesBefore) >> 18 >= 1; // about 1 Mb/s over two seconds
			m_receivedBytesBefore = bytes;
			r.Write16(kRxAggregation, together ? 0x2005 : 0x0100);
			r.Change8(kQueueMap, 0, Bit(2));
			if (together != m_together)
				Log("gamepad: the Wi-Fi adapter hands frames over %s", together ? "together" : "one by one");
			m_together = together;
		}

		// The gain the receiver starts with: higher numbers hear less, and less noise is taken for a frame.
		void Rtl8821au::WatchSensitivity()
		{
			Registers& r = m_registers;
			const bool cck = (r.Read32(kRxPath) & Bit(28)) != 0;
			const uint16_t cckAlarms = r.Read16(0x0a5c);
			const uint32_t alarms = r.Read16(0x0f48) + (cck ? cckAlarms : 0u);
			r.Change32(0x09a4, 0, Bit(17)); // the counters start anew
			r.Change32(0x09a4, Bit(17), 0);
			r.Change32(0x0a2c, Bit(15), 0);
			r.Change32(0x0a2c, 0, Bit(15));
			r.Change32(0x0b58, 0, Bit(0));
			r.Change32(0x0b58, Bit(0), 0);

			// somebody is there when something for us came in the last ten seconds
			const uint32_t forUs = m_forUs.load(std::memory_order_relaxed);
			m_quietRounds = forUs != m_forUsBefore ? 0 : std::min(m_quietRounds + 1, 100);
			m_forUsBefore = forUs;
			const bool peer = m_quietRounds < 5;
			m_weakestBefore = m_weakest;
			m_weakest = peer ? static_cast<uint8_t>(m_strength.load(std::memory_order_relaxed) / 16) : 255;

			// Going up and down in turn: it stays where it is for a while.
			if (m_damping)
			{
				if (std::abs(m_weakest - m_dampingStrength) <= 3 && m_dampingCount++ <= 20)
					return;
				m_damping = false;
			}
			else
			{
				constexpr uint16_t kMany = 500, kFew = 250;
				const uint8_t* g = m_gains;
				const uint16_t* a = m_alarms;
				const uint8_t trend = m_gainTrend & 15;
				const bool swings = trend == 5 ? g[0] >= g[1] + 2 && g[2] >= g[3] + 2 && a[0] > kMany && a[1] < kFew && a[2] > kMany && a[3] < kFew
								  : trend == 9 ? g[0] >= g[1] + 4 && g[3] >= g[2] + 2 && a[0] > kMany && a[1] < kFew && a[2] < kFew && a[3] > kMany
											   : false;
				if (swings)
				{
					m_damping = true;
					m_dampingCount = 0;
					m_dampingStrength = m_weakest;
					return;
				}
			}
			static constexpr uint16_t kAlarmsPeer[] = {750, 500, 250}, kAlarmsAlone[] = {5000, 4000, 2000};
			static constexpr uint8_t kSteps[] = {4, 3, 2}, kStepsWeaker[] = {6, 4, 2};
			const uint16_t* const thresholds = peer ? kAlarmsPeer : kAlarmsAlone;
			const uint8_t* const steps = peer && m_weakestBefore > m_weakest ? kStepsWeaker : kSteps;
			const uint8_t before = m_gains[0];
			int gain = before - 2;
			for (int i = 0; i < 3; ++i)
				if (alarms > thresholds[i])
				{
					gain += steps[i];
					break;
				}
			const int least = peer ? 0x20 : 0x1c, middle = peer ? 0x40 : 0x26, strength = peer ? std::max<int>(m_weakest, least) : least;
			const int most = std::min(peer ? 0x5a : 0x2a, strength + 15);
			const int lower = std::clamp(strength, least, middle);
			gain = std::clamp(gain, lower, std::clamp(lower + 15, least, most));
			m_gainTrend = static_cast<uint8_t>(m_gainTrend << 1 | (gain > m_gains[0]));
			std::copy_backward(m_gains, m_gains + 3, m_gains + 4);
			std::copy_backward(m_alarms, m_alarms + 3, m_alarms + 4);
			m_gains[0] = static_cast<uint8_t>(gain);
			m_alarms[0] = static_cast<uint16_t>(alarms);
			if (gain != before)
				r.Field(kInitialGain, 0x7f, static_cast<uint32_t>(gain));
		}

		// A warm transmitter is a weaker one: every other time the thermometer is started, then read.
		void Rtl8821au::WatchTemperature()
		{
			Registers& r = m_registers;
			if (!m_thermalAsked)
			{
				r.RfWrite(0x42, 0x30000, 3);
				m_thermalAsked = true;
				return;
			}
			m_thermalAsked = false;
			if (m_board.thermal == 0xff) // never measured
				return;
			const uint32_t now = r.RfRead(0x42, 0xfc00);
			m_thermalAverage = m_thermalAverage ? (m_thermalAverage * 3 + now * 1024) / 4 : now * 1024;
			const int average = static_cast<int>(m_thermalAverage / 1024);
			const bool calibrate = std::abs(average - m_thermalCalibrated) >= 8;
			if (calibrate)
				m_thermalCalibrated = static_cast<uint8_t>(average);
			if (m_thermalFirst || average != static_cast<int>(now))
			{
				m_thermalFirst = false;
				const size_t degrees = std::min<size_t>(static_cast<size_t>(std::abs(average - m_board.thermal)), std::size(kThermalSwing) - 1);
				const int more = average > m_board.thermal ? kThermalSwing[degrees] : -kThermalSwing[degrees];
				if (more != m_swingMore)
				{
					m_swingMore = more;
					// The swing has room up to a point that depends on the rate; the rest goes into the power's own number.
					const uint8_t rate = m_lastRate.load(std::memory_order_relaxed);
					const int most = rate == 11 || (rate >= 17 && rate <= 19) ? 28 : rate >= 12 && rate <= 14 ? 34 : 30;
					const int wanted = std::max(m_swingBase + more, 0);
					const int swing = std::min(wanted, most);
					r.Field(kTxScale, 0xffe00000, kSwings[swing]);
					if (wanted - swing != m_powerMore)
					{
						m_powerMore = wanted - swing;
						SetPower();
					}
				}
			}
			if (calibrate)
				Calibrate();
		}
	}

	void SetFirmware(std::function<FirmwareAnswer(std::vector<uint8_t>& bytes)> provider)
	{
		std::scoped_lock lock(s_firmwareLock);
		s_firmware = std::move(provider);
	}

	std::unique_ptr<Radio> OpenRtl8821au(ps5::usb::Bus& bus, std::string& name, std::string& why)
	{
		std::vector<ps5::usb::Node> nodes;
		if (!bus.List(nodes))
		{
			why = "The console's USB devices could not be listed.";
			return nullptr;
		}
		why = "No USB Wi-Fi adapter with the chip RTL8811AU or RTL8821AU is plugged in.";
		for (const ps5::usb::Node& node : nodes)
		{
			if (node.path == ps5::usb::kConsoleRadioNode)
				continue;
			int error = 0;
			std::shared_ptr<ps5::usb::Device> device = bus.Open(node, error);
			ps5::usb::Identity identity;
			if (!device || !device->Identify(identity) ||
				std::none_of(std::begin(kIds), std::end(kIds), [&](const Id& id) { return id.vendor == identity.vendor && id.product == identity.product; }))
				continue;
			name = identity.name;
			const std::vector<ps5::usb::Interface> interfaces = ps5::usb::Interfaces(device->Configuration());
			const auto interface = std::find_if(interfaces.begin(), interfaces.end(), [](const ps5::usb::Interface& i) {
				return i.interfaceClass == 0xff && std::any_of(i.endpoints.begin(), i.endpoints.end(), [](const ps5::usb::Endpoint& e) { return e.type == 2; });
			});
			if (interface == interfaces.end())
			{
				why = "The Wi-Fi adapter does not show its USB pipes.";
				continue;
			}
			std::vector<uint8_t> firmware;
			FirmwareAnswer answer = FirmwareAnswer::Missing;
			{
				std::scoped_lock lock(s_firmwareLock);
				if (s_firmware)
					answer = s_firmware(firmware);
			}
			if (answer != FirmwareAnswer::Here || firmware.size() <= 32 || firmware.size() > 32 + 8 * 4096)
			{
				why = answer == FirmwareAnswer::Coming ? "The Wi-Fi adapter's firmware is being downloaded."
													   : "The Wi-Fi adapter's firmware could not be downloaded: the console needs the internet for it once.";
				return nullptr;
			}
			auto radio = std::make_unique<Rtl8821au>(std::move(device), std::move(firmware));
			if (!radio->Open(*interface, why))
			{
				Log("gamepad: %s (%s): %s", node.path.c_str(), name.c_str(), why.c_str());
				continue;
			}
			why.clear();
			return radio;
		}
		return nullptr;
	}

	std::unique_ptr<Radio> OpenRadio(std::string& name, std::string& why)
	{
		ps5::usb::Bus* const bus = ps5::usb::SystemBus();
		if (!bus)
		{
			why = "This build of Cemu cannot reach USB devices.";
			return nullptr;
		}
		return OpenRtl8821au(*bus, name, why);
	}
}
