// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the two conversations that end in a key, without the air around them (Link.cpp has that):
//   Registrar      pairing: Wi-Fi Protected Setup 1.0 as the Wii U runs it. The GamePad is the enrollee, the four symbols and
//                  5678 are the PIN, and what it gets is the normal network's name and key.
//   Authenticator  connecting: WPA2's four messages, with Nintendo's own numbers for the cipher and the key's kind.
// Both answer a frame with a frame. A lost one is sent again by asking Again().
#pragma once

#include "gamepad/LinkCrypto.h"

#include <functional>
#include <string>

namespace ps5::gamepad
{
	using LogLine = std::function<void(const std::string& line)>;

	// Attributes of WPS: a type and a length of 16 bits each, big endian. False when the last one is cut off.
	namespace wps
	{
		void Put(Bytes& out, uint16_t type, View value);
		void Put8(Bytes& out, uint16_t type, uint8_t value);
		void Put16(Bytes& out, uint16_t type, uint16_t value);
		void PutText(Bytes& out, uint16_t type, const std::string& value);
		bool WellFormed(View attributes);
		View Find(View attributes, uint16_t type); // empty when it is not there
		void PutDevice(Bytes& out, const std::string& name); // who the Wii U says it is
		extern const std::array<uint8_t, 16> kUuid;
	}

	class Registrar
	{
	public:
		struct Setup
		{
			std::array<uint8_t, 6> console{}, gamepad{};
			std::string pin;
			std::string network; // the normal one's name
			std::array<uint8_t, 32> key{};
		};
		enum class Result : uint8_t
		{
			Running,
			Done,		  // the GamePad has the key
			WrongSymbols,
			Broken,		  // something else went wrong; it can be begun again
		};
		Registrar(Setup setup, LogLine log) : m_setup(std::move(setup)), m_log(std::move(log)) {}
		~Registrar() { Wipe(); }

		// EAP packets (what follows the EAPOL header). An empty answer: nothing is to be sent.
		Bytes Begin();
		Bytes Answer(View eap);
		const Bytes& Again() const { return m_last; }
		Result Now() const { return m_result; }

	private:
		enum class Await : uint8_t { Nothing, Identity, M1, M3, M5, M7, Done, Nack };
		Bytes Request(uint8_t type, View data);
		Bytes Wsc(uint8_t operation, View message);
		Bytes End(Result result);
		Bytes Refuse(uint16_t error, Result result);
		Bytes Message(uint8_t operation, View message);
		Bytes OnM1(View message);
		Bytes OnM3(View message);
		Bytes OnM5(View message);
		Bytes OnM7(View message);
		void Head(Bytes& out, uint8_t message) const;
		bool Seal(Bytes& message, Bytes& plain); // the encrypted settings
		void Sign(Bytes& message);
		bool Signed(View message) const;
		// The enrollee's secret number in it, checked against the hash of M3
		enum class Secret : uint8_t { Right, Wrong, Unreadable };
		Secret CheckSecret(View message, uint16_t attribute, View half, const crypto::Hash256& promised) const;
		void Wipe();

		Setup m_setup;
		LogLine m_log;
		Result m_result = Result::Running, m_after = Result::Broken;
		Await m_await = Await::Nothing;
		uint8_t m_id = 0;
		Bytes m_last;			  // the last EAP packet sent
		Bytes m_previous;		  // the last WPS message, sent or received: the next one's proof covers it
		Bytes m_parts;			  // a message that comes in pieces
		size_t m_partsSize = 0;
		uint8_t m_partsOperation = 0;
		crypto::DiffieHellman m_exchange;
		std::array<uint8_t, crypto::kDhSize> m_peerPublic{};
		std::array<uint8_t, 16> m_peerNonce{}, m_nonce{};
		std::array<uint8_t, 32> m_authKey{};
		std::array<uint8_t, 16> m_wrapKey{};
		std::array<uint8_t, 16> m_half1{}, m_half2{};	  // from the PIN's halves
		std::array<uint8_t, 16> m_secret1{}, m_secret2{}; // ours
		crypto::Hash256 m_hash1{}, m_hash2{};			  // the GamePad's
	};

	class Authenticator
	{
	public:
		struct Setup
		{
			std::array<uint8_t, 6> console{}, gamepad{};
			std::array<uint8_t, 32> key{};
			std::array<uint8_t, 16> groupKey{};
			Bytes ours, theirs; // the RSN elements of the beacon and of the association request
		};
		enum class Result : uint8_t { Running, Done, WrongKey, Broken };
		Authenticator(Setup setup, LogLine log) : m_setup(std::move(setup)), m_log(std::move(log)) {}
		~Authenticator() { crypto::Wipe(m_setup.key.data(), 32); crypto::Wipe(m_setup.groupKey.data(), 16); }

		// EAPOL frames, whole
		Bytes Begin();
		Bytes Answer(View frame);
		Bytes Again(); // the last message with a new number; the GamePad may answer either
		Result Now() const { return m_result; }
		bool HasKeys() const { return m_step > 1; }
		const std::array<uint8_t, 16>& FrameKey() const { return m_keys.frames; }

	private:
		Bytes Build();
		Bytes Ignore(const char* why); // told of, three times an exchange
		Setup m_setup;
		LogLine m_log;
		int m_ignored = 0;
		Result m_result = Result::Running;
		int m_step = 0; // 1: the first message is out, 2: the third, 3: done
		uint64_t m_counter = 0, m_firstOfStep = 0;
		std::array<uint8_t, 32> m_nonce{}, m_theirNonce{};
		crypto::PairwiseKeys m_keys;
	};
}
