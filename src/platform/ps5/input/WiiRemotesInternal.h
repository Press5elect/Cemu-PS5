// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - what WiiRemotes.cpp, WiiRemoteRadio.cpp and WiiRemoteBar.cpp share. Not for others.
#pragma once

#include "WiiRemotes.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <utility>

namespace ps5::input
{
	struct WiiRemotes::Shared
	{
		using Clock = std::chrono::steady_clock;
		static constexpr size_t kLine = 64; // reports that wait, each way
		struct Place
		{
			uint32_t connection = 0; // 0: no Remote
			bool taken = false;		 // someone takes this Remote's reports
			std::deque<std::pair<Report, uint8_t>> in, out;
		};

		mutable std::mutex mutex;
		std::condition_variable forReader, forThread, forEnd;
		bool stop = false, pause = false, running = false, resting = false;
		ps5::usb::Bus* bus = nullptr;
		Options options;
		RemotesInfo info;
		uint32_t changes = 0, connections = 0, woken = 0;
		std::array<Place, kPlaces> place;
		// what the player asked for, until the thread takes it
		int search = -1; // 0 off, 1 on
		int forget = -1;
		Clock::time_point awaitUntil{};
		std::mutex callMutex; // held while the call runs: unsetting it waits for it
		std::function<void()> call;

		// all with the mutex held
		void Say(RadioState state, int error = 0);
		void Came(int n);
		void Left(int n);
		void LeaveAll();
		void Heard(int n, const uint8_t* data, size_t length);
		void Wait(int milliseconds); // for a wish of the player's
		void SetBonds(const std::vector<ps5::bluetooth::Bond>& bonds, const ps5::bluetooth::Address& host);
		void Call(); // without the mutex

		void Run();
	};

	// A Bluetooth controller's endpoints, and what it is.
	struct Radio
	{
		std::shared_ptr<ps5::usb::Device> device;
		std::string path, name;
		bool console = false;
		bool bar = false; // not one: Mayflash's DolphinBar (WiiRemoteBar.cpp)
		uint8_t interface = 0, events = 0x81, dataIn = 0x82, dataOut = 0x02;
		uint16_t eventSize = 16;
	};
	enum class RadioEnd : uint8_t { Gone, Stopped, Unusable, Rest };

	bool IsBluetooth(const ps5::usb::Identity& id);
	// The console's own chips that are known (MediaTek's and Marvell's/NXP's).
	bool IsConsoleRadio(const ps5::usb::Identity& id);
	// Fills in the endpoints. False: not a Bluetooth controller's.
	bool FindEndpoints(const std::vector<uint8_t>& configuration, const ps5::usb::Identity& id, Radio& radio);
	// Runs it until it is unplugged, Cemu ends or the player wishes otherwise.
	RadioEnd RunRadio(WiiRemotes::Shared& shared, Radio& radio);

	// A DolphinBar in the mode for Wii Remotes; one in another mode.
	bool IsBar(const ps5::usb::Identity& id);
	bool IsBarInAnotherMode(const ps5::usb::Identity& id);
	RadioEnd RunBar(WiiRemotes::Shared& shared, Radio& radio);

	// HCI events from the pieces of an interrupt endpoint. A piece shorter than the endpoint's packet is an event's last; a
	// piece that never comes (another reader took it) must not spoil what follows.
	class EventPieces
	{
	public:
		explicit EventPieces(size_t packet) : m_packet(packet) {}
		template<typename Emit>
		void Piece(const uint8_t* data, size_t length, int64_t now, Emit&& emit)
		{
			if (!m_part.empty() && now - m_at > 100)
				Drop();
			m_at = now;
			const bool last = length < m_packet;
			m_part.insert(m_part.end(), data, data + length);
			size_t at = 0;
			while (m_part.size() - at >= 2 && m_part.size() - at >= 2u + m_part[at + 1])
			{
				const size_t whole = 2u + m_part[at + 1];
				emit(m_part.data() + at, whole);
				at += whole;
			}
			m_part.erase(m_part.begin(), m_part.begin() + static_cast<std::ptrdiff_t>(at));
			if (last && !m_part.empty())
				Drop();
		}
		unsigned dropped = 0;

	private:
		void Drop()
		{
			m_part.clear();
			++dropped;
		}
		size_t m_packet;
		int64_t m_at = 0;
		std::vector<uint8_t> m_part;
	};
}
