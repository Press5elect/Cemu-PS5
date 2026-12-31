// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the real Wii U GamePad: owns the adapter, the link and the conversation (Radio.h, Link.h, Session.h), on a
// thread of its own. The adapter is only touched when a GamePad is paired or the person pairs one. No Cemu here; the
// title's side is frontend/RealGamePad.cpp.
#pragma once

#include "gamepad/Session.h"

#include <chrono>
#include <condition_variable>
#include <mutex>
#include <optional>
#include <thread>

namespace ps5::gamepad
{
	// The figures for the log, in one line.
	std::string Describe(const Session::Stats& stats);

	class Host
	{
	public:
		struct Options
		{
			std::optional<Pairing> pairing;
			std::function<void(const std::optional<Pairing>&)> save;
			std::function<bool(std::array<uint8_t, 32>&)> random;
			std::function<void(const char* line)> log;
			std::function<void()> thread; // the new thread's name and place
			// the tests' own
			std::function<std::unique_ptr<Radio>(std::string& name, std::string& why)> open = OpenRadio;
			std::function<std::unique_ptr<Link>(Radio&, Link::Events)> link = MakeLink;
			decltype(&MakeSession) session = MakeSession;
			int retryMs = 5000, pairSeconds = 120;
		};
		enum class State : uint8_t { Idle, NoAdapter, Starting, Pairing, Waiting, Connected, Failed };
		struct View
		{
			State state = State::Idle;
			bool paired = false;
			std::string adapter, detail; // detail: a sentence for the person, or empty
			std::array<uint8_t, 4> symbols{};
			int secondsLeft = 0;
		};

		explicit Host(Options options);
		~Host(); // everything ended and let go of
		void Pair(bool on);
		void Forget();
		void Rest(bool on); // the console's rest mode: the adapter is let go of, and taken again
		View Look() const;
		// The conversation while a GamePad is connected; null otherwise. Holding it keeps it alive.
		std::shared_ptr<Session> Current() const;

	private:
		void Run();
		void Close(std::unique_lock<std::mutex>& lock);
		void Say(const char* format, ...) __attribute__((format(printf, 2, 3)));

		Options m_options;
		mutable std::mutex m_mutex;
		std::condition_variable m_wake;
		bool m_quit = false, m_pair = false, m_stopPair = false, m_forget = false, m_rest = false, m_lost = false, m_again = false; // m_again: lost, and to be opened at once
		bool m_wasConnected = false;
		bool m_told = false; // no adapter: said once
		View m_view;
		std::chrono::steady_clock::time_point m_pairUntil{};
		// the thread's
		std::unique_ptr<Radio> m_radio;
		std::unique_ptr<Link> m_link;
		std::shared_ptr<Session> m_session;
		bool m_connected = false;
		std::thread m_thread;
	};
}
