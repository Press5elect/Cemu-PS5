// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the Wii U's side of the GamePad's Wi-Fi: the access point, pairing (WPS with the Wii U's changes), the WPA2
// key exchange (likewise), CCMP, power saving, and just enough IPv4 to hold UDP conversations with one GamePad (ARP, DHCP).
// All of it in software on Radio.h.
#pragma once

#include "gamepad/Radio.h"

namespace ps5::gamepad
{
	// What pairing leaves behind; kept in the port's settings folder, never logged.
	struct Pairing
	{
		Mac console{};				 // the access point's address
		Mac gamepad{};
		std::array<uint8_t, 32> key{}; // the WPA2 pre-shared key
		bool Valid() const { return gamepad != Mac{}; }
	};

	// The four symbols the person presses on the GamePad: 0 spade, 1 heart, 2 diamond, 3 club. They follow from the
	// address's last byte, two bits each, the highest first.
	std::array<uint8_t, 4> Symbols(const Mac& console);

	inline constexpr uint32_t kConsoleIp = 0xC0A8010A, kGamePadIp = 0xC0A8010B; // 192.168.1.10 and .11, host order

	class Link
	{
	public:
		virtual ~Link() = default;
		enum class State : uint8_t { Off, Pairing, Paired, Waiting, Connected, Failed, Again };
		// What the owner can count on:
		//   - Pair and Run start the radio themselves, once for each Radio; Run after Pair needs the same address and does not
		//     start it again;
		//   - `detail` is a short plain sentence for the person (the pairing page shows it);
		//   - wrong symbols, the time being over and a lost adapter are all Failed, with the reason in `detail`. After the first
		//     two Pair or Run may be called again on the same Link; after a lost adapter it takes a new Radio and a new Link;
		//   - Again: the paired GamePad joins, and the key exchange comes to nothing time after time. The adapter is to be started
		//     anew, with a new Radio and a new Link: that has helped where trying again did not;
		//   - after Stop has returned no event runs any more, and the radio's callbacks do nothing, even when the Link is
		//     destroyed before the Radio. Stop, Pair, Run and the destructor must not be called from an event.
		struct Events // all on the link's or the radio's thread, one at a time; Send may be called from them
		{
			std::function<void(State state, const char* detail)> state;
			std::function<void(const Pairing& pairing)> paired; // to be kept; then Waiting follows by itself
			std::function<void(uint16_t sourcePort, uint16_t port, std::span<const uint8_t> payload)> datagram;
			std::function<void(const char* line)> log; // for the boot log: each step, and why one failed; never a key. From any thread
			std::function<void()> thread; // the link's new thread calls it first: its name and place
		};
		// The symbols are Symbols(console). Ends by itself after `seconds` (Failed).
		virtual bool Pair(const Mac& console, const std::array<uint8_t, 32>& newKey, int seconds, std::string& error) = 0;
		virtual bool Run(const Pairing& pairing, std::string& error) = 0;
		virtual void Stop() = 0;
		virtual State Now() const = 0;
		// To the GamePad, from any thread. Video goes out at the console's rate with RTS, in its traffic class. False: not sent.
		virtual bool Send(uint16_t sourcePort, uint16_t port, std::span<const uint8_t> payload, bool media) = 0;
		// How fast video goes from now on: a step of AirSpeed.h's kAirSteps, 0 the fastest (every connection begins with it).
		// Returns how strong the GamePad is heard, in dBm; 0 when that is not known. Cheap, from any thread.
		virtual int PictureSpeed(int step) = 0;
	};
	std::unique_ptr<Link> MakeLink(Radio& radio, Link::Events events);
}
