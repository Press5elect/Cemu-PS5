// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - see LinkNet.h.
#include "gamepad/LinkNet.h"

#include "gamepad/Link.h"

#include <algorithm>
#include <cstring>

namespace ps5::gamepad::net
{
	namespace
	{
		uint16_t Big16(const uint8_t* p) { return static_cast<uint16_t>(p[0] << 8 | p[1]); }
		uint32_t Big32(const uint8_t* p) { return static_cast<uint32_t>(p[0]) << 24 | static_cast<uint32_t>(p[1]) << 16 | static_cast<uint32_t>(p[2]) << 8 | p[3]; }
		void Put16(uint8_t* p, uint32_t value)
		{
			p[0] = static_cast<uint8_t>(value >> 8);
			p[1] = static_cast<uint8_t>(value);
		}
		void Put32(uint8_t* p, uint32_t value)
		{
			Put16(p, value >> 16);
			Put16(p + 2, value & 0xffff);
		}
		void PutIp(uint8_t* packet, size_t total, uint32_t from, uint32_t to, uint8_t protocol, uint16_t id, uint8_t service)
		{
			std::memset(packet, 0, 20);
			packet[0] = 0x45;
			packet[1] = service;
			Put16(packet + 2, static_cast<uint32_t>(total));
			Put16(packet + 4, id);
			packet[6] = 0x40; // not to be divided
			packet[8] = 64;
			packet[9] = protocol;
			Put32(packet + 12, from);
			Put32(packet + 16, to);
			Put16(packet + 10, Checksum(View(packet, 20)));
		}
		uint32_t PseudoSum(uint32_t from, uint32_t to, uint8_t protocol, size_t size)
		{
			return (from >> 16) + (from & 0xffff) + (to >> 16) + (to & 0xffff) + protocol + static_cast<uint32_t>(size);
		}
	}

	uint16_t Checksum(View data, uint32_t start)
	{
		uint64_t sum = start;
		size_t i = 0;
		for (; i + 1 < data.size(); i += 2)
			sum += Big16(&data[i]);
		if (i < data.size())
			sum += static_cast<uint32_t>(data[i]) << 8;
		while (sum >> 16)
			sum = (sum & 0xffff) + (sum >> 16);
		return static_cast<uint16_t>(~sum);
	}

	void PutUdpHeaders(uint8_t* packet, size_t payload, uint32_t from, uint32_t to, uint16_t sourcePort, uint16_t port, uint16_t id, uint8_t service)
	{
		PutIp(packet, payload + kUdpHeaders, from, to, 17, id, service);
		uint8_t* udp = packet + 20;
		Put16(udp, sourcePort);
		Put16(udp + 2, port);
		Put16(udp + 4, static_cast<uint32_t>(payload + 8));
		Put16(udp + 6, 0);
		const uint16_t sum = Checksum(View(udp, payload + 8), PseudoSum(from, to, 17, payload + 8));
		Put16(udp + 6, sum ? sum : 0xffff);
	}

	bool Reassembly::Take(View ip, Packet& packet, std::chrono::steady_clock::time_point now)
	{
		if (ip.size() < 20 || ip[0] >> 4 != 4)
			return false;
		const size_t header = static_cast<size_t>(ip[0] & 15) * 4, total = Big16(&ip[2]);
		if (header < 20 || total < header || total > ip.size() || Checksum(ip.first(header)) != 0)
			return false;
		packet.from = Big32(&ip[12]);
		packet.to = Big32(&ip[16]);
		packet.protocol = ip[9];
		packet.payload = ip.subspan(header, total - header);
		const uint16_t where = Big16(&ip[6]);
		const bool more = (where & 0x2000) != 0;
		const size_t offset = static_cast<size_t>(where & 0x1fff) * 8;
		if (!more && !offset)
			return true;

		// One datagram at a time is put together; the GamePad sends nothing that comes in pieces side by side
		const uint16_t id = Big16(&ip[4]);
		if (!m_used || id != m_id || packet.from != m_from || packet.to != m_to || packet.protocol != m_protocol || now - m_since > std::chrono::seconds(1))
		{
			m_used = true;
			m_id = id;
			m_from = packet.from;
			m_to = packet.to;
			m_protocol = packet.protocol;
			m_total = 0;
			m_have.reset();
			m_since = now;
		}
		const size_t size = packet.payload.size(), end = offset + size;
		if (!size || end > kLargest || (more && size % 8) || (!more && m_total && m_total != end) || (m_total && end > m_total))
		{
			m_used = false;
			return false;
		}
		for (size_t unit = offset / 8; unit < (end + 7) / 8; ++unit)
		{
			if (m_have[unit]) // a repeat, or two that disagree
				return false;
		}
		for (size_t unit = offset / 8; unit < (end + 7) / 8; ++unit)
			m_have[unit] = true;
		std::memcpy(&m_data[offset], packet.payload.data(), size);
		if (!more)
			m_total = end;
		if (!m_total || m_have.count() != (m_total + 7) / 8)
			return false;
		m_used = false;
		packet.payload = View(m_data).first(m_total);
		return true;
	}

	bool ReadUdp(const Packet& packet, Udp& udp)
	{
		const View data = packet.payload;
		if (packet.protocol != 17 || data.size() < 8)
			return false;
		const size_t size = Big16(&data[4]);
		if (size < 8 || size > data.size())
			return false;
		if (Big16(&data[6]) != 0 && Checksum(data.first(size), PseudoSum(packet.from, packet.to, 17, size)) != 0)
			return false;
		udp.sourcePort = Big16(&data[0]);
		udp.port = Big16(&data[2]);
		udp.payload = data.subspan(8, size - 8);
		return true;
	}

	namespace
	{
		constexpr uint8_t kArpHead[6] = {0, 1, 8, 0, 6, 4};
		Bytes Arp(uint8_t operation, const uint8_t* from, uint32_t fromIp, const uint8_t* to, uint32_t toIp)
		{
			Bytes out(28, 0);
			std::memcpy(&out[0], kArpHead, 6);
			out[7] = operation;
			std::memcpy(&out[8], from, 6);
			Put32(&out[14], fromIp);
			if (to)
				std::memcpy(&out[18], to, 6);
			Put32(&out[24], toIp);
			return out;
		}
	}
	Bytes AnswerArp(View arp, const std::array<uint8_t, 6>& console, bool& told)
	{
		told = false;
		if (arp.size() < 28 || std::memcmp(arp.data(), kArpHead, 6) != 0)
			return {};
		told = Big32(&arp[14]) == kGamePadIp;
		if (Big16(&arp[6]) != 1 || Big32(&arp[24]) != kConsoleIp)
			return {};
		return Arp(2, console.data(), kConsoleIp, &arp[8], Big32(&arp[14]));
	}
	Bytes AskArp(const std::array<uint8_t, 6>& console) { return Arp(1, console.data(), kConsoleIp, nullptr, kGamePadIp); }

	Bytes AnswerPing(const Packet& packet, uint16_t id)
	{
		if (packet.protocol != 1 || packet.payload.size() < 8 || packet.payload.size() > kMtu - 20 || packet.payload[0] != 8 || Checksum(packet.payload) != 0)
			return {};
		Bytes out(20 + packet.payload.size());
		PutIp(out.data(), out.size(), kConsoleIp, packet.from, 1, id, 0);
		std::copy(packet.payload.begin(), packet.payload.end(), out.begin() + 20);
		out[20] = 0;
		Put16(&out[22], 0);
		Put16(&out[22], Checksum(View(out).subspan(20)));
		return out;
	}

	Bytes AnswerDhcp(View request, const std::array<uint8_t, 6>& gamepad, Lease& lease, uint16_t id)
	{
		lease = Lease::None;
		constexpr size_t kFixed = 236;
		if (request.size() < kFixed + 4 || request[0] != 1 || request[1] != 1 || request[2] != 6 || Big32(&request[kFixed]) != 0x63825363 ||
			!std::equal(gamepad.begin(), gamepad.end(), request.begin() + 28))
			return {};
		uint8_t kind = 0;
		uint32_t wanted = Big32(&request[12]), server = kConsoleIp;
		for (size_t i = kFixed + 4; i < request.size() && request[i] != 255;)
		{
			if (request[i] == 0)
			{
				++i;
				continue;
			}
			if (i + 2 > request.size() || i + 2 + request[i + 1] > request.size())
				return {};
			const uint8_t option = request[i], size = request[i + 1];
			const uint8_t* value = &request[i + 2 < request.size() ? i + 2 : i];
			if (option == 53 && size == 1)
				kind = value[0];
			else if (option == 50 && size == 4)
				wanted = Big32(value);
			else if (option == 54 && size == 4)
				server = Big32(value);
			i += 2u + size;
		}
		uint8_t answer = 0;
		if (kind == 1)
			answer = 2;
		else if (kind == 3 && server == kConsoleIp)
			answer = wanted == kGamePadIp || wanted == 0 ? 5 : 6;
		else if (kind == 8)
			answer = 5;
		if (!answer)
			return {};
		lease = answer == 2 ? Lease::Offered : answer == 5 ? Lease::Given : Lease::Refused;

		Bytes reply(kFixed, 0);
		reply[0] = 2;
		std::copy_n(request.begin() + 1, 2, reply.begin() + 1);
		std::copy_n(request.begin() + 4, 4, reply.begin() + 4);   // the conversation's number
		std::copy_n(request.begin() + 10, 6, reply.begin() + 10); // flags, the address it has
		if (answer != 6 && kind != 8)
			Put32(&reply[16], kGamePadIp);
		if (answer != 6)
			Put32(&reply[20], kConsoleIp);
		std::copy_n(request.begin() + 28, 16, reply.begin() + 28);
		const auto option = [&](uint8_t code, uint32_t value, size_t size) {
			reply.push_back(code);
			reply.push_back(static_cast<uint8_t>(size));
			for (size_t i = size; i--;)
				reply.push_back(static_cast<uint8_t>(value >> (8 * i)));
		};
		reply.insert(reply.end(), {0x63, 0x82, 0x53, 0x63});
		option(53, answer, 1);
		option(54, kConsoleIp, 4);
		if (answer != 6)
		{
			if (kind != 8)
				option(51, 3600, 4);
			option(1, 0xffffff00, 4);
			option(3, kConsoleIp, 4);
			option(28, kConsoleIp | 0xff, 4);
			option(26, kMtu, 2);
		}
		reply.push_back(255);
		reply.resize(std::max<size_t>(reply.size(), 300), 0); // BOOTP's least

		// To everyone when it says it cannot take anything else yet, or is refused; over the air it goes to the one GamePad
		const bool everyone = (request[10] & 0x80) != 0 || answer == 6;
		Bytes packet(kUdpHeaders + reply.size());
		std::copy(reply.begin(), reply.end(), packet.begin() + kUdpHeaders);
		PutUdpHeaders(packet.data(), reply.size(), kConsoleIp, everyone ? 0xffffffff : kGamePadIp, 67, 68, id, 0x10);
		return packet;
	}
}
