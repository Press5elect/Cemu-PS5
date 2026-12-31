// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a made-up RTL8821AU for gamepad_radio_test.cpp: the registers a driver waits for, the memory with the adapter's
// description, the firmware's place, the RF chip behind the baseband, the beacon's place, and a USB device with the bulk pipes.
#pragma once

#include "usb/UsbBus.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace ps5::test
{
	using Bytes = std::vector<uint8_t>;

	// The chip. Every write is kept, in order.
	class FakeChip
	{
	public:
		struct Write
		{
			uint16_t address = 0;
			uint8_t bytes = 0; // of a register; 0: `data` went into the firmware's window or through the bulk pipe
			uint32_t value = 0;
			Bytes data;
			bool operator==(const Write&) const = default;
		};
		struct Options
		{
			uint8_t cut = 1;
			bool bluetooth = false;
			uint32_t seed = 1;		  // of what the calibration measures
			bool calibrates = true;	  // it measures about the same each time
			bool ignoresFirmware = false, ignoresBeacon = false;
			uint8_t thermometer = 0x1a;
		};

		explicit FakeChip(const Options& options) : options(options)
		{
			cells.fill(0xff);
			registers[0x100] = 0xea;
			registers[0xf5] = 1;
			registers[0x06] = 2;
			registers[0xf1] = static_cast<uint8_t>(options.cut << 4);
			if (options.bluetooth)
				registers[0x6a] = 4;
			registers[0x41a] = 0x30;
			registers[0x80] = 0;
			registers[0xc50] = 0x20;
			registers[0xc00] = 0;
			registers[0x550] = 0x10;
			for (int i = 0x808; i < 0x80c; ++i)
				registers[static_cast<size_t>(i)] = 0x11;
			radio[0x18] = 0x12d00;
			radio[0x08] = 0x0a5c0;
		}

		// The adapter's description, a block of eight bytes at a time, as the maker's tools write it.
		void Describe(const std::array<uint8_t, 512>& map)
		{
			size_t at = 0;
			for (size_t block = 0; block < 64; ++block)
			{
				uint8_t absent = 0;
				for (size_t word = 0; word < 4; ++word)
					if (map[block * 8 + word * 2] == 0xff && map[block * 8 + word * 2 + 1] == 0xff)
						absent |= static_cast<uint8_t>(1 << word);
				if (absent == 15)
					continue;
				if (block < 15)
					cells[at++] = static_cast<uint8_t>(block << 4 | absent);
				else
				{
					cells[at++] = static_cast<uint8_t>((block & 7) << 5 | 0x0f);
					cells[at++] = static_cast<uint8_t>((block >> 3) << 4 | absent);
				}
				for (size_t word = 0; word < 4; ++word)
					if (!(absent & 1 << word))
					{
						cells[at++] = map[block * 8 + word * 2];
						cells[at++] = map[block * 8 + word * 2 + 1];
					}
			}
		}

		void Read(uint16_t address, uint8_t* data, uint16_t length)
		{
			std::scoped_lock lock(mutex);
			++reads;
			if (Second(address))
			{
				std::memcpy(data, &second[address - 0xc00u], length);
				return;
			}
			if (address == 0xd00 && length == 4) // what the calibration measured
				Put(0xd00, Measured());
			if ((address & ~3) == 0xd04 || (address & ~3) == 0xd08)
				Put(static_cast<uint16_t>(address & ~3), radio[registers[0x8b0]]);
			if ((address & ~7) == 0x560)
			{
				const uint64_t now = Time();
				std::memcpy(&registers[0x560], &now, 8);
			}
			std::memcpy(data, &registers[address], length);
		}

		void Put(uint16_t address, uint32_t value) { std::memcpy(&registers[address], &value, 4); }
		uint32_t Get(uint16_t address) const
		{
			uint32_t value;
			std::memcpy(&value, &registers[address], 4);
			return value;
		}
		bool Bit(uint16_t address, unsigned bit) const { return (registers[address + bit / 8] >> bit % 8 & 1) != 0; }

		void WriteBytes(uint16_t address, const uint8_t* data, uint16_t length)
		{
			std::scoped_lock lock(mutex);
			if (address >= 0x1000 && address < 0x2000)
			{
				writes.push_back({address, 0, 0, Bytes(data, data + length)});
				const size_t at = (registers[0x82] & 7u) * 4096u + address - 0x1000u;
				if (firmware.size() < at + length)
					firmware.resize(at + length);
				std::memcpy(&firmware[at], data, length);
				return;
			}
			uint32_t value = 0;
			std::memcpy(&value, data, std::min<size_t>(length, 4));
			writes.push_back({address, static_cast<uint8_t>(length), value, {}});
			if (Second(address))
			{
				std::memcpy(&second[address - 0xc00u], data, length);
				return;
			}
			const uint8_t enabledBefore = registers[0x03], controlBefore = registers[0x550];
			const uint8_t beaconBefore = registers[0x20a];
			if ((controlBefore & 8) && address == 0x550 && !(data[0] & 8)) // the clock stops
				clock = Time();
			std::memcpy(&registers[address], data, length);
			const auto covers = [&](uint16_t which) { return which >= address && which < address + length; };

			if (covers(0x05))
				registers[0x05] &= 0xfc; // power on and power off, both at once done
			if (covers(0x100))
				registers[0xf5] = registers[0x100] ? 0 : registers[0xf5];
			if (address == 0x1e0 && length == 4 && value >> 30 == 1)
			{
				pages[value >> 8 & 0xff] = static_cast<uint8_t>(value);
				registers[0x1e3] &= 0x3f;
			}
			if (address == 0x30 && length == 4 && !(value & 0x80000000))
				Put(0x30, (value & ~0xffu) | cells[value >> 8 & 0x1ff] | 0x80000000);
			if (covers(0x80) && !options.ignoresFirmware)
			{
				if (registers[0x80] & 1)
					registers[0x80] |= 4; // the sum is right
			}
			if (covers(0x03) && !(enabledBefore & 4) && (registers[0x03] & 4) && (registers[0x80] & 2) && !options.ignoresFirmware)
				registers[0x80] |= 0xc4;
			if (address == 0xc90 && length == 4)
				radio[value >> 20 & 0xff] = value & 0xfffff;
			if (address == 0xc90 && length == 4 && (value >> 20 & 0xff) == 0x42 && (value & 0x30000) == 0x30000)
				radio[0x42] = (radio[0x42] & ~0xfc00u) | static_cast<uint32_t>(options.thermometer) << 10;
			if (covers(0x20a))
				registers[0x20a] = static_cast<uint8_t>((registers[0x20a] & ~1) | (beaconBefore & 1 & ~registers[0x20a]));
			if (!(controlBefore & 8) && (registers[0x550] & 8))
				started = std::chrono::steady_clock::now();
		}

		void Bulk(uint8_t endpoint, const uint8_t* data, size_t length)
		{
			std::scoped_lock lock(mutex);
			writes.push_back({endpoint, 0, 1, Bytes(data, data + length)});
			if (length >= 40 && (data[5] & 0x1f) == 16 && !options.ignoresBeacon && (registers[0x101] & 1))
			{
				beacon.assign(data + 40, data + length);
				registers[0x20a] |= 1;
				++beacons;
			}
		}

		uint64_t Time() const
		{
			if (!(registers[0x550] & 8))
				return clock;
			return clock + static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - started).count());
		}

		Options options;
		std::mutex mutex;
		std::array<uint8_t, 0x10004> registers{};
		std::array<uint8_t, 0x304> second{};
		std::array<uint32_t, 256> radio{};
		std::array<uint8_t, 512> cells{};
		std::array<uint8_t, 256> pages{};
		std::vector<Write> writes;
		uint64_t reads = 0;
		Bytes firmware, beacon;
		int beacons = 0;
		uint64_t clock = 0xffff0000; // about to go round its low half
		std::chrono::steady_clock::time_point started{};

	private:
		// The baseband's second page is over 0xc00 to 0xeff when this bit is set.
		bool Second(uint16_t address) const { return address >= 0xc00 && address < 0xf00 && (registers[0x82f] & 0x80); }
		uint32_t Measured()
		{
			options.seed = options.seed * 1664525 + 1013904223;
			const uint32_t noise = options.seed >> 8;
			if (!options.calibrates)
				return noise << 11 ^ noise;
			const uint8_t which = second[0xcbb - 0xc00];
			const uint32_t about = which == 2 || which == 6 ? 0x204 : 0x7f8;
			return (about + (noise & 1)) << 16;
		}
	};

	class FakeAdapter final : public ps5::usb::Device
	{
	public:
		FakeAdapter(std::shared_ptr<FakeChip> chip, int pipes) : chip(std::move(chip)), pipes(pipes) {}
		~FakeAdapter() override { destroyed = true; }
		static inline std::atomic<bool> destroyed{false};

		std::shared_ptr<FakeChip> chip;
		int pipes;
		uint16_t vendor = 0x2357, product = 0x011e;
		std::atomic<int> openError{0};
		std::atomic<bool> unplugged{false}, blocked{false};
		std::atomic<int> controlFailures{0}; // so many requests fail from now on

		bool Identify(ps5::usb::Identity& identity) override
		{
			identity.vendor = vendor;
			identity.product = product;
			identity.name = "802.11ac NIC";
			return true;
		}
		Bytes Configuration() override
		{
			Bytes c = {9, 2, 0, 0, 1, 1, 0, 0x80, 250, 9, 4, 0, 0, static_cast<uint8_t>(pipes + 1), 0xff, 0xff, 0xff, 0};
			const auto endpoint = [&](uint8_t address) { c.insert(c.end(), {7, 5, address, 2, 0, 2, 0}); };
			endpoint(0x84);
			for (int i = 0; i < pipes; ++i)
				endpoint(static_cast<uint8_t>(5 + i));
			c[2] = static_cast<uint8_t>(c.size());
			return c;
		}
		int Channels(int count) override
		{
			channels.resize(static_cast<size_t>(count));
			return openError == EBUSY ? 0 : openError.load();
		}
		int OpenChannel(int channel, uint8_t endpoint, uint32_t size) override
		{
			channels[static_cast<size_t>(channel)].endpoint = endpoint;
			channels[static_cast<size_t>(channel)].data.resize(size);
			return openError;
		}
		int Submit(int index, uint32_t length, bool) override
		{
			std::scoped_lock lock(mutex);
			if (unplugged)
				return ENXIO;
			Channel& channel = channels[static_cast<size_t>(index)];
			if (channel.busy || length > channel.data.size())
				return EINVAL;
			channel.busy = true;
			if (channel.endpoint & 0x80)
				reading.push_back(index);
			else
			{
				if (!blocked)
					chip->Bulk(channel.endpoint, channel.data.data(), length);
				ps5::usb::Ended end;
				end.channel = index;
				end.ok = !blocked;
				end.length = length;
				end.error = blocked ? ETIMEDOUT : 0;
				ended.push_back(end);
			}
			Match();
			changed.notify_all();
			return 0;
		}
		uint8_t* Data(int channel) override { return channels[static_cast<size_t>(channel)].data.data(); }
		void Cancel(int) override {}
		Next Collect(ps5::usb::Ended& out) override
		{
			std::scoped_lock lock(mutex);
			if (unplugged)
				return Next::Gone;
			if (ended.empty())
				return Next::None;
			out = ended.front();
			ended.pop_front();
			channels[static_cast<size_t>(out.channel)].busy = false;
			return Next::One;
		}
		void Wait(int milliseconds) override
		{
			std::unique_lock lock(mutex);
			changed.wait_for(lock, std::chrono::milliseconds(milliseconds), [&] { return !ended.empty() || unplugged; });
		}
		int Control(uint8_t type, uint8_t request, uint16_t value, uint16_t index, const uint8_t* data, uint16_t length) override
		{
			if (const int error = Refuse(type == 0x40 && request == 5 && index == 0))
				return error;
			chip->WriteBytes(value, data, length);
			return 0;
		}
		int ControlIn(uint8_t type, uint8_t request, uint16_t value, uint16_t index, uint8_t* data, uint16_t length, uint16_t& got) override
		{
			got = 0;
			if (const int error = Refuse(type == 0xc0 && request == 5 && index == 0))
				return error;
			chip->Read(value, data, length);
			got = length;
			return 0;
		}

		void Receive(const Bytes& bytes) // the next read's
		{
			std::scoped_lock lock(mutex);
			incoming.push_back(bytes);
			Match();
			changed.notify_all();
		}
		void Unplug()
		{
			std::scoped_lock lock(mutex);
			unplugged = true;
			changed.notify_all();
		}
		size_t Reading()
		{
			std::scoped_lock lock(mutex);
			return reading.size();
		}

	private:
		struct Channel
		{
			uint8_t endpoint = 0;
			Bytes data;
			bool busy = false;
		};
		int Refuse(bool known)
		{
			if (unplugged)
				return ENXIO;
			if (controlFailures > 0)
				return --controlFailures, EIO;
			return known ? 0 : EINVAL;
		}
		void Match()
		{
			while (!incoming.empty() && !reading.empty())
			{
				Channel& channel = channels[static_cast<size_t>(reading.front())];
				ps5::usb::Ended end;
				end.channel = reading.front();
				end.ok = !incoming.front().empty(); // nothing: a read that failed
				end.error = end.ok ? 0 : EIO;
				end.length = static_cast<uint32_t>(std::min(incoming.front().size(), channel.data.size()));
				std::copy_n(incoming.front().begin(), end.length, channel.data.begin());
				reading.pop_front();
				incoming.pop_front();
				ended.push_back(end);
			}
		}
		std::mutex mutex;
		std::condition_variable changed;
		std::vector<Channel> channels;
		std::deque<int> reading;
		std::deque<Bytes> incoming;
		std::deque<ps5::usb::Ended> ended;
	};

	class FakeWifiBus final : public ps5::usb::Bus
	{
	public:
		std::vector<std::pair<std::string, std::shared_ptr<FakeAdapter>>> devices;
		int openError = 0;
		std::vector<std::string> opened;

		bool List(std::vector<ps5::usb::Node>& nodes) override
		{
			for (const auto& [path, device] : devices)
			{
				ps5::usb::Node node;
				node.path = path;
				nodes.push_back(node);
			}
			return true;
		}
		std::shared_ptr<ps5::usb::Device> Open(const ps5::usb::Node& node, int& error) override
		{
			opened.push_back(node.path);
			for (const auto& [path, device] : devices)
				if (path == node.path && !openError)
					return device;
			error = openError ? openError : ENOENT;
			return nullptr;
		}
	};
}
