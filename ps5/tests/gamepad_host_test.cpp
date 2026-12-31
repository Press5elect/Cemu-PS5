// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
//
// gamepad/Host.h with a made-up adapter, link and conversation: when the adapter is touched, in which order the parts go,
// and what the pairing page is told.
#include "gamepad/Host.h"
#include "host_check.h"

#include <chrono>

using namespace ps5::gamepad;
#define OK(...) CHECK((__VA_ARGS__), "%s", #__VA_ARGS__)

namespace ps5::gamepad // the title's own, which this test does not link
{
	std::unique_ptr<Radio> OpenRadio(std::string&, std::string&) { return nullptr; }
	std::unique_ptr<Link> MakeLink(Radio&, Link::Events) { return nullptr; }
	std::unique_ptr<Session> MakeSession(std::function<uint64_t(bool&)>, std::function<bool(uint16_t, uint16_t, std::span<const uint8_t>, bool)>, std::function<int(int)>) { return nullptr; }
	std::array<uint8_t, 4> Symbols(const Mac& console)
	{
		return {static_cast<uint8_t>(console[5] >> 6), static_cast<uint8_t>(console[5] >> 4 & 3), static_cast<uint8_t>(console[5] >> 2 & 3), static_cast<uint8_t>(console[5] & 3)};
	}
}

namespace
{
	std::atomic<int> s_radios, s_links, s_sessions, s_opened, s_sent, s_wrong;
	std::atomic<bool> s_plugged{true}, s_startOk{true};
	struct FakeLink;
	std::atomic<FakeLink*> s_link{nullptr};

	struct FakeRadio final : Radio
	{
		FakeRadio() { ++s_radios; }
		~FakeRadio() override
		{
			s_wrong += s_links != 0;
			--s_radios;
		}
		bool Start(const Setup&, std::string&) override { return true; }
		Mac BurntAddress() const override { return {2, 0, 0, 0, 0, 0x1b}; }
		bool SetBeacon(std::span<const uint8_t>, size_t, uint16_t) override { return true; }
		bool Send(const Transmit&) override { return true; }
		uint64_t Tsf(bool& valid) const override { valid = true; return 1; }
		Counts Counted() const override { return {}; }
	};
	struct FakeLink final : Link
	{
		Events events;
		bool stopped = false;
		explicit FakeLink(Events e) : events(std::move(e)) { ++s_links; s_link = this; }
		~FakeLink() override
		{
			s_wrong += !stopped || s_sessions != 0;
			--s_links;
		}
		bool Pair(const Mac& console, const std::array<uint8_t, 32>& key, int, std::string& error) override
		{
			s_wrong += key[0] != 7 || console[5] != 0x1b;
			error = "The adapter did not start.";
			if (s_startOk)
				events.state(State::Pairing, "");
			return s_startOk;
		}
		bool Run(const Pairing& pairing, std::string&) override
		{
			s_wrong += !pairing.Valid();
			events.state(State::Waiting, "");
			return true;
		}
		void Stop() override
		{
			stopped = true;
			s_link = nullptr;
		}
		State Now() const override { return State::Off; }
		bool Send(uint16_t, uint16_t, std::span<const uint8_t>, bool) override { ++s_sent; return true; }
		int PictureSpeed(int step) override { return -50 - step; }
	};
	struct FakeSession final : Session
	{
		std::function<bool(uint16_t, uint16_t, std::span<const uint8_t>, bool)> send;
		explicit FakeSession(decltype(send) s) : send(std::move(s)) { ++s_sessions; }
		~FakeSession() override
		{
			(void)send(1, 2, {}, false); // the link is still there
			--s_sessions;
		}
		void Connected(bool) override {}
		void Datagram(uint16_t, uint16_t, std::span<const uint8_t>) override {}
		bool Ready() const override { return true; }
		bool Latest(Input&) const override { return true; }
		bool WantPicture() const override { return true; }
		void Give(const uint8_t*, int, int, std::atomic<bool>*) override {}
		void Withdraw() override {}
		void Sound(std::span<const int16_t>) override {}
		void Vibrate(bool) override {}
		Stats TakeStats() override { return {}; }
	};
	bool Soon(auto condition)
	{
		for (int i = 0; i < 3000 && !condition(); ++i)
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		return condition();
	}
	std::mutex s_mutex;
	std::optional<Pairing> s_saved;
	std::string s_log;
	Host::Options Made(std::optional<Pairing> pairing)
	{
		s_opened = 0;
		Host::Options o;
		o.pairing = pairing;
		o.save = [](const std::optional<Pairing>& p) { std::lock_guard lock(s_mutex); s_saved = p; };
		o.random = [](std::array<uint8_t, 32>& key) { key.fill(7); return true; };
		o.log = [](const char* line) { std::lock_guard lock(s_mutex); s_log += line; s_log += '\n'; };
		o.open = [](std::string& name, std::string& why) -> std::unique_ptr<Radio> {
			++s_opened;
			name = "made up";
			why = "No adapter is plugged in.";
			return s_plugged ? std::make_unique<FakeRadio>() : nullptr;
		};
		o.link = [](Radio&, Link::Events e) -> std::unique_ptr<Link> { return std::make_unique<FakeLink>(std::move(e)); };
		static const auto session = +[](std::function<uint64_t(bool&)>, std::function<bool(uint16_t, uint16_t, std::span<const uint8_t>, bool)> send, std::function<int(int)> air) -> std::unique_ptr<Session> {
			s_wrong += air(2) != 0; // no link yet, no signal
			return std::make_unique<FakeSession>(std::move(send));
		};
		o.session = session;
		o.retryMs = 30;
		return o;
	}
}

int main()
{
	using State = Host::State;
	Pairing pairing;
	pairing.console = {2, 0, 0, 0, 0, 0x1b};
	pairing.gamepad = {1, 2, 3, 4, 5, 6};
	{
		Host host(Made({}));
		std::this_thread::sleep_for(std::chrono::milliseconds(60));
		OK(s_opened == 0 && host.Look().state == State::Idle && !host.Current()); // nothing paired: the adapter is left alone
		host.Pair(true);
		OK(Soon([&] { return host.Look().state == State::Pairing; }));
		const auto view = host.Look();
		OK(view.symbols == std::array<uint8_t, 4>{0, 1, 2, 3} && view.secondsLeft > 100 && view.adapter == "made up");
		host.Pair(false);
		OK(Soon([&] { return host.Look().state == State::Idle && s_radios == 0; }));
		host.Pair(true);
		OK(Soon([&] { return host.Look().state == State::Pairing; }));
		s_link.load()->events.paired(pairing);
		s_link.load()->events.state(Link::State::Waiting, "");
		OK(host.Look().paired && host.Look().state == State::Waiting && !host.Current());
		{
			std::lock_guard lock(s_mutex);
			OK(s_saved && s_saved->gamepad == pairing.gamepad);
		}
		s_link.load()->events.state(Link::State::Connected, "");
		OK(host.Look().state == State::Connected && host.Current());
		// it goes away while a game's thread is in a call, and is looked for again
		auto held = host.Current();
		s_link.load()->events.state(Link::State::Failed, "The adapter was unplugged.");
		OK(!host.Current());
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
		OK(s_sessions == 1);
		held.reset();
		OK(Soon([&] { return host.Look().state == State::Waiting && s_link; }));
		host.Rest(true);
		OK(Soon([] { return s_radios == 0; }));
		std::this_thread::sleep_for(std::chrono::milliseconds(80));
		OK(s_radios == 0);
		host.Rest(false);
		OK(Soon([&] { return s_radios == 1 && host.Look().state == State::Waiting; }));
		host.Forget();
		OK(Soon([&] { return !host.Look().paired && s_radios == 0; }));
		std::this_thread::sleep_for(std::chrono::milliseconds(60));
		OK(s_radios == 0 && host.Look().state == State::Idle);
		std::lock_guard lock(s_mutex);
		OK(!s_saved);
	}
	OK(s_radios == 0 && s_links == 0 && s_sessions == 0);
	{
		s_plugged = false;
		{
			std::lock_guard lock(s_mutex);
			s_log.clear();
		}
		Host host(Made(pairing)); // paired, the adapter comes later
		OK(Soon([] { return s_opened >= 4; }));
		OK(host.Look().state == State::NoAdapter && host.Look().detail == "No adapter is plugged in.");
		{
			std::lock_guard lock(s_mutex);
			OK(s_log.find("no adapter") == s_log.rfind("no adapter")); // said once, not every few seconds
		}
		s_plugged = true;
		OK(Soon([&] { return host.Look().state == State::Waiting; }));
	}
	{
		s_plugged = false; // pairing asked for first, the adapter plugged in then
		Host host(Made({}));
		host.Pair(true);
		OK(Soon([] { return s_opened >= 4; }));
		OK(host.Look().state == State::NoAdapter);
		s_plugged = true;
		OK(Soon([&] { return host.Look().state == State::Pairing; }));
		s_plugged = false;
		host.Pair(false);
		OK(Soon([&] { return host.Look().state == State::Idle; }));
		host.Pair(true);
		OK(Soon([&] { return host.Look().state == State::NoAdapter; }));
		host.Pair(false); // the page is left: nothing pairs later by itself
		OK(Soon([&] { return host.Look().state == State::Idle; }));
		s_plugged = true;
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		OK(s_radios == 0);
	}
	{
		s_startOk = false;
		Host host(Made({}));
		host.Pair(true);
		OK(Soon([&] { return host.Look().state == State::Failed; }));
		OK(host.Look().detail == "The adapter did not start." && s_radios == 0);
		s_startOk = true;
	}
	{
		// the key exchange comes to nothing: the adapter is opened again at once
		Host::Options options = Made(pairing);
		options.retryMs = 60000;
		Host host(std::move(options));
		OK(Soon([&] { return host.Look().state == State::Waiting && s_link.load(); }));
		s_link.load()->events.state(Link::State::Again, "The GamePad did not finish connecting. The Wi-Fi adapter is started again.");
		OK(Soon([&] { return s_opened == 2 && host.Look().state == State::Waiting && s_link.load(); }));
		// the figures of a connection that ends are in the log, once
		s_link.load()->events.state(Link::State::Connected, "");
		s_link.load()->events.state(Link::State::Waiting, "");
		s_link.load()->events.state(Link::State::Waiting, "");
		std::lock_guard lock(s_mutex);
		OK(s_log.find("until then: 0 pictures sent") != std::string::npos && s_log.find("until then") == s_log.rfind("until then"));
	}
	for (int i = 0; i < 40; ++i) // ended at any moment
	{
		Host host(Made(i % 2 ? std::optional(pairing) : std::nullopt));
		host.Pair(true);
		std::this_thread::sleep_for(std::chrono::microseconds(i * 37));
		if (i % 3 == 0)
			host.Forget();
	}
	OK(s_radios == 0 && s_links == 0 && s_sessions == 0 && s_wrong == 0 && s_sent > 0);
	std::lock_guard lock(s_mutex);
	OK(s_log.find("0707") == std::string::npos);
	std::printf("gamepad host: %u checks, %u failed\n", g_checks, g_failed);
	return g_failed ? 1 : 0;
}
