// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a made-up Bluetooth controller with made-up Wii Remotes, for wii_remotes_test.cpp and cemu-guest-host's
// --input-test. The controller speaks HCI (Core Specification, Vol 4 Part E), the Remotes L2CAP and the reports of WiiBrew's
// "Wiimote". It can be the console's chip as well: then the system has a DualSense on it, and takes some of the packets.
#pragma once

#include "usb/UsbBus.h"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace ps5::test
{
	using Bytes = std::vector<uint8_t>;
	using Address = std::array<uint8_t, 6>;

	inline unsigned Le(const Bytes& b, size_t at) { return at + 1 < b.size() ? b[at] | b[at + 1] << 8 : 0; }

	struct FakeRemote
	{
		Address address{};
		uint32_t cls = 0x002504;
		std::string name = "Nintendo RVL-CNT-01";
		enum class Mode : uint8_t { Off, Sync, Guest } mode = Mode::Off;
		bool plus = false;				 // RVL-CNT-01-TR: off at once when its data channel is opened before it knows who asks
		bool stubborn = false;			 // refuses every PIN
		bool openPins = false;			 // an old one that wants none
		// One that called opens its channels itself. When the host asks for the second one meanwhile: the two are taken for one,
		// it has two and talks on the host's, or the host is refused.
		enum class Crossed : uint8_t { Merged, Two, Refused } crossed = Crossed::Merged;
		unsigned crossings = 0;
		int64_t askAt = 0; // its second request, on its way
		int opensAfter = 300; // ms from the host's yes to its call until it opens the first
		uint16_t second[2] = {}; // the host's channel and its own: the other one of two
		bool secondReady = false;
		std::map<Address, Bytes> keys;	 // the hosts it is bonded with
		// a Wii Remote's own
		uint16_t buttons = 0;
		uint8_t accel[3] = {0x80, 0x80, 0x9A}; // zero, and one g on Z: lying flat
		bool nunchuck = false, classic = false, hasMotionPlus = false;
		uint8_t nunchuckData[6] = {0x80, 0x80, 0x80, 0x80, 0xB3, 0x03};
		uint8_t classicData[6] = {0x20, 0x20, 0x10, 0x00, 0xFF, 0xFF};
		uint16_t gyro[3] = {8063, 8063, 8063}; // yaw, roll, pitch
		std::vector<std::pair<int, int>> dots;
		uint8_t battery = 0xC0, leds = 0, reportMode = 0x30;
		bool continuous = false, rumble = false, motionPlusOn = false, through = false;
		unsigned reports = 0, motors = 0, setUps = 0;
		std::map<uint32_t, uint8_t> written;
		// What it does with a command: this long until it confirms it. One that comes meanwhile is lost, and its camera, in the
		// middle of being set up, then takes no picture.
		int takes = 0;
		int64_t busy = 0;
		unsigned hurried = 0;
		// A real one, asked for this register of its MotionPlus, took no command any more: no answer, no motor, while its reports
		// went on, until it was connected again. (0: none)
		uint32_t deafAt = 0;
		bool deaf = false;
		bool asked = false;		// what it is now, since its MotionPlus was turned on
		unsigned meanwhile = 0; // registers written between the two
		int camera = 0; // how many of its seven steps are done, in the Wii's order; with `takes` it sees nothing before the last

		// its link
		uint16_t handle = 0;
		bool known = false; // authenticated
		bool interleave = false;
		uint16_t theirs[2] = {}, ours[2] = {}; // control and interrupt: the host's channel, its own
		bool configured[2] = {};
		int64_t nextReport = 0, openAt = 0;
		std::deque<Bytes> replies;
	};

	class FakeController
	{
	public:
		Address address{0x66, 0x55, 0x44, 0x33, 0x22, 0x11};
		uint16_t maker = 0x000A;
		// what its version says; a Realtek chip's ROM (0x8761) becomes `loaded` when it has got a firmware
		uint8_t hci = 6;
		uint16_t revision = 0, subversion = 0x1234;
		uint8_t cut = 0;
		std::pair<uint16_t, uint16_t> loaded{0xDFC6, 0xD922}; // revision, subversion
		Bytes firmware;	   // what was loaded
		int refusePiece = -1, pieces = 0;
		bool deafToPieces = false;
		bool worn = false;	  // its firmware is from an earlier run: once a Remote sends its reports nothing goes out to it any more
		bool keepsIt = false; // it does not go back to its ROM
		std::vector<std::unique_ptr<FakeRemote>> remotes;
		bool mute = false;
		// the console's chip
		bool shared = false;
		int takenPercent = 0;
		static constexpr uint16_t kDualSense = 0x032;
		Address dualSense{1, 2, 3, 4, 5, 6};
		std::vector<std::string> violations;
		unsigned taken = 0;
		// what was asked of it
		std::map<uint16_t, unsigned> commands;
		bool inquiry = false;
		uint8_t scan = 0;
		unsigned scanEvery = 1280;
		int keyTakes = 20; // ms until it asks for a Remote's key
		int newsLate = 0;  // ms the news of a link comes after its first data: they come on two endpoints
		std::deque<Bytes> events, data;
		std::mt19937 random{1};

		FakeRemote& Add(uint8_t n)
		{
			remotes.push_back(std::make_unique<FakeRemote>());
			remotes.back()->address = {n, 0x20, 0x30, 0x40, 0x50, 0x60};
			return *remotes.back();
		}

		void Command(const Bytes& c, int64_t now)
		{
			if (mute || c.size() < 3 || c.size() != 3u + c[2])
			{
				if (!mute)
					violations.push_back("a broken command");
				return;
			}
			const uint16_t code = static_cast<uint16_t>(Le(c, 0));
			const Bytes p(c.begin() + 3, c.end());
			++commands[code];
			if (shared)
				Guard(code, p);
			const auto status = [&](uint8_t s) { Event(0x0F, {s, 1, c[0], c[1]}); };
			const auto complete = [&](Bytes more) {
				Bytes e{1, c[0], c[1]};
				e.insert(e.end(), more.begin(), more.end());
				Event(0x0E, e);
			};
			const auto withAddress = [&](uint8_t s) {
				Bytes r{s};
				r.insert(r.end(), p.begin(), p.begin() + 6);
				complete(r);
			};
			switch (code)
			{
			case 0x0C03:
				for (auto& r : remotes)
					r->handle = 0;
				complete({0});
				break;
			case 0x1001:
				complete({0, hci, static_cast<uint8_t>(revision), static_cast<uint8_t>(revision >> 8), 6, static_cast<uint8_t>(maker), static_cast<uint8_t>(maker >> 8),
						  static_cast<uint8_t>(subversion), static_cast<uint8_t>(subversion >> 8)});
				break;
			case 0xFC6D:
				if (maker != 0x005D)
					violations.push_back("a Realtek command to another chip");
				complete({0, cut});
				break;
			case 0xFC66: // no answer
				if (maker != 0x005D)
					violations.push_back("a Realtek command to another chip");
				if (!keepsIt)
					revision = 0x000B, subversion = 0x8761, worn = false, pieces = 0, firmware.clear();
				break;
			case 0x0807:
				status(0);
				if (p.size() != 20 || p[3] != 2)
					violations.push_back("a broken wish for quality");
				Event(0x0D, Bytes{0, p[0], p[1], 0, p[3], 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
				break;
			case 0xFC20:
			{
				if (maker != 0x005D || subversion != 0x8761 || p.empty())
				{
					violations.push_back("a firmware for a chip that wants none");
					break;
				}
				if (deafToPieces)
					break;
				const int wanted = pieces < 0x80 ? pieces : (pieces - 1) % 0x7F + 1;
				const bool last = p[0] & 0x80;
				if ((p[0] & 0x7F) != wanted || (!last && p.size() != 253))
					violations.push_back("a piece of the firmware out of order");
				if (pieces++ == refusePiece)
				{
					complete({0x12, p[0]});
					break;
				}
				firmware.insert(firmware.end(), p.begin() + 1, p.end());
				complete({0, p[0]});
				if (last)
					revision = loaded.first, subversion = loaded.second;
				break;
			}
			case 0x1009:
			{
				Bytes r{0};
				r.insert(r.end(), address.begin(), address.end());
				complete(r);
				break;
			}
			case 0x1005: complete({0, 0x36, 0x01, 0x40, 8, 0, 8, 0}); break;
			case 0x0C1A: scan = p[0]; complete({0}); break;
			case 0x0C19: complete({0, scan}); break;
			case 0x0C1B: complete({0, 0, 8, 0x12, 0}); break;
			case 0x0C1C: scanEvery = Le(p, 0) * 5 / 8; complete({0}); break; // in ms
			case 0x0C47: complete({0}); break;
			case 0x0C37: complete({0, p[0], p[1]}); break;
			case 0x0401:
				status(0);
				inquiry = true;
				m_inquiryEnd = now + p[3] * 1280;
				m_answerAt = now + 100;
				break;
			case 0x0402:
				complete({static_cast<uint8_t>(inquiry ? 0 : 0x0C)});
				inquiry = false;
				break;
			case 0x0419:
			{
				status(0);
				Bytes e{0};
				e.insert(e.end(), p.begin(), p.begin() + 6);
				FakeRemote* r = By(p);
				if (!r || r->mode == FakeRemote::Mode::Off)
					e[0] = 0x04;
				Bytes name(248);
				if (r)
					std::memcpy(name.data(), r->name.data(), r->name.size());
				e.insert(e.end(), name.begin(), name.end());
				Later(now + 60, 0x07, e);
				break;
			}
			case 0x0405:
			{
				status(0);
				FakeRemote* r = By(p);
				if (r && r->mode != FakeRemote::Mode::Off && !r->handle)
					Link(*r, now + 80);
				else
				{
					Bytes e{static_cast<uint8_t>(r && r->handle ? 0x0B : 0x04), 0, 0};
					e.insert(e.end(), p.begin(), p.begin() + 6);
					e.insert(e.end(), {1, 0});
					Later(now + 200, 0x03, e);
				}
				break;
			}
			case 0x0408: withAddress(0x02); break;
			case 0x0406:
				status(0);
				if (FakeRemote* r = ByHandle(Le(p, 0)))
					Drop(*r, 0x16);
				break;
			case 0x0409:
				status(0);
				if (FakeRemote* r = By(p); r && m_calling == r)
				{
					m_calling = nullptr;
					Link(*r, now + 50 + newsLate);
					r->openAt = now + r->opensAfter;
				}
				break;
			case 0x040A:
				status(0);
				++rejected;
				m_calling = nullptr;
				break;
			case 0x0411:
				status(0);
				if (FakeRemote* r = ByHandle(Le(p, 0)))
				{
					m_proving = r;
					Later(now + keyTakes, 0x17, Bytes(r->address.begin(), r->address.end()));
				}
				break;
			case 0x040B:
			{
				FakeRemote* r = By(p);
				if (!r || r != m_proving)
				{
					withAddress(0x0C);
					break;
				}
				withAddress(0);
				const auto key = r->keys.find(address);
				Prove(*r, key != r->keys.end() && key->second == Bytes(p.begin() + 6, p.end()) ? 0 : 0x06, now);
				break;
			}
			case 0x040C:
				if (FakeRemote* r = By(p); r && r == m_proving)
				{
					withAddress(0);
					Later(now + 20, 0x16, Bytes(r->address.begin(), r->address.end()));
				}
				else
					withAddress(0x0C);
				break;
			case 0x040D:
			{
				FakeRemote* r = By(p);
				if (!r || r != m_proving)
				{
					withAddress(0x0C);
					break;
				}
				withAddress(0);
				const Address& wanted = r->mode == FakeRemote::Mode::Sync || r->mode == FakeRemote::Mode::Off ? address : r->address;
				const bool right = !r->stubborn && !r->openPins && p[6] == 6 && std::equal(wanted.begin(), wanted.end(), p.begin() + 7);
				if (right)
				{
					Bytes key(16);
					for (auto& b : key)
						b = static_cast<uint8_t>(random());
					Bytes e(r->address.begin(), r->address.end());
					e.insert(e.end(), key.begin(), key.end());
					e.push_back(0);
					Event(0x18, e);
					if (r->mode == FakeRemote::Mode::Sync)
						r->keys[address] = key;
				}
				Prove(*r, right ? 0 : 0x05, now);
				break;
			}
			case 0x040E: withAddress(0); break;
			default: complete({0x01}); break;
			}
		}

		void Data(const Bytes& packet, int64_t now)
		{
			if (packet.size() < 8 || packet.size() != 4u + Le(packet, 2) || Le(packet, 2) != 4u + Le(packet, 4))
			{
				violations.push_back("a broken data packet");
				return;
			}
			const uint16_t handle = Le(packet, 0) & 0x0FFF;
			if (shared && handle == kDualSense)
				violations.push_back("data on the DualSense's link");
			Later(now + 2, 0x13, {1, packet[0], static_cast<uint8_t>(packet[1] & 0x0F), 1, 0});
			FakeRemote* r = ByHandle(handle);
			if (!r)
				return;
			const uint16_t channel = static_cast<uint16_t>(Le(packet, 6));
			const Bytes body(packet.begin() + 8, packet.end());
			if (channel == 1)
				Signal(*r, body, now);
			else if (channel == r->ours[1] && r->configured[1] && !(worn && r->continuous))
				Output(*r, body, now);
		}

		void Tick(int64_t now)
		{
			for (auto it = m_later.begin(); it != m_later.end() && it->first <= now;)
			{
				Event(it->second.first, it->second.second);
				it = m_later.erase(it);
			}
			if (inquiry && now >= m_answerAt)
			{
				m_answerAt = now + 1280;
				for (auto& r : remotes)
					if (r->mode != FakeRemote::Mode::Off && !r->handle)
					{
						Bytes e{1};
						e.insert(e.end(), r->address.begin(), r->address.end());
						e.insert(e.end(), {1, 0, 0, static_cast<uint8_t>(r->cls), static_cast<uint8_t>(r->cls >> 8), static_cast<uint8_t>(r->cls >> 16), 0x34, 0x12});
						Event(0x02, e);
					}
			}
			if (inquiry && now >= m_inquiryEnd)
			{
				inquiry = false;
				Event(0x01, {0});
			}
			for (auto& r : remotes)
			{
				if (r->handle && r->openAt && now >= r->openAt) // one that called opens the channels itself
				{
					r->openAt = 0;
					Ask(*r, 0);
				}
				if (r->handle && r->askAt && now >= r->askAt)
				{
					r->askAt = 0;
					Ask(*r, 1);
				}
				if (r->handle && r->configured[0] && r->secondReady && now >= r->nextReport && r->continuous)
				{
					r->nextReport = now + 10;
					Send(*r, r->second[0], Report(*r));
					++r->reports;
					continue;
				}
				if (!r->handle || !r->configured[0] || !r->configured[1])
					continue;
				while (!r->replies.empty() && now >= r->busy)
				{
					Send(*r, r->theirs[1], r->replies.front());
					r->replies.pop_front();
				}
				if (now >= r->nextReport && r->continuous)
				{
					r->nextReport = now + 10;
					Send(*r, r->theirs[1], Report(*r));
					++r->reports;
				}
			}
		}

		// what a player does
		void PressAny(FakeRemote& r, int64_t)
		{
			if (r.handle || !r.keys.count(address))
				return;
			m_calling = &r;
			Call(r.address, r.cls);
		}
		void Call(const Address& from, uint32_t cls)
		{
			Bytes e(from.begin(), from.end());
			e.insert(e.end(), {static_cast<uint8_t>(cls), static_cast<uint8_t>(cls >> 8), static_cast<uint8_t>(cls >> 16), 1});
			Event(0x04, e);
		}
		// Something plugged in or out: the Remote says so, and sends no more reports until it is set up again.
		void Plugged(FakeRemote& r)
		{
			r.motionPlusOn = false;
			r.deaf = false;
			r.continuous = false;
			Status(r);
		}
		void SwitchOff(FakeRemote& r) { Drop(r, 0x13); }
		// The same Remote on a DolphinBar: its reports as they are.
		void BarOutput(FakeRemote& r, Bytes report, int64_t now)
		{
			report.insert(report.begin(), 0xA2);
			Output(r, report, now);
		}
		bool BarInput(FakeRemote& r, int64_t now, Bytes& report)
		{
			if (!r.replies.empty())
			{
				report = r.replies.front();
				r.replies.pop_front();
			}
			else if (r.continuous && now >= r.nextReport)
			{
				r.nextReport = now + 10;
				report = Report(r);
				++r.reports;
			}
			else
				return false;
			report.erase(report.begin());
			return true;
		}
		void Event(uint8_t code, Bytes parameters)
		{
			parameters.insert(parameters.begin(), {code, static_cast<uint8_t>(parameters.size())});
			events.push_back(std::move(parameters));
		}
		void Send(FakeRemote& r, uint16_t channel, const Bytes& body)
		{
			Bytes p{static_cast<uint8_t>(r.handle), static_cast<uint8_t>(r.handle >> 8 | 0x20)};
			for (const size_t v : {body.size() + 4, body.size(), static_cast<size_t>(channel)})
				p.push_back(static_cast<uint8_t>(v)), p.push_back(static_cast<uint8_t>(v >> 8));
			p.insert(p.end(), body.begin(), body.end());
			data.push_back(std::move(p));
		}
		unsigned rejected = 0;

	private:
		void Guard(uint16_t code, const Bytes& p)
		{
			static const std::set<uint16_t> allowed{0x0401, 0x0402, 0x0405, 0x0406, 0x0408, 0x0409, 0x040B, 0x040C, 0x040D, 0x040E, 0x0411, 0x0419, 0x0C37, 0x1005, 0x1009};
			if (!allowed.count(code))
				violations.push_back("command " + std::to_string(code) + " on the console's chip");
			if ((code == 0x0406 || code == 0x0411 || code == 0x0C37) && (Le(p, 0) & 0x0FFF) == kDualSense)
				violations.push_back("a command on the DualSense's link");
			if ((code == 0x0405 || (code >= 0x0408 && code <= 0x040E) || code == 0x0419) && !By(p))
				violations.push_back("a command to a device that is not a Wii Remote");
		}
		FakeRemote* By(const Bytes& p)
		{
			for (auto& r : remotes)
				if (p.size() >= 6 && std::equal(r->address.begin(), r->address.end(), p.begin()))
					return r.get();
			return nullptr;
		}
		FakeRemote* ByHandle(unsigned handle)
		{
			for (auto& r : remotes)
				if (r->handle && r->handle == (handle & 0x0FFF))
					return r.get();
			return nullptr;
		}
		void Later(int64_t when, uint8_t code, Bytes parameters) { m_later.emplace(when, std::make_pair(code, std::move(parameters))); }
		void Link(FakeRemote& r, int64_t when)
		{
			r.handle = m_nextHandle++;
			r.known = false;
			r.continuous = false;
			r.motionPlusOn = false;
			r.deaf = false;
			r.replies.clear();
			for (int i = 0; i < 2; ++i)
				r.theirs[i] = r.ours[i] = 0, r.configured[i] = false;
			Bytes e{0, static_cast<uint8_t>(r.handle), static_cast<uint8_t>(r.handle >> 8)};
			e.insert(e.end(), r.address.begin(), r.address.end());
			e.insert(e.end(), {1, 0});
			Later(when, 0x03, e);
		}
		void Drop(FakeRemote& r, uint8_t reason)
		{
			if (!r.handle)
				return;
			Event(0x05, {0, static_cast<uint8_t>(r.handle), static_cast<uint8_t>(r.handle >> 8), reason});
			r.handle = 0;
			r.openAt = 0;
			if (m_proving == &r)
				m_proving = nullptr;
		}
		void Prove(FakeRemote& r, uint8_t status, int64_t)
		{
			m_proving = nullptr;
			r.known = status == 0;
			Event(0x06, {status, static_cast<uint8_t>(r.handle), static_cast<uint8_t>(r.handle >> 8)});
		}
		void Signals(FakeRemote& r, uint8_t code, uint8_t id, const Bytes& body)
		{
			Bytes f{code, id, static_cast<uint8_t>(body.size()), static_cast<uint8_t>(body.size() >> 8)};
			f.insert(f.end(), body.begin(), body.end());
			Send(r, 1, f);
		}
		static void Put(Bytes& b, unsigned v)
		{
			b.push_back(static_cast<uint8_t>(v));
			b.push_back(static_cast<uint8_t>(v >> 8));
		}
		void Ask(FakeRemote& r, int which) // it opens a channel itself
		{
			r.ours[which] = static_cast<uint16_t>(0x0070 + which);
			Bytes b;
			Put(b, which ? 0x13 : 0x11);
			Put(b, r.ours[which]);
			Signals(r, 0x02, static_cast<uint8_t>(0x30 + which), b);
		}
		void AskConfig(FakeRemote& r, int which)
		{
			Bytes b;
			Put(b, r.theirs[which]);
			Put(b, 0);
			b.insert(b.end(), {1, 2, 0xB9, 0, 2, 2, 0xFF, 0xFF}); // its longest packet, and how long it tries
			Signals(r, 0x04, static_cast<uint8_t>(0x40 + which), b);
		}
		void Signal(FakeRemote& r, const Bytes& s, int64_t now)
		{
			if (s.size() < 4 || s.size() != 4u + Le(s, 2))
			{
				violations.push_back("a broken signal");
				return;
			}
			const Bytes d(s.begin() + 4, s.end());
			switch (s[0])
			{
			case 0x02:
			{
				const int which = Le(d, 0) == 0x13;
				if (which && r.plus && !r.known)
				{
					Drop(r, 0x13);
					return;
				}
				Bytes b;
				if (which && (r.askAt || r.ours[1]) && r.crossed != FakeRemote::Crossed::Merged)
				{
					++r.crossings;
					const bool two = r.crossed == FakeRemote::Crossed::Two;
					Put(b, two ? 0x0061 : 0);
					Put(b, Le(d, 2));
					Put(b, two ? 0 : 4);
					Put(b, 0);
					Signals(r, 0x03, s[1], b);
					if (two)
					{
						r.second[0] = static_cast<uint16_t>(Le(d, 2));
						r.second[1] = 0x0061;
						r.secondReady = true;
					}
					break;
				}
				r.theirs[which] = static_cast<uint16_t>(Le(d, 2));
				r.ours[which] = static_cast<uint16_t>(0x0060 + which);
				Put(b, r.ours[which]);
				Put(b, r.theirs[which]);
				Put(b, 0);
				Put(b, 0);
				Signals(r, 0x03, s[1], b);
				AskConfig(r, which);
				break;
			}
			case 0x03:
				for (int which = 0; which < 2; ++which)
					if (Le(d, 2) == r.ours[which] && Le(d, 4) == 0)
					{
						r.theirs[which] = static_cast<uint16_t>(Le(d, 0));
						AskConfig(r, which);
					}
				break;
			case 0x04:
				for (int which = 0; which < 2; ++which)
					if (Le(d, 0) == r.ours[which] && r.theirs[which])
					{
						Bytes b;
						Put(b, r.theirs[which]);
						Put(b, 0);
						Put(b, 0);
						Signals(r, 0x05, s[1], b);
						r.configured[which] = true;
						r.nextReport = now;
						if (!which && !r.ours[1] && r.openAt == 0 && r.theirs[0] && r.ours[0] == 0x0070)
							r.askAt = now + 20;
					}
				break;
			default: break;
			}
		}

		// ---- the Remote's reports
		void Put16be(Bytes& b, unsigned v)
		{
			b.push_back(static_cast<uint8_t>(v >> 8));
			b.push_back(static_cast<uint8_t>(v));
		}
		Bytes Head(FakeRemote& r, uint8_t id)
		{
			return {0xA1, id, static_cast<uint8_t>(r.buttons & 0xFF), static_cast<uint8_t>(r.buttons >> 8)};
		}
		void Status(FakeRemote& r)
		{
			Bytes b = Head(r, 0x20);
			const bool extension = r.nunchuck || r.classic || r.motionPlusOn;
			b.insert(b.end(), {static_cast<uint8_t>(r.leds << 4 | (extension ? 0x02 : 0)), 0, 0, r.battery});
			r.replies.push_back(b);
		}
		Bytes Memory(FakeRemote& r, bool registers, uint32_t from, size_t n, bool& there)
		{
			Bytes b(n, 0);
			there = true;
			const auto put = [&](uint32_t at, const Bytes& what) {
				for (size_t i = 0; i < what.size(); ++i)
					if (at + i >= from && at + i < from + n)
						b[at + i - from] = what[i];
			};
			if (!registers)
			{
				Bytes c{0x80, 0x80, 0x80, 0x00, 0x9A, 0x9A, 0x9A, 0x00, 0x40, 0x00};
				put(0x0016, c);
				put(0x0020, c);
				return b;
			}
			const Bytes calibration{0x80, 0x80, 0x80, 0x00, 0xB3, 0xB3, 0xB3, 0x00, 0xE0, 0x20, 0x80, 0xE0, 0x20, 0x80, 0x00, 0x00};
			if ((from >> 16) == 0xA4)
			{
				if (r.motionPlusOn)
					put(0xA400FA, {0, 0, 0xA4, 0x20, static_cast<uint8_t>(r.through ? 5 : 4), 5});
				else if (r.nunchuck)
					put(0xA400FA, {0, 0, 0xA4, 0x20, 0, 0}), put(0xA40020, calibration);
				else if (r.classic)
					put(0xA400FA, {0, 0, 0xA4, 0x20, 1, 1});
				else
					there = false;
			}
			else if ((from >> 16) == 0xA6)
			{
				there = r.hasMotionPlus && !r.motionPlusOn;
				put(0xA600FA, {0, 0, 0xA6, 0x20, 0, 5});
				put(0xA60020, {0x7D, 0xFC, 0x7D, 0xFC, 0x7D, 0xFC, 0xB1, 0x18, 0xB1, 0x18, 0xB1, 0x18, 0xB4, 0, 0, 0}); // 1080 a second
				put(0xA60030, {0x7D, 0xFC, 0x7D, 0xFC, 0x7D, 0xFC, 0xB8, 0x12, 0xB8, 0x12, 0xB8, 0x12, 0x2D, 0, 0, 0}); // 270
			}
			return b;
		}
		void Output(FakeRemote& r, const Bytes& o, int64_t now)
		{
			if (o.size() < 3 || o[0] != 0xA2)
			{
				violations.push_back("not an output report");
				return;
			}
			if (r.deafAt && (o[1] == 0x16 || o[1] == 0x17) && o.size() > 5 && (o[2] & 4) && static_cast<uint32_t>(o[3] << 16 | o[4] << 8 | o[5]) == r.deafAt)
				r.deaf = true;
			if (r.deaf)
				return;
			const bool motor = o[2] & 1;
			r.motors += motor && !r.rumble;
			r.rumble = motor;
			if (r.takes && (o[1] == 0x13 || o[1] == 0x1A || o[1] == 0x16 || o[1] == 0x17))
			{
				if (now < r.busy)
				{
					++r.hurried;
					r.camera = 0;
					return;
				}
				r.busy = now + r.takes;
				const uint32_t at = o[1] == 0x16 ? static_cast<uint32_t>(o[3] << 16 | o[4] << 8 | o[5]) : 0;
				const auto step = [&](int which) { r.camera = r.camera == which - 1 ? which : r.camera; };
				if (o[1] == 0x13)
					r.camera = o[2] & 4 ? 1 : 0;
				else if (o[1] == 0x1A)
					step(2);
				else if (at == 0xB00030 && o[7] == 1)
					step(3);
				else if (at == 0xB00000)
					step(4);
				else if (at == 0xB0001A)
					step(5);
				else if (at == 0xB00033)
					step(6);
				else if (at == 0xB00030 && o[7] == 8)
					step(7);
			}
			switch (o[1])
			{
			case 0x13:
			case 0x1A:
				if (o[2] & 2)
				{
					Bytes b = Head(r, 0x22);
					b.insert(b.end(), {o[1], 0});
					r.replies.push_back(b);
				}
				break;
			case 0x11: r.leds = o[2] >> 4; break;
			case 0x12:
				r.continuous = o[2] & 4;
				r.reportMode = o.size() > 3 ? o[3] : 0x30;
				r.nextReport = now;
				++r.setUps;
				break;
			case 0x15: Status(r); break;
			case 0x16:
			{
				if (o.size() != 23)
				{
					violations.push_back("a write of the wrong length");
					return;
				}
				const uint32_t at = o[3] << 16 | o[4] << 8 | o[5];
				if (o[2] & 4)
					for (int i = 0; i < o[6]; ++i)
						r.written[at + static_cast<uint32_t>(i)] = o[7 + i];
				r.meanwhile += r.motionPlusOn && !r.asked && at != 0xA400F0;
				if ((o[2] & 4) && at == 0xA600FE && r.hasMotionPlus)
				{
					r.motionPlusOn = true;
					r.through = o[7] == 5;
					r.asked = false;
					Status(r); // it is an extension now: the Remote says so
				}
				if ((o[2] & 4) && at == 0xA400F0 && r.motionPlusOn)
				{
					r.motionPlusOn = false;
					Status(r);
				}
				Bytes b = Head(r, 0x22);
				b.insert(b.end(), {0x16, 0});
				r.replies.push_back(b);
				break;
			}
			case 0x17:
			{
				const uint32_t at = o[3] << 16 | o[4] << 8 | o[5];
				size_t n = o[6] << 8 | o[7];
				r.asked = r.asked || at == 0xA400FA;
				for (uint32_t from = at; n; )
				{
					const size_t part = std::min<size_t>(n, 16);
					bool there = false;
					Bytes m = Memory(r, o[2] & 4, from, part, there);
					m.resize(16);
					Bytes b = Head(r, 0x21);
					b.push_back(static_cast<uint8_t>((part - 1) << 4 | (there ? 0 : 7)));
					Put16be(b, from & 0xFFFF);
					b.insert(b.end(), m.begin(), m.end());
					r.replies.push_back(b);
					if (!there)
						break;
					n -= part;
					from += static_cast<uint32_t>(part);
				}
				break;
			}
			default: break;
			}
		}
		Bytes Extension(FakeRemote& r)
		{
			if (r.motionPlusOn)
			{
				r.interleave = r.through && !r.interleave;
				const uint8_t* n = r.nunchuckData;
				const uint8_t plugged = r.nunchuck;
				if (r.through && r.interleave)
				{
					const int z = n[4] << 2 | n[5] >> 6, y = n[5] >> 4 & 3, x = n[5] >> 2 & 3;
					return {n[0], n[1], n[2], n[3], static_cast<uint8_t>((z >> 3) << 1 | plugged),
							static_cast<uint8_t>((z >> 1 & 3) << 6 | (y >> 1) << 5 | (x >> 1) << 4 | (n[5] >> 1 & 1) << 3 | (n[5] & 1) << 2)};
				}
				return {static_cast<uint8_t>(r.gyro[0]), static_cast<uint8_t>(r.gyro[1]), static_cast<uint8_t>(r.gyro[2]), static_cast<uint8_t>(r.gyro[0] >> 8 << 2 | 3),
						static_cast<uint8_t>(r.gyro[1] >> 8 << 2 | 2 | plugged), static_cast<uint8_t>(r.gyro[2] >> 8 << 2 | 2)};
			}
			if (r.nunchuck)
				return Bytes(r.nunchuckData, r.nunchuckData + 6);
			if (r.classic)
				return Bytes(r.classicData, r.classicData + 6);
			return Bytes(6, 0xFF);
		}
		Bytes Report(FakeRemote& r)
		{
			Bytes b = Head(r, r.reportMode);
			if (r.reportMode == 0x30)
				return b;
			b.insert(b.end(), r.accel, r.accel + 3);
			const auto dot = [&](size_t i) { return i < r.dots.size() && (!r.takes || r.camera == 7) ? r.dots[i] : std::pair<int, int>(1023, 1023); };
			if (r.reportMode == 0x33)
				for (size_t i = 0; i < 4; ++i)
				{
					const auto [x, y] = dot(i);
					b.insert(b.end(), {static_cast<uint8_t>(x), static_cast<uint8_t>(y), static_cast<uint8_t>(y >> 8 << 6 | x >> 8 << 4 | (i < r.dots.size() && (!r.takes || r.camera == 7) ? 3 : 15))});
				}
			else if (r.reportMode == 0x37)
			{
				for (size_t i = 0; i < 4; i += 2)
				{
					const auto [x1, y1] = dot(i);
					const auto [x2, y2] = dot(i + 1);
					b.insert(b.end(), {static_cast<uint8_t>(x1), static_cast<uint8_t>(y1), static_cast<uint8_t>(y1 >> 8 << 6 | x1 >> 8 << 4 | y2 >> 8 << 2 | x2 >> 8),
									   static_cast<uint8_t>(x2), static_cast<uint8_t>(y2)});
				}
				const Bytes e = Extension(r);
				b.insert(b.end(), e.begin(), e.end());
			}
			return b;
		}

		int64_t m_inquiryEnd = 0, m_answerAt = 0;
		uint16_t m_nextHandle = 0x040;
		FakeRemote* m_proving = nullptr;
		FakeRemote* m_calling = nullptr;
		std::multimap<int64_t, std::pair<uint8_t, Bytes>> m_later;
	};

	// Mayflash's DolphinBar: four HID interfaces, there with or without Remotes. A Remote is on it while its handle is not 0.
	struct FakeBar
	{
		FakeController remotes; // as many as there are places; its radio is not used
		bool endpoint = true;	// reports for a Remote have an endpoint of their own; else they are control requests
		unsigned toEmpty = 0, refuse = 0; // written to an empty place; how many of the next ones to a Remote are refused
		FakeBar()
		{
			for (uint8_t i = 0; i < 4; ++i)
				remotes.Add(static_cast<uint8_t>(0x80 + i));
		}
	};

	// The controller as a USB device, and the bus it is on. Any thread; the lock is the bus's.
	class FakeBus final : public ps5::usb::Bus
	{
	public:
		struct Port
		{
			std::string path;
			ps5::usb::Identity id;
			FakeController* controller = nullptr;
			FakeBar* bar = nullptr;
			uint64_t identity = 1;
			int openError = 0;
			bool busy = false; // it opens, and another program has its transfers
			bool plugged = true;
			unsigned opened = 0, open = 0;
			unsigned mostReads = 0, reads = 0;
			int controlDelay = 0; // milliseconds
		};
		std::mutex mutex;
		std::vector<std::shared_ptr<Port>> ports;
		int listError = 0;
		unsigned lists = 0;

		std::shared_ptr<Port> Plug(const char* path, uint16_t vendor, uint16_t product, FakeController* controller, bool bluetooth = true)
		{
			std::scoped_lock lock(mutex);
			auto port = std::make_shared<Port>();
			port->path = path;
			port->id.vendor = vendor;
			port->id.product = product;
			port->id.name = "made up";
			if (bluetooth)
				port->id.deviceClass = 0xE0, port->id.subclass = port->id.protocol = 1;
			port->controller = controller;
			port->identity = ++m_identity;
			ports.push_back(port);
			return port;
		}
		std::shared_ptr<Port> PlugBar(const char* path, FakeBar& bar)
		{
			auto port = Plug(path, 0x057E, 0x0306, nullptr, false);
			std::scoped_lock lock(mutex);
			port->bar = &bar;
			port->id.name = "Mayflash Wiimote PC Adapter";
			return port;
		}
		void Unplug(const std::shared_ptr<Port>& port)
		{
			std::scoped_lock lock(mutex);
			port->plugged = false;
			std::erase(ports, port);
		}
		static int64_t Now()
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		bool List(std::vector<ps5::usb::Node>& nodes) override
		{
			std::scoped_lock lock(mutex);
			++lists;
			errno = listError;
			for (const auto& port : ports)
				nodes.push_back({port->path, port->identity});
			return !listError;
		}
		std::shared_ptr<ps5::usb::Device> Open(const ps5::usb::Node& node, int& error) override
		{
			std::scoped_lock lock(mutex);
			for (const auto& port : ports)
				if (port->path == node.path)
				{
					++port->opened;
					error = port->openError;
					if (error)
						return {};
					++port->open;
					if (port->bar)
						return std::make_shared<BarHandle>(*this, port);
					return std::make_shared<Handle>(*this, port);
				}
			error = ENXIO;
			return {};
		}

	private:
		class BarHandle final : public ps5::usb::Device
		{
		public:
			BarHandle(FakeBus& bus, std::shared_ptr<Port> port) : m_bus(bus), m_port(std::move(port)) {}
			~BarHandle() override
			{
				std::scoped_lock lock(m_bus.mutex);
				--m_port->open;
			}
			bool Identify(ps5::usb::Identity& id) override
			{
				id = m_port->id;
				return true;
			}
			Bytes Configuration() override
			{
				Bytes c{9, 2, 0, 0, 4, 1, 0, 0x80, 50};
				for (uint8_t i = 0; i < 4; ++i)
				{
					const uint8_t out = m_port->bar->endpoint;
					const uint8_t in = static_cast<uint8_t>(0x81 + i);
					for (const Bytes& d : {Bytes{9, 4, i, 0, static_cast<uint8_t>(1 + out), 3, 0, 0, 0}, Bytes{9, 0x21, 0x11, 1, 0, 1, 0x22, 0xD9, 0}, Bytes{7, 5, in, 3, 32, 0, 1}})
						c.insert(c.end(), d.begin(), d.end());
					if (out)
						for (const uint8_t b : Bytes{7, 5, static_cast<uint8_t>(1 + i), 3, 32, 0, 1})
							c.push_back(b);
				}
				c[2] = static_cast<uint8_t>(c.size());
				return c;
			}
			int Channels(int count) override
			{
				m_channels.resize(static_cast<size_t>(count));
				return m_port->busy ? EBUSY : 0;
			}
			int OpenChannel(int channel, uint8_t endpoint, uint32_t size) override
			{
				m_channels[static_cast<size_t>(channel)] = {endpoint, false, Bytes(size)};
				return 0;
			}
			int Submit(int channel, uint32_t length, bool) override
			{
				std::scoped_lock lock(m_bus.mutex);
				if (!m_port->plugged)
					return ENXIO;
				Channel& c = m_channels[static_cast<size_t>(channel)];
				if (c.endpoint & 0x80)
					c.waits = true;
				else
				{
					const bool ok = Write(c.endpoint - 1, Bytes(c.bytes.begin(), c.bytes.begin() + length));
					m_ended.push_back({channel, ok, false, ok ? length : 0, ok ? 0 : 4});
				}
				return 0;
			}
			uint8_t* Data(int channel) override { return m_channels[static_cast<size_t>(channel)].bytes.data(); }
			void Cancel(int) override {}
			Next Collect(ps5::usb::Ended& ended) override
			{
				std::scoped_lock lock(m_bus.mutex);
				if (!m_port->plugged)
					return Next::Gone;
				Pump();
				if (m_ended.empty())
					return Next::None;
				ended = m_ended.front();
				m_ended.pop_front();
				return Next::One;
			}
			void Wait(int milliseconds) override
			{
				for (int i = 0; i < milliseconds; ++i)
				{
					{
						std::scoped_lock lock(m_bus.mutex);
						Pump();
						if (!m_ended.empty() || !m_port->plugged)
							return;
					}
					std::this_thread::sleep_for(std::chrono::milliseconds(1));
				}
			}
			int Control(uint8_t type, uint8_t request, uint16_t value, uint16_t index, const uint8_t* data, uint16_t length) override
			{
				std::scoped_lock lock(m_bus.mutex);
				if (!m_port->plugged)
					return ENXIO;
				if (type != 0x21 || request != 9 || !length || value != (0x0200 | data[0]) || index > 3)
					return EIO;
				return Write(index, Bytes(data, data + length)) ? 0 : EPIPE;
			}

		private:
			struct Channel
			{
				uint8_t endpoint = 0;
				bool waits = false;
				Bytes bytes;
			};
			bool Write(int place, const Bytes& report)
			{
				FakeBar& bar = *m_port->bar;
				FakeRemote& r = *bar.remotes.remotes[static_cast<size_t>(place)];
				if (!r.handle)
				{
					++bar.toEmpty;
					return false;
				}
				if (bar.refuse)
				{
					--bar.refuse;
					return false;
				}
				bar.remotes.BarOutput(r, report, Now());
				return true;
			}
			void Pump()
			{
				Bytes report;
				for (size_t i = 0; i < m_channels.size(); ++i)
				{
					Channel& c = m_channels[i];
					if (!c.waits)
						continue;
					FakeRemote& r = *m_port->bar->remotes.remotes[static_cast<size_t>(c.endpoint - 0x81)];
					if (!r.handle || !m_port->bar->remotes.BarInput(r, Now(), report))
						continue;
					c.waits = false;
					std::copy(report.begin(), report.end(), c.bytes.begin());
					m_ended.push_back({static_cast<int>(i), true, false, static_cast<uint32_t>(report.size()), 0});
				}
			}
			FakeBus& m_bus;
			std::shared_ptr<Port> m_port;
			std::vector<Channel> m_channels;
			std::deque<ps5::usb::Ended> m_ended;
		};
		class Handle final : public ps5::usb::Device
		{
		public:
			Handle(FakeBus& bus, std::shared_ptr<Port> port) : m_bus(bus), m_port(std::move(port)) { m_stale[0] = m_stale[1] = m_stale[2] = m_port->opened > 1 && m_port->controller && m_port->id.vendor != 0x0E8D; }
			~Handle() override
			{
				std::scoped_lock lock(m_bus.mutex);
				--m_port->open;
				m_port->reads = 0;
			}
			bool Identify(ps5::usb::Identity& id) override
			{
				id = m_port->id;
				return true;
			}
			Bytes Configuration() override
			{
				if (m_port->id.vendor == 0x0E8D) // as the console's: a second OUT, and that is the one for data
					return {9, 2, 46, 0, 1, 1, 0, 0xA0, 50, 9, 4, 0, 0, 4, 0xE0, 1, 1, 0, 7, 5, 0x81, 3, 16, 0, 1, 7, 5, 0x01, 2, 0, 2, 0, 7, 5, 0x82, 2, 0, 2, 0, 7, 5, 0x02, 2, 0, 2, 0};
				return {9, 2, 48, 0, 2, 1, 0, 0xE0, 50, 9, 4, 0, 0, 3, 0xE0, 1, 1, 0, 7, 5, 0x81, 3, 16, 0, 1, 7, 5, 0x02, 2, 64, 0, 1, 7, 5, 0x82, 2, 64, 0, 1, 9, 4, 1, 0, 0, 0xE0, 1, 1, 0};
			}
			int Channels(int count) override
			{
				if (m_port->busy)
					return EBUSY;
				m_channels.resize(static_cast<size_t>(count));
				return 0;
			}
			int OpenChannel(int channel, uint8_t endpoint, uint32_t size) override
			{
				m_channels[static_cast<size_t>(channel)].endpoint = endpoint;
				m_channels[static_cast<size_t>(channel)].bytes.resize(size);
				return 0;
			}
			int Submit(int channel, uint32_t length, bool clear) override
			{
				std::scoped_lock lock(m_bus.mutex);
				if (!m_port->plugged)
					return ENXIO;
				Channel& c = m_channels[static_cast<size_t>(channel)];
				bool& stale = m_stale[c.endpoint == 0x81 ? 0 : c.endpoint & 0x80 ? 1 : 2];
				if (clear)
					stale = false;
				if (c.endpoint & 0x80)
				{
					(c.endpoint == 0x81 ? m_eventReads : m_dataReads).push_back({channel, length});
					m_port->mostReads = std::max(m_port->mostReads, ++m_port->reads);
					return 0;
				}
				if (c.endpoint != 0x02 && m_port->controller)
					m_port->controller->violations.push_back("data on the endpoint for commands");
				if (m_port->controller && !std::exchange(stale, false))
					m_port->controller->Data(Bytes(c.bytes.begin(), c.bytes.begin() + length), Now());
				m_ended.push_back({channel, true, false, length, 0});
				return 0;
			}
			uint8_t* Data(int channel) override { return m_channels[static_cast<size_t>(channel)].bytes.data(); }
			void Cancel(int channel) override
			{
				std::scoped_lock lock(m_bus.mutex);
				for (auto* line : {&m_eventReads, &m_dataReads})
					for (auto it = line->begin(); it != line->end(); ++it)
						if (it->first == channel)
						{
							line->erase(it);
							--m_port->reads;
							m_ended.push_back({channel, false, true, 0, 5});
							return;
						}
			}
			Next Collect(ps5::usb::Ended& ended) override
			{
				std::scoped_lock lock(m_bus.mutex);
				if (!m_port->plugged)
					return Next::Gone;
				Pump();
				if (m_ended.empty())
					return Next::None;
				ended = m_ended.front();
				m_ended.pop_front();
				return Next::One;
			}
			void Wait(int milliseconds) override
			{
				for (int i = 0; i < milliseconds; ++i)
				{
					{
						std::scoped_lock lock(m_bus.mutex);
						Pump();
						if (!m_ended.empty() || !m_port->plugged)
							return;
					}
					std::this_thread::sleep_for(std::chrono::milliseconds(1));
				}
			}
			int Control(uint8_t type, uint8_t request, uint16_t, uint16_t, const uint8_t* data, uint16_t length) override
			{
				int delay;
				{
					std::scoped_lock lock(m_bus.mutex);
					if (!m_port->plugged)
						return ENXIO;
					if (type != 0x20 || request != 0 || !m_port->controller)
						return EPIPE;
					m_port->controller->Command(Bytes(data, data + length), Now());
					delay = m_port->controlDelay;
				}
				if (delay)
					std::this_thread::sleep_for(std::chrono::milliseconds(delay));
				return 0;
			}

		private:
			struct Channel
			{
				uint8_t endpoint = 0;
				Bytes bytes;
			};
			bool SystemTakes()
			{
				FakeController& c = *m_port->controller;
				const bool takes = c.shared && static_cast<int>(c.random() % 100) < c.takenPercent;
				c.taken += takes;
				return takes;
			}
			void Pump()
			{
				FakeController* c = m_port->controller;
				if (!c)
					return;
				c->Tick(Now());
				while (!c->events.empty() && (!m_eventReads.empty() || c->shared))
				{
					// a piece in each millisecond; one that finds no read of ours is the system's
					if (c->shared && std::exchange(m_piece, Now()) == Now())
						break;
					Bytes& e = c->events.front();
					const size_t n = std::min<size_t>(e.size(), 16);
					if (m_eventReads.empty() || std::exchange(m_stale[0], false) || SystemTakes())
						;
					else
						Deliver(m_eventReads, e, n);
					e.erase(e.begin(), e.begin() + static_cast<std::ptrdiff_t>(n));
					if (e.empty())
						c->events.pop_front();
				}
				while (!c->data.empty() && (!m_dataReads.empty() || c->shared))
				{
					if (!m_dataReads.empty() && !std::exchange(m_stale[1], false) && !SystemTakes())
						Deliver(m_dataReads, c->data.front(), c->data.front().size());
					c->data.pop_front();
				}
			}
			void Deliver(std::deque<std::pair<int, uint32_t>>& line, const Bytes& from, size_t n)
			{
				const int channel = line.front().first;
				line.pop_front();
				--m_port->reads;
				std::copy_n(from.begin(), n, m_channels[static_cast<size_t>(channel)].bytes.begin());
				m_ended.push_back({channel, true, false, static_cast<uint32_t>(n), 0});
			}
			FakeBus& m_bus;
			std::shared_ptr<Port> m_port;
			std::vector<Channel> m_channels;
			// opened before since it was plugged in: the first packet of an endpoint that was not cleared is lost (events, data in, out)
			bool m_stale[3] = {};
			std::deque<std::pair<int, uint32_t>> m_eventReads, m_dataReads;
			std::deque<ps5::usb::Ended> m_ended;
			int64_t m_piece = 0;
		};
		uint64_t m_identity = 0;
	};
}
