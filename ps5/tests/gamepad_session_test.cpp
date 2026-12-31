// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Host test of the conversation with a Wii U GamePad (platform/ps5/gamepad/Session.cpp, PadInput.cpp). A made-up GamePad
// answers as the real one is known to, and looks at every packet: its bytes, its place in the order, and its time on the
// adapter's (made-up) clock. What the pictures' packets hold goes through ffmpeg in the end. ffmpeg must be in the PATH.
#include "gamepad/AirSpeed.h"
#include "gamepad/PadInput.h"
#include "gamepad/Session.h"
#include "host_check.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace ps5::gamepad;
using namespace std::chrono_literals;

namespace
{
	using Bytes = std::vector<uint8_t>;
	int64_t NowUs() { return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
	uint32_t Le16(const Bytes& b, size_t at) { return b[at] | b[at + 1] << 8; }
	uint32_t Le32(const Bytes& b, size_t at) { return Le16(b, at) | Le16(b, at + 2) << 16; }
	bool Until(auto condition, int ms = 4000)
	{
		for (const int64_t end = NowUs() + ms * 1000; NowUs() < end; std::this_thread::sleep_for(1ms))
			if (condition())
				return true;
		return condition();
	}

	void Seal(Bytes& memory, size_t at, size_t size) // a record's checksum
	{
		uint32_t crc = 0xffff;
		for (size_t i = at; i < at + size - 2; ++i)
			for (int bit = 0; bit < 8; ++bit)
			{
				const uint32_t in = memory[i] >> bit & 1;
				crc = (crc >> 1) ^ ((crc ^ in) & 1 ? 0x8408 : 0);
			}
		memory[at + size - 2] = uint8_t(crc);
		memory[at + size - 1] = uint8_t(crc >> 8);
	}
	void Put(Bytes& b, size_t at, int value, int bytes)
	{
		for (int i = 0; i < bytes; ++i)
			b[at + size_t(i)] = uint8_t(value >> (8 * i));
	}
	Bytes StillInput()
	{
		Bytes p(128);
		for (const size_t at : {6, 8, 10, 12})
			Put(p, at, 2050, 2);
		Put(p, 19, -7845, 2); // lying flat: the third number is y, with the other sign
		p[5] = 4;
		p[14] = 200;
		return p;
	}

	struct Packet
	{
		int64_t tsf;
		uint16_t from, to;
		bool media;
		Bytes bytes;
	};

	struct Pad
	{
		std::mutex mutex;
		std::vector<Packet> packets;
		std::atomic<int64_t> clockAhead{int64_t{7} << 32};
		std::atomic<bool> clock{true}, refuse{false}, gone{false};
		std::atomic<int> late{0}; // calls after the session's end
		std::atomic<int> step{0}, carries{7}, signal{-80}; // the speed it was told; the fastest (MCS) that arrives; dBm
		std::atomic<bool> lost{false};		  // a picture's packet did not arrive
		std::unique_ptr<Session> session;
		std::thread voice;
		std::atomic<bool> quit{false}, answer{true}, talk{true};
		Bytes memory = Bytes(kCalibrationSize), input = StillInput();
		size_t answered = 0;

		Pad()
		{
			// the low 32 bits go round a second and a half from now
			clockAhead = (int64_t{7} << 32) - NowUs() - 1500000;
			session = MakeSession(
				[this](bool& valid) {
					late += gone;
					valid = clock;
					return valid ? uint64_t(NowUs() + clockAhead) : 0;
				},
				[this](uint16_t from, uint16_t to, std::span<const uint8_t> bytes, bool media) {
					late += gone;
					if (refuse)
						return false;
					std::lock_guard lock(mutex);
					packets.push_back({NowUs() + clockAhead, from, to, media, Bytes(bytes.begin(), bytes.end())});
					if (to == 50120 && kAirSteps[size_t(step.load())].mcs > carries)
						lost = true;
					return true;
				},
				[this](int now) {
					late += gone;
					step = now;
					return signal - now;
				});
			voice = std::thread([this] { Talk(); });
		}
		~Pad()
		{
			quit = true;
			voice.join();
			session.reset();
			gone = true;
			std::this_thread::sleep_for(20ms);
			CHECK(late == 0, "%d calls after the end", late.load());
		}
		void Say(uint16_t port, const Bytes& bytes) { session->Datagram(uint16_t(port + 100), port, bytes); }
		void Reply(uint32_t query, uint32_t sequence, const Bytes& payload)
		{
			Bytes b(8 + payload.size());
			Put(b, 0, 2, 2);
			Put(b, 2, int(query), 2);
			Put(b, 4, int(payload.size()), 2);
			Put(b, 6, int(sequence), 2);
			std::copy(payload.begin(), payload.end(), b.begin() + 8);
			Say(50023, b);
		}
		void Talk() // the real one's rate, and its answers
		{
			while (!quit)
			{
				std::this_thread::sleep_for(5ms);
				if (!talk)
					continue;
				Bytes now;
				std::vector<Bytes> questions;
				{
					std::lock_guard lock(mutex);
					now = input;
					for (; answered < packets.size(); ++answered)
						if (packets[answered].to == 50123 && Le16(packets[answered].bytes, 0) == 0)
							questions.push_back(packets[answered].bytes);
				}
				Say(50022, now);
				if (!answer)
					continue;
				for (const Bytes& q : questions)
				{
					Bytes ack(q.begin(), q.begin() + 8);
					ack[0] = 1;
					ack[4] = ack[5] = 0;
					Say(50023, ack);
					if (Le16(q, 2) == 1)
						Reply(1, Le16(q, 6), {0x34, 0x12, 0x78, 0x56, 0, 0, 0, 0, 0, 0, 0, 0, 1, 9, 5, 0});
					else
					{
						Bytes r(16 + kCalibrationSize);
						const uint8_t head[12] = {0x7e, 1, 0, 8, 0, 9, 5, 6, 0, 0, 3, 4};
						std::copy_n(head, 12, r.begin());
						std::copy(memory.begin(), memory.end(), r.begin() + 16);
						Reply(0, Le16(q, 6), r);
					}
				}
			}
		}
		std::vector<Packet> Take(uint16_t to)
		{
			std::lock_guard lock(mutex);
			std::vector<Packet> some;
			for (const Packet& p : packets)
				if (p.to == to)
					some.push_back(p);
			return some;
		}
		void Clear()
		{
			std::lock_guard lock(mutex);
			packets.clear();
			answered = 0;
		}
	};

	struct Picture
	{
		uint32_t timestamp = 0;
		bool idr = false, whole = false;
		Bytes bytes;
		std::array<std::vector<int64_t>, 5> at; // each chunk's packets, from the timestamp
	};

	// Every packet of the pictures: the datasheet's header, the order, no hole.
	std::vector<Picture> Pictures(const std::vector<Packet>& packets, int sequence = -1)
	{
		std::vector<Picture> all;
		size_t chunk = 0;
		int wrong = 0;
		for (const Packet& p : packets)
		{
			const Bytes& b = p.bytes;
			if (b.size() < 17 || b.size() > 16 + 1694 || p.from != 50020 || !p.media)
			{
				wrong++;
				continue;
			}
			const int now = (b[0] & 3) << 8 | b[1];
			wrong += (b[0] & 0xfc) != 0xf0 || (sequence >= 0 && now != ((sequence + 1) & 1023));
			sequence = now;
			const bool first = b[2] & 0x40, chunkEnd = b[2] & 0x20, last = b[2] & 0x10, init = b[2] & 0x80;
			wrong += !(b[2] & 8) || size_t((b[2] & 7) << 8 | b[3]) != b.size() - 16;
			const uint32_t timestamp = uint32_t(b[4]) << 24 | uint32_t(b[5]) << 16 | uint32_t(b[6]) << 8 | b[7];
			if (first)
			{
				all.emplace_back();
				all.back().timestamp = timestamp;
				all.back().idr = b[8] == 0x80;
				chunk = 0;
			}
			if (all.empty())
				continue; // the rest of one that had begun before the test looked
			if (all.back().whole)
			{
				wrong++;
				continue;
			}
			Picture& picture = all.back();
			const uint8_t idr[8] = {0x80, 0x82, 0, 0x83, 0x85, 6, 0, 0}, predicted[8] = {0x82, 0, 0x83, 0x85, 6, 0, 0, 0};
			wrong += timestamp != picture.timestamp || init != picture.idr || std::memcmp(&b[8], picture.idr ? idr : predicted, 8) != 0;
			wrong += !chunkEnd && b.size() != 16 + 1694;
			wrong += last && !(chunkEnd && chunk == 4);
			if (chunk < 5)
				picture.at[chunk].push_back(int32_t(uint32_t(p.tsf) - timestamp));
			else
				wrong++;
			picture.bytes.insert(picture.bytes.end(), b.begin() + 16, b.end());
			chunk += chunkEnd;
			picture.whole = last;
		}
		CHECK(wrong == 0, "%d packets of pictures are not as they should be", wrong);
		return all;
	}

	void Colour(std::vector<uint8_t>& rgba, int r, int g, int b)
	{
		for (size_t i = 0; i < rgba.size(); i += 4)
		{
			rgba[i] = uint8_t(r);
			rgba[i + 1] = uint8_t(g);
			rgba[i + 2] = uint8_t(b);
			rgba[i + 3] = 255;
		}
	}

	void InputTest()
	{
		Calibration usual;
		Input in;
		CHECK(!ReadInput(Bytes(127), usual, in) && !ReadInput(Bytes(129), usual, in) && !ReadInput({}, usual, in), "the size");
		Bytes p = StillInput();
		CHECK(ReadInput(p, usual, in), "a good one");
		CHECK(in.buttons == 0 && in.leftX == 0 && in.leftY == 0 && in.rightX == 0 && in.rightY == 0 && !in.touched && in.battery == 4 && in.volume == 200, "at rest");
		const auto near = [](float a, float b, float by) { return std::abs(a - b) <= by; };
		CHECK(near(in.acceleration[0], 0, .001f) && near(in.acceleration[1], 1, .001f) && near(in.acceleration[2], 0, .001f), "flat: %f %f %f", in.acceleration[0], in.acceleration[1], in.acceleration[2]);
		CHECK(in.rotation[0] == 0 && in.rotation[1] == 0 && in.rotation[2] == 0, "still");

		const struct { size_t at; uint8_t bit; uint32_t button; } buttons[] = {
			{2, 0x80, button::A}, {2, 0x40, button::B}, {2, 0x20, button::X}, {2, 0x10, button::Y}, {2, 8, button::Left}, {2, 4, button::Right}, {2, 2, button::Up}, {2, 1, button::Down},
			{3, 0x80, button::ZL}, {3, 0x40, button::ZR}, {3, 0x20, button::L}, {3, 0x10, button::R}, {3, 8, button::Plus}, {3, 4, button::Minus}, {3, 2, button::Home}, {3, 1, button::Sync},
			{80, 0x80, button::StickL}, {80, 0x40, button::StickR}, {80, 0x20, button::Tv}, {80, 0x1f, 0}};
		for (const auto& b : buttons)
		{
			Bytes q = p;
			q[b.at] = b.bit;
			CHECK(ReadInput(q, usual, in) && in.buttons == b.button, "button %x: %x", b.button, in.buttons);
		}
		float* const sticks[4] = {&in.leftX, &in.leftY, &in.rightX, &in.rightY};
		for (size_t i = 0; i < 4; ++i)
			for (const auto [raw, value] : {std::pair{3200, 1.f}, {900, -1.f}, {4095, 1.f}, {0, -1.f}, {2150, 0.f}, {2050 + 633, .5f}})
			{
				Bytes q = p;
				Put(q, 6 + 2 * i, raw, 2);
				ReadInput(q, usual, in);
				CHECK(near(*sticks[i], value, .002f), "stick %zu at %d: %f", i, raw, *sticks[i]);
			}
		const auto touch = [&](const Calibration& c, int x, int y) {
			Bytes q = p;
			for (size_t i = 0; i < 10; ++i)
			{
				Put(q, 36 + 4 * i, x + (i & 1 ? 3 : -3), 2);
				Put(q, 38 + 4 * i, y, 2);
			}
			q[37] |= 0x10 | 0x80; // some pressure, and the bit above that is always there
			CHECK(ReadInput(q, c, in) && in.touched, "touched");
		};
		touch(usual, 195, 3818);
		CHECK(near(in.touchX, 20 / 853.f, .001f) && near(in.touchY, 20 / 479.f, .001f), "above left: %f %f", in.touchX, in.touchY);
		touch(usual, 3877, 373);
		CHECK(near(in.touchX, 834 / 853.f, .001f) && near(in.touchY, 460 / 479.f, .001f), "below right: %f %f", in.touchX, in.touchY);
		touch(usual, 4000, 100);
		CHECK(in.touchX == 1 && in.touchY == 1, "past the edge");

		// z, x, y in the packet
		Bytes q = p;
		Put(q, 15, 7845, 2);
		Put(q, 17, 7845, 2);
		Put(q, 21, -1000, 3);
		Put(q, 24, 2000, 3);
		Put(q, 27, 3000, 3);
		ReadInput(q, usual, in);
		CHECK(near(in.acceleration[0], -1, .001f) && near(in.acceleration[2], 1, .001f), "x comes with the other sign, z does not");
		CHECK(near(in.rotation[0], 15.584f, .01f) && near(in.rotation[1], 23.377f, .01f) && near(in.rotation[2], -7.792f, .01f), "turning: %f %f %f", in.rotation[0], in.rotation[1], in.rotation[2]);

		// its own calibration
		Bytes memory(kCalibrationSize);
		CHECK(ReadCalibration(memory).found == 0 && ReadCalibration({}).found == 0, "an empty memory");
		const int counts[3] = {7000, 8000, 9000};
		for (size_t i = 0; i < 3; ++i)
		{
			Put(memory, 0x11e + 2 * i, -100, 2);
			Put(memory, 0x11e + 6 + 2 * i, counts[i] - 100, 2);
			Put(memory, 0x1ac + 3 * i, 50 + int(i), 3);
			Put(memory, 0x1ac + 9 + 3 * i, 77000, 3);
		}
		memory[0x1ac + 18] = 100;
		const int places[8] = {30, 40, 800, 440, 300, 3700, 3800, 400};
		for (size_t i = 0; i < 8; ++i)
			Put(memory, 0x244 + 2 * i, places[i], 2);
		CHECK(ReadCalibration(memory).found == 0, "checksums");
		Seal(memory, 0x11e, 14);
		Seal(memory, 0x1ac, 21);
		Seal(memory, 0x244, 18);
		const Calibration own = ReadCalibration(memory);
		CHECK(own.found == 7 && own.countsForG[0] == 7000 && own.countsForG[2] == 9000 && own.turnOffset[1] == 51 && near(own.degreesForCount[0], 600 / 77000.f, 1e-6f), "found %d", own.found);
		q = p;
		Put(q, 19, -9000, 2);
		for (size_t i = 0; i < 3; ++i)
			Put(q, 21 + 3 * i, -50 - int(i), 3);
		ReadInput(q, own, in);
		CHECK(near(in.acceleration[1], 1, .0001f) && in.rotation[0] == 0 && in.rotation[1] == 0 && in.rotation[2] == 0, "with its own numbers");
		touch(own, 300, 3700);
		CHECK(near(in.touchX, 30 / 853.f, .001f) && near(in.touchY, 40 / 479.f, .001f), "with its own places");
		// sound but senseless: a scale of 0, places on top of each other
		memory[0x1ac + 18] = 0;
		Put(memory, 0x244 + 12, 300, 2);
		Put(memory, 0x11e + 6, -100, 2);
		Seal(memory, 0x11e, 14);
		Seal(memory, 0x1ac, 21);
		Seal(memory, 0x244, 18);
		CHECK(ReadCalibration(memory).found == 0, "senseless ones are passed over");
	}

	void Conversation(const std::string& where)
	{
		Pad pad;
		Put(pad.memory, 0x213 + 6, 7900, 2);
		Put(pad.memory, 0x213 + 8, 7900, 2);
		Put(pad.memory, 0x213 + 10, 7900, 2);
		Seal(pad.memory, 0x213, 14);
		Session& s = *pad.session;
		std::this_thread::sleep_for(50ms);
		CHECK(pad.Take(50123).empty() && !s.Ready(), "nothing is said before there is anyone");
		s.Connected(true);
		CHECK(Until([&] { return s.Ready(); }), "it gets ready");

		// ----- the start
		const std::vector<Packet> commands = pad.Take(50123);
		CHECK(commands.size() >= 2 && commands[0].from == 50023 && !commands[0].media, "the first command");
		Bytes uvc(56);
		uvc[2] = 1;
		uvc[4] = 48;
		Put(uvc, 8 + 12, 16000, 2);
		Put(uvc, 6, int(Le16(commands[0].bytes, 6)), 2);
		CHECK(commands[0].bytes == uvc, "the first question");
		CHECK(commands[1].bytes == (Bytes{3, 0, 1, 0, 0, 0, uvc[6], uvc[7]}), "the reply is confirmed");
		CHECK(Until([&] { return pad.Take(50123).size() >= 4; }), "the next question");
		const std::vector<Packet> more = pad.Take(50123);
		const int next = int(Le16(uvc, 6)) + 1;
		CHECK(more[2].bytes == (Bytes{0, 0, 0, 0, 12, 0, uint8_t(next), uint8_t(next >> 8), 0x7e, 1, 0, 8, 0, 0x40, 5, 6, 0, 0, 0, 0}), "the question for its memory");
		CHECK(more[3].bytes == (Bytes{3, 0, 0, 0, 0, 0, uint8_t(next), uint8_t(next >> 8)}), "confirmed too");
		Input in;
		CHECK(Until([&] { return s.Latest(in) && std::abs(in.acceleration[1] - 7845.f / 7900) < 1e-5f; }), "its own calibration is used");
		CHECK(pad.Take(50120).empty() || pad.Take(50120)[0].tsf > commands[1].tsf, "no picture before it is ready");

		// ----- pictures, sound, and their time
		std::vector<uint8_t> rgba(854 * 480 * 4), other(854 * 480 * 4);
		Colour(rgba, 200, 40, 90);
		Colour(other, 30, 180, 60);
		std::atomic<bool> inUse{false}, otherInUse{false};
		std::vector<int16_t> sound;
		uint16_t count = 0;
		for (int i = 0; i < 180; ++i) // three seconds
		{
			if (s.WantPicture() && !inUse && !otherInUse)
				i % 2 ? s.Give(rgba.data(), 854, 480, &inUse) : s.Give(other.data(), 854, 480, &otherInUse);
			sound.clear();
			for (int k = 0; k < 800; ++k)
			{
				sound.push_back(int16_t(++count | 1));
				sound.push_back(int16_t(-(count | 1)));
			}
			s.Sound(sound);
			if (i == 90)
				s.Vibrate(true);
			std::this_thread::sleep_for(std::chrono::microseconds(16600));
		}
		s.Give(rgba.data(), 854, 480, &inUse);
		CHECK(Until([&] { return !inUse && !otherInUse; }, 500), "taken and given back");
		std::this_thread::sleep_for(100ms);
		const std::vector<Packet> audio = pad.Take(50121), video = pad.Take(50120);
		std::vector<Packet> formats, sounds;
		for (const Packet& p : audio)
			(p.bytes.size() == 32 ? formats : sounds).push_back(p);

		int wrong = 0, steps = 0, late = 0;
		std::vector<int64_t> lateness;
		for (size_t i = 0; i < formats.size(); ++i)
		{
			const Bytes& b = formats[i].bytes;
			Bytes should = {4, 0, 0, 0, 0x11, 0x11, 0x81, 8, b[8], b[9], b[10], b[11], 0x80, 0x3e, 0, 0, 0x80, 0x3e, 0, 0, 8, 0x52, 0, 0, 8, 0x52, 0, 0, 0, 0, 0, 0};
			wrong += b != should || formats[i].from != 50021 || !formats[i].media;
			const int64_t after = int32_t(uint32_t(formats[i].tsf) - Le32(b, 8));
			lateness.push_back(after - 1250);
			wrong += after < 1250;
			late += after > 1250 + 1000 + 500;
			if (i)
			{
				const uint32_t step = Le32(b, 8) - Le32(formats[i - 1].bytes, 8);
				// whole slots only, however late the machine is
				const double slots = std::round(step / 16683.333);
				wrong += slots < 1 || std::abs(step - slots * 16683.3333) > 1.01;
				steps += slots == 1;
			}
		}
		std::sort(lateness.begin(), lateness.end());
		CHECK(wrong == 0, "%d format messages are not as they should be", wrong);
		CHECK(formats.size() > 100 && steps > int(formats.size()) / 2, "%zu format messages, %d one slot apart", formats.size(), steps);
		std::printf("format messages: %zu, one slot apart %d, late by %lld us (99%% %lld), left behind %d\n", formats.size(), steps, (long long)lateness[lateness.size() / 2], (long long)lateness[lateness.size() * 99 / 100], late);

		const std::vector<Picture> pictures = Pictures(video);
		CHECK(pictures.size() > 100 && pictures[0].idr && std::count_if(pictures.begin(), pictures.end(), [](const Picture& p) { return p.idr; }) == 1, "%zu pictures, the first alone is an IDR", pictures.size());
		constexpr int64_t from[5] = {0, 3000, 6000, 9000, 11000}, to[5] = {2500, 5000, 7500, 10000, 13000};
		int early = 0, unknown = 0;
		lateness.clear();
		for (const Picture& p : pictures)
		{
			unknown += std::none_of(formats.begin(), formats.end(), [&](const Packet& f) { return Le32(f.bytes, 8) == p.timestamp; });
			for (size_t c = 0; c < 5; ++c)
				for (size_t k = 0; k < p.at[c].size(); ++k)
				{
					const int64_t due = 6250 + from[c] + (p.at[c].size() > 1 ? (to[c] - from[c]) * int64_t(k) / int64_t(p.at[c].size() - 1) : 0);
					early += p.at[c][k] < due - 2;
					lateness.push_back(p.at[c][k] - due);
				}
		}
		std::sort(lateness.begin(), lateness.end());
		CHECK(early == 0 && unknown == 0, "%d packets too early, %d pictures without their format message", early, unknown);
		CHECK(lateness[lateness.size() / 2] < 1500, "packets are late by %lld us", (long long)lateness[lateness.size() / 2]);
		std::printf("pictures: %zu, packets late by %lld us (99%% %lld)\n", pictures.size(), (long long)lateness[lateness.size() / 2], (long long)lateness[lateness.size() * 99 / 100]);
		CHECK(int32_t(pictures[1].timestamp - pictures[0].timestamp) > 2 * 16683 - 5, "an IDR's next slot has no picture");

		int bad = 0, mixed = 0, vibrating = 0, silent = 0, jumps = 0, previous = -1;
		for (size_t i = 0; i < sounds.size(); ++i)
		{
			const Bytes& b = sounds[i].bytes;
			if (b.size() != 8 + 1664)
			{
				bad++;
				continue;
			}
			const int64_t after = int32_t(uint32_t(sounds[i].tsf) - Le32(b, 4));
			bad += (b[0] & 0xf4) != 0x20 || b[2] != 6 || b[3] != 0x80 || after < 0 || (i && size_t((b[0] & 3) << 8 | b[1]) != ((size_t(sounds[i - 1].bytes[0] & 3) << 8 | sounds[i - 1].bytes[1]) + 1) % 1024);
			vibrating += (b[0] & 8) != 0;
			for (size_t k = 8; k < b.size(); k += 4)
			{
				const int l = int16_t(Le16(b, k)), r = int16_t(Le16(b, k + 2));
				mixed += l != int16_t(-r);
				silent += l == 0;
				if (l == 0)
				{
					previous = -1;
					continue;
				}
				jumps += previous >= 0 && uint16_t(l) - previous != 0 && uint16_t(l) - previous != 2 && uint16_t(l) != 1;
				previous = uint16_t(l);
			}
		}
		CHECK(bad == 0 && mixed == 0, "%d sound packets are not as they should be, %d frames mixed up", bad, mixed);
		CHECK(vibrating > 50 && vibrating < int(sounds.size()), "%d of %zu packets vibrate", vibrating, sounds.size());
		const double seconds = double(sounds.back().tsf - sounds.front().tsf) / 1e6, rate = double(sounds.size() - 1) / seconds;
		CHECK(rate < 116.5 && rate > 80, "%f sound packets a second", rate);
		std::printf("sound: %.2f packets a second (115.38), %d frames of silence, %d jumps\n", rate, silent, jumps);
		s.Vibrate(false);

		// ----- asked for an IDR: one, however often
		pad.Clear();
		for (int i = 0; i < 5; ++i)
			pad.Say(50010, {1, 0, 0, 0});
		pad.Say(50010, {1, 0, 0});
		pad.Say(50010, {2, 0, 0, 0});
		std::this_thread::sleep_for(400ms);
		const std::vector<Picture> answered = Pictures(pad.Take(50120));
		int idrs = 0;
		for (size_t i = 0; i < answered.size(); ++i)
			if (answered[i].idr)
			{
				idrs++;
				CHECK(i + 1 < answered.size() && int32_t(answered[i + 1].timestamp - answered[i].timestamp) > 2 * 16683 - 5, "the slot after it is empty");
				CHECK(i <= 3, "it comes soon: picture %zu", i);
			}
		CHECK(idrs == 1, "%d IDRs for five requests", idrs);
		pad.Say(50010, {1, 0, 0, 0});
		std::this_thread::sleep_for(300ms);
		CHECK(std::ranges::count_if(Pictures(pad.Take(50120)), [](const Picture& p) { return p.idr; }) == 2, "a later request is a new one");
		const Session::Stats stats = s.TakeStats();
		CHECK(stats.idr == 3 && stats.asked == 6 && stats.pictures > 100 && stats.audio > 100 && stats.input > 100 && stats.encodeMs > 0 && stats.encodeWorstMs >= stats.encodeMs, "the counts: %llu %llu", (unsigned long long)stats.idr, (unsigned long long)stats.asked);
		std::printf("encoding: %.2f ms, most %.2f ms\n", stats.encodeMs, stats.encodeWorstMs);

		// ----- the air is full for a while: what follows starts with an IDR
		pad.Clear();
		std::this_thread::sleep_for(100ms);
		pad.refuse = true;
		std::this_thread::sleep_for(60ms);
		pad.refuse = false;
		std::this_thread::sleep_for(200ms);
		{
			const std::vector<Packet> after = pad.Take(50120);
			std::vector<Picture> all;
			// by hand: a picture may be cut short
			bool broken = false, mended = false, predictedAfter = false;
			int sequence = -1;
			for (const Packet& p : after)
			{
				const int now = (p.bytes[0] & 3) << 8 | p.bytes[1];
				CHECK(sequence < 0 || now == ((sequence + 1) & 1023), "no number is used up by a packet that did not go");
				sequence = now;
			}
			for (size_t i = 0; i < after.size(); ++i)
			{
				if (i && after[i].tsf - after[i - 1].tsf > 55000)
					broken = true;
				if (broken && (after[i].bytes[2] & 0x40))
				{
					mended |= after[i].bytes[8] == 0x80;
					predictedAfter |= !mended;
				}
			}
			CHECK(broken && mended && !predictedAfter, "after a hole: %d %d %d", broken, mended, predictedAfter);
		}

		// ----- no clock: nothing at all, and then anew
		pad.clock = false;
		CHECK(Until([&] { return !s.Ready(); }, 500), "not ready without the clock");
		std::this_thread::sleep_for(60ms);
		pad.Clear();
		std::this_thread::sleep_for(150ms);
		CHECK(pad.Take(50120).empty() && pad.Take(50121).empty(), "no picture and no sound without the clock");
		pad.clockAhead += 5000000;
		pad.clock = true;
		CHECK(Until([&] { return s.Ready(); }, 500), "ready again");
		std::this_thread::sleep_for(200ms);
		{
			const std::vector<Picture> again = Pictures(pad.Take(50120));
			CHECK(again.size() > 2 && again[0].idr && !again[1].idr, "it begins with an IDR");
			// the last picture is what was given: through ffmpeg
			std::FILE* f = std::fopen((where + "/a.h264").c_str(), "wb");
			const auto put = [&](std::initializer_list<uint8_t> head, const Bytes& rest) {
				Bytes nal = head;
				nal.insert(nal.end(), rest.begin(), rest.end());
				Bytes out = {0, 0, 0, 1};
				int zeroes = 0;
				for (const uint8_t v : nal)
				{
					if (zeroes >= 2 && v <= 3)
					{
						out.push_back(3);
						zeroes = 0;
					}
					out.push_back(v);
					zeroes = v ? 0 : zeroes + 1;
				}
				std::fwrite(out.data(), 1, out.size(), f);
			};
			put({0x67, 0x64, 0x00, 0x20, 0xac, 0x2b, 0x40, 0x6c, 0x1e, 0xf3, 0x68}, {});
			put({0x68, 0xee, 0x06, 0x0c, 0xe8}, {});
			size_t whole = 0;
			for (; whole < again.size() && again[whole].whole; ++whole)
				if (again[whole].idr)
					put({0x25, 0xb8, 0x04, 0xff}, again[whole].bytes);
				else
					put({0x21, uint8_t(0xe0 | whole >> 3), uint8_t(0x03 | whole << 5), 0xff}, again[whole].bytes);
			std::fclose(f);
			CHECK(std::system(("env -u LD_PRELOAD ffmpeg -v error -xerror -y -c:v h264 -f h264 -i " + where + "/a.h264 -f rawvideo -pix_fmt rgba " + where + "/a.rgba").c_str()) == 0, "ffmpeg");
			Bytes shown(854 * 480 * 4);
			CHECK(std::filesystem::file_size(where + "/a.rgba") == whole * shown.size(), "all %zu pictures", whole);
			f = std::fopen((where + "/a.rgba").c_str(), "rb");
			std::fseek(f, -long(shown.size()), SEEK_END);
			CHECK(std::fread(shown.data(), 1, shown.size(), f) == shown.size(), "reading");
			std::fclose(f);
			int most = 0;
			for (size_t i = 0; i < shown.size(); ++i)
				most = std::max(most, std::abs(shown[i] - rgba[i]));
			CHECK(most <= 6, "the GamePad shows what was given, off by %d", most);
		}

		// ----- it falls silent, and comes back
		pad.talk = false;
		std::this_thread::sleep_for(700ms);
		CHECK(!s.Latest(in), "no old input");
		CHECK(s.Ready(), "not gone yet");
		CHECK(Until([&] { return !s.Ready(); }, 3500), "gone after three seconds");
		std::this_thread::sleep_for(50ms);
		pad.Clear();
		std::this_thread::sleep_for(100ms);
		CHECK(pad.Take(50120).empty(), "no pictures for nobody");
		std::atomic<bool> unread{false};
		s.Give(rgba.data(), 854, 480, &unread);
		CHECK(!unread, "a picture that is not wanted is given back at once");
		pad.talk = true;
		CHECK(Until([&] { return s.Ready(); }), "back");
		CHECK(Until([&] { return pad.Take(50120).size() > 50; }) && Pictures(pad.Take(50120))[0].idr, "from an IDR");
		s.Connected(false);
		CHECK(!s.Ready() && !s.Latest(in), "disconnected");
		s.Connected(true);
		CHECK(Until([&] { return s.Ready(); }), "connected again");

		// ----- withdrawing
		for (int i = 0; i < 60; ++i)
		{
			std::vector<uint8_t> brief(854 * 480 * 4, uint8_t(i));
			std::atomic<bool> use{false};
			s.Give(brief.data(), 854, 480, &use);
			std::this_thread::sleep_for(std::chrono::microseconds(i * 311 % 9000));
			s.Withdraw();
			CHECK(!use, "withdrawn");
		}

		// ----- nonsense
		std::mt19937 random(5);
		for (int i = 0; i < 20000; ++i)
		{
			Bytes b(random() % (i % 10 ? 40 : 900));
			for (uint8_t& v : b)
				v = random() % 3 ? uint8_t(random() % 4) : uint8_t(random());
			const uint16_t ports[] = {50010, 50020, 50021, 50022, 50023, 0, 65535};
			if (random() & 1 && b.size() >= 8)
			{
				Put(b, 0, random() % 4, 2);
				Put(b, 2, random() % 3, 2);
				Put(b, 4, int(b.size() - 8), 2);
				Put(b, 6, random() % 12, 2);
			}
			pad.Say(ports[random() % 7], b);
		}
		std::this_thread::sleep_for(100ms);
		CHECK(Until([&] { return s.Ready() && s.Latest(in); }), "still there");
	}

	// Far away: what is sent faster than the air carries is lost, and every picture that needs something lost is asked for
	// again. The conversation must find the speed that works, with pictures that fit, and go back up when it is near again.
	void FarAway()
	{
		AirSpeed speed;
		int64_t at = 1000000;
		CHECK(!speed.Lost(at, -80) && speed.Step() == 0, "one loss is nothing");
		CHECK(!speed.Lost(at += 5000000, -80) && speed.Step() == 0, "nor another one much later");
		CHECK(speed.Lost(at += 1000000, -80) && speed.Step() == 1, "two close together");
		CHECK(!speed.Lost(at += 50000, -80), "from before the change");
		for (int i = 0; i < 20; ++i)
			speed.Lost(at += 200000, -80);
		CHECK(speed.Step() == int(kAirSteps.size()) - 1, "down to the slowest: %d", speed.Step());
		CHECK(!speed.Calm(at + 7900000) && speed.Calm(at += 8100000) && speed.Step() == 3, "faster after a while");
		speed.Lost(at += 1000000, -80);
		CHECK(speed.Lost(at += 1000000, -80) && speed.Step() == 4, "which was too fast");
		CHECK(!speed.Calm(at + 15900000) && speed.Calm(at += 16100000), "so the next try takes longer");
		for (int i = 0; i < 3; ++i)
			CHECK(speed.Calm(at += 16100000), "up again %d", i);
		CHECK(speed.Step() == 0 && !speed.Calm(at + 100000000), "to the fastest");
		for (int i = 0; i < 20; ++i)
			speed.Lost(at += 200000, -54);
		CHECK(speed.Step() == 1, "a good signal: one step, not %d", speed.Step());
		// it was carried away and is back: at once, but for a good signal that lasts
		for (int i = 0; i < 20; ++i)
			speed.Lost(at += 200000, -80);
		CHECK(!speed.Near(at += 100000, -80) && !speed.Near(at += 5000000, 0) && speed.Step() == 4, "still far away, or not known");
		CHECK(!speed.Near(at += 100000, -55) && !speed.Near(at += 900000, -55) && !speed.Near(at += 50000, -80) && !speed.Near(at += 100000, -55) && speed.Step() == 4, "near for a moment");
		CHECK(speed.Near(at += 1000000, -55) && speed.Step() == 1 && !speed.Near(at += 9000000, -55), "near for a second: %d", speed.Step());
		CHECK(speed.Calm(at) && speed.Step() == 0, "and the last step as ever");

		Pad pad;
		pad.carries = 2; // MCS 3 and faster are lost
		pad.session->Connected(true);
		CHECK(Until([&] { return pad.session->Ready(); }), "ready");
		std::vector<uint8_t> rgba(854 * 480 * 4);
		std::mt19937 random(3);
		std::atomic<bool> use{false};
		std::atomic<bool> stop{false}, over{false};
		std::thread game([&] { // a busy picture: coloured blocks on the move
			for (int n = 0; !over; std::this_thread::sleep_for(16ms), ++n)
			{
				if (use)
					continue;
				for (int y = 0; y < 480; ++y)
					for (int x = 0; x < 854; ++x)
					{
						const uint32_t v = uint32_t((x + n * 3) / 20 * 7919 + y / 20 * 104729);
						rgba[size_t(y * 854 + x) * 4] = uint8_t(v * 2654435761u >> 26 << 1);
						rgba[size_t(y * 854 + x) * 4 + 1] = uint8_t(v * 2246822519u >> 25);
						rgba[size_t(y * 854 + x) * 4 + 2] = uint8_t(v >> 3);
					}
				pad.session->Give(rgba.data(), 854, 480, &use);
			}
		});
		// the GamePad: asks for an IDR for as long as it cannot show anything
		std::thread eyes([&] {
			for (; !stop; std::this_thread::sleep_for(16ms))
				if (pad.lost.exchange(false))
					pad.Say(50010, {1, 0, 0, 0});
		});
		CHECK(Until([&] { return pad.step >= 3; }, 6000), "slow enough: step %d", pad.step.load());
		std::this_thread::sleep_for(500ms);
		pad.Clear();
		std::this_thread::sleep_for(1500ms);
		const std::vector<Picture> pictures = Pictures(pad.Take(50120));
		size_t biggest = 0, whole = 0, idrs = 0;
		for (const Picture& p : pictures)
		{
			biggest = std::max(biggest, p.bytes.size());
			whole += p.whole;
			idrs += p.idr;
		}
		std::printf("far away: step %d, %zu pictures in 1.5 s (%zu IDRs), the biggest %zu bytes\n", pad.step.load(), whole, idrs, biggest);
		CHECK(pad.step == 3 && whole > 12 && idrs <= 1, "the picture is there: %zu, %zu IDRs", whole, idrs);
		CHECK(biggest <= kAirSteps[3].mostIdr, "and small: %zu", biggest);
		const Session::Stats stats = pad.session->TakeStats();
		CHECK(stats.mcs == 2 && stats.slowest == 2 && stats.changes == 3 && stats.signal == -83 && stats.weakest == -83, "the counts: %d %d %d %d %d", stats.mcs, stats.slowest, stats.changes, stats.signal, stats.weakest);
		pad.carries = 7;
		pad.signal = -50;
		CHECK(Until([&] { return pad.step <= 1; }, 2500), "near again, at once: step %d", pad.step.load());
		CHECK(Until([&] { return pad.step == 0; }, 60000), "near again: step %d", pad.step.load());
		// The GamePad asks in every picture until it shows the IDR, two pictures after it came: that is no reason for another.
		// One that is lost is answered with another, and those that do not help come further apart.
		stop = true;
		eyes.join();
		const auto asks = [&](int ms) {
			pad.Clear();
			for (const int64_t end = NowUs() + ms * 1000; NowUs() < end; std::this_thread::sleep_for(16ms))
				pad.Say(50010, {1, 0, 0, 0});
			std::this_thread::sleep_for(100ms);
			return std::ranges::count_if(Pictures(pad.Take(50120)), [](const Picture& p) { return p.idr; });
		};
		CHECK(asks(90) == 1, "one IDR while it is being shown");
		std::this_thread::sleep_for(400ms);
		const auto many = asks(1500);
		CHECK(many >= 3 && many <= 6, "%d IDRs in a second and a half", int(many));
		over = true;
		game.join();
		pad.session->Withdraw();
	}

	void Unanswered()
	{
		Pad pad;
		pad.answer = false;
		pad.session->Connected(true);
		std::this_thread::sleep_for(2300ms);
		const std::vector<Packet> asked = pad.Take(50123);
		CHECK(asked.size() == 3 && asked[0].bytes == asked[1].bytes && asked[1].bytes == asked[2].bytes, "%zu times the same question", asked.size());
		if (asked.size() > 1)
			CHECK(std::abs(asked[1].tsf - asked[0].tsf - 1000000) < 100000, "a second apart");
		CHECK(!pad.session->Ready() && pad.Take(50120).empty() && pad.Take(50121).empty(), "nothing without an answer");
		pad.answer = true;
		CHECK(Until([&] { return pad.session->Ready(); }), "the late answer is taken");
		CHECK(Until([&] { return pad.Take(50123).size() >= 8; }, 3000), "and it goes on");
		// the keep-alive gives the GamePad its own settings back
		for (const Packet& p : pad.Take(50123))
			if (Le16(p.bytes, 0) == 0 && Le16(p.bytes, 2) == 1 && p.bytes[8] == 1)
			{
				Bytes should(56);
				should[2] = 1;
				should[4] = 48;
				should[6] = p.bytes[6];
				should[7] = p.bytes[7];
				should[8] = 1;
				should[12] = 1;
				Put(should, 14, 0x1234, 2);
				Put(should, 16, 0x5678, 2);
				Put(should, 20, 16000, 2);
				should[24] = 9;
				should[25] = 1;
				CHECK(p.bytes == should, "the keep-alive");
				return;
			}
		CHECK(false, "no keep-alive");
	}

	void Ends() // at any moment
	{
		std::vector<uint8_t> rgba(854 * 480 * 4, 99);
		for (int i = 0; i < 12; ++i)
		{
			std::atomic<bool> use{false};
			{
				Pad pad;
				pad.session->Connected(true);
				if (i % 3)
					Until([&] { return pad.session->Ready(); });
				pad.session->Give(rgba.data(), 854, 480, &use);
				std::this_thread::sleep_for(std::chrono::microseconds(i * 1700));
			}
			CHECK(!use, "given back at the end");
		}
	}
}

int main()
{
	const std::string where = (std::filesystem::temp_directory_path() / ("gamepad-session-" + std::to_string(getpid()))).string();
	std::filesystem::create_directory(where);
	InputTest();
	Conversation(where);
	FarAway();
	Unanswered();
	Ends();
	std::filesystem::remove_all(where);
	std::printf("gamepad_session_test: %u checks, %u failed\n", g_checks, g_failed);
	return g_failed ? 1 : 0;
}
