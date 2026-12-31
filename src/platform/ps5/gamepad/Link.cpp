// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - see Link.h: the access point itself. LinkKeys has the two key exchanges, LinkNet the IPv4, LinkCrypto the rest.
//
// The elements a Wii U's beacons and answers carry are known from Barista, Cemu-GP and drc-hostap; the GamePad looks for
// exactly these while it pairs. Everything received is somebody's radio waves: nothing in it is believed before it is checked.
//
// Two locks. m_work: what is received, the timers and the events, one at a time (an event runs with it held, so that
// Stop, which takes it, is the end of them). m_air: what is sent and what waits for a sleeping GamePad; taken after m_work,
// or alone by Send, which an event may call. A lost adapter only leaves a note for the link's thread.
#include "gamepad/AirSpeed.h"
#include "gamepad/Link.h"

#include "gamepad/LinkKeys.h"
#include "gamepad/LinkNet.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>

namespace ps5::gamepad
{
	namespace
	{
		using Clock = std::chrono::steady_clock;
		using std::chrono::milliseconds;
		using std::chrono::seconds;

		constexpr uint8_t kChannel = 36;
		constexpr uint16_t kInterval = 100; // TU between beacons
		constexpr uint8_t kDtim = 3;
		constexpr uint16_t kAid = 1;
		constexpr size_t kWaitingPerClass = 64, kLargestBody = 2304;
		constexpr uint8_t kVideoTid = 5, kEapolTid = 7;

		uint16_t Little16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | p[1] << 8); }
		uint16_t Big16(const uint8_t* p) { return static_cast<uint16_t>(p[0] << 8 | p[1]); }
		void Append(Bytes& out, View data) { out.insert(out.end(), data.begin(), data.end()); }
		void Append(Bytes& out, std::initializer_list<uint8_t> data) { out.insert(out.end(), data.begin(), data.end()); }
		void AppendLittle16(Bytes& out, uint16_t value) { Append(out, {static_cast<uint8_t>(value), static_cast<uint8_t>(value >> 8)}); }

		std::string Hex(View data)
		{
			std::string out;
			char two[3];
			for (const uint8_t byte : data)
			{
				std::snprintf(two, sizeof(two), "%02x", static_cast<unsigned>(byte));
				out += two;
			}
			return out;
		}
		std::string Short(const uint8_t* address) { return ".." + Hex(View(address + 4, 2)); } // for the log: enough to tell two apart

		// 802.11 elements: a number and a length of one byte each
		View Element(View elements, uint8_t id, View start = {})
		{
			while (elements.size() >= 2 && elements.size() - 2 >= elements[1])
			{
				const View body = elements.subspan(2, elements[1]);
				if (elements[0] == id && body.size() >= start.size() && std::equal(start.begin(), start.end(), body.begin()))
					return elements.first(2 + body.size());
				elements = elements.subspan(2 + body.size());
			}
			return {};
		}

		// ---------------------------------------------------------------- what the console says of itself

		void PutSsid(Bytes& out, const std::string& name, bool hidden = false)
		{
			Append(out, {0, static_cast<uint8_t>(name.size())});
			for (const char c : name)
				out.push_back(hidden ? 0 : static_cast<uint8_t>(c));
		}
		void PutRates(Bytes& out) { Append(out, {0x01, 8, 0x8c, 0x12, 0x98, 0x24, 0xb0, 0x48, 0x60, 0x6c}); } // 6 to 54, the console's three basic ones
		// A real console's element while it pairs, as the GamePad looks for it; our own otherwise: one stream and no
		// greenfield, which is what the adapter receives.
		void PutHtCapability(Bytes& out, bool consoles)
		{
			const size_t start = out.size();
			out.resize(start + 28, 0);
			out[start] = 0x2d;
			out[start + 1] = 26;
			out[start + 2] = consoles ? 0x1c : 0x0c;
			out[start + 4] = consoles ? 0x19 : 0x17;
			out[start + 5] = 0xff;
			out[start + 6] = consoles ? 0xff : 0x00;
		}
		void PutHtOperation(Bytes& out, uint8_t subset, uint8_t mode)
		{
			const size_t start = out.size();
			out.resize(start + 24, 0);
			out[start] = 0x3d;
			out[start + 1] = 22;
			out[start + 2] = kChannel;
			out[start + 3] = subset;
			out[start + 4] = mode;
		}
		void PutWmm(Bytes& out, bool pairing)
		{
			Append(out, {0xdd, 0x18, 0x00, 0x50, 0xf2, 2, 1, 1, static_cast<uint8_t>(pairing ? 0x82 : 0x81), 0,
						 0x02, 0x54, 0x2f, 0x00, 0x27, 0xa4, 0x00, 0x00, 0x43, 0x54, 0x5e, 0x00, 0x63, 0x54, 0x2f, 0x00});
		}
		void PutBroadcom(Bytes& out) { Append(out, {0xdd, 0x09, 0x00, 0x10, 0x18, 0x02, 0x00, 0x00, 0x04, 0x00, 0x00}); }
		const Bytes& Rsn()
		{
			static const Bytes element = {0x30, 0x14, 1, 0, 0xa4, 0xc0, 0xe1, 4, 1, 0, 0xa4, 0xc0, 0xe1, 4, 1, 0, 0xa4, 0xc0, 0xe1, 2, 0x0c, 0x00};
			return element;
		}
		void PutNintendoWps(Bytes& out, View attributes)
		{
			Append(out, {0xdd, static_cast<uint8_t>(4 + attributes.size()), 0xa4, 0xc0, 0xe1, 0xf4});
			Append(out, attributes);
		}
		Bytes PairingAttributes(bool answer, const std::string& device)
		{
			Bytes out;
			wps::Put8(out, 0x104a, 0x10);
			wps::Put8(out, 0x1044, 2);		 // configured
			wps::Put8(out, 0x1041, 1);		 // a registrar is ready
			wps::Put16(out, 0x1012, 0);		 // for a PIN
			wps::Put16(out, 0x1053, 0x0084);
			if (answer)
			{
				wps::Put8(out, 0x103b, 3); // an access point
				wps::Put(out, 0x1047, wps::kUuid);
				wps::PutDevice(out, device);
				wps::Put16(out, 0x1008, 0x0084);
			}
			return out;
		}
		std::string DeviceName(const Mac& console) { return "WiiU" + Hex(console); }
		std::string PairingName(const Mac& console) { return "WiiU" + Hex(console).substr(0, 11) + Hex(console) + "_STA1"; }

		uint8_t ClassOf(uint8_t tid) // 0 voice, 1 video, 2 background, 3 best effort: the order of U-APSD's bits
		{
			static constexpr uint8_t classes[8] = {3, 2, 2, 3, 1, 1, 0, 0};
			return classes[tid & 7];
		}
		Queue QueueOf(uint8_t tid) { return ClassOf(tid) == 0 ? Queue::Voice : ClassOf(tid) == 1 ? Queue::Video : Queue::BestEffort; }

		// Which packet numbers were seen: none twice, and nothing older than the last 64. (The adapter answers blocks by
		// itself and may hand on a frame of one late, so not merely "newer than the last".)
		struct Window
		{
			uint64_t newest = 0, seen = 0;
			bool Fresh(uint64_t number) const
			{
				if (number > newest)
					return true;
				const uint64_t back = newest - number;
				return number != 0 && back < 64 && !(seen >> back & 1);
			}
			void Mark(uint64_t number)
			{
				if (number > newest)
				{
					const uint64_t step = number - newest;
					seen = step < 64 ? seen << step : 0;
					newest = number;
				}
				seen |= uint64_t{1} << (newest - number);
			}
		};
	}

	std::array<uint8_t, 4> Symbols(const Mac& console)
	{
		const uint8_t last = console[5];
		return {static_cast<uint8_t>(last >> 6), static_cast<uint8_t>(last >> 4 & 3), static_cast<uint8_t>(last >> 2 & 3), static_cast<uint8_t>(last & 3)};
	}

	namespace
	{
		class Core : public std::enable_shared_from_this<Core>
		{
		public:
			Core(Radio& radio, Link::Events events) : m_radio(&radio), m_events(std::move(events)) {}

			bool Pair(const Mac& console, const std::array<uint8_t, 32>& key, int time, std::string& error);
			bool Run(const Pairing& pairing, std::string& error);
			void Stop();
			void Close();
			Link::State Now() const { return m_state; }
			bool Send(uint16_t sourcePort, uint16_t port, View payload, bool media);
			int PictureSpeed(int step);

		private:
			enum class Mode : uint8_t { Off, Pairing, Paired, Normal };
			struct Station
			{
				Mac address{};
				bool associated = false, asked = false; // asked: the key exchange has begun
				Clock::time_point heard{}, begin{}, again{}, probe{};
				int tries = 0;
				std::unique_ptr<Registrar> registrar;
				bool answered = false; // the registrar got a first answer
				std::unique_ptr<Authenticator> authenticator;
				Bytes security; // its RSN element
				bool keyed = false, connected = false;
				Clock::time_point keyedAt{};
				crypto::Ccmp open;
				std::array<Window, 17> windows{};
				std::array<int32_t, 18> last{}; // sequence and fragment numbers: one for each TID, without one, management
				// a frame in fragments
				Bytes parts;
				int32_t partsOf = -1;
				uint8_t partsNext = 0;
				uint64_t partsNumber = 0;
				bool partsSealed = false;
				net::Reassembly pieces;
				uint64_t datagrams = 0, repeats = 0, replays = 0, unreadable = 0, plain = 0, broken = 0;
			};
			struct Item
			{
				uint8_t tid = 0;
				Rate rate = Rate::Ofdm6;
				bool rts = false, seal = true;
				uint16_t type = 0;
				Bytes payload;
				Clock::time_point since;
			};
			struct Air // under m_air
			{
				bool open = false;	  // a station has joined
				bool connected = false;
				Mac address{};
				bool qos = false, asleep = false, tim = false;
				uint8_t delivered = 0, largest = 0; // U-APSD: which classes, and frames at a time (0: all)
				uint8_t rates = 0; // of 802.11n's, the ones it takes (bit n: MCS n)
				crypto::Ccmp seal;
				uint64_t number = 0;
				std::array<std::deque<Item>, 4> waiting;
				uint64_t sent = 0, refused = 0, dropped = 0;
			};

			void Say(const char* format, ...) __attribute__((format(printf, 2, 3)));
			LogLine Log()
			{
				return [this](const std::string& line) { Say("%s", line.c_str()); };
			}
			void SetState(Link::State state, std::string detail, bool now = true);
			void Tell();
			bool Begin(const Mac& console, std::string& error);
			void Enter(Mode mode);
			void Loop();
			milliseconds Tick(Clock::time_point now);
			void Fail(const std::string& detail);

			void Received(const ps5::gamepad::Received& received);
			void Management(View frame, uint8_t kind, int signal);
			void Data(View frame);
			void Body(uint8_t tid, uint16_t type, View payload, bool sealed);
			void Ip(View packet);
			void Eapol(View frame);
			void Join(const uint8_t* from);
			void Associate(View frame, bool again);
			void Drop(const char* why, uint16_t reason); // the station; reason 0: it need not be told
			void StartKeys();
			void KeysDone();
			void Arrived(const char* how);
			void PairingEnded(Registrar::Result result);
			void OnPower(bool asleep, bool trigger, uint8_t tid);

			// under m_air
			void SendManagement(uint8_t kind, const Mac& to, View body, uint8_t retries = 7);
			bool SendData(uint8_t tid, uint16_t type, View payload, Rate rate, bool rts, bool seal);
			Rate MediaRate() const;
			bool Emit(uint8_t tid, uint16_t type, View payload, Rate rate, bool rts, bool seal, bool more, bool last);
			void EmitNull(uint8_t tid, bool last);
			void Wake();
			void Deliver(uint8_t classes, size_t most, bool period, uint8_t tid);
			void UpdateTim();
			void Forget();
			void Beacon(bool pairing);

			Radio* m_radio;
			Link::Events m_events;
			std::atomic<Link::State> m_state{Link::State::Off};

			std::mutex m_control; // Pair, Run and Stop, one after the other
			bool m_started = false;
			Mac m_console{};

			std::mutex m_work;
			std::condition_variable m_wake;
			bool m_quit = false;
			std::thread m_thread;
			Mode m_mode = Mode::Off;
			std::deque<std::pair<Link::State, std::string>> m_tell;
			Pairing m_pairing;
			std::unique_ptr<Station> m_station;
			std::array<uint8_t, 16> m_groupKey{};
			std::string m_name; // the network's
			Clock::time_point m_pairUntil{}, m_next{}, m_scolded{}, m_beaconAt{}, m_waitingFrom{};
			std::string m_lastProblem;
			bool m_heard = false;	 // a GamePad came near the pairing network
			bool m_strangers = false; // told of once
			int m_unfinished = 0;	  // key exchanges in a row that came to nothing
			uint16_t m_ip = 1;

			std::mutex m_lossLock;
			std::string m_loss; // why the adapter is gone
			std::atomic<bool> m_lost{false};
			std::atomic<int> m_step{0};	  // of kAirSteps: how fast video goes
			std::atomic<int> m_signal{0}; // of the GamePad's frames, dBm, 16 times; 0: none heard yet

			std::mutex m_air;
			Air m_out;
			std::array<uint16_t, 9> m_sequence{}; // for each TID, and for everything else
			Bytes m_beacon, m_plain, m_frame;
			size_t m_tim = 0;
			std::atomic<uint16_t> m_datagram{1};
		};

		void Core::Say(const char* format, ...)
		{
			if (!m_events.log)
				return;
			char line[400] = "gamepad: ";
			va_list args;
			va_start(args, format);
			std::vsnprintf(line + 9, sizeof(line) - 9, format, args);
			va_end(args);
			m_events.log(line);
		}

		// ---------------------------------------------------------------- what the owner asks for

		void Core::SetState(Link::State state, std::string detail, bool now)
		{
			m_state = state;
			m_tell.emplace_back(state, std::move(detail));
			if (now)
				Tell();
			else
				m_wake.notify_all();
		}
		void Core::Tell()
		{
			while (!m_tell.empty())
			{
				const auto [state, detail] = std::move(m_tell.front());
				m_tell.pop_front();
				if (m_events.state)
					m_events.state(state, detail.c_str());
			}
		}

		bool Core::Begin(const Mac& console, std::string& error)
		{
			if (m_lost)
			{
				error = "The Wi-Fi adapter is gone.";
				return false;
			}
			if ((console[0] & 1) || console == Mac{})
			{
				error = "The console's address cannot be used.";
				return false;
			}
			if (m_started && console != m_console)
			{
				error = "The Wi-Fi adapter is in use with another address.";
				return false;
			}
			{
				std::lock_guard work(m_work);
				if (!crypto::Random(m_groupKey))
				{
					error = "No random numbers could be had.";
					return false;
				}
				m_console = console;
				if (!m_thread.joinable())
					m_thread = std::thread([self = shared_from_this()] { self->Loop(); });
			}
			if (m_started)
				return true;
			Radio::Setup setup;
			setup.address = console;
			setup.channel = kChannel;
			setup.received = [self = shared_from_this()](const ps5::gamepad::Received& received) { self->Received(received); };
			setup.lost = [self = shared_from_this()](const char* why) {
				{
					std::lock_guard lock(self->m_lossLock);
					self->m_loss = why && *why ? why : "it does not answer";
				}
				self->m_lost = true;
				self->m_wake.notify_all();
			};
			if (!m_radio->Start(setup, error))
			{
				Say("link: the adapter does not start: %s", error.c_str());
				return false;
			}
			m_started = true;
			Say("link: the adapter is on channel %u as %s", static_cast<unsigned>(kChannel), Short(console.data()).c_str());
			return true;
		}

		bool Core::Pair(const Mac& console, const std::array<uint8_t, 32>& key, int time, std::string& error)
		{
			std::lock_guard control(m_control);
			if (!Begin(console, error))
				return false;
			std::lock_guard work(m_work);
			Drop("pairing begins", 3);
			m_pairing = {console, {}, key};
			m_pairUntil = Clock::now() + seconds(std::max(time, 1));
			m_heard = false;
			m_lastProblem.clear();
			const auto symbols = Symbols(console);
			Say("pairing: waiting for a GamePad, %d seconds; the symbols are %u %u %u %u (0 spade, 1 heart, 2 diamond, 3 club)", time, symbols[0], symbols[1], symbols[2], symbols[3]);
			Enter(Mode::Pairing);
			SetState(Link::State::Pairing, "Waiting for the GamePad.", false);
			return true;
		}

		bool Core::Run(const Pairing& pairing, std::string& error)
		{
			if (!pairing.Valid())
			{
				error = "No GamePad is paired.";
				return false;
			}
			std::lock_guard control(m_control);
			if (!Begin(pairing.console, error))
				return false;
			std::lock_guard work(m_work);
			Drop("the network begins anew", 3);
			m_pairing = pairing;
			Say("connecting: waiting for the paired GamePad %s", Short(pairing.gamepad.data()).c_str());
			Enter(Mode::Normal);
			SetState(Link::State::Waiting, "Waiting for the GamePad.", false);
			return true;
		}

		void Core::Stop()
		{
			std::lock_guard control(m_control);
			std::lock_guard work(m_work);
			Drop("the link is stopped", 3);
			m_mode = Mode::Off;
			m_tell.clear();
			m_state = Link::State::Off;
			crypto::Wipe(m_pairing.key.data(), m_pairing.key.size());
		}

		void Core::Close()
		{
			Stop();
			std::thread thread;
			{
				std::lock_guard work(m_work);
				m_quit = true;
				thread = std::move(m_thread);
			}
			m_wake.notify_all();
			if (thread.joinable())
				thread.join();
			std::lock_guard work(m_work); // a radio's callback may still be on its way; it finds the mode off
			m_events = {};
		}

		void Core::Enter(Mode mode)
		{
			m_mode = mode;
			m_strangers = false;
			m_name = mode == Mode::Pairing ? PairingName(m_console) : DeviceName(m_console);
			{
				std::lock_guard air(m_air);
				Beacon(mode == Mode::Pairing);
			}
			m_beaconAt = m_waitingFrom = Clock::now();
			m_wake.notify_all();
		}

		void Core::Fail(const std::string& detail)
		{
			Drop(detail.c_str(), 3);
			m_mode = Mode::Off;
			Say("link: ended: %s", detail.c_str());
			SetState(Link::State::Failed, detail);
		}

		// ---------------------------------------------------------------- the link's thread

		void Core::Loop()
		{
			if (m_events.thread)
				m_events.thread();
			std::unique_lock work(m_work);
			while (!m_quit)
			{
				Tell();
				milliseconds wait(1000);
				if (m_mode != Mode::Off)
				{
					if (m_lost)
					{
						std::string why;
						{
							std::lock_guard lock(m_lossLock);
							why = m_loss;
						}
						Say("link: the adapter is lost: %s", why.c_str());
						Fail("The Wi-Fi adapter was lost: " + why + (why.ends_with('.') ? "" : "."));
						continue;
					}
					wait = Tick(Clock::now());
				}
				m_wake.wait_for(work, wait);
			}
		}

		milliseconds Core::Tick(Clock::time_point now)
		{
			if (m_mode == Mode::Paired)
			{
				if (now < m_next)
					return milliseconds(10);
				Drop("paired", 23);
				Say("connecting: the network is on; waiting for the paired GamePad %s", Short(m_pairing.gamepad.data()).c_str());
				Enter(Mode::Normal);
				SetState(Link::State::Waiting, "Paired. Waiting for the GamePad to connect.");
				return milliseconds(100);
			}
			if (m_mode == Mode::Pairing && now >= m_pairUntil)
			{
				Fail(!m_heard				  ? "No GamePad came. Press SYNC on the GamePad and enter the four symbols, near the console."
					 : m_lastProblem.empty() ? "The time is over before the GamePad was paired."
											 : "The time is over. " + m_lastProblem);
				return milliseconds(1000);
			}
			if (!m_station)
			{
				if (now - m_beaconAt > seconds(60)) // nobody came: what tells the GamePad of the network is given to the adapter anew
				{
					m_beaconAt = now;
					std::lock_guard air(m_air);
					(void)m_radio->SetBeacon(m_beacon, m_tim, kInterval);
				}
				return milliseconds(100);
			}
			m_beaconAt = now;
			Station& station = *m_station;
			if (!station.associated)
			{
				if (now - station.heard > seconds(5))
					Drop("it did not go on to join", 0);
				return milliseconds(50);
			}
			if (!station.asked)
			{
				if (now >= station.begin)
					StartKeys();
				return milliseconds(5);
			}
			if (station.registrar)
			{
				if (now >= station.again)
				{
					if (++station.tries > 5)
					{
						m_lastProblem = "The GamePad stopped answering while it was paired.";
						Say("pairing: no answer to the last message, asked six times");
						Drop("no answer", 23);
						return milliseconds(50);
					}
					station.again = now + seconds(2);
					Eapol({}); // the last message again
				}
				return milliseconds(20);
			}
			if (station.authenticator && station.authenticator->Now() != Authenticator::Result::Done)
			{
				if (now >= station.again)
				{
					if (++station.tries > 4)
					{
						const bool key = station.authenticator->Now() == Authenticator::Result::WrongKey;
						Say("connecting: the key exchange came to nothing (%s, %s)", key ? "the GamePad has another key" : "no answer", station.authenticator->HasKeys() ? "message 3" : "message 1");
						Drop("no keys", 15);
						if (!key && ++m_unfinished >= 2)
						{
							Say("link: the Wi-Fi adapter is started again: the GamePad joins, and the key exchange is not finished");
							m_mode = Mode::Off;
							SetState(Link::State::Again, "The GamePad did not finish connecting. The Wi-Fi adapter is started again.");
							return milliseconds(1000);
						}
						SetState(Link::State::Waiting, key ? "The GamePad came with another console's key. Pair it again." : "The GamePad did not finish connecting. It will try again.");
						return milliseconds(50);
					}
					station.again = now + seconds(1);
					Eapol({});
				}
				return milliseconds(10);
			}
			if (!station.connected && now - station.keyedAt > seconds(4))
				Arrived("it sent nothing of its address");
			// The GamePad sends its buttons all the time. Silence is asked about, then taken for its absence.
			const auto silent = now - station.heard;
			bool asleep;
			{
				std::lock_guard air(m_air);
				asleep = m_out.asleep;
			}
			if (silent > (asleep ? seconds(60) : seconds(10)))
			{
				Drop("nothing was heard of it for too long", 4);
				SetState(Link::State::Waiting, "The GamePad is out of reach or off.");
			}
			else if (silent > seconds(3) && now >= station.probe)
			{
				station.probe = now + seconds(1);
				const Bytes question = net::AskArp(m_console);
				std::lock_guard air(m_air);
				SendData(0, net::kArp, question, Rate::Ofdm12, false, true);
			}
			return milliseconds(100);
		}

		// ---------------------------------------------------------------- sending; m_air is held

		void Core::Beacon(bool pairing)
		{
			Bytes& out = m_beacon;
			out.clear();
			Append(out, {0x80, 0, 0, 0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff});
			Append(out, m_console);
			Append(out, m_console);
			out.resize(24 + 8, 0); // sequence and clock: the adapter's
			out[22] = out[23] = 0;
			AppendLittle16(out, kInterval);
			AppendLittle16(out, pairing ? 0x0001 : 0x0011);
			PutSsid(out, m_name, !pairing);
			PutRates(out);
			m_tim = out.size();
			Append(out, {0x05, 4, 0, kDtim, 0, 0});
			if (!pairing)
				Append(out, Rsn());
			PutHtCapability(out, pairing);
			PutHtOperation(out, pairing ? 0x08 : 0x00, 0);
			if (pairing)
			{
				Append(out, {0xdd, 0x08, 0x00, 0x90, 0x4c, 0x07, 0x00, 0x51, 0x32, 0x06});
				PutNintendoWps(out, PairingAttributes(false, {}));
				PutBroadcom(out);
			}
			PutWmm(out, pairing);
			m_out.tim = false;
			if (!m_radio->SetBeacon(out, m_tim, kInterval))
				Say("link: the adapter does not take the beacon");
		}

		void Core::UpdateTim()
		{
			// What it fetches by U-APSD is not announced, unless everything is fetched so
			bool any = false;
			for (uint8_t c = 0; c < 4; ++c)
				any = any || (!m_out.waiting[c].empty() && (m_out.delivered == 15 || !(m_out.delivered >> c & 1)));
			if (any == m_out.tim || m_beacon.empty())
				return;
			m_out.tim = any;
			m_beacon[m_tim + 5] = any ? 1 << kAid : 0;
			(void)m_radio->SetBeacon(m_beacon, m_tim, kInterval);
		}

		void Core::SendManagement(uint8_t kind, const Mac& to, View body, uint8_t retries)
		{
			Bytes frame{static_cast<uint8_t>(kind << 4), 0, 0, 0};
			Append(frame, to);
			Append(frame, m_console);
			Append(frame, m_console);
			AppendLittle16(frame, static_cast<uint16_t>(m_sequence[8]++ << 4));
			Append(frame, body);
			(void)m_radio->Send({.frame = frame, .rate = Rate::Ofdm6, .queue = Queue::Management, .rts = false, .retries = retries});
		}

		bool Core::Emit(uint8_t tid, uint16_t type, View payload, Rate rate, bool rts, bool seal, bool more, bool last)
		{
			const size_t header = m_out.qos ? 26 : 24, body = 8 + payload.size();
			if (seal && !m_out.seal.Ready())
				return false;
			m_frame.resize(header + body + (seal ? crypto::Ccmp::kHeader + crypto::Ccmp::kProof : 0));
			uint8_t* frame = m_frame.data();
			frame[0] = m_out.qos ? 0x88 : 0x08;
			frame[1] = static_cast<uint8_t>(0x02 | (seal ? 0x40 : 0) | (more ? 0x20 : 0));
			frame[2] = frame[3] = 0;
			std::copy(m_out.address.begin(), m_out.address.end(), frame + 4);
			std::copy(m_console.begin(), m_console.end(), frame + 10);
			std::copy(m_console.begin(), m_console.end(), frame + 16);
			const uint16_t sequence = static_cast<uint16_t>(m_sequence[m_out.qos ? tid & 7 : 8]++ << 4);
			frame[22] = static_cast<uint8_t>(sequence);
			frame[23] = static_cast<uint8_t>(sequence >> 8);
			if (m_out.qos)
			{
				frame[24] = static_cast<uint8_t>(tid | (last ? 0x10 : 0));
				frame[25] = 0;
			}
			const uint8_t llc[8] = {0xaa, 0xaa, 3, 0, 0, 0, static_cast<uint8_t>(type >> 8), static_cast<uint8_t>(type)};
			if (seal)
			{
				m_plain.resize(body);
				std::copy_n(llc, 8, m_plain.begin());
				std::copy(payload.begin(), payload.end(), m_plain.begin() + 8);
				if (!m_out.seal.Seal(View(frame, header), ++m_out.number, m_plain, frame + header))
					return false;
			}
			else
			{
				std::copy_n(llc, 8, frame + header);
				std::copy(payload.begin(), payload.end(), frame + header + 8);
			}
			const bool sent = m_radio->Send({.frame = m_frame, .rate = rate, .queue = m_out.qos ? QueueOf(tid) : Queue::BestEffort, .rts = rts, .retries = rts ? kAirSteps[static_cast<size_t>(m_step.load(std::memory_order_relaxed))].retries : uint8_t{7}});
			(sent ? m_out.sent : m_out.refused)++;
			return sent;
		}

		void Core::EmitNull(uint8_t tid, bool last) // a frame that only says that nothing (more) waits
		{
			Bytes frame{static_cast<uint8_t>(m_out.qos ? 0xc8 : 0x48), 0x02, 0, 0};
			Append(frame, m_out.address);
			Append(frame, m_console);
			Append(frame, m_console);
			AppendLittle16(frame, static_cast<uint16_t>(m_sequence[m_out.qos ? tid & 7 : 8]++ << 4));
			if (m_out.qos)
				Append(frame, {static_cast<uint8_t>(tid | (last ? 0x10 : 0)), 0});
			(void)m_radio->Send({.frame = frame, .rate = Rate::Ofdm6, .queue = m_out.qos ? QueueOf(tid) : Queue::BestEffort, .rts = false, .retries = 7});
		}

		bool Core::SendData(uint8_t tid, uint16_t type, View payload, Rate rate, bool rts, bool seal)
		{
			if (!m_out.open || payload.size() + 8 > kLargestBody)
				return false;
			if (!m_out.asleep)
				return Emit(tid, type, payload, rate, rts, seal, false, false);
			auto& waiting = m_out.waiting[ClassOf(tid)];
			if (waiting.size() >= kWaitingPerClass)
			{
				waiting.pop_front();
				m_out.dropped++;
			}
			waiting.push_back({tid, rate, rts, seal, type, Bytes(payload.begin(), payload.end()), Clock::now()});
			UpdateTim();
			return true;
		}

		void Core::Deliver(uint8_t classes, size_t most, bool period, uint8_t tid)
		{
			const auto now = Clock::now();
			for (auto& waiting : m_out.waiting) // a picture of half a second ago helps nobody
			{
				while (!waiting.empty() && waiting.front().tid == kVideoTid && now - waiting.front().since > milliseconds(500))
				{
					waiting.pop_front();
					m_out.dropped++;
				}
			}
			size_t left = 0;
			for (uint8_t c = 0; c < 4; ++c)
				left += classes >> c & 1 ? m_out.waiting[c].size() : 0;
			size_t turn = std::min(left, most); // how many go now
			if (!turn && (period || most == 1))
				EmitNull(tid, period);
			for (uint8_t c = 0; c < 4 && turn; ++c)
			{
				if (!(classes >> c & 1))
					continue;
				while (turn && !m_out.waiting[c].empty())
				{
					const Item item = std::move(m_out.waiting[c].front());
					m_out.waiting[c].pop_front();
					--left;
					--turn;
					Emit(item.tid, item.type, item.payload, item.rate, item.rts, item.seal, left != 0 && most != SIZE_MAX, period && turn == 0);
				}
			}
			UpdateTim();
		}
		void Core::Wake()
		{
			m_out.asleep = false;
			Deliver(15, SIZE_MAX, false, 0);
		}

		void Core::Forget()
		{
			m_out.open = m_out.connected = m_out.asleep = m_out.qos = false;
			m_out.delivered = m_out.largest = 0;
			for (auto& waiting : m_out.waiting)
				waiting.clear();
			m_out.seal.Clear();
			m_out.number = m_out.sent = m_out.refused = m_out.dropped = 0;
			UpdateTim();
		}

		bool Core::Send(uint16_t sourcePort, uint16_t port, View payload, bool media)
		{
			if (payload.size() + net::kUdpHeaders > net::kMtu)
				return false;
			std::array<uint8_t, net::kMtu> packet;
			std::copy(payload.begin(), payload.end(), packet.begin() + net::kUdpHeaders);
			net::PutUdpHeaders(packet.data(), payload.size(), kConsoleIp, kGamePadIp, sourcePort, port, m_datagram++, media ? 0xa0 : 0);
			std::lock_guard air(m_air);
			if (!m_out.connected || m_lost)
				return false;
			return SendData(media ? kVideoTid : 0, net::kIpv4, View(packet).first(payload.size() + net::kUdpHeaders), media ? MediaRate() : Rate::Ofdm24, media, true);
		}

		// The step's speed, or the next slower one the GamePad takes. With m_air.
		Rate Core::MediaRate() const
		{
			const size_t step = static_cast<size_t>(m_step.load(std::memory_order_relaxed));
			for (size_t i = step; i < kAirSteps.size(); ++i)
				if (m_out.rates >> kAirSteps[i].mcs & 1)
					return kAirSteps[i].rate;
			return step < 3 ? Rate::Ofdm24 : Rate::Ofdm12;
		}

		int Core::PictureSpeed(int step)
		{
			m_step.store(std::clamp(step, 0, static_cast<int>(kAirSteps.size()) - 1), std::memory_order_relaxed);
			return m_signal.load(std::memory_order_relaxed) / 16;
		}

		// ---------------------------------------------------------------- the one GamePad

		void Core::Drop(const char* why, uint16_t reason)
		{
			if (!m_station)
				return;
			const Station& station = *m_station;
			std::lock_guard air(m_air);
			if (station.associated)
			{
				Say("%s: the GamePad %s goes: %s (reason told: %u; %llu datagrams in, %llu frames out, %llu refused, %llu dropped; repeats %llu, replays %llu, unreadable %llu, unprotected %llu, broken %llu)",
					m_mode == Mode::Pairing || m_mode == Mode::Paired ? "pairing" : "connecting", Short(station.address.data()).c_str(), why, static_cast<unsigned>(reason),
					static_cast<unsigned long long>(station.datagrams), static_cast<unsigned long long>(m_out.sent), static_cast<unsigned long long>(m_out.refused),
					static_cast<unsigned long long>(m_out.dropped), static_cast<unsigned long long>(station.repeats), static_cast<unsigned long long>(station.replays),
					static_cast<unsigned long long>(station.unreadable), static_cast<unsigned long long>(station.plain), static_cast<unsigned long long>(station.broken));
			}
			if (reason && !m_lost)
			{
				const uint8_t body[2] = {static_cast<uint8_t>(reason), static_cast<uint8_t>(reason >> 8)};
				SendManagement(12, station.address, body);
			}
			Forget();
			m_station.reset();
		}

		void Core::Join(const uint8_t* from)
		{
			const auto now = Clock::now();
			if (m_station && !std::equal(m_station->address.begin(), m_station->address.end(), from))
				Drop("another one joins", 0);
			if (!m_station)
			{
				m_station = std::make_unique<Station>();
				std::copy_n(from, 6, m_station->address.begin());
				m_station->last.fill(-1);
			}
			m_station->heard = now;
		}

		void Core::Management(View frame, uint8_t kind, int signal)
		{
			if (frame.size() < 24)
				return;
			const uint8_t* from = &frame[10];
			Mac address;
			std::copy_n(from, 6, address.begin());
			const View body = frame.subspan(24);
			const bool pairing = m_mode == Mode::Pairing, ours = std::equal(m_console.begin(), m_console.end(), &frame[4]);
			if (kind == 4) // who is there?
			{
				if (m_mode == Mode::Paired)
					return;
				const View name = Element(body, 0);
				if (name.size() < 2)
					return;
				const bool any = name.size() == 2, exact = name.size() - 2 == m_name.size() && std::equal(m_name.begin(), m_name.end(), name.begin() + 2);
				if (!exact && !(any && pairing))
					return; // the normal network is hidden
				Bytes answer(8, 0);
				bool valid = false;
				const uint64_t clock = m_radio->Tsf(valid);
				for (size_t i = 0; valid && i < 8; ++i)
					answer[i] = static_cast<uint8_t>(clock >> (8 * i));
				AppendLittle16(answer, kInterval);
				AppendLittle16(answer, pairing ? 0x0001 : 0x0011);
				PutSsid(answer, m_name);
				PutRates(answer);
				if (!pairing)
					Append(answer, Rsn());
				PutHtCapability(answer, pairing);
				PutHtOperation(answer, pairing ? 0x08 : 0x00, 0);
				if (pairing)
				{
					Append(answer, {0xdd, 0x05, 0xa4, 0xc0, 0xe1, 0xf5, 0x00});
					PutNintendoWps(answer, PairingAttributes(true, DeviceName(m_console)));
					PutBroadcom(answer);
				}
				PutWmm(answer, pairing);
				if (exact && !m_heard)
				{
					m_heard = true;
					Say("%s: %s asks for this network by name (%d dBm)", pairing ? "pairing" : "connecting", Short(from).c_str(), signal);
				}
				std::lock_guard air(m_air);
				SendManagement(5, address, answer, 2);
				return;
			}
			if (!ours || m_mode == Mode::Paired || !std::equal(m_console.begin(), m_console.end(), &frame[16]))
				return;
			const bool known = m_station && m_station->address == address;
			if (known)
			{
				const int32_t number = Little16(&frame[22]);
				if ((frame[1] & 0x08) && m_station->last[17] == number)
				{
					m_station->repeats++;
					return;
				}
				m_station->last[17] = number;
			}

			if (kind == 11) // may I?
			{
				if (body.size() < 6 || (frame[1] & 0x40) || Little16(&body[2]) != 1)
					return;
				const uint16_t method = Little16(&body[0]);
				uint16_t status = 0;
				if (method != 0)
					status = 13;
				else if (!pairing && address != m_pairing.gamepad)
					status = 1;
				else if (pairing && m_station && !known && Clock::now() - m_station->heard < seconds(10))
					status = 17; // one at a time
				if (!status)
				{
					m_heard = true;
					Say("%s: the GamePad %s is there (%d dBm; the network has been on for %lld s)", pairing ? "pairing" : "connecting", Short(from).c_str(), signal,
						static_cast<long long>(std::chrono::duration_cast<seconds>(Clock::now() - m_waitingFrom).count()));
					Join(from);
				}
				else if (!m_strangers)
				{
					m_strangers = true;
					Say("%s: %s is turned away (%s)", pairing ? "pairing" : "connecting", Short(from).c_str(),
						status == 13 ? "it asks for another way of joining" : status == 17 ? "another one is being paired" : "it is not the paired GamePad");
				}
				const uint8_t answer[6] = {static_cast<uint8_t>(method), static_cast<uint8_t>(method >> 8), 2, 0, static_cast<uint8_t>(status), 0};
				std::lock_guard air(m_air);
				SendManagement(11, address, answer);
				return;
			}
			if (!known)
				return;
			if (kind == 0 || kind == 2)
				Associate(frame, kind == 2);
			else if (kind == 10 || kind == 12)
			{
				Say("%s: the GamePad leaves (its reason %u)", pairing ? "pairing" : "connecting", body.size() >= 2 ? Little16(&body[0]) : 0u);
				const bool told = m_station->associated;
				if (pairing && told && m_lastProblem.empty())
					m_lastProblem = "The GamePad broke it off.";
				Drop("it left", 0);
				if (!pairing && told)
					SetState(Link::State::Waiting, "The GamePad has disconnected.");
			}
			else if (kind == 13 && m_station->associated)
			{
				m_station->heard = Clock::now();
				// Blocks of frames: declined. Its buttons do not need them, and each frame by itself then comes in order.
				if (body.size() >= 9 && body[0] == 3 && body[1] == 0)
				{
					const uint8_t answer[9] = {3, 1, body[2], 37, 0, body[3], body[4], body[5], body[6]};
					std::lock_guard air(m_air);
					SendManagement(13, address, answer);
				}
			}
		}

		void Core::Associate(View frame, bool again)
		{
			const bool pairing = m_mode == Mode::Pairing;
			const size_t fixed = again ? 34 : 28;
			if (frame.size() < fixed || (frame[1] & 0x40))
				return;
			const View elements = frame.subspan(fixed);
			const View name = Element(elements, 0), ht = Element(elements, 45);
			static const uint8_t wmmStart[5] = {0x00, 0x50, 0xf2, 2, 0};
			const View wmm = Element(elements, 0xdd, wmmStart), rsn = Element(elements, 48);
			uint16_t status = 0;
			if (name.size() != m_name.size() + 2 || !std::equal(m_name.begin(), m_name.end(), name.begin() + 2))
				status = 1;
			else if (!pairing)
			{
				// Version 1, one group cipher, one pairwise cipher, one kind of key: Nintendo's numbers for each
				static constexpr size_t kMust = 20;
				if (rsn.size() < kMust)
					status = 40;
				else if (!std::equal(rsn.begin() + 2, rsn.begin() + kMust, Rsn().begin() + 2))
					status = 43;
			}
			const auto now = Clock::now();
			const bool was = m_station->connected;
			Drop("it joins again", 0);
			Join(&frame[10]);
			if (was)
				SetState(Link::State::Waiting, "The GamePad is connecting again.");
			Station& station = *m_station;
			station.last[17] = Little16(&frame[22]);
			station.heard = now;
			if (status)
			{
				Say("%s: the GamePad cannot join (status %u): network \"%.32s\", security %s", pairing ? "pairing" : "connecting", static_cast<unsigned>(status),
					name.size() == m_name.size() + 2 && status != 1 ? m_name.c_str() : "another", rsn.empty() ? "none" : Hex(rsn.first(std::min<size_t>(rsn.size(), 40))).c_str());
				if (pairing)
					m_lastProblem = "The GamePad could not join.";
			}
			else
			{
				station.associated = true;
				station.begin = now + milliseconds(10); // after the answer below has gone out
				station.security.assign(rsn.begin(), rsn.end());
				std::lock_guard air(m_air);
				m_out.open = true;
				m_out.address = station.address;
				m_out.qos = wmm.size() >= 9;
				m_out.delivered = m_out.qos ? wmm[8] & 15 : 0;
				m_out.largest = m_out.qos ? static_cast<uint8_t>((wmm[8] >> 5 & 3) * 2) : 0;
				const uint8_t rates = ht.size() >= 28 ? ht[5] : 0;
				m_out.rates = rates;
				m_step.store(0, std::memory_order_relaxed);
				m_signal.store(0, std::memory_order_relaxed);
				Say("%s: the GamePad joins%s: %s, 802.11n %s (MCS %02x), power saving classes %u", pairing ? "pairing" : "connecting", again ? " again" : "", m_out.qos ? "traffic classes" : "no traffic classes",
					rates ? "yes" : "no", static_cast<unsigned>(rates), static_cast<unsigned>(m_out.delivered));
			}
			Bytes answer;
			AppendLittle16(answer, pairing ? 0x0001 : 0x0011);
			AppendLittle16(answer, status);
			AppendLittle16(answer, status ? 0 : 0xc000 | kAid);
			PutRates(answer);
			if (!ht.empty())
			{
				PutHtCapability(answer, false);
				PutHtOperation(answer, 0x00, ht.size() >= 4 && (ht[2] & 0x10) ? 0 : 0x04); // 0x04: one is there that knows no greenfield
			}
			if (!wmm.empty())
				PutWmm(answer, pairing);
			if (pairing)
				Append(answer, {0xdd, 0x18, 0x00, 0x50, 0xf2, 4, 0x10, 0x4a, 0, 1, 0x10, 0x10, 0x3b, 0, 1, 3, 0x10, 0x49, 0, 6, 0x00, 0x37, 0x2a, 0, 1, 0x20});
			std::lock_guard air(m_air);
			SendManagement(again ? 3 : 1, station.address, answer);
		}

		void Core::StartKeys()
		{
			Station& station = *m_station;
			station.asked = true;
			station.tries = 0;
			Bytes first;
			if (m_mode == Mode::Pairing)
			{
				Registrar::Setup setup;
				setup.console = m_console;
				setup.gamepad = station.address;
				for (const uint8_t symbol : Symbols(m_console))
					setup.pin += static_cast<char>('0' + symbol);
				setup.pin += "5678";
				setup.network = DeviceName(m_console);
				setup.key = m_pairing.key;
				station.registrar = std::make_unique<Registrar>(std::move(setup), Log());
				station.answered = false;
				station.again = Clock::now() + seconds(2);
				const Bytes eap = station.registrar->Begin();
				first = {1, 0, static_cast<uint8_t>(eap.size() >> 8), static_cast<uint8_t>(eap.size())};
				Append(first, eap);
				SetState(Link::State::Pairing, "The GamePad answers. Pairing.");
			}
			else
			{
				Authenticator::Setup setup{m_console, station.address, m_pairing.key, m_groupKey, Rsn(), station.security};
				station.authenticator = std::make_unique<Authenticator>(std::move(setup), Log());
				station.again = Clock::now() + milliseconds(200);
				first = station.authenticator->Begin();
			}
			std::lock_guard air(m_air);
			SendData(kEapolTid, net::kEapol, first, Rate::Ofdm6, false, false);
		}

		// frame: an EAPOL frame of the GamePad's; empty: the time for its answer is over
		void Core::Eapol(View frame)
		{
			Station& station = *m_station;
			if (!frame.empty() && (frame.size() < 4 || Big16(&frame[2]) > frame.size() - 4))
			{
				station.broken++;
				return;
			}
			if (!station.asked)
			{
				if (frame.empty() || frame[1] == 1) // it asks us to begin
					StartKeys();
				return;
			}
			Bytes answer;
			if (station.registrar)
			{
				Bytes eap;
				if (frame.empty())
					eap = station.registrar->Again();
				else if (frame[1] == 1)
				{
					if (station.answered)
					{
						Say("pairing: the GamePad begins again");
						StartKeys();
						return;
					}
					eap = station.registrar->Again();
				}
				else if (frame[1] == 0)
				{
					eap = station.registrar->Answer(frame.subspan(4, Big16(&frame[2])));
					if (!eap.empty())
					{
						station.answered = true;
						station.tries = 0;
						station.again = Clock::now() + seconds(2);
					}
				}
				if (eap.empty())
					return;
				answer = {1, 0, static_cast<uint8_t>(eap.size() >> 8), static_cast<uint8_t>(eap.size())};
				Append(answer, eap);
			}
			else if (station.authenticator)
			{
				if (frame.empty())
					answer = station.authenticator->Again();
				else
				{
					answer = station.authenticator->Answer(frame);
					if (!answer.empty()) // message 3: there are keys, or others than before
					{
						// From here on it may already send with the new key
						station.tries = 0;
						station.again = Clock::now() + milliseconds(200);
						station.windows.fill({});
						if (!station.open.Set(station.authenticator->FrameKey()))
							Say("connecting: the frames' key cannot be used");
					}
					if (station.authenticator->Now() == Authenticator::Result::Broken)
					{
						Drop("the key exchange broke off", 17);
						SetState(Link::State::Waiting, "The GamePad did not finish connecting. It will try again.");
						return;
					}
					if (!station.keyed && station.authenticator->Now() == Authenticator::Result::Done)
						KeysDone();
				}
				if (answer.empty())
					return;
			}
			{
				std::lock_guard air(m_air);
				SendData(kEapolTid, net::kEapol, answer, Rate::Ofdm6, false, false);
			}
			if (station.registrar && station.registrar->Now() != Registrar::Result::Running)
				PairingEnded(station.registrar->Now());
		}

		void Core::PairingEnded(Registrar::Result result)
		{
			const Mac gamepad = m_station->address;
			if (result == Registrar::Result::Done)
			{
				Pairing made = m_pairing;
				made.gamepad = gamepad;
				m_pairing = made;
				Say("pairing: done; the GamePad is %s", Short(gamepad.data()).c_str());
				m_mode = Mode::Paired; // the last answer goes out; then it is let go of and the normal network follows
				m_next = Clock::now() + milliseconds(100);
				if (m_events.paired)
					m_events.paired(made);
				crypto::Wipe(made.key.data(), made.key.size());
				SetState(Link::State::Paired, "The GamePad is paired.");
				m_wake.notify_all();
				return;
			}
			if (result == Registrar::Result::WrongSymbols)
			{
				Fail("The symbols entered on the GamePad are not the ones shown here. Try again.");
				return;
			}
			m_lastProblem = "Pairing broke off.";
			Drop("pairing broke off; it may begin again", 23);
			SetState(Link::State::Pairing, "Pairing broke off. Press SYNC on the GamePad again.");
		}

		void Core::KeysDone()
		{
			Station& station = *m_station;
			station.keyed = true;
			station.keyedAt = Clock::now();
			{
				std::lock_guard air(m_air);
				if (!m_out.seal.Set(station.authenticator->FrameKey()))
					Say("connecting: the frames' key cannot be used");
				m_out.number = 0;
			}
			Say("connecting: the keys are agreed on");
		}

		void Core::Arrived(const char* how)
		{
			Station& station = *m_station;
			if (station.connected || !station.keyed)
				return;
			station.connected = true;
			{
				std::lock_guard air(m_air);
				m_out.connected = true;
			}
			m_unfinished = 0;
			Say("connecting: connected (%s)", how);
			SetState(Link::State::Connected, "The GamePad is connected.");
		}

		// ---------------------------------------------------------------- receiving

		void Core::Received(const ps5::gamepad::Received& received)
		{
			const View frame = received.frame;
			if (frame.size() < 16 || frame.size() > 4096 || (frame[0] & 3) || (frame[10] & 1))
				return;
			std::lock_guard work(m_work);
			if (m_mode == Mode::Off)
				return;
			const uint8_t type = frame[0] >> 2 & 3, kind = frame[0] >> 4;
			if (type == 0)
			{
				Management(frame, kind, received.signal);
				return;
			}
			if (!std::equal(m_console.begin(), m_console.end(), &frame[4]))
				return;
			const bool known = m_station && m_station->associated && std::equal(m_station->address.begin(), m_station->address.end(), &frame[10]);
			if (type == 1)
			{
				if (kind == 10 && known && Little16(&frame[2]) == (0xc000 | kAid)) // a sleeping one asks for one frame
				{
					std::lock_guard air(m_air);
					if (m_out.asleep)
					{
						const uint8_t classes = m_out.delivered == 15 ? 15 : static_cast<uint8_t>(~m_out.delivered & 15);
						Deliver(classes, 1, false, 0);
					}
				}
				return;
			}
			if (type != 2 || frame.size() < 24 || (frame[1] & 3) != 1)
				return;
			if (known)
			{
				if (received.signal)
				{
					const int before = m_signal.load(std::memory_order_relaxed), heard = received.signal * 16;
					m_signal.store(before ? before + (heard - before) / 16 : heard, std::memory_order_relaxed);
				}
				Data(frame);
				return;
			}
			// It thinks it is connected (from before the console was started again): telling it makes it join again
			const auto now = Clock::now();
			if (m_mode == Mode::Normal && std::equal(m_pairing.gamepad.begin(), m_pairing.gamepad.end(), &frame[10]) && now - m_scolded > milliseconds(200))
			{
				m_scolded = now;
				static const uint8_t reason[2] = {7, 0};
				std::lock_guard air(m_air);
				SendManagement(12, m_pairing.gamepad, reason);
			}
		}

		void Core::OnPower(bool asleep, bool trigger, uint8_t tid)
		{
			std::lock_guard air(m_air);
			if (m_out.asleep && !asleep)
				Wake();
			else if (asleep)
			{
				if (m_out.asleep && trigger && m_out.qos && (m_out.delivered >> ClassOf(tid) & 1))
					Deliver(m_out.delivered, m_out.largest ? m_out.largest : SIZE_MAX - 1, true, tid);
				m_out.asleep = true;
			}
		}

		void Core::Data(View frame)
		{
			Station& station = *m_station;
			const uint8_t kind = frame[0] >> 4;
			const bool qos = (kind & 8) != 0, empty = (kind & 4) != 0, sealed = (frame[1] & 0x40) != 0;
			size_t header = qos ? 26 : 24;
			if (frame.size() < header)
				return;
			const uint8_t tid = qos ? frame[24] & 15 : 16;
			const int32_t number = Little16(&frame[22]);
			if ((frame[1] & 0x08) && station.last[tid] == number)
			{
				station.repeats++;
				return;
			}
			station.last[tid] = number;
			if (!(frame[1] & 0x04)) // power saving counts in a frame's last fragment
				OnPower((frame[1] & 0x10) != 0, qos, tid & 7);
			if (empty)
			{
				station.heard = Clock::now();
				return;
			}
			const View bound = frame.first(header);
			if (qos && (frame[1] & 0x80))
				header += 4; // HT control
			if (frame.size() <= header)
				return;

			View body = frame.subspan(header);
			uint64_t count = 0;
			Bytes plain;
			if (sealed)
			{
				if (!station.open.Ready() || body.size() <= crypto::Ccmp::kHeader + crypto::Ccmp::kProof)
				{
					station.unreadable++;
					return;
				}
				plain.resize(body.size() - crypto::Ccmp::kHeader - crypto::Ccmp::kProof);
				if (!station.open.Open(bound, body, plain.data(), count))
				{
					station.unreadable++;
					return;
				}
				if (!station.windows[tid].Fresh(count))
				{
					station.replays++;
					return;
				}
				station.windows[tid].Mark(count);
				body = plain;
			}
			station.heard = Clock::now();

			const uint8_t part = frame[22] & 15;
			const bool more = (frame[1] & 0x04) != 0;
			Bytes whole;
			if (part || more)
			{
				const int32_t which = (number >> 4) << 5 | tid;
				const bool goesOn = part && station.partsOf == which && station.partsNext == part && station.partsSealed == sealed && (!sealed || count == station.partsNumber + 1);
				if (part && !goesOn)
				{
					station.partsOf = -1;
					station.broken++;
					return;
				}
				if (!part)
					station.parts.clear();
				if (station.parts.size() + body.size() > kLargestBody + 64)
				{
					station.partsOf = -1;
					station.broken++;
					return;
				}
				Append(station.parts, body);
				station.partsOf = which;
				station.partsNext = part + 1;
				station.partsNumber = count;
				station.partsSealed = sealed;
				if (more)
					return;
				station.partsOf = -1;
				whole = std::move(station.parts);
				station.parts = {};
				body = whole;
			}

			static const uint8_t llc[6] = {0xaa, 0xaa, 3, 0, 0, 0};
			const auto one = [&](View msdu) {
				if (msdu.size() < 8 || !std::equal(llc, llc + 6, msdu.begin()))
				{
					station.broken++;
					return;
				}
				Body(tid & 7, Big16(&msdu[6]), msdu.subspan(8), sealed);
			};
			if (!qos || !(frame[24] & 0x80))
			{
				one(body);
				return;
			}
			// Several in one. The bit that says so is not part of the proof, so a frame that is not one must not be taken for it
			if (body.size() < 14 || std::equal(llc, llc + 6, body.begin()))
			{
				station.broken++;
				return;
			}
			const Station* same = m_station.get();
			while (body.size() >= 14 && m_station.get() == same)
			{
				const size_t size = Big16(&body[12]);
				if (size > body.size() - 14)
				{
					station.broken++;
					return;
				}
				one(body.subspan(14, size));
				const size_t step = (14 + size + 3) & ~size_t{3};
				if (step >= body.size())
					return;
				body = body.subspan(step);
			}
		}

		void Core::Body(uint8_t, uint16_t type, View payload, bool sealed)
		{
			if (type == net::kEapol)
			{
				Eapol(payload);
				return;
			}
			Station& station = *m_station;
			if (!sealed || !station.keyed)
			{
				if (!station.plain++)
					Say("connecting: the GamePad sends without protection (kind %04x, %zu bytes, %s)", static_cast<unsigned>(type), payload.size(), station.keyed ? "after the keys" : "before the keys are agreed on");
				return;
			}
			if (type == net::kIpv4)
				Ip(payload);
			else if (type == net::kArp)
			{
				bool told = false;
				const Bytes answer = net::AnswerArp(payload, m_console, told);
				if (!answer.empty())
				{
					std::lock_guard air(m_air);
					SendData(0, net::kArp, answer, Rate::Ofdm12, false, true);
				}
				if (told)
					Arrived("it has its address");
			}
		}

		void Core::Ip(View data)
		{
			Station& station = *m_station;
			net::Packet packet;
			if (!station.pieces.Take(data, packet, Clock::now()))
				return;
			net::Udp udp;
			const bool isUdp = net::ReadUdp(packet, udp);
			if (isUdp && udp.port == 67 && udp.sourcePort == 68)
			{
				net::Lease lease;
				const Bytes answer = net::AnswerDhcp(udp.payload, station.address, lease, m_ip++);
				if (answer.empty())
					return;
				{
					std::lock_guard air(m_air);
					SendData(0, net::kIpv4, answer, Rate::Ofdm12, false, true);
				}
				if (lease != net::Lease::Offered)
					Say("connecting: the GamePad asks for its address and %s", lease == net::Lease::Given ? "gets it" : "wants another one: refused");
				if (lease == net::Lease::Given)
					Arrived("it has its address");
				return;
			}
			if (packet.from != kGamePadIp || packet.to != kConsoleIp)
				return;
			Arrived("it uses its address");
			if (isUdp)
			{
				station.datagrams++;
				if (m_events.datagram)
					m_events.datagram(udp.sourcePort, udp.port, udp.payload);
				return;
			}
			const Bytes echo = net::AnswerPing(packet, m_ip++);
			if (!echo.empty())
			{
				std::lock_guard air(m_air);
				SendData(0, net::kIpv4, echo, Rate::Ofdm24, false, true);
			}
		}

		class LinkImpl final : public Link
		{
		public:
			LinkImpl(Radio& radio, Events events) : m_core(std::make_shared<Core>(radio, std::move(events))) {}
			~LinkImpl() override { m_core->Close(); }
			bool Pair(const Mac& console, const std::array<uint8_t, 32>& key, int time, std::string& error) override { return m_core->Pair(console, key, time, error); }
			bool Run(const Pairing& pairing, std::string& error) override { return m_core->Run(pairing, error); }
			void Stop() override { m_core->Stop(); }
			State Now() const override { return m_core->Now(); }
			bool Send(uint16_t sourcePort, uint16_t port, View payload, bool media) override { return m_core->Send(sourcePort, port, payload, media); }
			int PictureSpeed(int step) override { return m_core->PictureSpeed(step); }

		private:
			std::shared_ptr<Core> m_core;
		};
	}

	std::unique_ptr<Link> MakeLink(Radio& radio, Link::Events events) { return std::make_unique<LinkImpl>(radio, std::move(events)); }
}
