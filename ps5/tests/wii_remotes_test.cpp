// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - real Wii Remotes on the PC: the Bluetooth host (input/bluetooth/RemoteHost), the places and the USB side
// (input/WiiRemotes, input/WiiRemoteRadio, usb/UsbBus) against a made-up controller and made-up Remotes (FakeBluetooth.h).
// The first part has a clock of its own; the second one the threads and real time.
#include "FakeBluetooth.h"
#include "input/WiiRemotesInternal.h"

#include <cstdio>
#include <functional>

using namespace ps5::test;
using ps5::bluetooth::Bond;
using ps5::bluetooth::RemoteHost;
using ps5::input::RadioState;
using ps5::input::WiiRemotes;
using Mode = FakeRemote::Mode;

namespace
{
	int s_checks = 0, s_failed = 0;
	void Check(bool ok, const std::string& what)
	{
		++s_checks;
		if (ok)
			return;
		++s_failed;
		std::printf("FAIL %s\n", what.c_str());
	}

	// The host and the controller without USB or threads
	struct Rig
	{
		FakeController controller;
		int64_t now = 1000;
		std::vector<Bond> saved;
		unsigned saves = 0, came = 0, left = 0, reports = 0;
		std::array<bool, 4> there{};
		Bytes last;
		std::vector<std::string> log;
		std::unique_ptr<RemoteHost> host;

		void Begin(RemoteHost::Kind kind = RemoteHost::Kind::Own, std::vector<Bond> bonds = {})
		{
			controller.shared = kind == RemoteHost::Kind::Shared;
			RemoteHost::Hooks hooks;
			hooks.came = [this](int place) { ++came, there[static_cast<size_t>(place)] = true; };
			hooks.left = [this](int place, const char*) { ++left, there[static_cast<size_t>(place)] = false; };
			hooks.report = [this](int, const uint8_t* r, size_t n) { ++reports, last.assign(r, r + n); };
			hooks.bonds = [this](const std::vector<Bond>& b) { ++saves, saved = b; };
			hooks.log = [this](const std::string& line) { log.push_back(line); };
			host = std::make_unique<RemoteHost>(kind, std::move(bonds), std::move(hooks), now);
		}
		bool Taken() { return controller.shared && static_cast<int>(controller.random() % 100) < controller.takenPercent; }
		void Step()
		{
			now += 2;
			controller.Tick(now);
			while (!controller.events.empty())
			{
				const Bytes e = controller.events.front();
				controller.events.pop_front();
				if (!Taken())
					host->Event(e.data(), e.size(), now);
			}
			while (!controller.data.empty())
			{
				const Bytes d = controller.data.front();
				controller.data.pop_front();
				if (!Taken())
					host->Data(d.data(), d.size(), now);
			}
			host->Tick(now);
			for (RemoteHost::Packet p; host->Next(p);)
				p.command ? controller.Command(p.bytes, now) : controller.Data(p.bytes, now);
		}
		void Run(int ms)
		{
			for (const int64_t end = now + ms; now < end;)
				Step();
		}
		bool Until(const std::function<bool()>& done, int ms)
		{
			for (const int64_t end = now + ms; now < end && !done();)
				Step();
			return done();
		}
		void Clean(const char* what)
		{
			for (const auto& v : controller.violations)
				Check(false, std::string(what) + ": " + v);
		}
		bool Said(const char* text)
		{
			return std::any_of(log.begin(), log.end(), [&](const std::string& l) { return l.find(text) != std::string::npos; });
		}
		bool Continuous(int place)
		{
			const uint8_t r[] = {0x12, 0x04, 0x31};
			return host->Send(place, r, 3);
		}
	};

	void Pairing()
	{
		Rig r;
		r.Begin();
		Check(r.Until([&] { return r.host->Now() == RemoteHost::State::Ready; }, 500), "an adapter is ready");
		r.Run(20);
		Check(r.controller.scan == 2, "it can be called and not found");
		FakeRemote& a = r.controller.Add(0x10);
		r.Run(3000);
		Check(r.controller.commands[0x0401] == 0, "nothing is searched before the player asks");
		r.host->Search(true, r.now);
		r.Run(7000);
		Check(r.came == 0 && r.controller.commands[0x0401] >= 2, "nobody answers: the search goes on");
		a.mode = Mode::Sync;
		Check(r.Until([&] { return r.came == 1; }, 8000), "SYNC: it is connected");
		Check(r.saves == 1 && r.saved.size() == 1 && r.saved[0].place == 0 && Bytes(r.saved[0].key.begin(), r.saved[0].key.end()) == a.keys[r.controller.address], "and its key is kept, once");
		Check(!r.controller.inquiry && r.host->SearchState() == RemoteHost::Progress::Connected && r.host->SearchPlace() == 0, "the search is over");
		Check(r.controller.commands[0x0405] == 1, "it was called once");
		// reports, both ways
		Check(r.Continuous(0), "a report is taken");
		a.buttons = 0x0800;
		r.Run(1000);
		Check(r.reports > 80 && r.last.size() == 6 && r.last[0] == 0x31 && r.last[2] == 0x08, "its reports come, the id first");
		const uint8_t light[] = {0x11, 0x20};
		(void)r.host->Send(0, light, 2);
		r.Run(20);
		Check(a.leds == 2, "its lights");
		// switched off, and any button again
		a.mode = Mode::Off;
		r.controller.SwitchOff(a);
		r.Run(20);
		Check(r.left == 1 && !r.host->Connected(0), "switched off");
		const uint8_t late[] = {0x11, 0x10};
		Check(!r.host->Send(0, late, 2), "nothing can be sent to one that is gone");
		r.Run(500);
		r.controller.PressAny(a, r.now);
		Check(r.Until([&] { return r.came == 2; }, 3000), "a button: it is back");
		Check(r.saves == 1, "the same key is not written again");
		Check(r.Said("step by step"), "the log says how it came");
		for (const auto& line : r.log)
			if (line.find("step by step") != std::string::npos)
				std::printf("%s\n", line.c_str());
		Check(r.controller.commands[0x040D] == 1, "without a PIN");
		// Cemu ends
		r.host->Close(r.now);
		const int64_t from = r.now;
		Check(r.Until([&] { return r.host->Now() == RemoteHost::State::Closed; }, 700), "the end");
		Check(r.now - from < 500 && !a.handle && r.controller.scan == 0, "in time, with the Remote switched off");
		r.Clean("pairing");

		// the next start: the key from the file
		Rig s;
		s.controller.Add(0x10).keys = a.keys;
		s.Begin(RemoteHost::Kind::Own, r.saved);
		s.Run(300);
		s.controller.PressAny(*s.controller.remotes[0], s.now);
		Check(s.Until([&] { return s.came == 1; }, 3000), "after a new start a button connects it");
		s.host->Forget(0);
		s.Run(100);
		Check(s.left == 1 && s.saves == 1 && s.saved.empty(), "forgotten");
		s.controller.PressAny(*s.controller.remotes[0], s.now);
		s.Run(1000);
		Check(s.came == 1 && s.controller.rejected == 1, "and refused when it calls");
		// another adapter: its keys are not this one's
		Rig t;
		t.controller.address[0] = 0x67;
		t.controller.Add(0x10).keys[t.controller.address] = Bytes(16, 1);
		t.Begin(RemoteHost::Kind::Own, r.saved);
		t.Run(300);
		t.controller.PressAny(*t.controller.remotes[0], t.now);
		t.Run(1000);
		Check(t.came == 0, "a key of another adapter is not used");
		// it opens its channels itself: ours must not come between, and what it says is heard
		for (const auto crossed : {FakeRemote::Crossed::Two, FakeRemote::Crossed::Refused})
		{
			Rig c;
			FakeRemote& b = c.controller.Add(0x10);
			b.keys = a.keys;
			b.crossed = crossed;
			c.Begin(RemoteHost::Kind::Own, r.saved);
			c.Run(300);
			c.controller.PressAny(b, c.now);
			Check(c.Until([&] { return c.came == 1; }, 3000), "one that opens its channels itself is connected");
			(void)c.Continuous(0);
			c.Run(500);
			Check(b.crossings == 0, "without a request of ours in between");
			Check(c.reports > 30, "and its buttons are heard (" + std::to_string(c.reports) + ")");
		}
		// its channels and its key at the same time, in every order: the links' news and their data come on two endpoints
		for (const auto crossed : {FakeRemote::Crossed::Merged, FakeRemote::Crossed::Two, FakeRemote::Crossed::Refused})
			for (const int opens : {52, 80, 120, 300, 900})
				for (const int key : {20, 100, 400})
					for (const int late : {0, 60})
					{
						Rig c;
						FakeRemote& b = c.controller.Add(0x10);
						b.keys = a.keys;
						b.crossed = crossed;
						b.opensAfter = opens;
						c.controller.keyTakes = key;
						c.controller.newsLate = late;
						c.Begin(RemoteHost::Kind::Own, r.saved);
						c.Run(300);
						for (int again = 1; again <= 2; ++again) // and once more after it was switched off
						{
							const std::string which = " (its channels after " + std::to_string(opens) + " ms, its key after " + std::to_string(key) + ", the news " + std::to_string(late) + " late, call " + std::to_string(again) + ")";
							c.controller.PressAny(b, c.now);
							const bool came = c.Until([&] { return c.came == again; }, 3000);
							const int before = static_cast<int>(c.reports);
							if (came)
								(void)c.Continuous(0);
							c.Run(500);
							if (!came || static_cast<int>(c.reports) - before < 30 || b.crossings)
								Check(false, "a Remote that calls is back and heard" + which);
							c.controller.SwitchOff(b);
							c.Run(500);
						}
						Check(c.came == 2, "a Remote that calls is back, twice");
					}
		{
			// connected, and it says nothing to what it is asked
			Rig c;
			FakeRemote& b = c.controller.Add(0x10);
			b.keys = a.keys;
			c.Begin(RemoteHost::Kind::Own, r.saved);
			c.Run(300);
			c.controller.PressAny(b, c.now);
			Check(c.Until([&] { return c.came == 1; }, 3000), "one that will say nothing is connected");
			c.Run(6000);
			Check(c.left == 0, "not asked anything it may be silent");
			(void)c.host->Send(0, late, 2);
			c.Run(5000);
			Check(c.left == 1 && !b.handle && c.saves == 0, "asked and silent: let go, and still paired");
			c.controller.PressAny(b, c.now);
			Check(c.Until([&] { return c.came == 2; }, 3000), "the next button brings it back");
		}
		// it has forgotten the key
		Rig u;
		u.controller.Add(0x10).keys[u.controller.address] = Bytes(16, 9);
		u.Begin(RemoteHost::Kind::Own, r.saved);
		u.Run(300);
		u.controller.PressAny(*u.controller.remotes[0], u.now);
		u.Run(2000);
		Check(u.came == 0 && u.saved.empty() && u.saves == 1 && u.Said("paired again"), "a key it does not know is dropped");
	}

	void Pins()
	{
		{
			Rig r;
			r.Begin();
			FakeRemote& a = r.controller.Add(0x11);
			a.mode = Mode::Guest;
			a.plus = true;
			a.cls = 0x000508;
			a.name = "Nintendo RVL-CNT-01-TR";
			r.Run(100);
			r.host->Search(true, r.now);
			Check(r.Until([&] { return r.came == 1; }, 18000), "1 and 2 held: connected within the 20 s it can be found");
			Check(r.saves == 0 && r.controller.commands[0x0405] == 2, "for this time only, on the second PIN");
			r.Clean("1 and 2");
		}
		{
			Rig r;
			r.Begin();
			FakeRemote& a = r.controller.Add(0x12);
			a.mode = Mode::Guest;
			a.openPins = true;
			r.Run(100);
			r.host->Search(true, r.now);
			Check(r.Until([&] { return r.came == 1; }, 20000), "an old one that takes no PIN is connected without");
			r.Clean("no PIN");
		}
		{
			Rig r;
			r.Begin();
			FakeRemote& a = r.controller.Add(0x13);
			a.mode = Mode::Sync;
			a.stubborn = a.plus = true;
			r.Run(100);
			r.host->Search(true, r.now);
			r.Run(70000);
			Check(r.came == 0 && r.host->SearchState() == RemoteHost::Progress::Refused, "every PIN refused: the player is told");
			Check(r.controller.commands[0x0405] == 4, "after four tries");
			Check(!a.handle && !r.host->AnyLink(), "and nothing of it is left");
		}
		{
			Rig r;
			r.Begin();
			FakeRemote& board = r.controller.Add(0x14);
			board.mode = Mode::Sync;
			board.name = "Nintendo RVL-WBC-01";
			FakeRemote& pad = r.controller.Add(0x15);
			pad.mode = Mode::Sync;
			pad.cls = 0x002508;
			pad.name = "Wireless Controller";
			r.Run(100);
			r.host->Search(true, r.now);
			r.Run(65000);
			Check(r.controller.commands[0x0405] == 0 && r.host->SearchState() == RemoteHost::Progress::NotFound, "other devices are left alone");
			Check(r.controller.commands[0x0419] == 1, "only what has a Remote's class is asked for its name");
		}
	}

	void Four()
	{
		Rig r;
		r.Begin();
		r.Run(100);
		for (uint8_t i = 0; i < 5; ++i)
		{
			r.controller.Add(static_cast<uint8_t>(0x20 + i)).mode = Mode::Sync;
			r.host->Search(true, r.now);
			(void)r.Until([&] { return r.came == i + 1u || r.host->SearchState() == RemoteHost::Progress::Full; }, 20000);
			if (i < 4)
				Check(r.host->SearchPlace() == i && r.Continuous(i), "Remote " + std::to_string(i + 1) + " has the next place");
		}
		Check(r.came == 4 && r.host->SearchState() == RemoteHost::Progress::Full, "a fifth one has no place");
		r.reports = 0;
		r.Run(1000);
		Check(r.reports > 350, "four at once, a hundred reports a second each");
		// each comes back to its place, whatever the order
		for (auto& remote : r.controller.remotes)
			remote->mode = Mode::Off, r.controller.SwitchOff(*remote);
		r.Run(100);
		Check(r.left == 4, "all switched off");
		r.controller.PressAny(*r.controller.remotes[2], r.now);
		r.Run(2000);
		Check(r.there[2] && !r.there[0], "the third is the third again");
		r.Clean("four");
	}

	// A firmware file with programs for the cuts 0 and 1, the second of `length` bytes.
	Bytes Firmware(size_t length, uint8_t project, Bytes& program)
	{
		Bytes f{'R', 'e', 'a', 'l', 't', 'e', 'c', 'h', 0x22, 0xD9, 0xC6, 0xDF, 2, 0, 1, 0, 2, 0, 64, 0, static_cast<uint8_t>(length), static_cast<uint8_t>(length >> 8), 48, 0, 0, 0, 112, 0, 0, 0};
		f.resize(48, 0);
		f.insert(f.end(), 64, 0xEE);
		program.clear();
		for (size_t i = 0; i < length; ++i)
			program.push_back(static_cast<uint8_t>(i * 7 + i / 256));
		f.insert(f.end(), program.begin(), program.end());
		std::copy_n(f.begin() + 8, 4, program.end() - 4);
		// from the end: one entry of another kind, then the project
		f.insert(f.end(), {0xFF, project, 1, 0, 9, 9, 2, 5, 0x51, 0x04, 0xFD, 0x77});
		return f;
	}

	void Realtek(FakeController& c)
	{
		c.maker = 0x005D;
		c.hci = 0x0A;
		c.revision = 0x000B;
		c.subversion = 0x8761;
		c.cut = 1;
	}

	void RealtekChips()
	{
		using State = RemoteHost::State;
		namespace realtek = ps5::bluetooth::realtek;
		const Bytes configuration{0x55, 0xAB, 0x23, 0x87, 0, 0};
		// lengths around a full last piece, and more than 0x80 pieces
		for (const size_t length : {size_t{100}, size_t{252 * 3 - 6}, size_t{252 * 3 - 5}, size_t{252 * 127}, size_t{252 * 128}, size_t{252 * 256 + 9}})
		{
			Rig r;
			Realtek(r.controller);
			r.Begin();
			Check(r.Until([&] { return r.host->Now() == State::WantsFirmware; }, 500) && std::string(r.host->Chip()->name) == "RTL8761B", "a Realtek chip asks for its firmware");
			r.Run(3000);
			Check(r.host->Now() == State::WantsFirmware && r.controller.scan == 0 && r.controller.pieces == 0, "and waits for it");
			r.controller.commands.clear();
			Bytes program;
			const Bytes file = Firmware(length, 14, program);
			r.host->Load(file, configuration, r.now);
			Check(r.host->Now() == State::Loading, "it is on its way");
			Check(r.Until([&] { return r.host->Now() == State::Ready; }, 5000), "loaded: ready");
			program.insert(program.end(), configuration.begin(), configuration.end());
			Check(r.controller.firmware == program, "the cut's program, the version at its end, and the configuration, " + std::to_string(length));
			Check(r.controller.commands[0x0C03] == 1 && r.controller.commands[0x1001] == 1, "then it is set up anew");
			r.controller.Add(0x10).mode = Mode::Sync;
			r.host->Search(true, r.now);
			Check(r.Until([&] { return r.came == 1; }, 8000), "and a Remote is paired with it");
			r.Clean("Realtek");
		}
		// Cemu starts again, and the adapter had power all the time: the firmware is thrown out and loaded anew. One that was left
		// from an earlier run can stop sending to a Remote; the last one stays as it is and has to do.
		for (const bool keeps : {false, true})
		{
			Rig r;
			Realtek(r.controller);
			r.controller.revision = 0xDFC6, r.controller.subversion = 0xD922, r.controller.worn = !keeps, r.controller.keepsIt = keeps;
			r.Begin();
			if (!keeps)
			{
				Check(r.Until([&] { return r.host->Now() == State::WantsFirmware; }, 800), "a firmware from an earlier start: back to the ROM");
				Bytes program;
				r.host->Load(Firmware(2000, 14, program), configuration, r.now);
			}
			Check(r.Until([&] { return r.host->Now() == State::Ready; }, 1500) && r.controller.commands[0xFC66] == 1, "ready, asked once");
			Check((r.controller.pieces == 0) == keeps, "loaded anew, unless the chip keeps what it has");
			FakeRemote& a = r.controller.Add(0x10);
			a.mode = Mode::Sync;
			r.host->Search(true, r.now);
			Check(r.Until([&] { return r.came == 1; }, 8000) && r.Continuous(0), "a Remote is paired and sends its reports");
			r.Run(300);
			const uint8_t light[] = {0x11, 0x40};
			(void)r.host->Send(0, light, 2);
			r.Run(30);
			Check(a.leds == 4, "and still takes what is sent to it");
			r.Run(2500);
			Check(r.Said("packets sent to it") && r.controller.commands[0x0807] == 1, "the log counts them; it is given its turns");
			const unsigned resets = r.controller.commands[0x0C03];
			r.host->Close(r.now);
			Check(r.Until([&] { return r.host->Now() == State::Closed; }, 600) && r.controller.commands[0x0C03] == resets + 1, "at the end the chip is reset");
			r.Clean("Realtek, loaded before");
		}
		{
			Rig r;
			Realtek(r.controller);
			r.controller.revision = 0x000E, r.controller.hci = 0x0C;
			r.Begin();
			Check(r.Until([&] { return r.host->Now() == State::WantsFirmware; }, 500) && std::string(r.host->Chip()->name) == "RTL8761C", "the RTL8761C is another one");
		}
		{
			Rig r;
			Realtek(r.controller);
			r.controller.subversion = 0x8852;
			r.Begin();
			r.Run(500);
			Check(r.host->Now() == State::NeedsFirmware && r.controller.commands[0xFC6D] == 0, "a Realtek chip that is not known says so");
		}
		const auto refused = [&](const char* what, int time, const std::function<void(FakeController&, Bytes&)>& change) {
			Rig r;
			Realtek(r.controller);
			Bytes program, file = Firmware(2000, 14, program);
			change(r.controller, file);
			r.Begin();
			r.Run(100);
			r.host->Load(file, configuration, r.now);
			r.Run(time);
			Check(r.host->Now() == State::Silent && r.Said("could not be loaded"), what);
			const auto before = r.controller.commands;
			r.Run(3000);
			Check(before == r.controller.commands, std::string(what) + ": nothing more is sent");
			r.Clean(what);
		};
		refused("a refused piece", 500, [](FakeController& c, Bytes&) { c.refusePiece = 3; });
		refused("no answer to a piece", 11000, [](FakeController& c, Bytes&) { c.deafToPieces = true; });
		refused("a cut without a program", 100, [](FakeController& c, Bytes&) { c.cut = 7; });
		refused("still the ROM after it", 500, [](FakeController& c, Bytes&) { c.loaded = {0x000B, 0x8761}; });
		refused("a file of another project", 100, [](FakeController&, Bytes& f) { f[f.size() - 11] = 51; });
		refused("no firmware file", 100, [](FakeController&, Bytes& f) { f[0] = 'r'; });
		refused("an empty file", 100, [](FakeController&, Bytes& f) { f.clear(); });
		{
			Rig r;
			Realtek(r.controller);
			r.Begin();
			r.Run(100);
			Bytes program;
			r.host->Load(Firmware(252 * 200, 14, program), configuration, r.now);
			r.Run(20);
			r.host->Close(r.now);
			Check(r.Until([&] { return r.host->Now() == State::Closed; }, 600), "Cemu ends while it loads");
		}
		// files of no sense: no read beyond them (the sanitizer), and nothing but a program or a reason
		std::mt19937 random{7};
		const realtek::Chip* chip = realtek::Find(0x8761, 0x000B, 0x0A);
		for (int i = 0; i < 20000; ++i)
		{
			Bytes program, f = Firmware(300, 14, program);
			const size_t head = 48, tail = 12;
			for (int n = random() % 4; n >= 0; --n)
				f[random() % 2 ? 8 + random() % (head - 8) : f.size() - 4 - random() % tail] = static_cast<uint8_t>(random());
			if (random() % 4 == 0)
				f.erase(f.begin() + static_cast<std::ptrdiff_t>(14 + random() % (f.size() - 18)), f.end() - 4);
			std::string why;
			const Bytes got = realtek::Program(*chip, static_cast<uint8_t>(random() % 3), f, configuration, why);
			if (got.empty() == why.empty())
			{
				Check(false, "a bad file: a program or a reason");
				break;
			}
		}
	}

	void Trouble()
	{
		{
			Rig r;
			r.controller.maker = 0x0046;
			r.Begin();
			r.Run(500);
			Check(r.host->Now() == RemoteHost::State::NeedsFirmware, "an adapter that wants firmware says so");
		}
		{
			Rig r;
			r.controller.mute = true;
			r.Begin();
			r.Run(15000);
			Check(r.host->Now() == RemoteHost::State::Silent, "one that does not answer is given up");
		}
		{
			// it stops answering in the middle of everything: the end still comes
			Rig r;
			r.Begin();
			r.controller.Add(0x30).mode = Mode::Sync;
			r.Run(100);
			r.host->Search(true, r.now);
			(void)r.Until([&] { return r.came == 1; }, 9000);
			r.controller.mute = true;
			r.host->Close(r.now);
			Check(r.Until([&] { return r.host->Now() == RemoteHost::State::Closed; }, 600), "the end does not wait for a controller that is stuck");
		}
	}

	// The console's chip: a DualSense's link is on it, and the system's driver takes a part of everything
	void Shared()
	{
		unsigned connected = 0, bonded = 0, back = 0, runs = 40;
		for (unsigned seed = 1; seed <= runs; ++seed)
		{
			Rig r;
			r.controller.random.seed(seed);
			r.controller.takenPercent = seed <= 10 ? 0 : 25;
			r.Begin(RemoteHost::Kind::Shared);
			FakeRemote& a = r.controller.Add(0x40);
			const auto dualSense = [&] {
				// what the system's own device does meanwhile
				if (r.now % 10 == 0)
				{
					Bytes d{0x32, 0x20, 8, 0, 4, 0, 0x41, 0, 0xA1, 0x31, 1, 2};
					r.controller.data.push_back(d);
					r.controller.Event(0x13, {1, 0x32, 0, 1, 0});
				}
				if (r.now % 500 == 0)
				{
					r.controller.Call(r.controller.dualSense, 0x002508);
					Bytes key(r.controller.dualSense.begin(), r.controller.dualSense.end());
					r.controller.Event(0x17, key);
					r.controller.Event(0x16, key);
					r.controller.Event(0x06, {0, 0x32, 0});
					r.controller.Event(0x0E, {1, 0x03, 0x0C, 0});
				}
			};
			const auto run = [&](const std::function<bool()>& done, int ms) {
				for (const int64_t end = r.now + ms; r.now < end && !done();)
				{
					dualSense();
					r.Step();
				}
				return done();
			};
			(void)run([&] { return r.host->Now() == RemoteHost::State::Ready; }, 6000);
			if (r.host->Now() != RemoteHost::State::Ready)
				continue;
			bool ok = false;
			for (int tries = 0; tries < 4 && !ok; ++tries)
			{
				a.mode = Mode::Sync;
				r.host->Search(true, r.now);
				ok = run([&] { return r.came >= 1; }, 62000);
				if (!ok) // the player lets go and presses SYNC again
					r.controller.SwitchOff(a), run([] { return false; }, 1000);
			}
			connected += ok;
			if (seed <= 10)
				Check(ok, "the console's chip, nothing lost: connected");
			if (ok)
			{
				(void)r.Continuous(0);
				run([] { return false; }, 100);
				(void)r.Continuous(0);
				r.reports = 0;
				run([] { return false; }, 2000);
				Check(r.reports > 100 || r.left, "its reports come, some are lost");
				// its end may not be told
				a.mode = Mode::Off;
				r.controller.SwitchOff(a);
				Check(run([&] { return r.left >= 1; }, 7000), "one that is switched off is noticed, told or not");
				if (r.saved.empty()) // its key was among the lost
					continue;
				++bonded;
				for (int tries = 0; tries < 6 && r.came < 2; ++tries)
				{
					r.controller.PressAny(a, r.now);
					(void)run([&] { return r.came >= 2; }, 7000);
					if (r.came < 2)
						r.controller.SwitchOff(a), run([] { return false; }, 7000);
				}
				back += r.came >= 2;
			}
			Check(r.host->Counted().foreignCalls > 0 || seed > 10, "calls of others are counted");
			r.host->Close(r.now);
			Check(run([&] { return r.host->Now() == RemoteHost::State::Closed; }, 600), "the console's chip: the end is in time");
			Check(r.controller.commands[0x0C03] == 0 && r.controller.commands[0x0C1A] == 0 && r.controller.rejected == 0, "no reset, no setting, no refusal");
			r.Clean("the console's chip");
		}
		std::printf("the console's chip, a quarter of everything lost: %u of %u connected, %u of %u came back\n", connected, runs, back, bonded);
		Check(connected >= runs - 2 && bonded >= runs / 2 && back >= bonded * 3 / 4, "lost packets do not stop it"); // a try can lose its call or its handle: the next press

		// the end of our link went to the system, and the number is the DualSense's now
		Rig r;
		r.Begin(RemoteHost::Kind::Shared);
		FakeRemote& a = r.controller.Add(0x41);
		a.mode = Mode::Sync;
		r.Run(100);
		r.host->Search(true, r.now);
		(void)r.Until([&] { return r.came == 1; }, 9000);
		(void)r.Continuous(0);
		r.Run(200);
		const uint16_t handle = a.handle;
		a.handle = 0; // gone, and nobody said so
		Bytes d{static_cast<uint8_t>(handle), 0x20, 8, 0, 4, 0, 0x99, 0, 0xA1, 0x31, 1, 2};
		r.controller.data.push_back(d);
		const unsigned hangUps = r.controller.commands[0x0406];
		r.Run(50);
		Check(r.left == 1, "another device's data on our number: the link is given up");
		r.host->Close(r.now);
		r.Run(600);
		Check(r.controller.commands[0x0406] == hangUps, "without a word to whoever has it now");
	}

	void Garbage()
	{
		for (unsigned seed = 1; seed <= 60; ++seed)
		{
			Rig r;
			std::mt19937 random(seed);
			r.controller.random.seed(seed);
			r.Begin(seed % 2 ? RemoteHost::Kind::Own : RemoteHost::Kind::Shared);
			r.controller.Add(0x50).mode = Mode::Sync;
			r.Run(100);
			r.host->Search(true, r.now);
			for (int i = 0; i < 6000; ++i)
			{
				r.Step();
				const unsigned what = random() % 12;
				if (what == 0) // an event of no sense
				{
					Bytes e(2 + random() % 60);
					for (auto& b : e)
						b = static_cast<uint8_t>(random());
					static const uint8_t codes[] = {1, 2, 3, 4, 5, 6, 7, 0x0E, 0x0F, 0x13, 0x16, 0x17, 0x18, 0x22, 0x2F};
					e[0] = codes[random() % std::size(codes)];
					if (random() % 4)
						e[1] = static_cast<uint8_t>(e.size() - 2);
					if (e.size() >= 9 && random() % 2)
						std::copy(r.controller.remotes[0]->address.begin(), r.controller.remotes[0]->address.end(), e.begin() + 2 + random() % 2);
					r.host->Event(e.data(), e.size(), r.now);
				}
				else if (what == 1) // data of no sense on its own link
				{
					Bytes d(4 + random() % 60);
					for (auto& b : d)
						b = static_cast<uint8_t>(random());
					const uint16_t handle = r.controller.remotes[0]->handle;
					d[0] = static_cast<uint8_t>(handle);
					d[1] = static_cast<uint8_t>(handle >> 8 | (random() % 4) << 4);
					if (random() % 8)
						d[2] = static_cast<uint8_t>(d.size() - 4), d[3] = 0;
					if (d.size() >= 8 && random() % 4)
						d[4] = static_cast<uint8_t>(d.size() - 8), d[5] = 0, d[6] = random() % 2 ? 1 : static_cast<uint8_t>(0x40 + random() % 4), d[7] = 0;
					if (d.size() >= 12 && d[6] == 1 && random() % 4)
						d[8] = static_cast<uint8_t>(1 + random() % 12), d[10] = static_cast<uint8_t>(d.size() - 12), d[11] = 0;
					r.host->Data(d.data(), d.size(), r.now);
				}
			}
			r.controller.violations.clear(); // it answers what it was told
			r.host->Close(r.now);
			Check(r.Until([&] { return r.host->Now() == RemoteHost::State::Closed; }, 600), "garbage: the end is in time");
		}
	}

	void Pieces()
	{
		using ps5::input::EventPieces;
		std::vector<Bytes> got;
		EventPieces p(16);
		const auto feed = [&](const Bytes& b, int64_t now) { p.Piece(b.data(), b.size(), now, [&](const uint8_t* d, size_t n) { got.emplace_back(d, d + n); }); };
		Bytes longOne(2 + 40, 7);
		longOne[1] = 40;
		feed(Bytes(longOne.begin(), longOne.begin() + 16), 0);
		feed(Bytes(longOne.begin() + 16, longOne.begin() + 32), 1);
		feed(Bytes(longOne.begin() + 32, longOne.end()), 2);
		Check(got.size() == 1 && got[0] == longOne, "an event in three pieces");
		feed(Bytes(longOne.begin(), longOne.begin() + 16), 3);
		feed({0x01, 0x01, 0x00}, 4); // the rest went to the system
		feed({0x01, 0x01, 0x00}, 5);
		Check(got.size() == 2 && got[1].size() == 3 && p.dropped == 1, "a lost piece costs one event more, not the ones after it");
		feed(Bytes(longOne.begin(), longOne.begin() + 16), 6);
		Bytes full(16, 1);
		full[1] = 14;
		feed(full, 300);
		Check(got.size() == 3 && got[2] == full, "a half one is not waited for for ever");
		const Bytes cut{9, 2, 200, 0, 1, 1, 0, 0, 0, 9, 4, 0};
		Check(ps5::usb::Interfaces(cut).empty() && ps5::usb::Interfaces({0, 0, 0}).empty(), "descriptors that are cut off");
	}

	// ------------------------------------------------------------------ with the threads

	bool Wait(const std::function<bool()>& done, int ms)
	{
		for (int i = 0; i < ms / 5 && !done(); ++i)
			std::this_thread::sleep_for(std::chrono::milliseconds(5));
		return done();
	}

	void Threads()
	{
		FakeBus bus;
		FakeController controller;
		controller.Add(0x60);
		std::mutex savedLock;
		std::vector<Bond> saved;
		std::atomic<unsigned> calls{0};
		WiiRemotes remotes;
		WiiRemotes::Options options;
		options.look = 50;
		options.save = [&](const std::vector<Bond>& bonds) {
			std::scoped_lock lock(savedLock);
			saved = bonds;
		};
		bus.listError = EPERM;
		remotes.OnRemote([&] { ++calls; });
		remotes.Start(&bus, options);
		Check(Wait([&] { return remotes.Info().state == RadioState::NoAccess && remotes.Info().error == EPERM; }, 1000), "no access to /dev");
		bus.listError = 0;
		auto hub = bus.Plug("/dev/ugen0.1", 0, 0, nullptr, false);
		auto chip = bus.Plug("/dev/ugen0.2", 0x0E8D, 0x3603, nullptr);
		Check(Wait([&] { return remotes.Info().state == RadioState::NoRadio; }, 1000), "no adapter");
		{
			std::scoped_lock lock(bus.mutex);
			bus.lists = 0;
		}
		std::this_thread::sleep_for(std::chrono::milliseconds(500));
		{
			std::scoped_lock lock(bus.mutex);
			Check(bus.lists <= 11 && hub->opened == 1, "without one: a list now and then, and each device is opened once");
			Check(chip->opened == 0, "the console's own chip is not even opened");
		}
		remotes.Search(true);
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		Check(remotes.Info().state == RadioState::NoRadio, "a search without an adapter does nothing");

		auto adapter = bus.Plug("/dev/ugen1.3", 0x0A12, 0x0001, &controller);
		Check(Wait([&] { return remotes.Info().state == RadioState::Ready; }, 2000), "an adapter is plugged in");
		{
			std::scoped_lock lock(bus.mutex);
			controller.remotes[0]->mode = Mode::Sync;
		}
		remotes.Search(true);
		Check(Wait([&] { return remotes.Info().connected[0]; }, 5000), "a Remote is paired");
		Check(Wait([&] { return calls == 1; }, 500) && remotes.Info().paired[0], "and Cemu's side is told");
		const uint32_t connection = remotes.Connection(0);
		const uint8_t mode[] = {0x12, 0x04, 0x31};
		Check(remotes.Send(0, connection, mode, 3), "a report is taken");
		WiiRemotes::Report report{};
		size_t length = 0, got = 0;
		for (int i = 0; i < 200 && got < 50; ++i)
		{
			remotes.WaitForReport(50);
			while (remotes.Take(0, connection, report, length) && length)
				got += length == 6 && report[0] == 0x31;
		}
		Check(got >= 50, "reports come");
		bus.Unplug(adapter);
		Check(Wait([&] { return !remotes.Info().connected[0]; }, 1000), "the adapter is unplugged");
		Check(!remotes.Take(0, connection, report, length) && !remotes.Send(0, connection, mode, 3), "the connection is over for its user");
		{
			std::scoped_lock lock(bus.mutex);
			controller.remotes[0]->mode = Mode::Off;
			controller.remotes[0]->handle = 0;
		}
		adapter = bus.Plug("/dev/ugen1.3", 0x0A12, 0x0001, &controller);
		Check(Wait([&] { return remotes.Info().state == RadioState::Ready; }, 2000), "and plugged in again");
		{
			std::scoped_lock lock(bus.mutex);
			controller.PressAny(*controller.remotes[0], 0);
		}
		Check(Wait([&] { return remotes.Info().connected[0]; }, 3000) && remotes.Connection(0) != connection, "the Remote is back, as another connection");
		remotes.Pause(1000);
		{
			std::scoped_lock lock(bus.mutex);
			Check(adapter->open == 0 && controller.remotes[0]->handle == 0, "rest mode: the Remote is off and the node closed");
		}
		const auto again = std::chrono::steady_clock::now();
		remotes.Resume();
		Check(Wait([&] { return remotes.Info().state == RadioState::Ready; }, 2000), "and again after it");
		Check(std::chrono::steady_clock::now() - again < std::chrono::milliseconds(1000), "at once: an adapter that stayed in loses no packet of ours");
		const auto from = std::chrono::steady_clock::now();
		Check(remotes.Stop(1500), "the end");
		Check(std::chrono::steady_clock::now() - from < std::chrono::milliseconds(700), "without a long wait");
		{
			std::scoped_lock lock(bus.mutex);
			Check(adapter->open == 0 && controller.violations.empty(), "the node is closed");
		}
		std::scoped_lock lock(savedLock);
		Check(saved.size() == 1, "one key was saved");
	}

	void OddAdapters()
	{
		const auto state = [](FakeBus& bus, bool console, RadioState wanted, const char* what) {
			WiiRemotes remotes;
			WiiRemotes::Options options;
			options.look = 30;
			options.consoleRadio = console;
			remotes.Start(&bus, options);
			Check(Wait([&] { return remotes.Info().state == wanted; }, 1500), what);
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
			Check(remotes.Info().state == wanted, std::string(what) + ", still");
			(void)remotes.Stop(1500);
		};
		{
			FakeBus bus;
			FakeController controller;
			auto port = bus.Plug("/dev/ugen0.3", 0x0A12, 0x0001, &controller);
			state(bus, true, RadioState::Unsure, "without the console's chip at its node nothing is used");
			Check(controller.commands.empty(), "and nothing is said to it");
		}
		{
			FakeBus bus;
			FakeController controller;
			bus.Plug("/dev/ugen0.2", 0x0E8D, 0x3603, nullptr);
			bus.Plug("/dev/ugen0.4", 0x0E8D, 0x3605, &controller);
			state(bus, true, RadioState::Unsure, "one of the console's kind at another node");
			Check(controller.commands.empty(), "is not spoken to");
		}
		{
			FakeBus bus;
			FakeController controller;
			auto port = bus.Plug("/dev/ugen0.2", 0x0A12, 0x0001, &controller);
			WiiRemotes remotes;
			WiiRemotes::Options options;
			options.look = 30;
			options.consoleRadio = true;
			remotes.Start(&bus, options);
			remotes.Search(true);
			Check(Wait([&] { return remotes.Info().state == RadioState::Unsure; }, 1500), "an unknown one at the console's node");
			(void)remotes.Stop(1500);
			Check(controller.commands.empty(), "is not spoken to either");
		}
		{
			FakeBus bus;
			FakeController controller;
			controller.maker = 0x0046;
			bus.Plug("/dev/ugen0.2", 0x0E8D, 0x3603, nullptr);
			bus.Plug("/dev/ugen1.2", 0x0BDA, 0x8771, &controller);
			state(bus, false, RadioState::NeedsFirmware, "an adapter that needs firmware");
		}
		{
			// a Realtek one: its firmware is on its way, cannot be had, comes; then a Remote
			using Answer = WiiRemotes::FirmwareAnswer;
			FakeBus bus;
			FakeController controller;
			Realtek(controller);
			controller.Add(0x65).mode = Mode::Sync;
			bus.Plug("/dev/ugen0.2", 0x0E8D, 0x3603, nullptr);
			auto adapter = bus.Plug("/dev/ugen1.2", 0x2357, 0x0604, &controller);
			std::atomic<Answer> answer{Answer::Coming};
			std::atomic<unsigned> asked{0};
			WiiRemotes remotes;
			WiiRemotes::Options options;
			options.look = 30;
			options.firmware = [&](const ps5::bluetooth::realtek::Chip&, Bytes& firmware, Bytes& configuration) {
				++asked;
				Bytes program;
				if (answer == Answer::Here)
					firmware = Firmware(14048, 14, program), configuration = {0x55, 0xAB, 0x23, 0x87, 0, 0};
				return answer.load();
			};
			remotes.Start(&bus, options);
			Check(Wait([&] { return remotes.Info().state == RadioState::FirmwareComing && remotes.Info().adapter == "2357:0604"; }, 1500), "its firmware is being fetched");
			answer = Answer::Missing;
			Check(Wait([&] { return remotes.Info().state == RadioState::FirmwareMissing; }, 1500), "it cannot be had");
			std::this_thread::sleep_for(std::chrono::milliseconds(600));
			Check(asked < 15, "asked for now and then");
			bus.Unplug(adapter);
			Check(Wait([&] { return remotes.Info().state == RadioState::NoRadio; }, 1500), "pulled out meanwhile");
			adapter = bus.Plug("/dev/ugen1.2", 0x2357, 0x0604, &controller);
			Check(Wait([&] { return remotes.Info().state == RadioState::FirmwareMissing; }, 1500), "and put in again");
			answer = Answer::Here;
			Check(Wait([&] { return remotes.Info().state == RadioState::Ready; }, 3000), "there it is: ready");
			remotes.Search(true);
			Check(Wait([&] { return remotes.Info().connected[0]; }, 5000), "a Remote is paired with it");
			Check(remotes.Stop(1500), "its end");
			std::scoped_lock lock(bus.mutex);
			Check(controller.violations.empty() && adapter->open == 0, "in order");
		}
		{
			FakeBus bus;
			FakeController controller;
			bus.Plug("/dev/ugen0.2", 0x0E8D, 0x3603, nullptr);
			bus.Plug("/dev/ugen1.2", 0x0A12, 0x0001, &controller)->busy = true;
			state(bus, false, RadioState::Busy, "an adapter another program has");
		}
		{
			// a request that stays in the kernel
			FakeBus bus;
			FakeController controller;
			bus.Plug("/dev/ugen0.2", 0x0E8D, 0x3603, nullptr);
			bus.Plug("/dev/ugen1.2", 0x0A12, 0x0001, &controller)->controlDelay = 1500;
			WiiRemotes remotes;
			WiiRemotes::Options options;
			options.look = 30;
			remotes.Start(&bus, options);
			std::this_thread::sleep_for(std::chrono::milliseconds(200));
			const auto from = std::chrono::steady_clock::now();
			Check(!remotes.Stop(300), "a stuck request: Stop says so");
			Check(std::chrono::steady_clock::now() - from < std::chrono::milliseconds(600), "and does not wait for it");
			std::this_thread::sleep_for(std::chrono::milliseconds(3500)); // the thread ends by itself
		}
	}

	void Bar(bool endpoint)
	{
		const std::string kind = endpoint ? "DolphinBar: " : "DolphinBar, control requests: ";
		FakeBus bus;
		FakeBar bar;
		bar.endpoint = endpoint;
		std::atomic<unsigned> calls{0};
		WiiRemotes remotes;
		WiiRemotes::Options options;
		options.look = 50;
		remotes.OnRemote([&] { ++calls; });
		bus.Plug("/dev/ugen0.2", 0x0E8D, 0x3603, nullptr);
		auto other = bus.Plug("/dev/ugen1.4", 0x0079, 0x1803, nullptr, false);
		remotes.Start(&bus, options);
		Check(Wait([&] { return remotes.Info().state == RadioState::BarMode; }, 1000), kind + "in another mode");
		bus.Unplug(other);
		auto port = bus.PlugBar("/dev/ugen1.4", bar);
		Check(Wait([&] { return remotes.Info().state == RadioState::Ready && remotes.Info().bar; }, 1000), kind + "in its fourth");
		const auto with = [&](const std::function<void()>& what) {
			std::scoped_lock lock(bus.mutex);
			what();
		};
		remotes.Search(true);
		Check(Wait([&] { return remotes.Info().search == RemoteHost::Progress::Searching && remotes.Info().searchLeft > 50; }, 1000), kind + "waits for a Remote");
		std::this_thread::sleep_for(std::chrono::milliseconds(2200));
		with([&] { Check(bar.toEmpty >= 8 && bar.toEmpty <= 13, kind + "empty places are asked once a second (" + std::to_string(bar.toEmpty) + ")"); });
		Check(!remotes.Connection(0) && !calls, kind + "and are no Remotes");
		FakeRemote& second = *bar.remotes.remotes[1];
		with([&] { second.handle = 1; });
		Check(Wait([&] { return remotes.Info().connected[1] && calls == 1; }, 2000), kind + "a Remote comes, in its place");
		Check(remotes.Info().search == RemoteHost::Progress::Connected && remotes.Info().searchPlace == 1 && !remotes.Info().connected[0], kind + "and the page knows");
		const uint32_t connection = remotes.Connection(1);
		const uint8_t light[] = {0x11, 0x21}, mode[] = {0x12, 0x05, 0x31};
		Check(remotes.Send(1, connection, light, 2) && remotes.Send(1, connection, mode, 3), kind + "reports are taken");
		Check(Wait([&] { std::scoped_lock lock(bus.mutex); return second.leds == 2 && second.rumble && second.reportMode == 0x31; }, 500), kind + "and reach it: its light, its motor");
		WiiRemotes::Report report{};
		size_t length = 0, got = 0;
		const auto from = std::chrono::steady_clock::now();
		while (got < 150 && std::chrono::steady_clock::now() - from < std::chrono::seconds(4))
		{
			remotes.WaitForReport(50);
			while (remotes.Take(1, connection, report, length) && length)
				got += length == 6 && report[0] == 0x31;
		}
		Check(got >= 150, kind + "its reports come (" + std::to_string(got) + ")");
		with([&] { Check(second.rumble, kind + "the motor stays on while nothing else is written"); bar.refuse = 2; });
		const uint8_t quiet[] = {0x10, 0x00};
		Check(remotes.Send(1, connection, quiet, 2), kind + "the motor off");
		Check(Wait([&] { std::scoped_lock lock(bus.mutex); return !second.rumble; }, 500) && remotes.Connection(1) == connection, kind + "refused twice, it is written again and the Remote stays");
		with([&] { second.handle = 0; });
		Check(Wait([&] { return !remotes.Info().connected[1]; }, 2000), kind + "it is switched off");
		Check(!remotes.Send(1, connection, quiet, 2), kind + "its connection is over");
		with([&] { second.replies.clear(); second.continuous = false; second.handle = 2; });
		Check(Wait([&] { return remotes.Info().connected[1] && remotes.Connection(1) != connection; }, 2000), kind + "it is back by itself");
		with([&] { for (auto& r : bar.remotes.remotes) r->handle = 3; });
		Check(Wait([&] { const auto c = remotes.Info().connected; return c[0] && c[1] && c[2] && c[3]; }, 2000), kind + "four");
		remotes.Pause(1000);
		with([&] { Check(port->open == 0, kind + "rest mode: it is closed"); });
		remotes.Resume();
		Check(Wait([&] { return remotes.Info().connected[3]; }, 2500), kind + "and back after it");
		bus.Unplug(port);
		Check(Wait([&] { return remotes.Info().state == RadioState::NoRadio && !remotes.Info().bar && !remotes.Info().connected[3]; }, 1000), kind + "unplugged");
		with([&] { for (auto& r : bar.remotes.remotes) r->handle = 0; });
		port = bus.PlugBar("/dev/ugen1.4", bar);
		Check(Wait([&] { return remotes.Info().state == RadioState::Ready; }, 1000), kind + "plugged in again");
		FakeController controller;
		bus.Plug("/dev/ugen1.5", 0x0A12, 0x0001, &controller);
		Check(Wait([&] { return remotes.Info().adapter == "0a12:0001" && !remotes.Info().bar && remotes.Info().state == RadioState::Ready; }, 2000), kind + "a Bluetooth adapter is taken instead of an empty one");
		Check(remotes.Stop(1500), kind + "the end");
		with([&] {
			Check(port->open == 0 && bar.remotes.violations.empty(), kind + "in order");
			for (const auto& v : bar.remotes.violations)
				Check(false, kind + v);
		});
	}

	void ConsoleChip()
	{
		FakeBus bus;
		FakeController controller;
		controller.shared = true;
		controller.Add(0x70);
		auto chip = bus.Plug("/dev/ugen0.2", 0x0E8D, 0x3603, &controller);
		std::atomic<bool> other{false};
		WiiRemotes remotes;
		WiiRemotes::Options options;
		options.look = 30;
		options.consoleWait = 600;
		options.other = [&]() -> const char* { return other ? "another program" : nullptr; };
		remotes.Start(&bus, options);
		std::this_thread::sleep_for(std::chrono::milliseconds(200));
		{
			std::scoped_lock lock(bus.mutex);
			Check(chip->opened == 0, "the console's chip is not opened while it is not allowed");
		}
		remotes.AllowConsoleRadio(true);
		Check(Wait([&] { return remotes.Info().state == RadioState::Resting; }, 1000), "allowed, with nothing to do");
		{
			std::scoped_lock lock(bus.mutex);
			Check(chip->opened == 0, "it is still not opened");
			controller.remotes[0]->mode = Mode::Sync;
		}
		other = true;
		remotes.Search(true);
		Check(Wait([&] { return remotes.Info().state == RadioState::Busy; }, 1000), "another program has it: left alone");
		other = false;
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		remotes.Search(true);
		Check(Wait([&] { return remotes.Info().connected[0]; }, 6000), "a Remote is paired by the console's chip");
		std::this_thread::sleep_for(std::chrono::milliseconds(200));
		{
			std::scoped_lock lock(bus.mutex);
			Check(chip->reads <= 5, "connected: few reads wait (" + std::to_string(chip->reads) + ")");
			controller.remotes[0]->mode = Mode::Off;
			controller.SwitchOff(*controller.remotes[0]);
		}
		Check(Wait([&] { return !remotes.Info().connected[0]; }, 1000), "it is switched off");
		std::this_thread::sleep_for(std::chrono::milliseconds(200));
		{
			std::scoped_lock lock(bus.mutex);
			Check(chip->open == 1 && chip->reads == 1, "waited for: one read (" + std::to_string(chip->reads) + ")");
			controller.PressAny(*controller.remotes[0], 0);
		}
		Check(Wait([&] { return remotes.Info().connected[0]; }, 3000), "and it is back");
		{
			std::scoped_lock lock(bus.mutex);
			controller.SwitchOff(*controller.remotes[0]);
		}
		Check(Wait([&] { return remotes.Info().state == RadioState::Resting; }, 3000), "nobody comes: the chip is let go");
		{
			std::scoped_lock lock(bus.mutex);
			Check(chip->open == 0, "its node is closed");
		}
		remotes.Await();
		Check(Wait([&] { return remotes.Info().state == RadioState::Ready; }, 1000), "waited for once more");
		remotes.AllowConsoleRadio(false);
		Check(Wait([&] { return remotes.Info().state == RadioState::NoRadio; }, 1500), "not allowed any more");
		(void)remotes.Stop(1500);
		std::scoped_lock lock(bus.mutex);
		Check(chip->open == 0, "closed");
		for (const auto& v : controller.violations)
			Check(false, "the console's chip: " + v);
	}
}

int main(int argc, char**)
{
	if (argc > 1)
		ps5::usb::SetHooks([](const char* line) { std::printf("  %s\n", line); }, nullptr);
	Pairing();
	Pins();
	Four();
	RealtekChips();
	Trouble();
	Pieces();
	Shared();
	Garbage();
	Threads();
	OddAdapters();
	Bar(true);
	Bar(false);
	ConsoleChip();
	std::printf("wii remotes: %d checks, %d failed\n", s_checks, s_failed);
	return s_failed ? 1 : 0;
}
