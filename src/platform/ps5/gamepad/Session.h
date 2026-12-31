// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a running conversation with a Wii U GamePad: its start-up commands, the picture (H.264 as the GamePad's
// decoder wants it), sound, vibration, and the buttons, sticks, touch and motion it sends. On Link.h; no Cemu here.
#pragma once

#include "gamepad/Link.h"

#include <atomic>

namespace ps5::gamepad
{
	struct Input
	{
		uint32_t buttons = 0;		  // the GamePad's own bits, see PadInput.h's table
		float leftX = 0, leftY = 0, rightX = 0, rightY = 0; // -1..1, up and right positive
		bool touched = false;
		float touchX = 0, touchY = 0; // 0..1 across the screen
		// x to the GamePad's right, y out of its screen, z towards the player (SDL's axes for a controller); turning is
		// right-handed. Lying flat and still, face up: acceleration (0, +1, 0), rotation 0.
		std::array<float, 3> acceleration{}; // g
		std::array<float, 3> rotation{};	  // degrees a second
		uint8_t battery = 0, volume = 0;	  // battery 0..6 as sent; volume 0..255
		uint64_t atNs = 0;			  // steady clock
	};

	class Session
	{
	public:
		virtual ~Session() = default;
		virtual void Connected(bool connected) = 0; // from Link's state
		virtual void Datagram(uint16_t sourcePort, uint16_t port, std::span<const uint8_t> payload) = 0;
		virtual bool Ready() const = 0; // the GamePad takes pictures
		// The newest input; false when none came in the last half second.
		virtual bool Latest(Input& input) const = 0;
		// On the GPU thread: WantPicture is cheap; Give's RGBA (4 bytes a pixel) stays as it is until inUse is false again.
		virtual bool WantPicture() const = 0;
		virtual void Give(const uint8_t* rgba, int width, int height, std::atomic<bool>* inUse) = 0;
		virtual void Withdraw() = 0; // no given picture is read any more when this returns
		// 48 kHz stereo, from the audio thread; never waits.
		virtual void Sound(std::span<const int16_t> interleaved) = 0;
		virtual void Vibrate(bool on) = 0;
		struct Stats { uint64_t pictures = 0, idr = 0, asked = 0, audio = 0, input = 0; double encodeMs = 0, encodeWorstMs = 0;
					   int signal = 0, weakest = 0, mcs = 0, slowest = 0, changes = 0;
					   uint64_t news = 0, late = 0; // pictures that were new ones; that were not ready in time
					   size_t biggest = 0;			// of the predicted ones, in bytes
					   uint64_t bytes = 0;
					   double qp = 0; }; // dBm, 0 when unknown; the picture's speed (AirSpeed.h)
		virtual Stats TakeStats() = 0;
	};
	// tsf: Radio::Tsf. send: Link::Send. air: Link::PictureSpeed. All are called from the session's own thread, never with a lock of its own held,
	// and no more once its destructor has returned. Connected and Datagram may run while Send does, but not once the
	// destructor has begun.
	std::unique_ptr<Session> MakeSession(std::function<uint64_t(bool& valid)> tsf,
										 std::function<bool(uint16_t sourcePort, uint16_t port, std::span<const uint8_t> payload, bool media)> send,
										 std::function<int(int step)> air = {});
}
