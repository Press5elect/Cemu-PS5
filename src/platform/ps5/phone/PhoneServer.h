// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Phone GamePad: the GamePad's screen on a phone, and the phone's finger as its touch screen.
//
// A small web server of the title's own (after the Remote Control of PSSwanStation, Press5elect,
// GPL-3.0-or-later, which has the same shape on the same console). It serves one page at "/". The page
// opens a WebSocket at "/ws" with the key the QR code carries, and then:
//   to the phone     a binary message: a type byte and its body
//                      1  a picture: its number (32 bits, little endian), then a JPEG
//                      2  the state: 0 no game, 1 a game without a GamePad picture yet, 2 a game,
//                         3 another phone took over (the server closes the connection after it)
//   from the phone   a binary message
//                      1  the finger at x, y (16 bits each, little endian, 0..65535 across the screen)
//                      2  the finger lifted
//                      3  a picture is on the screen: its number (32 bits)
//                      4  the page is still there (once a second)
//
// Never slower than the phone: at most kInFlight pictures are on their way, and a picture is only taken
// from the game when one can be sent (WantPicture), so a slow phone or network gets fewer pictures and the
// game is never waited for. A picture equal to the last is not sent. One phone at a time; a second one
// takes over and the first is told.
//
// No Cemu here: the title and the tests (ps5/tests/phone) build the same files.
#pragma once

#include "phone/PhoneTouch.h"
#include "vulkan/PadPictureHook.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace ps5::phone
{
	constexpr int kPort = 3312; // PSSwanStation's Remote Control has 3311
	constexpr int kPictureWidth = 854, kPictureHeight = 480; // the GamePad's screen
	constexpr int kQuality = 85;

	enum class GameState : uint8_t
	{
		NoGame,
		NoPicture,
		Playing,
		TakenOver,
	};

	// What was measured since the last look.
	struct Stats
	{
		uint64_t sent = 0;		// pictures
		uint64_t same = 0;		// equal to the last, not sent
		uint64_t bytes = 0;
		uint64_t touches = 0;	// events
		double encodeMs = 0;	// a picture's JPEG, on average
		double shownMs = 0;		// from the picture given to the phone's word that it is shown, on average
		double shownWorstMs = 0;
		double seconds = 0;
	};

	class Server final : public PS5PadPictureSink
	{
	public:
		using Log = std::function<void(const char*)>;
		explicit Server(Log log) : m_log(std::move(log)) {}
		~Server() { Stop(); }

		// False when the port could not be opened (said in the log); Running() then stays false.
		bool Start(int port, const std::string& key);
		void Stop();
		bool Running() const { return m_running.load(); }
		void SetKey(const std::string& key); // the phone there now is let go
		bool Connected() const { return m_connected.load(); }
		void SetState(GameState state);

		// The game's side, on the GPU thread. WantPicture: a phone is there and can take one. Give: RGBA,
		// 4 bytes a pixel, which must stay as it is until `inUse` is false again (the server sets it).
		bool WantPicture() const override { return m_connected.load(std::memory_order_acquire) && m_onTheWay.load(std::memory_order_acquire) < kInFlight; }
		// The game sent a GamePad picture (taken or not): from here on the state is Playing.
		void PictureSeen() override
		{
			if (!m_seen.load(std::memory_order_relaxed))
				FirstPicture();
		}
		// A phone has waited a moment for its first picture: the game's last one is wanted again.
		bool NeedsPicture() const override;
		void Give(const uint8_t* rgba, int width, int height, std::atomic<bool>* inUse) override;
		// Every picture given is let go of when this returns (the pictures' memory goes away).
		void Withdraw() override;

		TouchQueue& Touch() { return m_touch; }
		Stats TakeStats();

		static constexpr int kInFlight = 2;

	private:
		struct Connection;
		struct Picture
		{
			const uint8_t* rgba = nullptr;
			int width = 0, height = 0;
			std::atomic<bool>* inUse = nullptr;
			uint64_t givenUs = 0;
		};
		void FirstPicture();
		bool Listen();
		void Accept();
		void Handle(const std::shared_ptr<Connection>& connection);
		void Phone(const std::shared_ptr<Connection>& connection);
		void Message(Connection& connection, const uint8_t* data, size_t size);
		void Encode();
		bool Send(Connection& connection, int opcode, const uint8_t* head, size_t headSize, const uint8_t* body, size_t bodySize);
		void SendState(Connection& connection, GameState state);
		void Say(const char* format, ...) __attribute__((format(printf, 2, 3)));

		Log m_log;
		int m_port = 0;
		std::atomic<int> m_listener{-1};
		std::atomic<bool> m_running{false}, m_quit{false}, m_connected{false};
		std::atomic<int> m_onTheWay{0};
		std::atomic<int> m_handlers{0};
		std::thread m_accept, m_encode;

		std::mutex m_mutex; // the key, the phone, the state
		std::string m_key;
		std::shared_ptr<Connection> m_phone;
		GameState m_state = GameState::NoGame;
		std::atomic<bool> m_seen{false};
		std::atomic<bool> m_fresh{true}; // the next picture is sent even when it equals the last (a new phone, a new state)
		std::atomic<uint64_t> m_freshSince{0};

		std::mutex m_pictureMutex;
		std::condition_variable m_pictureWait;
		Picture m_next;
		bool m_encoding = false;

		std::mutex m_statsMutex;
		Stats m_stats;
		uint64_t m_shown = 0;
		uint64_t m_statsFrom = 0;
		uint64_t m_sentAt[16] = {}; // when the picture of each number was given
		uint32_t m_number = 0;

		TouchQueue m_touch;
	};

	// A new key: 16 letters and digits from the system's random numbers; "" when it has none.
	std::string NewKey();
	bool ValidKey(const std::string& key);
	// This console's address on the local network; "" when there is none.
	std::string LocalAddress();
	// What the QR code says and the phone opens.
	std::string Address(const std::string& ip, int port, const std::string& key);
}
