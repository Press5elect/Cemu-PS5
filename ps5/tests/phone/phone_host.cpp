// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Phone GamePad on the PC: the title's own server (src/platform/ps5/phone) with a game's place
// taken by a moving test picture at 60 a second, driven by commands on the standard input and read by
// run-phone-test.js, which opens the page in a real browser.
//
//   phone_host --touch              the touch queue's own checks
//   phone_host PORT KEY             commands, a line each: state N | still 0|1 | key K | touch | stats | quit
// The test picture: moving stripes and noise, with the picture's number in 16 black and white squares along
// the top, so the test can read from the phone's screen which picture is shown.

#include "phone/PhoneServer.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <iostream>
#include <sstream>

using namespace ps5::phone;

static uint64_t NowUs()
{
	return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}

static int TouchChecks()
{
	int failed = 0;
	auto check = [&](bool ok, const char* what) {
		std::printf("phone: touch: %s: %s\n", what, ok ? "passed" : "FAILED");
		failed += !ok;
	};
	{
		TouchQueue q;
		q.Down(.25f, .5f);
		q.Up(); // both before the game looks once
		uint64_t t = 1000000;
		const TouchPoint a = q.Get(t);
		check(a.down && a.x == .25f && a.y == .5f, "a tap shorter than a picture is seen");
		check(q.Get(t + 49000).down && !q.Get(t + 50000).down, "and held for 50 ms, then let go");
	}
	{
		TouchQueue q;
		q.Down(.1f, .1f);
		q.Up();
		q.Down(.9f, .9f);
		uint64_t t = 1000000;
		q.Get(t);
		const TouchPoint gap = q.Get(t + 60000);
		check(!gap.down, "two quick taps have a release between them");
		const TouchPoint second = q.Get(t + 120000);
		check(second.down && second.x == .9f, "and the second is where it was made");
	}
	{
		TouchQueue q;
		q.Down(0.f, 0.f);
		for (int i = 1; i <= 1000; ++i)
			q.Down(i / 1000.f, .5f);
		const TouchPoint end = q.Get(1000000);
		check(end.down && end.x == 1.f, "a drag ends where the finger is");
		q.Up();
		check(!q.Get(1100000).down, "a long drag's release is not lost");
	}
	{
		TouchQueue q;
		for (int i = 0; i < 100; ++i)
		{
			q.Down(.5f, .5f);
			q.Up();
		}
		TouchPoint p;
		for (uint64_t t = 1000000; t < 4000000; t += 10000)
			p = q.Get(t);
		check(!p.down, "a hundred taps at once end let go");
	}
	{
		TouchOwner o;
		using W = TouchOwner::Who;
		check(o.Update(true, false) == W::Pad && o.Update(true, true) == W::Pad && o.Update(false, true) == W::Phone && o.Update(true, true) == W::Phone &&
				  o.Update(false, false) == W::None,
			  "the one touched first has it until it is let go");
	}
	return failed ? 1 : 0;
}

int main(int argc, char** argv)
{
	if (argc == 2 && std::strcmp(argv[1], "--touch") == 0)
		return TouchChecks();
	if (argc != 3)
		return 2;
	std::setvbuf(stdout, nullptr, _IOLBF, 0);
	Server server([](const char* line) { std::printf("log %s\n", line); });
	if (!server.Start(std::atoi(argv[1]), argv[2]))
		return 1;
	std::atomic<bool> quit{false}, still{false};
	std::atomic<uint64_t> asked{0}, made{0};
	std::thread game([&] {
		struct Slot
		{
			std::vector<uint8_t> rgba = std::vector<uint8_t>(kPictureWidth * kPictureHeight * 4, 255);
			std::atomic<bool> inUse{false};
		} slots[3];
		uint32_t n = 0;
		auto next = std::chrono::steady_clock::now();
		while (!quit.load())
		{
			next += std::chrono::microseconds(16667);
			std::this_thread::sleep_until(next);
			if (!still.load())
				++n;
			++asked;
			if (!server.WantPicture())
				continue;
			for (Slot& s : slots)
			{
				if (s.inUse.load())
					continue;
				uint32_t noise = 12345;
				for (int y = 0; y < kPictureHeight; ++y)
					for (int x = 0; x < kPictureWidth; ++x)
					{
						uint8_t* p = &s.rgba[static_cast<size_t>(y * kPictureWidth + x) * 4];
						if (y < 40)
						{
							const int bit = x * 16 / kPictureWidth;
							p[0] = p[1] = p[2] = n >> bit & 1 ? 255 : 0;
							continue;
						}
						noise = noise * 1664525 + 1013904223;
						const int grain = (x / 90 + y / 90) % 3 == 0 ? noise >> 27 : 0;
						p[0] = static_cast<uint8_t>(x + n * 3) / 2 + grain;
						p[1] = static_cast<uint8_t>(y * 2 + n) / 2 + grain;
						p[2] = static_cast<uint8_t>((x ^ y) + n * 2) / 2 + grain;
					}
				server.Give(s.rgba.data(), kPictureWidth, kPictureHeight, &s.inUse);
				++made;
				break;
			}
		}
		server.Withdraw();
	});
	std::string line;
	while (std::getline(std::cin, line))
	{
		std::istringstream in(line);
		std::string what;
		in >> what;
		if (what == "state")
		{
			int s = 0;
			in >> s;
			server.SetState(static_cast<GameState>(s));
			std::printf("ok\n");
		}
		else if (what == "still")
		{
			int s = 0;
			in >> s;
			still.store(s != 0);
			std::printf("ok\n");
		}
		else if (what == "key")
		{
			std::string key;
			in >> key;
			server.SetKey(key);
			std::printf("ok\n");
		}
		else if (what == "touch")
		{
			const TouchPoint p = server.Touch().Get(NowUs());
			std::printf("touch %d %.4f %.4f\n", p.down, p.x, p.y);
		}
		else if (what == "stats")
		{
			timespec cpu{};
			clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &cpu);
			const Stats s = server.TakeStats();
			std::printf("stats sent=%llu same=%llu bytes=%llu touches=%llu encode=%.3f shown=%.3f worst=%.3f seconds=%.3f asked=%llu made=%llu cpu=%.3f connected=%d\n",
						(unsigned long long)s.sent, (unsigned long long)s.same, (unsigned long long)s.bytes, (unsigned long long)s.touches, s.encodeMs, s.shownMs, s.shownWorstMs,
						s.seconds, (unsigned long long)asked.exchange(0), (unsigned long long)made.exchange(0), cpu.tv_sec + cpu.tv_nsec / 1e9, server.Connected());
		}
		else if (what == "quit")
			break;
	}
	quit.store(true);
	game.join();
	server.Stop();
	std::printf("ended\n");
	return 0;
}
