// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - real Wii Remotes: four places for them, whoever brings them. Cemu's Wii Remote code (input/api/Wiimote)
// takes a place's reports and sends its own through here; the radio (WiiRemoteRadio.cpp: a USB Bluetooth adapter, or
// the console's own chip when the player allows it; or WiiRemoteBar.cpp: a DolphinBar) fills the places.
//
// One thread: it looks for a radio every three seconds (a list of /dev, and each new device is opened once and its ids
// are read from the kernel) and then runs it. Nobody waits for USB but this thread, and Stop does not wait for ever.
#pragma once

#include "../usb/UsbBus.h"
#include "bluetooth/RemoteHost.h"

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ps5::input
{
	enum class RadioState : uint8_t
	{
		Off,		   // not started, or a build without USB
		NoAccess,	   // the console does not show or open its USB devices (errno)
		NoRadio,	   // no adapter is plugged in
		BarMode,	   // a DolphinBar that is a mouse, keyboard or game pad now
		Unsure,		   // there is a Bluetooth controller, and it could be the console's own under another number: neither is used
		NeedsFirmware, // an adapter Cemu cannot use
		FirmwareComing,	 // an adapter whose firmware is being fetched
		FirmwareMissing, // it could not be fetched: tried again by itself
		Busy,		   // another program has it
		Failed,		   // it could not be opened or does not answer (errno, or 0)
		Starting,
		Ready,
		Resting, // the console's own chip: allowed, and left alone because no Remote is searched, waited for or connected
	};

	struct RemotesInfo
	{
		RadioState state = RadioState::Off;
		int error = 0;
		bool console = false; // the console's own chip, not an adapter
		bool bar = false;	  // a DolphinBar: it pairs its Remotes itself
		std::string adapter;  // "0a12:0001", for the player who asks for help
		ps5::bluetooth::RemoteHost::Progress search = ps5::bluetooth::RemoteHost::Progress::None;
		int searchPlace = -1; // where the Remote that was found is
		int searchLeft = 0;	  // seconds
		std::array<bool, 4> connected{}, paired{};
	};

	class WiiRemotes
	{
	public:
		static constexpr int kPlaces = 4;
		static constexpr size_t kReport = 22; // the longest report of a Wii Remote, its id first
		using Report = std::array<uint8_t, kReport>;

		enum class FirmwareAnswer : uint8_t { Here, Coming, Missing };
		struct Options
		{
			// An adapter's firmware. Asked for every quarter of a second, from the thread, until it is Here; must not wait.
			std::function<FirmwareAnswer(const ps5::bluetooth::realtek::Chip& chip, std::vector<uint8_t>& firmware, std::vector<uint8_t>& configuration)> firmware;
			std::vector<ps5::bluetooth::Bond> bonds;
			std::function<void(const std::vector<ps5::bluetooth::Bond>&)> save; // called from the thread, on a change only
			std::function<const char*()> other;	// another program that uses the console's chip, or null
			bool consoleRadio = false;
			int look = 3000;		 // milliseconds between two looks
			int consoleWait = 120000; // how long the console's chip is held for a paired Remote's call
		};

		WiiRemotes();
		~WiiRemotes();
		static WiiRemotes& Instance();

		void Start(ps5::usb::Bus* bus, Options options);
		// For good. False: the thread is still in the kernel after this time; it touches nothing but its own state then.
		bool Stop(int milliseconds);

		RemotesInfo Info() const;
		uint32_t Changes() const; // another number whenever Info has something new

		void Search(bool on);
		void Forget(int place);
		// The player's setting. Off ends what runs on the console's chip.
		void AllowConsoleRadio(bool allow);
		// The console's chip once more held for a paired Remote's call (it is after a start, and after a Remote went).
		void Await();
		// Before the console rests: the links end and the USB node is closed. Until Resume.
		void Pause(int milliseconds);
		void Resume();

		// The Remote in a place: another number each time one comes, 0 without one.
		uint32_t Connection(int place) const;
		// Takes the report for that connection; false when it is over.
		bool Send(int place, uint32_t connection, const uint8_t* data, size_t length);
		// The next report: false when the connection is over; length 0 when there is none.
		bool Take(int place, uint32_t connection, Report& report, size_t& length);
		// Until a report comes, a Remote comes or goes, or Wake; at most this long.
		void WaitForReport(int milliseconds);
		void Wake();
		// Called from the thread when a Remote comes. Unset it before what it uses goes.
		void OnRemote(std::function<void()> call);

		struct Shared;

	private:
		std::shared_ptr<Shared> m_shared;
		struct Thread;
		std::unique_ptr<Thread> m_thread;
	};
}
