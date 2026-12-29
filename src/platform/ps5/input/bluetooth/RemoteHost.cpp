// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a Bluetooth host for Wii Remotes. See RemoteHost.h.
//
// HCI commands and events: Core Specification, Vol 4 Part E, 7.1 (link control), 7.3 (baseband), 7.4 (informational), 7.7
// (events). L2CAP: Vol 3 Part A, 3.1 (the header) and 4 (signalling). Every length is checked before it is used.
#include "RemoteHost.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string_view>
#include <utility>

namespace ps5::bluetooth
{
	namespace
	{
		enum : uint16_t
		{
			kInquiry = 0x0401,
			kInquiryCancel = 0x0402,
			kCreateConnection = 0x0405,
			kDisconnect = 0x0406,
			kQuality = 0x0807,
			kCreateCancel = 0x0408,
			kAccept = 0x0409,
			kReject = 0x040A,
			kKeyReply = 0x040B,
			kKeyNegative = 0x040C,
			kPinReply = 0x040D,
			kPinNegative = 0x040E,
			kAuthenticate = 0x0411,
			kRemoteName = 0x0419,
			kReset = 0x0C03,
			kReadScanEnable = 0x0C19,
			kScanEnable = 0x0C1A,
			kReadPageScan = 0x0C1B,
			kSupervision = 0x0C37,
			kReadVersion = 0x1001,
			kReadBuffers = 0x1005,
			kReadAddress = 0x1009,
			// Realtek's own
			kRealtekLoad = 0xFC20,
			kRealtekCut = 0xFC6D,
			kRealtekDrop = 0xFC66, // back to what is in its ROM; it has no answer
		};
		constexpr uint16_t kControlPsm = 0x11, kInterruptPsm = 0x13; // the HID profile's two
		constexpr uint32_t kRemoteClass = 0x002504, kRemotePlusClass = 0x000508;
		// The company numbers of other chips that hold no complete program of their own: MediaTek, Intel
		bool WantsProgram(uint16_t maker) { return maker == 0x0046 || maker == 0x0002; }
		constexpr int64_t kSearch = 60000;

		uint16_t Get16(const uint8_t* d) { return static_cast<uint16_t>(d[0] | d[1] << 8); }
		void Put16(std::vector<uint8_t>& v, unsigned value)
		{
			v.push_back(static_cast<uint8_t>(value));
			v.push_back(static_cast<uint8_t>(value >> 8));
		}
		std::vector<uint8_t> With(const Address& address, std::initializer_list<uint8_t> more = {})
		{
			std::vector<uint8_t> v(address.begin(), address.end());
			v.insert(v.end(), more);
			return v;
		}
	}

	std::string Text(const Address& a)
	{
		// its last three bytes tell two apart; a log that is passed on need not have all of a device's address
		char text[18];
		std::snprintf(text, sizeof(text), "..:%02x:%02x:%02x", a[2], a[1], a[0]);
		return text;
	}

	RemoteHost::RemoteHost(Kind kind, std::vector<Bond> bonds, Hooks hooks, int64_t now)
		: m_kind(kind), m_hooks(std::move(hooks)), m_bonds(std::move(bonds)), m_now(now)
	{
		Ask();
	}

	void RemoteHost::Ask()
	{
		if (m_kind == Kind::Own)
		{
			Do(kReset);
			Do(kReadVersion);
		}
		Do(kReadAddress);
		Do(kReadBuffers);
	}

	void RemoteHost::Say(const char* format, ...)
	{
		if (!m_hooks.log)
			return;
		char line[300];
		va_list args;
		va_start(args, format);
		std::vsnprintf(line, sizeof(line), format, args);
		va_end(args);
		m_hooks.log(line);
	}

	// The steps of a connection, with the ms since it was made. No key and no PIN is ever in them.
	void RemoteHost::Note(Link& link, const char* format, ...)
	{
		if (!m_hooks.log || link.steps.size() > 1200)
			return;
		char text[140];
		int n = std::snprintf(text, sizeof(text), "%s%d ", link.steps.empty() ? "" : ", ", static_cast<int>(link.began ? m_now - link.began : 0));
		va_list args;
		va_start(args, format);
		std::vsnprintf(text + n, sizeof(text) - static_cast<size_t>(n), format, args);
		va_end(args);
		link.steps += text;
	}

	void RemoteHost::SaySteps(Link& link)
	{
		for (size_t at = 0; at < link.steps.size(); at += 240)
			Say("bluetooth: %s, step by step (ms): %s", Text(link.address).c_str(), link.steps.substr(at, 240).c_str());
		link.steps.clear();
	}

	void RemoteHost::SayCounts(Link& link)
	{
		Say("bluetooth: Remote %d: %u packets sent to it, %u confirmed, %d on their way, %zu waiting, held up %u times; %u reports came", link.place + 1, link.sent,
			link.arrived, link.flying, link.out.size(), link.stuck, link.reports);
	}

	void RemoteHost::Do(uint16_t code, std::vector<uint8_t> parameters)
	{
		m_commands.push_back({code, std::move(parameters)});
	}

	RemoteHost::Link* RemoteHost::ByHandle(uint16_t handle)
	{
		for (Link& link : m_links)
			if (link.handle == handle && handle != 0xFFFF)
				return &link;
		return nullptr;
	}

	RemoteHost::Link* RemoteHost::ByAddress(const uint8_t* address)
	{
		for (Link& link : m_links)
			if (std::memcmp(link.address.data(), address, 6) == 0)
				return &link;
		return nullptr;
	}

	Bond* RemoteHost::BondOf(const Address& address)
	{
		for (Bond& bond : m_bonds)
			if (bond.remote == address && bond.host == m_host)
				return &bond;
		return nullptr;
	}

	RemoteHost::Seen* RemoteHost::SeenOf(const Address& address)
	{
		for (Seen& seen : m_seen)
			if (seen.address == address)
				return &seen;
		return nullptr;
	}

	bool RemoteHost::Connected(int place) const
	{
		return std::any_of(m_links.begin(), m_links.end(), [&](const Link& link) { return link.step == Step::Up && link.place == place; });
	}

	bool RemoteHost::Handshaking() const
	{
		return m_searching || m_state == State::Starting || m_state == State::Loading || m_closing || std::any_of(m_links.begin(), m_links.end(), [](const Link& link) { return link.step != Step::Up; });
	}

	// Its own place, else one nobody has, else any that is empty. -1: four are connected.
	int RemoteHost::FreePlace(const Address& address) const
	{
		const auto taken = [&](int place) { return std::any_of(m_links.begin(), m_links.end(), [&](const Link& link) { return link.place == place; }); };
		for (const Bond& bond : m_bonds)
			if (bond.remote == address && bond.host == m_host && !taken(bond.place))
				return bond.place;
		for (int place = 0; place < kPlaces; ++place)
			if (!taken(place) && std::none_of(m_bonds.begin(), m_bonds.end(), [&](const Bond& bond) { return bond.host == m_host && bond.place == place; }))
				return place;
		for (int place = 0; place < kPlaces; ++place)
			if (!taken(place))
				return place;
		return -1;
	}

	// Whether the handle is surely still this link's. On a shared controller the news of its end can have gone to the
	// system, and the number to another device since.
	bool RemoteHost::Sure(const Link& link, int64_t now) const
	{
		return link.handle != 0xFFFF && (m_kind == Kind::Own || now - link.heard < 3000);
	}

	// ------------------------------------------------------------------ commands

	bool RemoteHost::Next(Packet& packet)
	{
		if (!m_commands.empty() && !m_running)
		{
			const Command command = std::move(m_commands.front());
			m_commands.pop_front();
			m_running = command.code;
			m_ranAt = m_now;
			packet.command = true;
			packet.bytes.clear();
			Put16(packet.bytes, command.code);
			packet.bytes.push_back(static_cast<uint8_t>(command.parameters.size()));
			packet.bytes.insert(packet.bytes.end(), command.parameters.begin(), command.parameters.end());
			return true;
		}
		int flying = 0;
		for (const Link& link : m_links)
			flying += link.flying;
		if (flying >= m_buffers)
			return false;
		for (Link& link : m_links)
		{
			if (link.out.empty() || !Sure(link, m_now) || link.step == Step::Ending)
				continue;
			packet.command = false;
			packet.bytes = std::move(link.out.front());
			link.out.pop_front();
			++link.flying;
			++link.sent;
			link.flew = m_now;
			return true;
		}
		return false;
	}

	// A command was answered: by Command Complete, by Command Status, or (status 0xFF) not at all.
	void RemoteHost::Done(uint16_t code, uint8_t status, const uint8_t* data, size_t length, int64_t now)
	{
		switch (code)
		{
		case kReadVersion: // version, revision, LMP version, manufacturer, LMP subversion
			if (status == 0 && length >= 8)
			{
				m_manufacturer = Get16(data + 4);
				m_hci = data[0];
				m_revision = Get16(data + 1);
				m_subversion = Get16(data + 6);
				Say("bluetooth: the adapter's maker is %u, HCI version %u, revision %04x, LMP subversion %04x", m_manufacturer, m_hci, m_revision, m_subversion);
			}
			break;
		case kReadAddress:
			if (status == 0 && length >= 6)
				std::memcpy(m_host.data(), data, 6);
			else if (m_state == State::Starting && ++m_startStep < 4)
			{
				m_commands.push_front({kReadAddress, {}});
				return;
			}
			break;
		case kReadBuffers: // ACL length, SCO length, ACL packets, SCO packets
			if (status == 0 && length >= 7)
				m_buffers = std::clamp<int>(Get16(data + 3), 1, m_kind == Kind::Own ? 6 : 2);
			if (m_state == State::Starting)
				Start(now);
			break;
		case kRealtekCut:
			if (m_state != State::Starting)
				break;
			if (status != 0 || length < 1)
			{
				NotTaken("the chip does not say which cut it is");
				break;
			}
			m_cut = data[0];
			m_state = State::WantsFirmware;
			Say("bluetooth: a Realtek %s, cut %u: it needs its firmware (%s)", m_chip->name, m_cut, m_chip->firmware.name);
			break;
		case kRealtekDrop:
			m_askAt = m_ranAt + 200; // Linux waits this long too
			break;
		case kRealtekLoad:
			if (m_state != State::Loading)
				break;
			if (status != 0)
				NotTaken(status == 0xFF ? "no answer to piece " + std::to_string(m_piece) : "piece " + std::to_string(m_piece) + " was refused, status " + std::to_string(status));
			else if (!m_lastPiece)
			{
				++m_piece;
				LoadPiece();
			}
			else
			{
				m_loaded = true;
				Say("bluetooth: the firmware is loaded: %zu bytes in %d ms", m_program.size(), static_cast<int>(now - m_loadedAt));
				m_program = {};
				m_state = State::Starting;
				m_startStep = 0;
				Ask(); // it is another controller now
			}
			break;
		case kInquiry:
			if (status != 0)
			{
				m_inquiry = false; // refused: another one runs (the system's, perhaps)
				m_nextInquiry = now + 4000;
				if (status != 0xFF)
					Say("bluetooth: the search was refused (0x%02x), again in 4 s", status);
				else
					Do(kInquiryCancel); // it may run all the same
			}
			break;
		case kCreateConnection:
			if (status != 0 && status != 0xFF)
				for (Link& link : m_links)
					if (link.step == Step::Calling)
					{
						CallFailed(link, status, now);
						break;
					}
			break;
		case kKeyReply:
		case kKeyNegative:
		case kPinReply: // its answer names the device
			if (Link* link = length >= 6 ? ByAddress(data) : nullptr)
			{
				if (status == 0)
					link->heard = now; // the controller has a link to it
				else if (m_kind == Kind::Shared && code == kPinReply && link->step == Step::Proving)
					Proved(*link, 0, now); // nothing is asked any more: the news of the end went to the system
			}
			break;
		case kScanEnable:
			if (status != 0)
				Say("bluetooth: the adapter did not take that it can be called (0x%02x)", status);
			break;
		case kReadScanEnable:
			Say("bluetooth: the adapter can be called: %s", status != 0 || length < 1 ? "it does not say" : data[0] & 2 ? "yes" : "no");
			break;
		case kReadPageScan:
			if (status == 0 && length >= 4)
				Say("bluetooth: it listens for a call every %u ms, for %u ms", Get16(data) * 5u / 8, Get16(data + 2) * 5u / 8);
			break;
		case kReset:
			if (status == 0xFF && !m_resetAgain) // its answer was lost, or it slept: once more
			{
				m_resetAgain = true;
				m_commands.push_front({kReset, {}});
			}
			else if (status != 0)
				Say("bluetooth: the adapter did not take the reset (0x%02x)", status);
			break;
		default:
			break;
		}
	}

	bool RemoteHost::Firmware()
	{
		if (m_kind != Kind::Own || m_manufacturer != realtek::kMaker)
			return false;
		m_chip = realtek::Find(m_subversion, m_revision, m_hci);
		if (m_chip && !m_loaded)
		{
			Do(kRealtekCut);
			return true;
		}
		if (m_chip)
		{
			NotTaken("the chip still runs its ROM");
			return true;
		}
		if (realtek::IsRom(m_subversion))
		{
			m_state = State::NeedsFirmware;
			Say("bluetooth: this adapter has a Realtek chip Cemu has no firmware for (%04x, revision %04x)", m_subversion, m_revision);
			return true;
		}
		if (!m_loaded && !m_dropped)
		{
			// Realtek's firmware is not good for more than one run: Linux throws it out and loads it anew each time.
			m_dropped = true;
			Say("bluetooth: a Realtek chip that has its firmware from an earlier start (%04x%04x): it is loaded anew", m_revision, m_subversion);
			Do(kRealtekDrop);
			return true;
		}
		if (!m_loaded)
			Say("bluetooth: the chip kept its firmware (%04x%04x)", m_revision, m_subversion);
		return false;
	}

	void RemoteHost::NotTaken(const std::string& why)
	{
		m_commands.clear();
		m_program = {};
		m_state = State::Silent;
		Say("bluetooth: the adapter's firmware could not be loaded: %s", why.c_str());
	}

	void RemoteHost::Load(const std::vector<uint8_t>& firmware, const std::vector<uint8_t>& configuration, int64_t now)
	{
		m_now = now;
		if (m_state != State::WantsFirmware || m_closing)
			return;
		std::string why;
		m_program = realtek::Program(*m_chip, m_cut, firmware, configuration, why);
		if (m_program.empty())
		{
			NotTaken(why);
			return;
		}
		m_state = State::Loading;
		m_loadedAt = now;
		m_piece = 0;
		LoadPiece();
	}

	void RemoteHost::LoadPiece() { Do(kRealtekLoad, realtek::Piece(m_program, m_piece, m_lastPiece)); }

	void RemoteHost::Start(int64_t now)
	{
		if (Firmware())
			return;
		if (m_host == Address{})
		{
			m_state = State::Silent;
			Say("bluetooth: the controller does not answer");
			return;
		}
		if (m_kind == Kind::Own && WantsProgram(m_manufacturer))
		{
			m_state = State::NeedsFirmware;
			Say("bluetooth: this adapter works only after a program is loaded into it (maker %u), which Cemu does not have", m_manufacturer);
			return;
		}
		if (m_kind == Kind::Own)
		{
			Do(kScanEnable, {2}); // it can be called; it is not to be found
			Do(kReadPageScan);
			Do(kReadScanEnable);
		}
		m_state = State::Ready;
		const auto known = std::count_if(m_bonds.begin(), m_bonds.end(), [&](const Bond& bond) { return bond.host == m_host; });
		Say("bluetooth: ready, address %s, %d data packets at a time, %d paired Remotes", Text(m_host).c_str(), m_buffers, static_cast<int>(known));
		m_nextInquiry = now;
	}

	// ------------------------------------------------------------------ events

	void RemoteHost::Event(const uint8_t* e, size_t length, int64_t now)
	{
		m_now = now;
		if (length < 2 || length != 2u + e[1])
		{
			++m_counts.broken;
			return;
		}
		const uint8_t code = e[0];
		const uint8_t* d = e + 2;
		const size_t n = e[1];
		// what each event has at least; a piece of a longer one must not pass for another
		const auto least = [&](size_t bytes, bool exactly = true) {
			if (n >= bytes && (!exactly || n == bytes))
				return true;
			++m_counts.broken;
			return false;
		};
		switch (code)
		{
		case 0x01: // Inquiry Complete
			if (!least(1))
				return;
			if (m_inquiry)
			{
				m_inquiry = false;
				m_nextInquiry = now + 200;
			}
			else
				++m_counts.foreignEvents;
			return;
		case 0x02: // Inquiry Result: address, scan repetition, 2 reserved, class, clock
		case 0x22: // with RSSI: address, scan repetition, 1 reserved, class, clock, RSSI
			if (!least(1, false) || !least(1 + d[0] * 14u))
				return;
			for (size_t i = 0; i < d[0]; ++i)
			{
				const uint8_t* r = d + 1 + i * 14;
				const uint8_t* c = r + (code == 0x02 ? 9 : 8);
				Found(r, c[0] | c[1] << 8 | c[2] << 16, r[6], Get16(c + 3), now);
			}
			return;
		case 0x2F: // Extended Inquiry Result: one, as with RSSI, and 240 bytes more
			if (!least(15, false))
				return;
			Found(d + 1, d[9] | d[10] << 8 | d[11] << 16, d[7], Get16(d + 12), now);
			return;
		case 0x03: // Connection Complete: status, handle, address, type, encryption
		{
			if (!least(11))
				return;
			const uint16_t handle = Get16(d + 1) & 0x0FFF;
			if (d[0] == 0)
				if (Link* old = ByHandle(handle); old && std::memcmp(old->address.data(), d + 3, 6) != 0)
					Remove(*old, "its number is another device's"); // we were not told of its end
			Link* link = ByAddress(d + 3);
			if (!link || (link->step != Step::Calling && link->step != Step::Answering) || d[9] != 1)
			{
				++m_counts.foreignEvents;
				return;
			}
			if (d[0] != 0)
			{
				CallFailed(*link, d[0], now);
				return;
			}
			link->handle = handle;
			link->heard = link->began = now;
			Note(*link, "connected");
			Say("bluetooth: %s connected (%s)", Text(link->address).c_str(), link->incoming ? "it called" : "called");
			Do(kSupervision, {d[1], d[2], 0x40, 0x1F}); // 5 s without a sign end the link
			if (m_kind == Kind::Own) // a turn for it every 10 ms at least, whatever else the adapter does; Dolphin asks for that too
				Do(kQuality, {d[1], d[2], 0, 2, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x10, 0x27, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF});
			if (link->pin == Pin::None)
			{
				link->step = Step::Opening;
				link->since = now;
				link->acted = 0;
			}
			else
				Prove(*link, now);
			// what it said before this news came
			for (const std::vector<uint8_t>& early : std::exchange(m_early, {}))
				if ((Get16(early.data()) & 0x0FFF) == handle && link->step != Step::Ending)
				{
					Note(*link, "(sent before this)");
					Data(early.data(), early.size(), now);
				}
			return;
		}
		case 0x04: // Connection Request: address, class, type
		{
			if (!least(10))
				return;
			Address address;
			std::memcpy(address.data(), d, 6);
			if (d[9] == 1 && BondOf(address) && m_state == State::Ready && !m_closing)
			{
				if (Link* link = ByAddress(d)) // it calls anew: the old link is over, or is ours that crossed with its call
				{
					if (link->step == Step::Answering)
						return;
					Remove(*link, "it called again");
				}
				const int place = FreePlace(address);
				if (place >= 0)
				{
					Link& link = m_links.emplace_back();
					link.address = address;
					link.incoming = true;
					link.step = Step::Answering;
					link.place = place;
					link.since = link.acted = now;
					StopInquiry();
					Do(kAccept, With(address, {0x00})); // and be the one who sets the pace, as with every Remote
					return;
				}
			}
			++m_counts.foreignCalls;
			if (m_kind == Kind::Own)
				Say("bluetooth: %s calls and is not answered (%s)", Text(address).c_str(), d[9] != 1 ? "not a data link" : BondOf(address) ? "four are connected, or Cemu is not ready" : "it is not paired with this adapter");
			if (m_kind == Kind::Own)
				Do(kReject, With(address, {0x0F}));
			else
			{
				if (m_counts.foreignCalls == 1) // the others are counted
					Say("bluetooth: a call of another device (class %02x%02x%02x) came here instead of to the system; not answered", d[8], d[7], d[6]);
			}
			return;
		}
		case 0x05: // Disconnection Complete: status, handle, reason
		{
			if (!least(4))
				return;
			Link* link = ByHandle(Get16(d + 1) & 0x0FFF);
			if (!link)
			{
				++m_counts.foreignEvents;
				return;
			}
			if (d[0] != 0)
				return;
			Say("bluetooth: %s disconnected (0x%02x)", Text(link->address).c_str(), d[3]);
			if (link->step == Step::Up)
				SayCounts(*link);
			SaySteps(*link);
			if (m_kind == Kind::Own && !m_closing && m_state == State::Ready)
			{
				Do(kScanEnable, {2}); // so that it can call again, whatever the chip made of the link's end
				Do(kReadScanEnable);
			}
			link->handle = 0xFFFF;
			if (link->step == Step::Proving && link->pinSent)
				Proved(*link, 0x05, now); // it hung up on the PIN
			else
				Remove(*link, d[3] == 0x08 ? "out of reach" : "it was switched off");
			return;
		}
		case 0x06: // Authentication Complete: status, handle
		{
			if (!least(3))
				return;
			Link* link = ByHandle(Get16(d + 1) & 0x0FFF);
			if (!link)
				++m_counts.foreignEvents;
			else if (link->step == Step::Proving)
			{
				link->heard = now;
				Note(*link, "key checked: 0x%02x", d[0]);
				Proved(*link, d[0], now);
			}
			return;
		}
		case 0x07: // Remote Name Request Complete: status, address, name
			if (!least(7, false))
				return;
			Names(d + 1, d[0], reinterpret_cast<const char*>(d + 7), n - 7, now);
			return;
		case 0x0E: // Command Complete: how many more, the command, its answer
		case 0x0F: // Command Status: status, how many more, the command
		{
			if (code == 0x0E ? !least(3, false) : !least(4))
				return;
			const uint16_t command = Get16(d + (code == 0x0E ? 1 : 2));
			if (!m_running || command != m_running)
			{
				if (command)
					++m_counts.foreignEvents;
				return;
			}
			m_running = 0;
			m_silent = 0;
			if (code == 0x0F)
				Done(command, d[0], nullptr, 0, now);
			else
				Done(command, n > 3 ? d[3] : 0, d + std::min<size_t>(n, 4), n > 4 ? n - 4 : 0, now);
			return;
		}
		case 0x13: // Number Of Completed Packets: for each handle how many
			if (!least(1, false) || !least(1 + d[0] * 4u))
				return;
			for (size_t i = 0; i < d[0]; ++i)
			{
				if (Link* link = ByHandle(Get16(d + 1 + i * 4) & 0x0FFF))
				{
					link->flying = std::max(0, link->flying - Get16(d + 3 + i * 4));
					link->arrived += Get16(d + 3 + i * 4);
					link->heard = now;
				}
				else
					++m_counts.foreignEvents;
			}
			return;
		case 0x16: // PIN Code Request: address
		case 0x17: // Link Key Request: address
		{
			if (!least(6))
				return;
			Link* link = ByAddress(d);
			if (!link)
			{
				++m_counts.foreignEvents; // the system's device: the system's answer
				return;
			}
			link->heard = now;
			Note(*link, code == 0x17 ? "asked for the key" : "asked for the PIN");
			if (code == 0x17)
				ReplyKey(*link);
			else
				ReplyPin(*link);
			return;
		}
		case 0x18: // Link Key Notification: address, key, type
		{
			if (!least(23))
				return;
			Link* link = ByAddress(d);
			if (!link)
			{
				++m_counts.foreignEvents;
				return;
			}
			link->heard = now;
			link->key.emplace();
			std::memcpy(link->key->data(), d + 6, 16);
			if (link->step == Step::Up)
				Keep(*link);
			return;
		}
		case 0x0D: // QoS Setup Complete: status, handle, flags, service, ...
			if (m_kind == Kind::Own && n >= 5)
				Say("bluetooth: a turn every 10 ms: %s (0x%02x, service %u)", d[0] == 0 ? "yes" : "no", d[0], d[4]);
			return;
		default:
			++m_counts.foreignEvents;
			// 0x10, the chip's own failure, above all; the others tell what the link was made into
			if (m_kind == Kind::Own && code != 0x1B && code != 0x20 && m_told < 12)
			{
				++m_told;
				Say("bluetooth: %s %02x (%02x %02x %02x %02x)", code == 0x10 ? "the adapter reports a failure:" : "event", code, n > 0 ? d[0] : 0, n > 1 ? d[1] : 0, n > 2 ? d[2] : 0, n > 3 ? d[3] : 0);
			}
			return;
		}
	}

	// ------------------------------------------------------------------ the search

	void RemoteHost::Search(bool on, int64_t now)
	{
		m_now = now;
		if (on == m_searching)
			return;
		m_searching = on;
		m_seen.clear();
		if (on)
		{
			m_searchEnd = now + kSearch;
			m_nextInquiry = now;
			m_limited = false;
			m_progress = Progress::Searching;
			m_progressPlace = -1;
			Say("bluetooth: looking for a Wii Remote for 60 s");
		}
		else
		{
			StopInquiry();
			if (m_progress == Progress::Searching || m_progress == Progress::Connecting)
				m_progress = Progress::None;
		}
	}

	void RemoteHost::StopInquiry()
	{
		if (!m_inquiry)
			return;
		m_inquiry = false;
		std::erase_if(m_commands, [](const Command& command) { return command.code == kInquiry; });
		Do(kInquiryCancel);
	}

	void RemoteHost::Found(const uint8_t* address, uint32_t cls, uint8_t scan, uint16_t clock, int64_t now)
	{
		if (!m_searching)
			return;
		if (cls != kRemoteClass && cls != kRemotePlusClass)
			return;
		Address a;
		std::memcpy(a.data(), address, 6);
		if (ByAddress(address))
			return;
		Seen* seen = SeenOf(a);
		if (!seen)
		{
			if (m_seen.size() >= 16)
				return;
			seen = &m_seen.emplace_back();
			seen->address = a;
			Say("bluetooth: %s answers (class %06x)", Text(a).c_str(), cls);
		}
		seen->cls = cls;
		seen->scan = scan;
		seen->clock = clock;
		seen->at = now;
	}

	void RemoteHost::Names(const uint8_t* address, uint8_t status, const char* name, size_t length, int64_t now)
	{
		Address a;
		std::memcpy(a.data(), address, 6);
		Seen* seen = SeenOf(a);
		if (!seen || seen->name != Seen::Name::Asked)
		{
			++m_counts.foreignEvents;
			return;
		}
		if (status != 0)
		{
			seen->name = Seen::Name::Unknown;
			seen->next = now + 500;
			return;
		}
		const std::string_view text(name, ::strnlen(name, length));
		const bool wii = text == "Nintendo RVL-CNT-01" || text == "Nintendo RVL-CNT-01-TR";
		seen->name = wii ? Seen::Name::Wii : Seen::Name::Other;
		Say("bluetooth: %s is \"%.*s\"%s", Text(a).c_str(), static_cast<int>(std::min<size_t>(text.size(), 40)), text.data(), wii ? "" : ": left alone");
	}

	void RemoteHost::SearchStep(int64_t now)
	{
		if (!m_searching || m_state != State::Ready || m_closing)
			return;
		const bool busy = std::any_of(m_links.begin(), m_links.end(), [](const Link& link) { return link.step != Step::Up; });
		if (now >= m_searchEnd && !busy)
		{
			const bool refused = std::any_of(m_seen.begin(), m_seen.end(), [](const Seen& seen) { return seen.calls > 0; });
			Search(false, now);
			m_progress = refused ? Progress::Refused : Progress::NotFound;
			Say("bluetooth: the search is over: %s", refused ? "a Remote answered and could not be connected" : "no Remote answered");
			return;
		}
		if (busy)
			return;
		for (Seen& seen : m_seen)
		{
			if (seen.name == Seen::Name::Asked)
			{
				// `next` is when it was asked. On the shared controller the answer seldom comes whole (17 pieces, and the system
				// takes some), and a Remote can be found for 20 s only.
				if (now - seen.next < (m_kind == Kind::Own ? 6000 : 2500))
					return;
				seen.name = Seen::Name::Unknown; // its answer was lost
				seen.next = now;
			}
			// a Remote can be found for 20 s; one that has not answered for longer was switched off
			if (seen.name == Seen::Name::Other || now - seen.at > 25000 || now < seen.next)
				continue;
			if (seen.calls >= 4)
				continue;
			if (FreePlace(seen.address) < 0)
			{
				Search(false, now);
				m_progress = Progress::Full;
				return;
			}
			if (seen.name == Seen::Name::Unknown && seen.nameTries < (m_kind == Kind::Own ? 2 : 1))
			{
				StopInquiry();
				++seen.nameTries;
				seen.name = Seen::Name::Asked;
				seen.next = now;
				std::vector<uint8_t> p = With(seen.address, {seen.scan, 0});
				Put16(p, seen.clock | 0x8000);
				Do(kRemoteName, std::move(p));
				return;
			}
			// its name was lost: the class is a Remote's
			Call(seen, now);
			return;
		}
		if (m_inquiry)
		{
			if (now - m_inquiryAt > 8000) // 5.12 s long: its end was lost
			{
				++m_counts.lost;
				StopInquiry();
				m_nextInquiry = now + 200;
			}
			return;
		}
		if (now < m_nextInquiry)
			return;
		m_inquiry = true;
		m_inquiryAt = now;
		// 4 x 1.28 s, any number of answers; the general and the limited access code in turn
		Do(kInquiry, {static_cast<uint8_t>(m_limited ? 0x00 : 0x33), 0x8B, 0x9E, 4, 0});
		m_limited = !m_limited;
	}

	void RemoteHost::Call(Seen& seen, int64_t now)
	{
		StopInquiry();
		++seen.calls;
		seen.next = now + 4000;
		Link& link = m_links.emplace_back();
		link.address = seen.address;
		link.place = FreePlace(seen.address);
		link.pin = seen.pin;
		link.since = link.acted = now;
		m_progress = Progress::Connecting;
		std::vector<uint8_t> p = With(seen.address);
		Put16(p, 0xCC18); // every ACL packet of the basic rate
		p.push_back(seen.scan);
		p.push_back(0);
		Put16(p, seen.clock | 0x8000);
		p.push_back(0); // no change of roles: with four Remotes there is one who sets the pace
		Do(kCreateConnection, std::move(p));
	}

	void RemoteHost::CallFailed(Link& link, uint8_t status, int64_t now)
	{
		Say("bluetooth: %s could not be connected (0x%02x)", Text(link.address).c_str(), status);
		if (Seen* seen = SeenOf(link.address))
			seen->next = std::max(seen->next, now + (m_kind == Kind::Own ? 1000 : 4000));
		link.handle = 0xFFFF;
		Remove(link, "not connected");
	}

	// ------------------------------------------------------------------ a link: who it is

	void RemoteHost::Prove(Link& link, int64_t now)
	{
		link.step = Step::Proving;
		link.since = link.acted = now;
		link.keySent = link.pinSent = false;
		link.nudges = 0;
		std::vector<uint8_t> p;
		Put16(p, link.handle);
		Do(kAuthenticate, std::move(p));
	}

	void RemoteHost::ReplyKey(Link& link)
	{
		// one that is being paired anew has forgotten its old key
		const Bond* bond = link.incoming ? BondOf(link.address) : nullptr;
		if (bond)
		{
			std::vector<uint8_t> p = With(link.address);
			p.insert(p.end(), bond->key.begin(), bond->key.end());
			Do(kKeyReply, std::move(p));
		}
		else
			Do(kKeyNegative, With(link.address));
		link.keySent = true;
		link.acted = m_now;
	}

	void RemoteHost::ReplyPin(Link& link)
	{
		if (link.pin == Pin::None)
		{
			Do(kPinNegative, With(link.address));
			return;
		}
		const Address& pin = link.pin == Pin::Host ? m_host : link.address;
		std::vector<uint8_t> p = With(link.address, {6});
		p.insert(p.end(), pin.begin(), pin.end());
		p.resize(6 + 1 + 16);
		Do(kPinReply, std::move(p));
		link.pinSent = true;
		link.acted = m_now;
	}

	void RemoteHost::Proved(Link& link, uint8_t status, int64_t now)
	{
		if (status == 0)
		{
			link.step = Step::Opening;
			link.since = now;
			MaybeUp(link, now); // one that called can have opened both its channels meanwhile
			return;
		}
		Say("bluetooth: %s refused %s (0x%02x)", Text(link.address).c_str(),
			link.incoming ? "its key" : link.pin == Pin::Host ? "the PIN of the SYNC button" : "the PIN of 1 and 2", status);
		if (link.incoming)
		{
			if (status == 0x05 || status == 0x06) // the Remote has forgotten us
			{
				const Address address = link.address;
				std::erase_if(m_bonds, [&](const Bond& bond) { return bond.remote == address && bond.host == m_host; });
				if (m_hooks.bonds)
					m_hooks.bonds(m_bonds);
				Say("bluetooth: %s has to be paired again", Text(address).c_str());
			}
		}
		else if (Seen* seen = SeenOf(link.address))
		{
			if (link.pinSent)
				seen->pin = link.pin == Pin::Host ? Pin::Remote : link.pin == Pin::Remote ? Pin::None : Pin::Host;
			seen->next = std::max(seen->next, now + (m_kind == Kind::Own ? 500 : 4000));
			seen->at = now; // it was here just now
		}
		Hang(link, now, "refused");
	}

	// ------------------------------------------------------------------ a link: its channels

	void RemoteHost::Queue(Link& link, uint16_t channel, const uint8_t* data, size_t length)
	{
		if (link.handle == 0xFFFF)
			return;
		if (link.out.size() >= 64)
		{
			link.out.pop_front();
			++m_counts.lost;
		}
		std::vector<uint8_t> packet;
		packet.reserve(8 + length);
		Put16(packet, link.handle | 0x2000); // the first piece, and the only one: these are short
		Put16(packet, static_cast<unsigned>(length + 4));
		Put16(packet, static_cast<unsigned>(length));
		Put16(packet, channel);
		packet.insert(packet.end(), data, data + length);
		link.out.push_back(std::move(packet));
	}

	void RemoteHost::Signal(Link& link, uint8_t code, uint8_t id, const std::vector<uint8_t>& data)
	{
		std::vector<uint8_t> frame{code, id};
		Put16(frame, static_cast<unsigned>(data.size()));
		frame.insert(frame.end(), data.begin(), data.end());
		Queue(link, 0x0001, frame.data(), frame.size());
	}

	// What is missing is asked for, and asked for again: an answer may never come.
	void RemoteHost::OpenChannels(Link& link, int64_t now)
	{
		// One that called opens them both itself, and gets a second for that. A request of ours for the second one, on its way
		// while its own is, can leave it with two of them: its reports then come on the one that is not listened to.
		if (link.incoming && now - link.since < 1000)
			return;
		if (link.acted && now - link.acted < (m_kind == Kind::Own ? 1000 : 500))
			return;
		link.acted = now;
		for (Channel* channel : {&link.control, &link.interrupt})
		{
			if (channel->Open())
				continue;
			if (!channel->remote)
			{
				if (!channel->local)
					channel->local = m_nextChannel++;
				if (m_nextChannel < 0x0040)
					m_nextChannel = 0x0040;
				channel->asked = true;
				std::vector<uint8_t> p;
				Put16(p, channel == &link.control ? kControlPsm : kInterruptPsm);
				Put16(p, channel->local);
				Note(link, "we ask for %s", channel == &link.control ? "control" : "data");
				Signal(link, 0x02, link.signal, p);
			}
			else if (!channel->ours)
			{
				std::vector<uint8_t> p;
				Put16(p, channel->remote);
				Put16(p, 0); // no option: 672 bytes at most, which is more than any report
				Signal(link, 0x04, link.signal, p);
			}
			link.signal = link.signal == 0xFF ? 1 : link.signal + 1;
			break; // the second one after the first
		}
	}

	void RemoteHost::MaybeUp(Link& link, int64_t now)
	{
		if (link.step != Step::Opening)
			return;
		if (!link.interrupt.Open() || !link.control.Open())
		{
			link.acted = 0; // the next thing at once
			return;
		}
		link.step = Step::Up;
		link.since = now;
		Note(link, "ready");
		SaySteps(link);
		Say("bluetooth: Remote %d is ready (%s, %s)", link.place + 1, Text(link.address).c_str(),
			link.incoming ? "paired before" : link.pin == Pin::Host ? "paired with SYNC" : "for this time, with 1 and 2");
		if (!link.incoming)
		{
			std::erase_if(m_seen, [&](const Seen& seen) { return seen.address == link.address; });
			if (m_searching)
				Search(false, now);
			m_progress = Progress::Connected;
			m_progressPlace = link.place;
		}
		if (link.key)
			Keep(link);
		else if (!link.incoming && link.pin == Pin::Host)
			Say("bluetooth: Remote %d's key went to the system: it is connected, and has to be paired again the next time", link.place + 1);
		if (m_hooks.came)
			m_hooks.came(link.place);
	}

	// Its key, when it is bonded: only the PIN of the SYNC button makes a Remote call back.
	void RemoteHost::Keep(Link& link)
	{
		if (link.pin != Pin::Host || !link.key)
			return;
		Bond bond{link.address, m_host, *link.key, link.place};
		link.key.reset();
		std::vector<Bond> bonds = m_bonds;
		std::erase_if(bonds, [&](const Bond& old) { return old.host == m_host && (old.remote == bond.remote || old.place == bond.place); });
		bonds.push_back(bond);
		if (bonds == m_bonds)
			return;
		m_bonds = std::move(bonds);
		if (m_hooks.bonds)
			m_hooks.bonds(m_bonds);
	}

	void RemoteHost::Signals(Link& link, const uint8_t* data, size_t length, int64_t now)
	{
		const auto channelOf = [&](uint16_t local) -> Channel* {
			for (Channel* channel : {&link.control, &link.interrupt})
				if (local && channel->local == local)
					return channel;
			return nullptr;
		};
		while (length >= 4)
		{
			const uint8_t code = data[0], id = data[1];
			const size_t n = Get16(data + 2);
			const uint8_t* d = data + 4;
			if (n > length - 4)
			{
				++m_counts.broken;
				return;
			}
			data += 4 + n;
			length -= 4 + n;
			switch (code)
			{
			case 0x02: // Connection Request: PSM, its channel
			{
				if (n < 4)
					break;
				const uint16_t psm = Get16(d), theirs = Get16(d + 2);
				Note(link, "it opens %02x (%x)", psm, theirs);
				Channel* channel = psm == kControlPsm ? &link.control : psm == kInterruptPsm ? &link.interrupt : nullptr;
				std::vector<uint8_t> p;
				if (channel && theirs >= 0x40 && link.step != Step::Calling)
				{
					if (!channel->local || channel->remote != theirs)
					{
						const uint16_t local = channel->local && !channel->remote ? channel->local : m_nextChannel++;
						if (channel == &link.interrupt && channel->local != local)
							link.older = channel->local;
						*channel = {};
						channel->local = local;
						channel->remote = theirs;
					}
					Put16(p, channel->local);
					Put16(p, theirs);
					Put16(p, 0);
					Put16(p, 0);
				}
				else
				{
					Put16(p, 0);
					Put16(p, theirs);
					Put16(p, 2); // nothing here by that number
					Put16(p, 0);
				}
				Signal(link, 0x03, id, p);
				if (channel && !channel->ours)
				{
					std::vector<uint8_t> c;
					Put16(c, channel->remote);
					Put16(c, 0);
					Signal(link, 0x04, link.signal, c);
					link.signal = link.signal == 0xFF ? 1 : link.signal + 1;
					link.acted = now;
				}
				break;
			}
			case 0x03: // Connection Response: its channel, ours, result, status
			{
				if (n < 8)
					break;
				Channel* channel = channelOf(Get16(d + 2));
				Note(link, "its answer for %x: %x, %u", Get16(d + 2), Get16(d), Get16(d + 4));
				if (!channel || channel->remote)
					break;
				const uint16_t result = Get16(d + 4);
				if (result == 1) // it is thinking about it
					link.acted = now;
				else if (result == 0 && Get16(d) >= 0x40)
				{
					channel->remote = Get16(d);
					link.acted = 0;
				}
				else
					channel->local = 0; // refused: asked again, with another number
				break;
			}
			case 0x04: // Configuration Request: our channel, flags, options
			{
				if (n < 4)
					break;
				Channel* channel = channelOf(Get16(d));
				Note(link, "its set-up of %x", Get16(d));
				std::vector<uint8_t> p;
				if (!channel || !channel->remote)
				{
					Put16(p, 2); // no such channel
					Put16(p, Get16(d));
					Put16(p, 0);
					Signal(link, 0x01, id, p);
					break;
				}
				const uint16_t more = Get16(d + 2) & 1;
				Put16(p, channel->remote);
				Put16(p, more);
				Put16(p, 0); // whatever it wants: these are the sizes and times of short reports
				Signal(link, 0x05, id, p);
				if (!more)
					channel->theirs = true;
				MaybeUp(link, now);
				break;
			}
			case 0x05: // Configuration Response: our channel, flags, result
			{
				if (n < 6)
					break;
				Channel* channel = channelOf(Get16(d));
				Note(link, "our set-up of %x: %u", Get16(d), Get16(d + 4));
				if (!channel)
					break;
				if (Get16(d + 4) == 0)
					channel->ours = true;
				MaybeUp(link, now);
				break;
			}
			case 0x06: // Disconnection Request: our channel, its
			{
				if (n < 4)
					break;
				Channel* channel = channelOf(Get16(d));
				Note(link, "it closes %x", Get16(d));
				if (!channel || channel->remote != Get16(d + 2))
					break;
				Signal(link, 0x07, id, {d[0], d[1], d[2], d[3]});
				*channel = {};
				if (link.step == Step::Up)
				{
					Hang(link, now, "it closed its channel");
					return;
				}
				break;
			}
			case 0x08: // Echo Request
				Signal(link, 0x09, id, {});
				break;
			case 0x0A: // Information Request: not supported, whatever it is
				if (n >= 2)
					Signal(link, 0x0B, id, {d[0], d[1], 1, 0});
				break;
			case 0x01: // Command Reject
				Note(link, "it does not know that (%u)", n >= 2 ? Get16(d) : 0u);
				break;
			case 0x07:
			case 0x09:
			case 0x0B:
				break;
			default:
				Signal(link, 0x01, id, {0, 0});
				break;
			}
			if (link.step == Step::Ending)
				return;
		}
	}

	void RemoteHost::Frame(Link& link, uint16_t channel, const uint8_t* data, size_t length, int64_t now)
	{
		if (channel == 0x0001)
		{
			Signals(link, data, length, now);
			return;
		}
		if ((channel == link.interrupt.local && link.interrupt.remote) || (link.older && channel == link.older))
		{
			if (link.step == Step::Up && !link.answered)
			{
				link.answered = now;
				Say("bluetooth: Remote %d: its first report came %d ms after it was ready", link.place + 1, static_cast<int>(now - link.since));
			}
			++link.reports;
			// a HID "input" and the report's id; the longest report has 21 bytes more
			if (link.step == Step::Up && length >= 2 && length <= 1 + 22 && data[0] == 0xA1 && m_hooks.report)
				m_hooks.report(link.place, data + 1, length - 1);
			return;
		}
		if (channel == link.control.local && link.control.remote)
			return; // the answers to nothing we ask there
		++m_counts.foreignData;
		if (m_kind == Kind::Shared && channel >= 0x0040)
			Remove(link, "its number is another device's");
	}

	void RemoteHost::Data(const uint8_t* data, size_t length, int64_t now)
	{
		m_now = now;
		if (length < 4 || length != 4u + Get16(data + 2))
		{
			++m_counts.broken;
			return;
		}
		Link* link = ByHandle(Get16(data) & 0x0FFF);
		if (!link || link->step == Step::Ending)
		{
			// The news of a link and its data come on two endpoints: the data can be first
			if (!link && m_kind == Kind::Own && m_early.size() < 16 && std::any_of(m_links.begin(), m_links.end(), [](const Link& l) { return l.step == Step::Answering || l.step == Step::Calling; }))
				m_early.emplace_back(data, data + length);
			else
				m_counts.foreignData += !link;
			return;
		}
		const int piece = data[1] >> 4 & 3;
		data += 4;
		length -= 4;
		if (piece != 1) // the first
		{
			if (!link->part.empty())
				++m_counts.lost;
			link->part.assign(data, data + length);
		}
		else
		{
			if (link->part.empty())
			{
				++m_counts.lost;
				return;
			}
			link->part.insert(link->part.end(), data, data + length);
		}
		if (link->part.size() < 4)
			return;
		const size_t whole = 4u + Get16(link->part.data());
		if (whole > 4 + 1024 || link->part.size() > whole)
		{
			++m_counts.broken;
			link->part.clear();
			return;
		}
		if (link->part.size() < whole)
			return;
		const std::vector<uint8_t> frame = std::move(link->part);
		link->part.clear();
		link->heard = now;
		Frame(*link, Get16(frame.data() + 2), frame.data() + 4, frame.size() - 4, now);
	}

	bool RemoteHost::Send(int place, const uint8_t* report, size_t length)
	{
		for (Link& link : m_links)
		{
			if (link.step != Step::Up || link.place != place || !length || length > 22)
				continue;
			uint8_t bytes[23] = {0xA2}; // a HID "output"
			std::memcpy(bytes + 1, report, length);
			if (!link.asked)
				link.asked = m_now;
			Queue(link, link.interrupt.remote, bytes, length + 1);
			return true;
		}
		return false;
	}

	// ------------------------------------------------------------------ the end of a link

	void RemoteHost::Hang(Link& link, int64_t now, const char* why)
	{
		if (link.step == Step::Up && m_hooks.left)
			m_hooks.left(link.place, why);
		if (link.handle == 0xFFFF || !Sure(link, now))
		{
			link.step = Step::Ending;
			link.handle = 0xFFFF;
			return;
		}
		link.step = Step::Ending;
		link.since = now;
		link.out.clear();
		std::vector<uint8_t> p;
		Put16(p, link.handle);
		p.push_back(0x13); // the user's wish
		Do(kDisconnect, std::move(p));
	}

	// Over, without a word to it. The link itself goes with the next Tick: callers may still hold it.
	void RemoteHost::Remove(Link& link, const char* why)
	{
		if (link.step == Step::Up)
		{
			Say("bluetooth: Remote %d is gone (%s)", link.place + 1, why);
			if (m_hooks.left)
				m_hooks.left(link.place, why);
		}
		link.step = Step::Ending;
		link.handle = 0xFFFF;
		link.address = {};
		link.place = -1;
		link.out.clear();
	}

	void RemoteHost::Forget(int place)
	{
		std::optional<Address> address;
		for (Link& link : m_links)
			if (link.place == place && link.step != Step::Ending)
			{
				address = link.address;
				Hang(link, m_now, "forgotten");
			}
		const size_t before = m_bonds.size();
		std::erase_if(m_bonds, [&](const Bond& bond) { return bond.host == m_host && (address ? bond.remote == *address : bond.place == place); });
		if (m_bonds.size() != before && m_hooks.bonds)
			m_hooks.bonds(m_bonds);
	}

	void RemoteHost::Close(int64_t now)
	{
		m_now = now;
		if (m_closing || m_state == State::Closed)
			return;
		Search(false, now);
		m_closing = now;
		// what has not been sent yet is not needed any more, except the end of a search
		std::erase_if(m_commands, [](const Command& command) { return command.code != kInquiryCancel && command.code != kDisconnect; });
		for (Link& link : m_links)
		{
			if (link.step == Step::Calling)
				Do(kCreateCancel, With(link.address));
			else if (link.step != Step::Ending)
				Hang(link, now, "Cemu ends");
		}
		if (m_kind == Kind::Own && m_state == State::Ready)
			Do(kScanEnable, {0});
	}

	// ------------------------------------------------------------------ time

	void RemoteHost::LinkStep(Link& link, int64_t now)
	{
		const int64_t in = now - link.since;
		if (link.flying && now - link.flew > (m_kind == Kind::Own ? 1000 : 250)) // the news of their arrival was lost, or they were
		{
			link.flying = 0;
			++link.stuck;
			++m_counts.lost;
		}
		switch (link.step)
		{
		case Step::Calling: // the controller gives up after 5.12 s by itself
			if (in > 8000)
			{
				++m_counts.lost;
				Do(kCreateCancel, With(link.address));
				CallFailed(link, 0xFF, now);
			}
			break;
		case Step::Answering:
			if (in > 6000)
				Remove(link, "its call was over");
			break;
		case Step::Proving:
			// A question can have gone to the system: it is answered without having been heard. If it was not asked, the
			// controller refuses the answer, and that is all.
			if (m_kind == Kind::Shared && link.key && now - link.acted > 700)
			{
				++m_counts.lost;
				Proved(link, 0, now); // it has a key: it was accepted
				break;
			}
			if (m_kind == Kind::Shared && now - link.acted > 1000 && link.nudges < 4)
			{
				++link.nudges;
				++m_counts.lost;
				if (!link.keySent)
					ReplyKey(link);
				else
					ReplyPin(link);
				link.acted = now;
			}
			// on the shared controller while the handle is surely still its: a link left behind keeps the Remote from coming back
			if (in > 9000 || (m_kind == Kind::Shared && now - link.heard > 2500))
			{
				Note(link, "we hang up: its key was not checked");
				Hang(link, now, "it did not answer");
			}
			break;
		case Step::Opening:
			if (in > 8000 || (m_kind == Kind::Shared && now - link.heard > 2500))
			{
				if (Seen* seen = SeenOf(link.address))
					seen->next = now + 4000;
				Note(link, "we hang up: its channels are not open (control %d%d%d, data %d%d%d)", link.control.remote != 0, link.control.ours, link.control.theirs, link.interrupt.remote != 0, link.interrupt.ours, link.interrupt.theirs);
				Hang(link, now, "its channels did not open");
			}
			else
				OpenChannels(link, now);
			break;
		case Step::Up:
			if (m_kind == Kind::Own && link.counts < 4 && now - std::max(link.since, link.counted) > (link.counts ? 10000 : 2000))
			{
				link.counted = now;
				++link.counts;
				SayCounts(link);
			}
			// a Remote sends a hundred reports a second, once it is told to
			if (m_kind == Kind::Shared && now - link.heard > 6000)
				Remove(link, "nothing more was heard of it");
			// Asked for its status each second and never an answer: better off, and back with the next button, than dead.
			else if (m_kind == Kind::Own && link.asked && !link.answered && now - link.asked > 4000)
			{
				Say("bluetooth: Remote %d is connected and says nothing: it is let go", link.place + 1);
				Hang(link, now, "it said nothing");
			}
			break;
		case Step::Ending:
			if (link.handle != 0xFFFF && in > 2000)
				link.handle = 0xFFFF;
			break;
		}
	}

	void RemoteHost::Tick(int64_t now)
	{
		m_now = now;
		if (m_running && now - m_ranAt > (m_running == kRealtekLoad ? 10000 : m_running == kReset ? 1500 : m_running == kRealtekDrop ? 200 : 1000))
		{
			const uint16_t code = m_running;
			m_running = 0;
			m_counts.lost += code != kRealtekDrop;
			if (code != kRealtekDrop && ++m_silent >= 6 && m_state == State::Starting)
			{
				m_commands.clear();
				m_state = State::Silent;
				Say("bluetooth: the controller does not answer (%04x)", code);
			}
			else
				Done(code, 0xFF, nullptr, 0, now);
		}
		for (Link& link : m_links)
			LinkStep(link, now);
		std::erase_if(m_links, [](const Link& link) { return link.step == Step::Ending && link.handle == 0xFFFF; });
		if (!m_early.empty() && std::none_of(m_links.begin(), m_links.end(), [](const Link& link) { return link.step == Step::Answering || link.step == Step::Calling; }))
			m_early.clear();
		SearchStep(now);
		if (m_askAt && now >= m_askAt && !m_closing)
		{
			m_askAt = 0;
			m_startStep = 0;
			Ask();
		}
		// As Linux does it, "to avoid firmware crash" in its words: a Realtek chip is left reset, not in the middle of things.
		if (m_closing && m_kind == Kind::Own && m_state == State::Ready && !m_closeReset && ((m_links.empty() && m_commands.empty() && !m_running) || now - m_closing > 350))
		{
			m_closeReset = true;
			m_commands.clear();
			Do(kReset);
		}
		if (m_closing && ((m_links.empty() && m_commands.empty() && !m_running) || now - m_closing > 500))
			m_state = State::Closed;
	}
}
