// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - just enough IPv4 for one GamePad (Link.cpp): UDP both ways, pieces put together, ARP and ping answered, and a
// DHCP server that knows one address. What comes in is what follows the LLC header; what goes out, too.
#pragma once

#include "gamepad/LinkCrypto.h"

#include <bitset>
#include <chrono>

namespace ps5::gamepad::net
{
	constexpr uint16_t kIpv4 = 0x0800, kArp = 0x0806, kEapol = 0x888e;
	constexpr size_t kMtu = 1800, kUdpHeaders = 28;

	uint16_t Checksum(View data, uint32_t start = 0); // the Internet checksum, ready to be written big endian

	// Headers for a UDP datagram, written before the payload that follows it at packet + 28.
	void PutUdpHeaders(uint8_t* packet, size_t payload, uint32_t from, uint32_t to, uint16_t sourcePort, uint16_t port, uint16_t id, uint8_t service);

	struct Packet
	{
		uint32_t from = 0, to = 0;
		uint8_t protocol = 0;
		View payload;
	};
	class Reassembly
	{
	public:
		// False: nothing whole (yet). The packet's payload stays until the next call.
		bool Take(View ip, Packet& packet, std::chrono::steady_clock::time_point now);
		void Clear() { m_used = false; }

	private:
		static constexpr size_t kLargest = 8192;
		bool m_used = false;
		uint16_t m_id = 0;
		uint32_t m_from = 0, m_to = 0;
		uint8_t m_protocol = 0;
		size_t m_total = 0; // 0: the last piece is not there yet
		std::bitset<kLargest / 8> m_have;
		std::array<uint8_t, kLargest> m_data;
		std::chrono::steady_clock::time_point m_since;
	};

	struct Udp
	{
		uint16_t sourcePort = 0, port = 0;
		View payload;
	};
	bool ReadUdp(const Packet& packet, Udp& udp);

	// The answer to an ARP question for the console's address, or empty. told: the sender says it is the GamePad's address
	Bytes AnswerArp(View arp, const std::array<uint8_t, 6>& console, bool& told);
	Bytes AskArp(const std::array<uint8_t, 6>& console);
	Bytes AnswerPing(const Packet& packet, uint16_t id);

	enum class Lease : uint8_t { None, Offered, Given, Refused };
	Bytes AnswerDhcp(View request, const std::array<uint8_t, 6>& gamepad, Lease& lease, uint16_t id); // a whole IP packet, or empty
}
