// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the real Wii U GamePad's owner. See Host.h.
#include "gamepad/Host.h"

#include <chrono>
#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <utility>

namespace ps5::gamepad
{
	using Clock = std::chrono::steady_clock;

	Host::Host(Options options) : m_options(std::move(options))
	{
		m_view.paired = m_options.pairing.has_value();
		m_thread = std::thread([this] { Run(); });
	}

	Host::~Host()
	{
		{
			std::lock_guard lock(m_mutex);
			m_quit = true;
		}
		m_wake.notify_all();
		m_thread.join();
	}

	void Host::Pair(bool on)
	{
		{
			std::lock_guard lock(m_mutex);
			m_pair = on;
			m_stopPair = !on;
			if (on)
			{
				m_view.state = State::Starting;
				m_view.detail.clear();
			}
		}
		m_wake.notify_all();
	}

	void Host::Forget()
	{
		{
			std::lock_guard lock(m_mutex);
			m_forget = true;
		}
		m_wake.notify_all();
	}

	void Host::Rest(bool on)
	{
		{
			std::lock_guard lock(m_mutex);
			m_rest = on;
		}
		m_wake.notify_all();
	}

	Host::View Host::Look() const
	{
		std::lock_guard lock(m_mutex);
		View view = m_view;
		if (view.state == State::Pairing)
			view.secondsLeft = static_cast<int>(std::max<int64_t>(0, std::chrono::duration_cast<std::chrono::seconds>(m_pairUntil - Clock::now()).count()));
		return view;
	}

	std::string Describe(const Session::Stats& s)
	{
		char line[600];
		std::snprintf(line, sizeof(line), "%llu pictures sent (%llu new, %llu not ready in time, %llu whole ones, %llu asked for by the GamePad), %.1f KB each, the biggest predicted one %.1f KB, QP %.1f; %.2f ms each to encode (worst %.2f); %llu sound packets, %llu input packets; signal %d dBm (weakest %d), the picture goes at MCS %d (slowest %d, %d changes)",
						   static_cast<unsigned long long>(s.pictures), static_cast<unsigned long long>(s.news), static_cast<unsigned long long>(s.late), static_cast<unsigned long long>(s.idr), static_cast<unsigned long long>(s.asked), static_cast<double>(s.bytes) / 1000 / static_cast<double>(std::max<uint64_t>(s.pictures, 1)), static_cast<double>(s.biggest) / 1000, s.qp, s.encodeMs, s.encodeWorstMs,
						   static_cast<unsigned long long>(s.audio), static_cast<unsigned long long>(s.input), s.signal, s.weakest, s.mcs, s.slowest, s.changes);
		return line;
	}

	std::shared_ptr<Session> Host::Current() const
	{
		std::lock_guard lock(m_mutex);
		return m_connected ? m_session : nullptr;
	}

	void Host::Say(const char* format, ...)
	{
		char line[640];
		va_list args;
		va_start(args, format);
		std::vsnprintf(line, sizeof(line), format, args);
		va_end(args);
		if (m_options.log)
			m_options.log(line);
	}

	// The link's events stop first, then the conversation goes, then the link it sends on, then the adapter.
	void Host::Close(std::unique_lock<std::mutex>& lock)
	{
		m_connected = false;
		std::shared_ptr<Session> session = std::move(m_session);
		std::unique_ptr<Link> link = std::move(m_link);
		std::unique_ptr<Radio> radio = std::move(m_radio);
		lock.unlock();
		if (link)
			link->Stop();
		if (session)
		{
			session->Connected(false);
			// a game's thread may still hold it for the length of a call
			while (session.use_count() > 1)
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
			session.reset();
		}
		link.reset();
		if (radio)
		{
			radio.reset();
			Say("gamepad: the adapter is let go of");
		}
		lock.lock();
	}

	void Host::Run()
	{
		if (m_options.thread)
			m_options.thread();
		std::unique_lock lock(m_mutex);
		Clock::time_point retry{};
		bool again = false; // a pairing that waits for the adapter, or for the adapter's firmware
		int slower = 1;		// an adapter that does not start is not tried every few seconds for hours
		const auto later = [&] {
			retry = Clock::now() + std::chrono::milliseconds(static_cast<int64_t>(m_options.retryMs) * slower);
			slower = std::min(slower * 2, 12);
		};
		while (!m_quit)
		{
			if (m_forget)
			{
				m_forget = m_pair = again = false;
				m_options.pairing.reset();
				Close(lock);
				m_view = {};
				lock.unlock();
				m_options.save({});
				Say("gamepad: the paired GamePad is forgotten");
				lock.lock();
				continue;
			}
			if (m_stopPair)
			{
				m_stopPair = again = false;
				if (m_view.state != State::Connected)
				{
					Close(lock);
					m_view.state = State::Idle;
					m_view.detail.clear();
					retry = {};
				}
				continue;
			}
			if (m_lost || (m_rest && m_radio))
			{
				m_lost = false;
				if (m_wasConnected)
					slower = 1;
				m_wasConnected = false;
				Close(lock);
				if (!std::exchange(m_again, false))
					later();
				else
					retry = {};
				continue;
			}
			const bool pressed = m_pair, pair = pressed || again;
			const bool wanted = !m_rest && (pair || (m_options.pairing && !m_link));
			if (!wanted || (!pressed && Clock::now() < retry))
			{
				const auto wake = [this] { return m_quit || m_pair || m_stopPair || m_forget || m_lost || (m_rest && m_radio); };
				if (wanted)
					m_wake.wait_until(lock, retry, wake);
				else
					m_wake.wait(lock, [&] { return wake() || (!m_rest && m_options.pairing && !m_link); });
				continue;
			}
			m_pair = again = false;
			Close(lock);
			if (pressed)
				m_view.state = State::Starting;
			const std::optional<Pairing> pairing = m_options.pairing;
			lock.unlock();

			std::string name, why;
			std::unique_ptr<Radio> radio = m_options.open(name, why);
			if (!radio)
			{
				if (!std::exchange(m_told, true) || pressed)
					Say("gamepad: no adapter: %s", why.c_str());
				lock.lock();
				m_view.state = State::NoAdapter;
				m_view.adapter.clear();
				m_view.detail = why;
				again = pair;
				retry = Clock::now() + std::chrono::milliseconds(m_options.retryMs);
				continue;
			}
			m_told = false;
			Say("gamepad: adapter %s", name.c_str());
			Radio* const air = radio.get();
			auto linkOf = std::make_shared<std::atomic<Link*>>(nullptr);
			std::shared_ptr<Session> session = m_options.session([air](bool& valid) { return air->Tsf(valid); },
				[linkOf](uint16_t from, uint16_t to, std::span<const uint8_t> payload, bool media) {
					Link* link = linkOf->load(std::memory_order_acquire);
					return link && link->Send(from, to, payload, media);
				},
				[linkOf](int step) {
					Link* link = linkOf->load(std::memory_order_acquire);
					return link ? link->PictureSpeed(step) : 0;
				});
			Session* const talk = session.get();
			Link::Events events;
			events.state = [this, talk, connected = false](Link::State state, const char* detail) mutable {
				Say("gamepad: link: %s%s%s",
					state == Link::State::Pairing ? "pairing" : state == Link::State::Paired ? "paired" : state == Link::State::Waiting ? "waiting for the GamePad"
						: state == Link::State::Connected ? "connected" : state == Link::State::Failed ? "failed" : state == Link::State::Again ? "once more" : "off",
					detail && *detail ? ": " : "", detail ? detail : "");
				if (state == Link::State::Connected)
					connected = true;
				else if (std::exchange(connected, false)) // how it went until then
					Say("gamepad: until then: %s", Describe(talk->TakeStats()).c_str());
				talk->Connected(state == Link::State::Connected);
				{
					std::lock_guard events(m_mutex);
					m_connected = state == Link::State::Connected;
					m_view.detail = detail ? detail : "";
					switch (state)
					{
					case Link::State::Pairing: m_view.state = State::Pairing; break;
					case Link::State::Connected:
						m_view.state = State::Connected;
						m_wasConnected = true;
						break;
					case Link::State::Failed:
						m_view.state = State::Failed;
						m_lost = true;
						break;
					case Link::State::Again:
						m_view.state = State::Starting;
						m_lost = m_again = true;
						break;
					case Link::State::Off: break;
					default: m_view.state = State::Waiting; break;
					}
				}
				m_wake.notify_all();
			};
			events.paired = [this](const Pairing& made) {
				{
					std::lock_guard events(m_mutex);
					m_options.pairing = made;
					m_view.paired = true;
				}
				m_options.save(made);
				Say("gamepad: a GamePad is paired and kept");
			};
			events.log = m_options.log;
			events.thread = m_options.thread;
			events.datagram = [talk](uint16_t from, uint16_t to, std::span<const uint8_t> payload) { talk->Datagram(from, to, payload); };
			std::unique_ptr<Link> link = m_options.link(*radio, std::move(events));
			linkOf->store(link.get(), std::memory_order_release);

			std::array<uint8_t, 32> key{};
			Mac console = pairing ? pairing->console : radio->BurntAddress();
			if (pair)
				console = radio->BurntAddress();
			lock.lock();
			m_view.state = State::Starting;
			m_view.detail.clear();
			m_view.adapter = name;
			m_view.symbols = Symbols(console);
			m_pairUntil = Clock::now() + std::chrono::seconds(m_options.pairSeconds);
			Link* const start = link.get();
			m_radio = std::move(radio);
			m_link = std::move(link);
			m_session = std::move(session);
			lock.unlock();
			bool ok;
			if (pair)
			{
				ok = m_options.random(key);
				if (!ok)
					why = "The console has no random numbers for the key.";
				ok = ok && start->Pair(console, key, m_options.pairSeconds, why);
			}
			else
				ok = start->Run(*pairing, why);
			key.fill(0);
			lock.lock();
			if (!ok)
			{
				Say("gamepad: the link did not start: %s", why.c_str());
				m_lost = false;
				Close(lock);
				m_view.state = State::Failed;
				m_view.detail = why;
				later();
			}
		}
		Close(lock);
		m_view.state = State::Idle;
	}
}
