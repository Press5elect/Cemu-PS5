// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a Wi-Fi adapter as the Wii U GamePad's access point needs it: whole 802.11 frames in and out, a beacon the
// adapter sends by itself, and the adapter's clock (TSF). It knows nothing of keys: frames go out as they are given,
// encrypted already (gamepad/Link.h does that). The console's adapter is Rtl8821au.cpp; the tests have a made-up one.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace ps5::gamepad
{
	using Mac = std::array<uint8_t, 6>;

	enum class Rate : uint8_t { Ofdm6, Ofdm12, Ofdm24, Mcs0, Mcs1, Mcs2, Mcs3, Mcs4, Mcs5, Mcs6, Mcs7 }; // 20 MHz, long guard interval
	enum class Queue : uint8_t { Management, BestEffort, Video, Voice };

	struct Transmit
	{
		std::span<const uint8_t> frame; // from the frame control on, without the FCS; the sequence number is in it
		Rate rate = Rate::Ofdm6;
		Queue queue = Queue::Management;
		bool rts = false;	  // RTS/CTS before it
		uint8_t retries = 7;  // for a frame to one station; a group's frames are sent once
	};

	struct Received
	{
		std::span<const uint8_t> frame; // without the FCS, which was right; only during the call
		int8_t signal = 0;				// dBm
		uint32_t tsf = 0;				// the adapter's clock when it came, low 32 bits
	};

	class Radio
	{
	public:
		virtual ~Radio() = default; // the adapter is silent and let go of afterwards

		struct Setup
		{
			Mac address{};		  // the access point's own; the adapter acknowledges what is sent to it
			uint8_t channel = 36; // 5 GHz, 20 MHz
			std::function<void(const Received&)> received; // on the radio's own thread; may call Send
			std::function<void(const char* why)> lost;	   // unplugged or not answering; once, then nothing works any more
		};
		// Firmware, tables, channel, access point mode. Takes a second or so. False: error says why, in plain words.
		virtual bool Start(const Setup& setup, std::string& error) = 0;
		// The address burnt into the adapter; known after opening it, before Start.
		virtual Mac BurntAddress() const = 0;
		// The beacon's whole frame (its timestamp and sequence number are the adapter's), sent every `interval` TU. May be
		// called again at any time with other bytes (the TIM). timOffset: where the TIM element starts.
		virtual bool SetBeacon(std::span<const uint8_t> frame, size_t timOffset, uint16_t interval) = 0;
		// From any thread; never waits for the air. False when the queue is full or the adapter is gone.
		virtual bool Send(const Transmit& transmit) = 0;
		// The clock in the beacons, in microseconds. Cheap: carried on from the last reading of the adapter (at least
		// twice a second) with the system's clock. valid is false when no reading of the last second is there.
		virtual uint64_t Tsf(bool& valid) const = 0;
		struct Counts { uint64_t sent = 0, received = 0, refused = 0, badFcs = 0, usbErrors = 0; };
		virtual Counts Counted() const = 0;
	};

	// The adapters the port can drive, among what is plugged in; null with `why` when there is none (or it is in use).
	std::unique_ptr<Radio> OpenRadio(std::string& name, std::string& why);
}
