// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a USB Bluetooth controller run for Wii Remotes (bluetooth/RemoteHost.h has the protocol).
//
// Core Specification, Vol 4 Part B: a controller has the class e0/01/01; commands go to the control endpoint, events come
// on an interrupt endpoint, data goes both ways on bulk ones.
//
// The console's own chip. What is known of it was found out by the authors of WhateverPad, AnyACE and ps5-wireless-pads
// (ps5/notices/NOTICE); it is one USB device with two controllers, of which they use the first, and so does this:
//   - the system's driver has reads on the same endpoints. Which of the two gets a packet is a matter of whose read is
//     first in the line. An event of the DualSense that comes here is lost to the system: the news that it was
//     switched off, and it is not let in again until the console restarts. So there are only as many reads here as the
//     moment needs, and none when no Remote is searched, connected or waited for;
//   - on MediaTek's the first bulk OUT endpoint takes commands; data goes to the second. Data sent to the first would
//     be run as commands;
//   - a reset takes the DualSense away from the system. RemoteHost never sends one to a shared controller.
#include "WiiRemotesInternal.h"

#include <algorithm>
#include <cerrno>
#include <cstring>

namespace ps5::input
{
	using namespace ps5::usb;
	using ps5::bluetooth::RemoteHost;

	bool IsBluetooth(const Identity& id)
	{
		return id.deviceClass == 0xE0 && id.subclass == 0x01 && id.protocol == 0x01;
	}

	bool IsConsoleRadio(const Identity& id)
	{
		return id.vendor == 0x0E8D || id.vendor == 0x1286; // seen: 0e8d:3603, 0e8d:3605, 1286:2059
	}

	bool FindEndpoints(const std::vector<uint8_t>& configuration, const Identity& id, Radio& radio)
	{
		if (configuration.empty())
			return !radio.console; // an adapter has them where the specification puts them; the chip is not guessed at
		for (const Interface& interface : Interfaces(configuration))
		{
			if (interface.interfaceClass != 0xE0 || interface.subclass != 0x01 || interface.protocol != 0x01)
				continue;
			uint8_t events = 0, in = 0, out = 0, second = 0;
			uint16_t size = 0;
			for (const Endpoint& endpoint : interface.endpoints)
			{
				if (endpoint.type == 3 && endpoint.In() && !events)
					events = endpoint.address, size = endpoint.size;
				else if (endpoint.type == 2 && endpoint.In() && !in)
					in = endpoint.address;
				else if (endpoint.type == 2 && !endpoint.In())
					(!out ? out : second) = endpoint.address;
			}
			if (!events || !in || !out || !size)
				continue;
			if (radio.console && id.vendor == 0x0E8D && !second)
				return false; // which of its two kinds the only one is cannot be told
			radio.interface = interface.number;
			radio.events = events;
			radio.eventSize = size;
			radio.dataIn = in;
			radio.dataOut = radio.console && id.vendor == 0x0E8D ? second : out;
			return true;
		}
		return false;
	}

	RadioEnd RunRadio(WiiRemotes::Shared& shared, Radio& radio)
	{
		using Clock = WiiRemotes::Shared::Clock;
		const auto begun = Clock::now();
		const auto time = [&] { return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - begun).count(); };
		Device& device = *radio.device;
		const auto fail = [&](RadioState state, int error, const char* what) {
			Log("wii remotes: %s: %s (errno %d)", radio.path.c_str(), what, error);
			std::scoped_lock lock(shared.mutex);
			shared.Say(state, error);
			return RadioEnd::Unusable;
		};

		// the transfers: reads of events, reads of data, one write
		const int events = radio.console ? 8 : 2, datas = radio.console ? 6 : 3;
		int eventReads = 0, dataReads = 0;
		if (const int error = device.Channels(events + datas + 1))
			return fail(error == EBUSY ? RadioState::Busy : RadioState::Failed, error, "its transfers could not be set up");
		const int out = events + datas;
		int error = device.OpenChannel(out, radio.dataOut, 1024);
		for (int i = 0; i < events && !error; ++i, ++eventReads)
			if ((error = device.OpenChannel(i, radio.events, radio.eventSize)) && i)
			{
				error = 0; // fewer do as well
				break;
			}
		for (int i = 0; i < datas && !error; ++i, ++dataReads)
			if ((error = device.OpenChannel(events + i, radio.dataIn, 1024 + 64)) && i)
			{
				error = 0;
				break;
			}
		if (error)
			return fail(error == EBUSY ? RadioState::Busy : RadioState::Failed, error, "its endpoints could not be opened");
		Log("wii remotes: %s opened at %s: %s, events %02x, data %02x and %02x, %d and %d reads", radio.name.c_str(), radio.path.c_str(),
			radio.console ? "the console's own chip, shared with the system" : "a USB adapter", radio.events, radio.dataIn, radio.dataOut, eventReads, dataReads);

		std::vector<ps5::bluetooth::Bond> bonds;
		{
			std::scoped_lock lock(shared.mutex);
			bonds = shared.options.bonds;
		}
		bool came = false, heard = false;
		RemoteHost::Hooks hooks;
		hooks.came = [&](int place) {
			std::scoped_lock lock(shared.mutex);
			shared.Came(place);
			came = true;
		};
		hooks.left = [&](int place, const char*) {
			std::scoped_lock lock(shared.mutex);
			shared.Left(place);
		};
		hooks.report = [&](int place, const uint8_t* report, size_t length) {
			std::scoped_lock lock(shared.mutex);
			shared.Heard(place, report, length);
			heard = true;
		};
		hooks.bonds = [&](const std::vector<ps5::bluetooth::Bond>& now) {
			{
				std::scoped_lock lock(shared.mutex);
				shared.options.bonds = now;
			}
			if (shared.options.save)
				shared.options.save(now);
		};
		hooks.log = [](const std::string& line) { Log("%s", line.c_str()); };
		RemoteHost host(radio.console ? RemoteHost::Kind::Shared : RemoteHost::Kind::Own, std::move(bonds), std::move(hooks), 0);

		struct Transfer
		{
			bool running = false, clear = false, cancelled = false;
			int failures = 0;
			int64_t after = 0;
		};
		std::vector<Transfer> transfers(static_cast<size_t>(out) + 1);
		// An adapter that stayed plugged in since the last start is in the middle of its packets' count (USB's data toggle): the
		// first packet each way would be taken for a repeated one and lost. Clearing an endpoint starts both counts anew.
		if (!radio.console)
			transfers[0].clear = transfers[static_cast<size_t>(events)].clear = transfers[static_cast<size_t>(out)].clear = true;
		EventPieces pieces(radio.eventSize);
		std::vector<uint8_t> data; // of an adapter: a packet's rest comes with the next read
		RadioEnd end = RadioEnd::Stopped;
		bool gone = false, closing = false, outFailed = false;
		int refused = 0, notSent = 0;
		int64_t counted = 0, checked = 0, askAgain = 0;
		RemoteHost::Counts said;
		const auto count = [&](const char* when) {
			const auto& c = host.Counted();
			Log("wii remotes: %s: taken from the system: %u events, %u calls, %u data packets; missed %u, broken %u", when, c.foreignEvents, c.foreignCalls,
				c.foreignData, c.lost, c.broken + pieces.dropped);
			said = c;
		};

		while (!gone)
		{
			const int64_t now = time();
			// what the player and the game want
			{
				std::scoped_lock lock(shared.mutex);
				const bool ready = host.Now() == RemoteHost::State::Ready;
				if (ready && !closing)
				{
					if (shared.search >= 0)
						host.Search(shared.search == 1, now), shared.search = -1;
				}
				const int forget = std::exchange(shared.forget, ready ? -1 : shared.forget);
				for (int n = 0; n < WiiRemotes::kPlaces; ++n)
				{
					auto& line = shared.place[n].out;
					for (; !line.empty(); line.pop_front())
						(void)host.Send(n, line.front().first.data(), line.front().second);
				}
				const bool idle = ready && !host.AnyLink() && host.SearchState() != RemoteHost::Progress::Searching && host.SearchState() != RemoteHost::Progress::Connecting;
				if (!closing)
				{
					if (shared.stop || shared.pause)
						closing = true;
					else if (radio.console && !shared.options.consoleRadio)
						closing = true;
					else if (radio.console && idle && forget < 0 && (Clock::now() >= shared.awaitUntil || host.Bonds().empty()))
						closing = true, end = RadioEnd::Rest;
				}
				if (forget >= 0)
				{
					// its hooks take the mutex
					shared.mutex.unlock();
					host.Forget(forget);
					shared.mutex.lock();
				}
			}
			if (radio.console && !closing && now - checked > 10000)
			{
				checked = now;
				if (const char* other = shared.options.other ? shared.options.other() : nullptr)
				{
					Log("wii remotes: %s was started: the console's Bluetooth is left to it", other);
					closing = true;
				}
			}
			if (closing)
				host.Close(now);
			host.Tick(now);

			if (host.Now() == RemoteHost::State::NeedsFirmware || host.Now() == RemoteHost::State::Silent)
			{
				std::scoped_lock lock(shared.mutex);
				shared.Say(host.Now() == RemoteHost::State::Silent ? RadioState::Failed : RadioState::NeedsFirmware);
				end = RadioEnd::Unusable;
				break;
			}
			if (host.Now() == RemoteHost::State::Closed)
				break;
			if (host.Now() == RemoteHost::State::WantsFirmware && !closing && now >= askAgain)
			{
				askAgain = now + 250;
				std::vector<uint8_t> firmware, configuration;
				const auto answer = shared.options.firmware ? shared.options.firmware(*host.Chip(), firmware, configuration) : WiiRemotes::FirmwareAnswer::Missing;
				if (answer == WiiRemotes::FirmwareAnswer::Here)
					host.Load(firmware, configuration, now);
				std::scoped_lock lock(shared.mutex);
				shared.Say(answer == WiiRemotes::FirmwareAnswer::Here	  ? RadioState::Starting
						   : answer == WiiRemotes::FirmwareAnswer::Coming ? RadioState::FirmwareComing
																		  : RadioState::FirmwareMissing);
			}

			// The reads: enough to win the race for the console's packets while a Remote is being connected; then few.
			const bool busy = host.Handshaking();
			const int wantEvents = !radio.console || busy ? eventReads : host.AnyLink() ? 2 : 1;
			const int wantData = !radio.console ? dataReads : !host.AnyLink() ? 0 : busy ? dataReads : 3;
			for (int i = 0; i < out && !gone; ++i)
			{
				const bool event = i < events;
				if (event ? i >= eventReads : i - events >= dataReads)
					continue;
				Transfer& t = transfers[static_cast<size_t>(i)];
				const bool want = event ? i < wantEvents : i - events < wantData;
				if (!want && t.running && !t.cancelled)
					device.Cancel(i), t.cancelled = true;
				if (!want || t.running || now < t.after)
					continue;
				const int failed = device.Submit(i, event ? radio.eventSize : 1024, t.clear);
				t.clear = t.cancelled = false;
				t.running = !failed;
				gone = MeansGone(failed);
				if (failed)
					t.after = now + 200;
			}
			// what goes out
			RemoteHost::Packet packet;
			while (!gone && !transfers[static_cast<size_t>(out)].running && host.Next(packet))
			{
				if (packet.command)
				{
					const int failed = device.Control(0x20, 0, 0, radio.interface, packet.bytes.data(), static_cast<uint16_t>(packet.bytes.size()));
					gone = MeansGone(failed);
					if (failed && refused++ % 20 == 0)
						Log("wii remotes: the controller did not take command %02x%02x (errno %d)", packet.bytes[1], packet.bytes[0], failed);
				}
				else if (packet.bytes.size() <= 1024)
				{
					Transfer& t = transfers[static_cast<size_t>(out)];
					std::memcpy(device.Data(out), packet.bytes.data(), packet.bytes.size());
					const int failed = device.Submit(out, static_cast<uint32_t>(packet.bytes.size()), t.clear);
					t.clear = false;
					t.running = !failed;
					gone = MeansGone(failed);
					if (failed)
					{
						if (notSent++ % 100 == 0)
							Log("wii remotes: a data packet was not taken (errno %d), %d so far", failed, notSent);
						t.clear = true;
						break;
					}
				}
			}
			if (gone)
				break;

			device.Wait(host.AnyLink() || busy ? 4 : 50);
			Ended ended;
			for (Device::Next next; !gone && (next = device.Collect(ended)) != Device::Next::None;)
			{
				if (next == Device::Next::Gone)
				{
					gone = true;
					break;
				}
				if (ended.channel < 0 || ended.channel > out)
					continue;
				Transfer& t = transfers[static_cast<size_t>(ended.channel)];
				t.running = t.cancelled = false;
				const int64_t at = time();
				if (!ended.ok)
				{
					if (ended.cancelled && ended.channel != out)
						continue;
					if (ended.channel == out ? !std::exchange(outFailed, true) : t.failures == 0)
						Log("wii remotes: a transfer on %02x ended with USB error %d", ended.channel == out ? radio.dataOut : ended.channel < events ? radio.events : radio.dataIn, ended.error);
					++t.failures;
					t.clear = true;
					t.after = at + std::min(20 * t.failures, 1000);
					continue;
				}
				t.failures = 0;
				const uint8_t* bytes = device.Data(ended.channel);
				if (ended.channel < events)
					pieces.Piece(bytes, ended.length, at, [&](const uint8_t* event, size_t length) { host.Event(event, length, at); });
				else if (ended.channel < out)
				{
					data.insert(data.end(), bytes, bytes + ended.length);
					size_t from = 0;
					while (data.size() - from >= 4)
					{
						const size_t whole = 4u + (data[from + 2] | data[from + 3] << 8);
						if (whole > 4 + 1024 * 4)
						{
							from = data.size(); // not a packet
							break;
						}
						if (data.size() - from < whole)
							break;
						host.Data(data.data() + from, whole, at);
						from += whole;
					}
					// The end of a read that was not full is a packet's end. A rest of one is the console's chip's: the system
					// has the other part.
					if (radio.console || ended.length < 1024)
						from = data.size();
					data.erase(data.begin(), data.begin() + static_cast<std::ptrdiff_t>(from));
				}
			}

			{
				std::scoped_lock lock(shared.mutex);
				if (heard)
					shared.forReader.notify_all();
				auto& info = shared.info;
				if (host.Now() == RemoteHost::State::Ready)
					shared.Say(RadioState::Ready);
				if (info.search != host.SearchState() || info.searchPlace != host.SearchPlace())
				{
					info.search = host.SearchState();
					info.searchPlace = host.SearchPlace();
					++shared.changes;
				}
				info.searchLeft = host.SearchLeft(time());
				shared.SetBonds(host.Bonds(), host.Host());
			}
			heard = false;
			if (std::exchange(came, false))
				shared.Call();
			if (radio.console && now - counted > 30000)
			{
				counted = now;
				const auto& c = host.Counted();
				if (c.foreignEvents != said.foreignEvents || c.foreignCalls != said.foreignCalls || c.foreignData != said.foreignData || c.lost != said.lost)
					count("so far");
			}
		}
		if (gone)
		{
			Log("wii remotes: %s was unplugged", radio.name.c_str());
			return RadioEnd::Gone;
		}
		if (radio.console)
			count("the console's chip is let go");
		else
			Log("wii remotes: the adapter is let go");
		return end;
	}
}
