// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Mayflash's DolphinBar in its fourth mode. It has a Bluetooth controller of its own, pairs the Remotes itself
// (its SYNC button) and shows them as one USB device, 057e:0306, with a HID interface for each of four Remotes. A Remote's
// reports come and go there as they are, their id first.
//
// The four interfaces are there with or without Remotes. What Dolphin's developers found out (IOWin.cpp, IOhidapi.cpp,
// WiimoteReal.cpp): one without a Remote refuses what is written to it, and that a Remote went shows only by a write. So:
//   - an empty place is asked for the Remote's status once a second; a Remote is there when it was taken and one answers;
//   - when nothing was written to a Remote for a second, the motor's state is written again: no answer comes to that.
// In its other modes the bar is a mouse, a keyboard or a game pad, with another id.
#include "WiiRemotesInternal.h"

#include <algorithm>
#include <cerrno>
#include <cstring>

namespace ps5::input
{
	using namespace ps5::usb;
	using Progress = ps5::bluetooth::RemoteHost::Progress;

	bool IsBar(const Identity& id)
	{
		return id.vendor == 0x057E && id.product == 0x0306 && !IsBluetooth(id);
	}

	bool IsBarInAnotherMode(const Identity& id)
	{
		return (id.vendor == 0x0079 && id.product == 0x1803) || (!IsBar(id) && (id.name.find("DolphinBar") != std::string::npos || id.name.find("Wiimote PC Adapter") != std::string::npos));
	}

	RadioEnd RunBar(WiiRemotes::Shared& shared, Radio& radio)
	{
		using Clock = WiiRemotes::Shared::Clock;
		constexpr int kReads = 2, kEach = kReads + 1; // a place's transfers: its reads, then its write
		constexpr int kTries = 3;					  // a report that is refused this often: the Remote is gone
		constexpr int64_t kAsk = 1000, kSearch = 60000;
		constexpr uint8_t kMotor = 0x10, kStatus = 0x15, kFirstInput = 0x20;
		const auto begun = Clock::now();
		const auto time = [&] { return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - begun).count(); };
		Device& device = *radio.device;
		const auto fail = [&](RadioState state, int error, const char* what) {
			Log("wii remotes: %s: the DolphinBar: %s (errno %d)", radio.path.c_str(), what, error);
			std::scoped_lock lock(shared.mutex);
			shared.Say(state, error);
			return RadioEnd::Unusable;
		};

		struct Slot
		{
			uint8_t interface = 0, in = 0, out = 0;
			uint16_t size = 0;
			bool reading[kReads]{};
			bool clearIn = true, clearOut = true; // the count of an endpoint that stayed plugged in; see WiiRemoteRadio.cpp
			int64_t readAfter = 0;
			bool there = false;
			WiiRemotes::Report report{}; // the one that is written, or tried again
			size_t length = 0;
			bool writing = false;
			int64_t writeAfter = 0, written = 0, taken = -1; // taken: when an empty place last took a report
			int refused = 0;
			uint8_t motor = 0;
			unsigned came = 0, sent = 0, failed = 0;
			int64_t since = 0, said = 0;
		};
		std::vector<Slot> slots;
		for (const Interface& interface : Interfaces(device.Configuration()))
		{
			if (interface.interfaceClass != 3 || slots.size() == WiiRemotes::kPlaces)
				continue;
			Slot slot;
			slot.interface = interface.number;
			for (const Endpoint& endpoint : interface.endpoints)
			{
				if (endpoint.type != 3)
					continue;
				if (endpoint.In() && !slot.in)
					slot.in = endpoint.address, slot.size = endpoint.size;
				else if (!endpoint.In() && !slot.out)
					slot.out = endpoint.address;
			}
			if (slot.in && slot.size)
				slots.push_back(slot);
		}
		if (slots.empty())
			return fail(RadioState::Failed, 0, "it has no interface for a Remote");
		const int places = static_cast<int>(slots.size());
		if (const int error = device.Channels(places * kEach))
			return fail(error == EBUSY ? RadioState::Busy : RadioState::Failed, error, "its transfers could not be set up");
		int reads = kReads;
		for (int n = 0; n < places; ++n)
		{
			Slot& slot = slots[static_cast<size_t>(n)];
			for (int i = 0; i < reads; ++i)
				if (const int error = device.OpenChannel(n * kEach + i, slot.in, slot.size))
				{
					if (i == 0)
						return fail(error == EBUSY ? RadioState::Busy : RadioState::Failed, error, "its endpoints could not be opened");
					reads = i; // fewer do as well
				}
			if (slot.out)
				if (const int error = device.OpenChannel(n * kEach + kReads, slot.out, 64))
				{
					Log("wii remotes: the DolphinBar: endpoint %02x could not be opened (errno %d): its reports go the other way", slot.out, error);
					slot.out = 0;
				}
			slot.writeAfter = n * kAsk / places;
		}
		Log("wii remotes: a DolphinBar at %s: %d places, reports %02x, %s", radio.path.c_str(), places, slots[0].in, slots[0].out ? "written to an endpoint of their own" : "written as control requests");

		bool gone = false, arrived = false, heard = false;
		int64_t searchUntil = -1, checked = 0;
		std::vector<Node> known;
		(void)shared.bus->List(known);
		RadioEnd end = RadioEnd::Stopped;
		const auto any = [&] { return std::any_of(slots.begin(), slots.end(), [](const Slot& slot) { return slot.there; }); };
		const auto counts = [&](int n, const char* when) {
			const Slot& slot = slots[static_cast<size_t>(n)];
			Log("wii remotes: Remote %d %s: %u reports came, %u were written, %u refused", n + 1, when, slot.came, slot.sent, slot.failed);
		};
		const auto left = [&](int n) {
			Slot& slot = slots[static_cast<size_t>(n)];
			counts(n, "left the DolphinBar");
			slot.there = false;
			slot.taken = -1;
			slot.motor = 0;
			std::scoped_lock lock(shared.mutex);
			shared.Left(n);
		};
		// how a write ended
		const auto wrote = [&](int n, bool ok, int error, int64_t now) {
			Slot& slot = slots[static_cast<size_t>(n)];
			slot.writing = false;
			slot.written = now;
			if (ok)
			{
				slot.refused = 0;
				++slot.sent;
				slot.length = 0;
				if (!slot.there)
					slot.taken = now;
				return;
			}
			if (slot.out)
				slot.clearOut = true;
			++slot.failed;
			if (!slot.there)
			{
				slot.length = 0;
				slot.taken = -1;
				return;
			}
			if (slot.failed == 1)
				Log("wii remotes: Remote %d: the DolphinBar refused report %02x (error %d)", n + 1, slot.report[0], error);
			slot.writeAfter = now + 50;
			if (++slot.refused < kTries)
				return;
			slot.length = 0;
			slot.refused = 0;
			left(n);
		};

		{
			std::scoped_lock lock(shared.mutex);
			shared.Say(RadioState::Ready);
		}
		while (!gone)
		{
			const int64_t now = time();
			{
				std::scoped_lock lock(shared.mutex);
				if (shared.stop || shared.pause)
					break;
				auto& info = shared.info;
				if (shared.search >= 0)
				{
					searchUntil = shared.search == 1 ? now + kSearch : -1;
					info.search = shared.search == 1 ? Progress::Searching : Progress::None;
					info.searchPlace = -1;
					++shared.changes;
					shared.search = -1;
				}
				if (searchUntil >= 0 && now >= searchUntil)
				{
					searchUntil = -1;
					info.search = Progress::NotFound;
					++shared.changes;
				}
				info.searchLeft = searchUntil >= 0 ? static_cast<int>((searchUntil - now + 999) / 1000) : 0;
				shared.forget = -1; // the bar remembers its Remotes, not Cemu
				for (int n = 0; n < places; ++n)
				{
					Slot& slot = slots[static_cast<size_t>(n)];
					auto& line = shared.place[static_cast<size_t>(n)].out;
					if (!slot.there || slot.length || line.empty())
						continue;
					slot.report = line.front().first;
					slot.length = line.front().second;
					line.pop_front();
					if (slot.length > 1)
						slot.motor = slot.report[1] & 1; // each report has it
				}
			}
			// An adapter that is plugged in later is taken instead, when no Remote is on the bar.
			if (now - checked > shared.options.look)
			{
				checked = now;
				std::vector<Node> nodes;
				if (!any() && shared.bus->List(nodes) && std::any_of(nodes.begin(), nodes.end(), [&](const Node& node) {
						return std::none_of(known.begin(), known.end(), [&](const Node& old) { return old.path == node.path && old.identity == node.identity; });
					}))
				{
					end = RadioEnd::Rest;
					break;
				}
			}

			for (int n = 0; n < places && !gone; ++n)
			{
				Slot& slot = slots[static_cast<size_t>(n)];
				for (int i = 0; i < reads && !gone; ++i)
				{
					if (slot.reading[i] || now < slot.readAfter)
						continue;
					const int failed = device.Submit(n * kEach + i, slot.size, slot.clearIn);
					slot.clearIn = false;
					slot.reading[i] = !failed;
					gone = MeansGone(failed);
					if (failed)
						slot.readAfter = now + 200;
				}
				if (gone || slot.writing || now < slot.writeAfter)
					continue;
				if (!slot.length && (slot.there ? now - slot.written >= kAsk : slot.taken < 0 || now - slot.taken >= kAsk))
				{
					slot.report[0] = slot.there ? kMotor : kStatus;
					slot.report[1] = slot.there ? slot.motor : 0;
					slot.length = 2;
					if (!slot.there)
						slot.writeAfter = now + kAsk; // the next time
				}
				if (!slot.length)
					continue;
				if (!slot.out)
				{
					// HID 1.11, 7.2.2: Set_Report, an output report
					const int failed = device.Control(0x21, 0x09, static_cast<uint16_t>(0x0200 | slot.report[0]), slot.interface, slot.report.data(), static_cast<uint16_t>(slot.length));
					gone = MeansGone(failed);
					if (!gone)
						wrote(n, !failed, failed, time());
					continue;
				}
				const int channel = n * kEach + kReads;
				std::memcpy(device.Data(channel), slot.report.data(), slot.length);
				const int failed = device.Submit(channel, static_cast<uint32_t>(slot.length), slot.clearOut);
				slot.clearOut = false;
				slot.writing = !failed;
				gone = MeansGone(failed);
				if (failed && !gone)
					wrote(n, false, failed, now);
			}
			if (gone)
				break;

			device.Wait(any() ? 4 : 50);
			Ended ended;
			for (Device::Next next; !gone && (next = device.Collect(ended)) != Device::Next::None;)
			{
				if (next == Device::Next::Gone)
				{
					gone = true;
					break;
				}
				if (ended.channel < 0 || ended.channel >= places * kEach)
					continue;
				const int n = ended.channel / kEach, which = ended.channel % kEach;
				Slot& slot = slots[static_cast<size_t>(n)];
				const int64_t at = time();
				if (which == kReads)
				{
					wrote(n, ended.ok, ended.error, at);
					continue;
				}
				slot.reading[which] = false;
				if (!ended.ok)
				{
					slot.clearIn = true;
					slot.readAfter = at + 200;
					continue;
				}
				const uint8_t* bytes = device.Data(ended.channel);
				if (!ended.length || bytes[0] < kFirstInput)
					continue;
				std::scoped_lock lock(shared.mutex);
				if (slot.there)
				{
					++slot.came;
					shared.Heard(n, bytes, ended.length);
					heard = true;
				}
				else if (slot.taken >= 0)
				{
					Log("wii remotes: Remote %d is on the DolphinBar", n + 1);
					slot.there = true;
					slot.came = slot.sent = slot.failed = 0;
					slot.refused = 0;
					slot.length = slot.writing ? slot.length : 0;
					slot.writeAfter = 0;
					slot.since = slot.said = at;
					shared.Came(n);
					arrived = true;
					if (searchUntil >= 0)
					{
						searchUntil = -1;
						shared.info.search = Progress::Connected;
						shared.info.searchPlace = n;
					}
				}
			}
			if (std::exchange(heard, false))
			{
				std::scoped_lock lock(shared.mutex);
				shared.forReader.notify_all();
			}
			if (std::exchange(arrived, false))
				shared.Call();
			for (int n = 0; n < places; ++n)
				if (Slot& slot = slots[static_cast<size_t>(n)]; slot.there && slot.said - slot.since < 30000 && time() - slot.said >= (slot.said == slot.since ? 2000 : 10000))
				{
					slot.said = time();
					counts(n, "on the DolphinBar");
				}
		}
		if (gone)
		{
			Log("wii remotes: the DolphinBar was unplugged");
			return RadioEnd::Gone;
		}
		for (const Slot& slot : slots)
			if (slot.there && slot.motor)
			{
				const uint8_t off[2] = {kMotor, 0};
				(void)device.Control(0x21, 0x09, 0x0200 | kMotor, slot.interface, off, sizeof(off));
			}
		Log("wii remotes: the DolphinBar is let go");
		return end;
	}
}
