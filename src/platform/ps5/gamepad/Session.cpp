// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the conversation with the GamePad (Session.h). Two threads: "GamePadSend" does everything that has its time
// (commands, format messages, pictures' and sound's packets), "GamePadVideo" makes the pictures. What the GamePad wants
// and when is what libdrc's documentation, Barista and Cemu-GP found on real ones; the code is written anew.
//
// A picture's time, on the adapter's clock (TSF), every 16683 1/3 us whether there is a picture or not:
//   -6 ms    the newest picture of the game is taken and encoded
//   0        a format message; its timestamp is 1250 us before now, and the picture's packets carry the same
//   +5 ms    the picture's five chunks, begun at +0, +3, +6, +9 and +11 ms from here and spread out
// A picture that is not ready waits for the next time; one behind schedule is never made up for in a hurry.
#include "gamepad/Session.h"
#include "gamepad/AirSpeed.h"
#include "gamepad/PadEncoder.h"
#include "gamepad/PadInput.h"

#include <pthread.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>

#if defined(__PROSPERO__)
void CemuPS5_ThreadNamed(const char* name); // cpu/ThreadLayout.cpp: off the game's cores
#endif

namespace ps5::gamepad
{
	namespace
	{
		constexpr uint16_t kMessagePort = 50010, kVideoPort = 50020, kAudioPort = 50021, kInputPort = 50022, kCommandPort = 50023;
		constexpr uint16_t kPadPorts = 100; // the GamePad's are higher by this

		// Barista's QP on this very adapter: 32 showed its blocks. Where pictures get too big (AirSpeed.h) it goes
		// up; where they leave room it goes down, as a Wii U's does (12 to 20).
		constexpr int kQp = 28, kQpFine = 16;

		constexpr size_t kVideoPayload = 1694;
		constexpr size_t kSoundFrames = 416;
		constexpr int64_t kTimestampBefore = 1250, kVideoAfter = 5000, kEncodeBefore = 6000;
		constexpr int64_t kChunkFrom[kChunks] = {0, 3000, 6000, 9000, 11000}, kChunkTo[kChunks] = {2500, 5000, 7500, 10000, 13000};
		constexpr int64_t kLateMost = 1000;		   // a format message this late is left out
		constexpr int64_t kPictureMost = 16000;	   // a picture not sent by then is given up
		constexpr int64_t kAgain = 500;			   // a full queue is asked again after this
		constexpr int64_t kSecond = 1000000, kSilence = 3 * kSecond;
		// The GamePad asks in every picture until it shows an IDR, and that takes it two pictures. Another one before that and it
		// starts over, for ever. So a request counts as the IDR's own loss this long after its last packet, and twice as long
		// after every one that did not help.
		constexpr int64_t kHelps = 100000, kHelpsMost = 400000, kStill = 250000;
		constexpr int kAttempts = 10;
		constexpr int64_t kNever = INT64_MAX;

		int64_t NowUs()
		{
			return std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
		}

		void NameThread(const char* name)
		{
#if defined(__PROSPERO__)
			CemuPS5_ThreadNamed(name);
#else
			pthread_setname_np(pthread_self(), name);
#endif
		}

		void Put16(uint8_t* p, uint32_t v)
		{
			p[0] = static_cast<uint8_t>(v);
			p[1] = static_cast<uint8_t>(v >> 8);
		}
		void Put32(uint8_t* p, uint32_t v)
		{
			Put16(p, v);
			Put16(p + 2, v >> 16);
		}
		uint32_t Get16(const uint8_t* p) { return static_cast<uint32_t>(p[0] | p[1] << 8); }

		// The game's sound on its way: one thread writes, one reads, neither waits.
		class SoundRing
		{
		public:
			void Write(std::span<const int16_t> samples)
			{
				const size_t frames = samples.size() / 2;
				const uint64_t head = m_head.load(std::memory_order_relaxed);
				const size_t room = kFrames - static_cast<size_t>(head - m_tail.load(std::memory_order_acquire));
				const size_t count = std::min(frames, room);
				for (size_t i = 0; i < count; ++i)
				{
					m_frames[(head + i) % kFrames][0] = samples[i * 2];
					m_frames[(head + i) % kFrames][1] = samples[i * 2 + 1];
				}
				m_head.store(head + count, std::memory_order_release);
			}
			void Drop() { m_tail.store(m_head.load(std::memory_order_acquire), std::memory_order_release), m_flowing = false; }
			// Silence when there is too little; it starts again with two packets' worth.
			void Read(uint8_t* bytes, size_t frames)
			{
				uint64_t tail = m_tail.load(std::memory_order_relaxed);
				size_t there = static_cast<size_t>(m_head.load(std::memory_order_acquire) - tail);
				if (there > kMostWaiting) // the sound must not fall behind the picture
				{
					tail += there - 2 * kSoundFrames;
					there = 2 * kSoundFrames;
				}
				m_flowing = m_flowing ? there > 0 : there >= 2 * kSoundFrames;
				const size_t count = m_flowing ? std::min(there, frames) : 0;
				for (size_t i = 0; i < count; ++i)
				{
					const int16_t* frame = m_frames[(tail + i) % kFrames];
					Put16(bytes + i * 4, static_cast<uint16_t>(frame[0]));
					Put16(bytes + i * 4 + 2, static_cast<uint16_t>(frame[1]));
				}
				std::memset(bytes + count * 4, 0, (frames - count) * 4);
				m_flowing = m_flowing && count == frames;
				m_tail.store(tail + count, std::memory_order_release);
			}

		private:
			static constexpr size_t kFrames = 8192, kMostWaiting = 3840; // 80 ms
			int16_t m_frames[kFrames][2] = {};
			std::atomic<uint64_t> m_head{0}, m_tail{0};
			bool m_flowing = false; // the reader's
		};

		struct Sending
		{
			EncodedPicture picture;
			uint32_t timestamp = 0;
			int64_t from = 0, at = 0; // the picture's start, the next packet's time
			int chunk = 0;
			size_t packet = 0;
		};

		class PadSession final : public Session
		{
		public:
			PadSession(std::function<uint64_t(bool& valid)> tsf, std::function<bool(uint16_t, uint16_t, std::span<const uint8_t>, bool)> send, std::function<int(int)> air)
				: m_tsf(std::move(tsf)), m_send(std::move(send)), m_air(std::move(air))
			{
				m_picture.Black();
				m_videoThread = std::thread([this] { MakePictures(); });
				m_sendThread = std::thread([this] { SendAll(); });
			}

			~PadSession() override
			{
				Withdraw();
				{
					std::lock_guard lock(m_mutex);
					m_quit = true;
				}
				m_wakeSend.notify_all();
				m_wakeVideo.notify_all();
				m_sendThread.join();
				m_videoThread.join();
			}

			void Connected(bool connected) override
			{
				{
					std::lock_guard lock(m_mutex);
					m_connected = connected;
					m_heardAt = NowUs();
					Forget();
				}
				m_wakeSend.notify_all();
			}

			void Datagram(uint16_t, uint16_t port, std::span<const uint8_t> payload) override
			{
				if (port == kInputPort)
				{
					std::lock_guard lock(m_mutex);
					Input input;
					if (!m_connected || !ReadInput(payload, m_calibration, input))
						return;
					m_heardAt = NowUs();
					input.atNs = static_cast<uint64_t>(m_heardAt) * 1000;
					m_input = input;
					m_stats.input++;
					if (std::exchange(m_inputSeen, true))
						return;
				}
				else if (port == kMessagePort)
				{
					constexpr uint8_t kResync[4] = {1, 0, 0, 0};
					if (payload.size() != 4 || std::memcmp(payload.data(), kResync, 4) != 0)
						return;
					std::lock_guard lock(m_mutex);
					if (!m_connected)
						return;
					m_heardAt = NowUs();
					m_stats.asked++;
					const bool still = m_heardAt - std::exchange(m_askedAt, m_heardAt) < kStill;
					if (!still)
						m_helps = kHelps;
					if (m_idrAhead || m_heardAt < m_idrGone + m_helps)
						return; // it says the same again
					if (still)
						m_helps = std::min(m_helps * 2, kHelpsMost);
					m_needIdr = m_idrAhead = true;
					if (m_speed.Lost(m_heardAt, m_signal))
						ChangeSpeed();
					return;
				}
				else if (port != kCommandPort || !Command(payload))
					return;
				m_wakeSend.notify_all();
			}

			bool Ready() const override { return m_ready.load(std::memory_order_acquire); }

			bool Latest(Input& input) const override
			{
				std::lock_guard lock(m_mutex);
				if (!m_connected || !m_inputSeen || NowUs() - static_cast<int64_t>(m_input.atNs / 1000) > kSecond / 2)
					return false;
				input = m_input;
				return true;
			}

			bool WantPicture() const override { return Ready(); }

			void Give(const uint8_t* rgba, int width, int height, std::atomic<bool>* inUse) override
			{
				if (inUse)
					inUse->store(true, std::memory_order_release);
				std::lock_guard lock(m_mutex);
				if (m_given.rgba) // never taken: this one is newer
					Release(m_given);
				m_given = {rgba, width, height, inUse};
				if (!Ready() || !rgba || width <= 0 || height <= 0)
					Release(m_given);
			}

			void Withdraw() override
			{
				std::unique_lock lock(m_mutex);
				Release(m_given);
				m_taken.wait(lock, [&] { return !m_taking; });
			}

			void Sound(std::span<const int16_t> interleaved) override
			{
				if (Ready())
					m_sound.Write(interleaved);
			}
			void Vibrate(bool on) override { m_vibrate.store(on, std::memory_order_relaxed); }

			Stats TakeStats() override
			{
				std::lock_guard lock(m_mutex);
				Stats stats = std::exchange(m_stats, {});
				if (const uint64_t encoded = std::exchange(m_encoded, 0))
					stats.encodeMs /= static_cast<double>(encoded), stats.qp /= static_cast<double>(encoded);
				stats.signal = m_signal;
				stats.weakest = std::exchange(m_weakest, m_signal);
				stats.mcs = kAirSteps[static_cast<size_t>(m_speed.Step())].mcs;
				stats.slowest = std::exchange(m_slowest, stats.mcs);
				return stats;
			}

		private:
			struct Given
			{
				const uint8_t* rgba = nullptr;
				int width = 0, height = 0;
				std::atomic<bool>* inUse = nullptr;
			};
			void ChangeSpeed() // with the lock
			{
				const int mcs = kAirSteps[static_cast<size_t>(m_speed.Step())].mcs;
				m_step.store(m_speed.Step(), std::memory_order_relaxed);
				m_slowest = std::min(m_slowest, mcs);
				m_stats.changes++;
			}
			static void Release(Given& given)
			{
				if (given.inUse)
					given.inUse->store(false, std::memory_order_release);
				given = {};
			}

			// With the lock: nothing the GamePad said counts any more.
			void Forget()
			{
				m_generation++;
				m_inputSeen = m_uvcSeen = m_configSeen = false;
				m_calibration = {};
				m_answers.clear();
				m_uvc = {};
				m_replied = false;
				m_needIdr = m_idrAhead = true;
				m_havePicture = false;
				m_speed.Reset();
				m_step.store(0, std::memory_order_relaxed);
				m_signal = m_weakest = 0;
				m_ready.store(false, std::memory_order_release);
				Release(m_given);
			}

			// ----- commands

			// True when the sending thread has something to do.
			bool Command(std::span<const uint8_t> packet)
			{
				if (packet.size() < 8)
					return false;
				const uint32_t type = Get16(&packet[0]), query = Get16(&packet[2]), size = Get16(&packet[4]), sequence = Get16(&packet[6]);
				if (type > 3 || query > 2 || size != packet.size() - 8)
					return false;
				std::lock_guard lock(m_mutex);
				if (!m_connected)
					return false;
				m_heardAt = NowUs();
				if (type != 2)
					return false; // it has our question (1), or is asking something of its own that nobody knows an answer to
				if (m_answers.size() < 16)
					m_answers.emplace_back(static_cast<uint16_t>(query), static_cast<uint16_t>(sequence));
				if (!m_asking || query != m_askingQuery || sequence != m_askingSequence)
					return true; // said again: our answer was lost
				const std::span<const uint8_t> reply = packet.subspan(8);
				if (query == 1)
				{
					if (reply.size() < 16)
						return true;
					std::memcpy(m_uvc.data(), reply.data(), m_uvc.size());
					m_uvcSeen = true;
				}
				else
				{
					constexpr size_t kAt = 12 + 4;
					if (reply.size() < 12 || reply[0] != 0x7e || reply[6] != 5 || reply[7] != 6)
						return true;
					// a refusal is an answer too: the usual numbers stay
					if (reply[8] == 0 && reply[9] == 0 && reply.size() == kAt + kCalibrationSize)
						m_calibration = ReadCalibration(reply.subspan(kAt));
					m_configSeen = true;
				}
				m_replied = true;
				return true;
			}

			// The question for now: whether there is a camera and a microphone once a second (it also tells the GamePad that
			// the console is there), and what the GamePad's own memory holds once.
			void AskNext(int64_t now)
			{
				std::unique_lock lock(m_mutex);
				if (!m_connected)
				{
					m_asking = false;
					return;
				}
				if (m_asking && m_replied)
				{
					m_asking = false;
					if (m_askingQuery == 1)
						m_uvcAt = now + kSecond;
				}
				if (m_asking && now < m_askAt)
					return;
				if (m_asking && m_attempts >= kAttempts)
				{
					m_asking = false; // not now; the other one may be answered
					(m_askingQuery == 1 ? m_uvcAt : m_configAt) = now + kSecond;
				}
				if (!m_asking)
				{
					if (now >= m_uvcAt)
						AskUvc();
					else if (!m_configSeen && now >= m_configAt)
						AskConfig();
					else
						return;
					m_asking = true;
					m_replied = false;
					m_attempts = 0;
					m_askingSequence = m_commandSequence++;
					Put16(&m_question[0], 0);
					Put16(&m_question[2], m_askingQuery);
					Put16(&m_question[4], static_cast<uint32_t>(m_question.size() - 8));
					Put16(&m_question[6], m_askingSequence);
				}
				m_attempts++;
				m_askAt = now + kSecond;
				const std::vector<uint8_t> question = m_question;
				lock.unlock();
				(void)m_send(kCommandPort, kCommandPort + kPadPorts, question, false);
			}
			void AskUvc()
			{
				m_askingQuery = 1;
				m_question.assign(8 + 48, 0);
				uint8_t* q = &m_question[8];
				Put16(q + 12, 16000); // the microphone's rate
				if (!m_uvcSeen)
					return;
				// the GamePad's settings, given back to it
				q[0] = 1;
				q[4] = m_uvc[12] != 0;
				std::memcpy(q + 6, &m_uvc[0], 4);
				q[16] = m_uvc[13];
				q[17] = m_uvc[14] != 0;
			}
			void AskConfig()
			{
				m_askingQuery = 0;
				constexpr uint8_t kQuestion[12] = {0x7e, 1, 0, 8, 0, 0x40, 5, 6, 0, 0, 0, 0};
				m_question.assign(8 + sizeof(kQuestion), 0);
				std::memcpy(&m_question[8], kQuestion, sizeof(kQuestion));
			}
			int64_t NextQuestion() const // with the lock
			{
				if (!m_connected)
					return kNever;
				if (m_asking)
					return m_replied ? 0 : m_askAt;
				return m_configSeen ? m_uvcAt : std::min(m_uvcAt, m_configAt);
			}

			// ----- pictures: the encoding thread

			void MakePictures()
			{
				NameThread("GamePadVideo");
				PadEncoder encoder({.qp = kQp});
				EncodedPicture made;
				std::unique_lock lock(m_mutex);
				for (;;)
				{
					m_wakeVideo.wait(lock, [&] { return m_quit || m_encode; });
					if (m_quit)
						return;
					m_encode = false;
					const uint64_t generation = m_generation;
					const bool idr = std::exchange(m_needIdr, false);
					const bool news = m_given.rgba != nullptr;
					if (news)
					{
						Given given = std::exchange(m_given, {});
						m_taking = true;
						lock.unlock();
						ToPadPicture(given.rgba, given.width, given.height, m_picture);
						lock.lock();
						Release(given);
						m_taking = false;
						m_taken.notify_all();
					}
					lock.unlock();
					const int64_t from = NowUs();
					encoder.Source() = m_picture; // the last one again when there is nothing new
					const AirStep& air = kAirSteps[static_cast<size_t>(m_step.load(std::memory_order_relaxed))];
					encoder.SetMost(air.most, air.mostIdr);
					encoder.SetFine(kQpFine, air.most * 7 / 10);
					encoder.SetTime(8000); // of the 16.7 ms there are
					encoder.Encode(idr, made);
					const double ms = static_cast<double>(NowUs() - from) / 1000;
					lock.lock();
					m_encoding = false;
					m_encoded++;
					m_stats.encodeMs += ms;
					m_stats.encodeWorstMs = std::max(m_stats.encodeWorstMs, ms);
					m_stats.news += news;
					m_stats.bytes += made.bytes.size();
					if (!idr)
						m_stats.biggest = std::max(m_stats.biggest, made.bytes.size());
					m_stats.qp += (made.leastQp + made.mostQp) / 2.0;
					if (generation != m_generation)
						continue; // for a GamePad that is gone
					std::swap(m_made, made);
					m_havePicture = true;
				}
			}

			// ----- sending: everything that has its time

			void SendAll()
			{
				NameThread("GamePadSend");
				std::unique_lock lock(m_mutex);
				while (!m_quit)
				{
					if (m_connected && m_inputSeen && NowUs() - m_heardAt > kSilence)
						Forget(); // it is off or away, whatever the link thinks; the questions go on
					if (std::exchange(m_sendGeneration, m_generation) != m_generation)
						StartAnew();
					const bool connected = m_connected, talking = m_inputSeen && m_uvcSeen;
					const auto answers = std::exchange(m_answers, {});
					lock.unlock();

					for (const auto& [query, sequence] : answers)
					{
						uint8_t answer[8];
						Put16(answer, 3);
						Put16(answer + 2, query);
						Put16(answer + 4, 0);
						Put16(answer + 6, sequence);
						(void)m_send(kCommandPort, kCommandPort + kPadPorts, answer, false);
					}
					AskNext(NowUs());
					int64_t next = connected && talking ? Stream() : kNever;

					lock.lock();
					next = std::min(next, NextQuestion());
					if (m_connected && m_inputSeen)
						next = std::min(next, m_heardAt + kSilence + 1);
					if (m_quit || !m_answers.empty() || m_sendGeneration != m_generation || (m_connected && !talking && m_inputSeen && m_uvcSeen))
						continue;
					if (next == kNever)
						m_wakeSend.wait(lock);
					else if (const int64_t now = NowUs(); next > now)
						m_wakeSend.wait_until(lock, std::chrono::steady_clock::time_point(std::chrono::microseconds(next)));
				}
			}

			void StartAnew() // with the lock
			{
				m_asking = false;
				m_uvcAt = m_configAt = 0;
				m_running = false;
				m_sending.reset();
				m_rest = false;
				m_lost = true;
			}

			// The slot's time on the system's clock.
			int64_t FormatAt() const { return static_cast<int64_t>(m_gridFrom + m_slot * 50050 / 3) - m_tsfAhead; }

			// The next thing to do is at the time it returns.
			int64_t Stream()
			{
				bool valid = false;
				const uint64_t tsf = m_tsf(valid);
				const int64_t now = NowUs(), ahead = static_cast<int64_t>(tsf) - now;
				if (!valid)
				{
					// Without the adapter's clock the GamePad takes no picture and no sound: a made-up one it refuses.
					if (std::exchange(m_running, false))
						Broken();
					m_ready.store(false, std::memory_order_release);
					return now + 50000;
				}
				if (m_running && std::abs(ahead - m_tsfAhead) > 20000)
				{
					m_running = false; // the adapter began anew
					Broken();
				}
				if (!m_running)
				{
					m_running = true;
					m_tsfAhead = ahead;
					m_gridFrom = tsf + 20000;
					m_slot = 0;
					m_asked = false;
					m_startVideoAt = kNever;
					m_soundAt = now;
					m_soundSlot = 0;
					m_soundFrom = now;
					m_sound.Drop();
					MarkReady();
				}
				m_tsfAhead = ahead;
				LookAtAir(now);

				// a format message is due, or too late
				if (now >= FormatAt())
				{
					if (now > FormatAt() + kLateMost)
					{
						while (FormatAt() < now)
							m_slot++;
						m_asked = m_rest = false;
						m_startVideoAt = kNever;
					}
					else
					{
						const uint32_t timestamp = static_cast<uint32_t>(m_gridFrom + m_slot * 50050 / 3 - kTimestampBefore);
						SendFormat(timestamp);
						if (!m_rest)
						{
							m_startVideoAt = FormatAt() + kVideoAfter;
							m_startTimestamp = timestamp;
						}
						m_rest = false;
						m_slot++;
						m_asked = false;
					}
				}
				if (now >= m_startVideoAt)
				{
					if (now <= m_startVideoAt + kLateMost)
						StartPicture();
					m_startVideoAt = kNever;
				}
				if (m_sending)
					SendPicture();
				// The slot after an IDR has no picture (m_rest is set as the IDR starts, before this is due).
				if (!m_asked && now >= FormatAt() - kEncodeBefore)
				{
					m_asked = true;
					if (!m_rest)
						AskForPicture();
				}
				if (now >= m_soundAt)
				{
					SendSound(now);
					do // a time that is gone is gone
						m_soundAt = m_soundFrom + static_cast<int64_t>(++m_soundSlot * 26000 / 3);
					while (m_soundAt <= now);
				}
				return std::min({m_soundAt, m_startVideoAt, m_sending ? m_sending->at : kNever, m_asked ? FormatAt() : FormatAt() - kEncodeBefore});
			}

			void LookAtAir(int64_t now)
			{
				const int signal = m_air ? m_air(m_step.load(std::memory_order_relaxed)) : 0;
				std::lock_guard lock(m_mutex);
				m_signal = signal;
				if (!m_weakest || signal < m_weakest)
					m_weakest = signal;
				if (m_speed.Near(now, signal) || m_speed.Calm(now))
					ChangeSpeed();
			}
			void MarkReady()
			{
				std::lock_guard lock(m_mutex);
				if (m_connected && m_inputSeen && m_uvcSeen && m_sendGeneration == m_generation)
					m_ready.store(true, std::memory_order_release);
			}
			void Broken() // what follows cannot build on what was sent
			{
				m_sending.reset();
				m_startVideoAt = kNever;
				m_rest = false;
				m_lost = true;
				std::lock_guard lock(m_mutex);
				m_needIdr = m_idrAhead = true;
			}
			void AskForPicture()
			{
				{
					std::lock_guard lock(m_mutex);
					if (m_encoding || m_havePicture)
						return;
					m_encoding = m_encode = true;
				}
				m_wakeVideo.notify_one();
			}

			void SendFormat(uint32_t timestamp)
			{
				uint8_t packet[32] = {4, 0, 0, 0, 0x11, 0x11, 0x81, 0x08};
				Put32(packet + 8, timestamp);
				Put32(packet + 12, 16000);
				Put32(packet + 16, 16000);
				Put32(packet + 20, 21000);
				Put32(packet + 24, 21000);
				(void)m_send(kAudioPort, kAudioPort + kPadPorts, packet, true);
			}

			void SendSound(int64_t now)
			{
				uint8_t packet[8 + kSoundFrames * 4];
				packet[0] = static_cast<uint8_t>(0x20 | (m_vibrate.load(std::memory_order_relaxed) ? 8 : 0) | (m_soundSequence >> 8 & 3));
				packet[1] = static_cast<uint8_t>(m_soundSequence);
				packet[2] = static_cast<uint8_t>(kSoundFrames * 4 >> 8);
				packet[3] = static_cast<uint8_t>(kSoundFrames * 4 & 0xff);
				Put32(packet + 4, static_cast<uint32_t>(now + m_tsfAhead));
				m_sound.Read(packet + 8, kSoundFrames);
				m_soundSequence = (m_soundSequence + 1) & 1023;
				if (m_send(kAudioPort, kAudioPort + kPadPorts, packet, true))
				{
					std::lock_guard lock(m_mutex);
					m_stats.audio++;
				}
			}

			static std::pair<size_t, size_t> Chunk(const EncodedPicture& picture, int chunk)
			{
				return {chunk ? picture.ends[static_cast<size_t>(chunk - 1)] : 0, picture.ends[static_cast<size_t>(chunk)]};
			}

			void StartPicture()
			{
				std::lock_guard lock(m_mutex);
				if (!m_havePicture || m_sendGeneration != m_generation)
				{
					m_stats.late++;
					return;
				}
				m_havePicture = false;
				if (m_lost && !m_made.idr)
					return; // it builds on one that never went out whole
				m_lost = false;
				if (m_made.idr)
				{
					m_idrAhead = false;
					m_idrGone = kNever - kHelpsMost; // not yet
				}
				// The slot after an IDR stays empty; at the slowest speed every second one does, and
				// so does the one after a picture that stays too big however coarse it is.
				const int step = m_step.load(std::memory_order_relaxed);
				const AirStep& air = kAirSteps[static_cast<size_t>(step)];
				m_rest = m_made.idr || air.everySecond || m_made.bytes.size() > air.most + air.most / 4;
				m_sending.emplace();
				std::swap(m_sending->picture, m_made);
				m_sending->timestamp = m_startTimestamp;
				m_sending->from = m_sending->at = m_startVideoAt;
				m_stats.pictures++;
				m_stats.idr += m_sending->picture.idr;
			}

			void SendPicture()
			{
				while (m_sending && NowUs() >= m_sending->at)
				{
					Sending& s = *m_sending;
					const auto [begin, end] = Chunk(s.picture, s.chunk);
					const size_t count = (end - begin + kVideoPayload - 1) / kVideoPayload;
					const size_t from = begin + s.packet * kVideoPayload, size = std::min(kVideoPayload, end - from);
					const bool last = s.packet + 1 == count, idr = s.picture.idr;

					uint8_t packet[16 + kVideoPayload];
					packet[0] = static_cast<uint8_t>(0xf0 | m_videoSequence >> 8);
					packet[1] = static_cast<uint8_t>(m_videoSequence);
					packet[2] = static_cast<uint8_t>(0x08 | (idr ? 0x80 : 0) | (s.chunk == 0 && s.packet == 0 ? 0x40 : 0) | (last ? 0x20 : 0) | (last && s.chunk == kChunks - 1 ? 0x10 : 0) | size >> 8);
					packet[3] = static_cast<uint8_t>(size);
					for (int i = 0; i < 4; ++i)
						packet[4 + i] = static_cast<uint8_t>(s.timestamp >> (24 - 8 * i));
					constexpr uint8_t kIdr[8] = {0x80, 0x82, 0x00, 0x83, 0x85, 0x06, 0, 0}, kPredicted[8] = {0x82, 0x00, 0x83, 0x85, 0x06, 0, 0, 0};
					std::memcpy(packet + 8, idr ? kIdr : kPredicted, 8);
					std::memcpy(packet + 16, &s.picture.bytes[from], size);
					if (!m_send(kVideoPort, kVideoPort + kPadPorts, {packet, 16 + size}, true))
					{
						s.at = NowUs() + kAgain;
						if (s.at <= s.from + kPictureMost)
							return;
						// The air cannot take it. The rest is worth nothing now, nor is what builds on it.
						Broken();
						return;
					}
					m_videoSequence = (m_videoSequence + 1) & 1023;
					if (!last)
						s.packet++;
					else if (s.packet = 0; ++s.chunk == kChunks)
					{
						if (idr)
						{
							std::lock_guard lock(m_mutex);
							m_idrGone = NowUs();
						}
						m_sending.reset();
						return;
					}
					// times are counted from the picture's start: one late packet makes no other late
					const auto [b, e] = Chunk(s.picture, s.chunk);
					const int64_t packets = static_cast<int64_t>((e - b + kVideoPayload - 1) / kVideoPayload);
					const int64_t first = kChunkFrom[s.chunk], spread = kChunkTo[s.chunk] - first;
					s.at = s.from + first + (packets > 1 ? spread * static_cast<int64_t>(s.packet) / (packets - 1) : 0);
				}
			}

			const std::function<uint64_t(bool& valid)> m_tsf;
			const std::function<bool(uint16_t, uint16_t, std::span<const uint8_t>, bool)> m_send;
			const std::function<int(int)> m_air; // may be empty

			mutable std::mutex m_mutex; // never held while m_tsf, m_send or m_air run
			std::condition_variable m_wakeSend, m_wakeVideo, m_taken;
			std::thread m_sendThread, m_videoThread;
			std::atomic<bool> m_ready{false}, m_vibrate{false};
			std::atomic<int> m_step{0}; // m_speed's, for the other threads
			SoundRing m_sound;

			// with the lock
			bool m_quit = false, m_connected = false, m_inputSeen = false, m_uvcSeen = false, m_configSeen = false;
			int64_t m_heardAt = 0;
			uint64_t m_generation = 0; // of the conversation
			Input m_input;
			Calibration m_calibration;
			std::vector<std::pair<uint16_t, uint16_t>> m_answers; // replies to be confirmed
			std::array<uint8_t, 16> m_uvc{};
			bool m_asking = false, m_replied = false;
			uint16_t m_askingQuery = 0, m_askingSequence = 0;
			Given m_given;
			bool m_taking = false;					   // a given picture is being read
			bool m_encode = false, m_encoding = false; // asked for; not finished
			bool m_havePicture = false;				   // m_made waits for its time
			bool m_needIdr = true, m_idrAhead = true;  // to be encoded; to be sent
			int64_t m_idrGone = 0;					   // when the last IDR's last packet went
			int64_t m_helps = kHelps, m_askedAt = 0;   // the wait for it to help; when the GamePad asked last
			AirSpeed m_speed;
			int m_signal = 0, m_weakest = 0, m_slowest = kAirSteps[0].mcs;
			EncodedPicture m_made;
			Stats m_stats;
			uint64_t m_encoded = 0;

			PadPicture m_picture; // the encoding thread's

			// the sending thread's
			uint64_t m_sendGeneration = UINT64_MAX;
			std::vector<uint8_t> m_question;
			uint16_t m_commandSequence = 0;
			int m_attempts = 0;
			int64_t m_askAt = 0, m_uvcAt = 0, m_configAt = 0;
			bool m_running = false, m_asked = false;
			int64_t m_tsfAhead = 0; // of the system's clock
			uint64_t m_gridFrom = 0, m_slot = 0;
			int64_t m_startVideoAt = kNever;
			uint32_t m_startTimestamp = 0;
			std::optional<Sending> m_sending;
			bool m_rest = false, m_lost = true; // no picture in the next slot; only an IDR may follow
			uint32_t m_videoSequence = 0, m_soundSequence = 0;
			int64_t m_soundAt = 0, m_soundFrom = 0;
			uint64_t m_soundSlot = 0;
		};
	}

	std::unique_ptr<Session> MakeSession(std::function<uint64_t(bool& valid)> tsf, std::function<bool(uint16_t, uint16_t, std::span<const uint8_t>, bool)> send, std::function<int(int)> air)
	{
		return std::make_unique<PadSession>(std::move(tsf), std::move(send), std::move(air));
	}
}
