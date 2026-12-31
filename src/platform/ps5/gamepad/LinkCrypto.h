// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the cryptography of the GamePad's Wi-Fi (Link.h), on OpenSSL's libcrypto: the key derivations of WPS and WPA2
// with the Wii U's change to each (the result turned left by three bytes), key wrapping, and CCMP's sealing of a frame.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <span>
#include <string_view>
#include <vector>

struct evp_cipher_ctx_st;

namespace ps5::gamepad
{
	using Bytes = std::vector<uint8_t>;
	using View = std::span<const uint8_t>;

	namespace crypto
	{
		using Hash256 = std::array<uint8_t, 32>;

		bool Random(std::span<uint8_t> out);
		void Wipe(void* data, size_t size); // not optimised away
		bool Same(View a, View b);			// in a time that does not depend on where they differ

		Hash256 Sha256(View data);
		Hash256 HmacSha256(View key, std::initializer_list<View> parts);
		std::array<uint8_t, 20> HmacSha1(View key, std::initializer_list<View> parts);
		// IEEE 802.11's PRF with SHA-1; WPS's key derivation with SHA-256 (WSC 1.0h, 7.3)
		void PrfSha1(View key, std::string_view label, View data, std::span<uint8_t> out);
		void WpsKdf(View key, std::string_view label, std::span<uint8_t> out);
		// The Wii U's change to both protocols
		void TurnLeft3(std::span<uint8_t> data);

		bool AesCbc(bool encrypt, const std::array<uint8_t, 16>& key, View iv, View in, std::span<uint8_t> out); // whole blocks
		Bytes AesWrap(View key, View data);					 // RFC 3394; empty on failure
		std::optional<Bytes> AesUnwrap(View key, View data);

		// Diffie-Hellman in RFC 3526's 1536 bit group (WPS). One use: the secret is gone after Shared.
		constexpr size_t kDhSize = 192;
		class DiffieHellman
		{
		public:
			~DiffieHellman() { Wipe(m_secret.data(), m_secret.size()); }
			bool Make(); // a new pair
			const std::array<uint8_t, kDhSize>& Public() const { return m_public; }
			bool Shared(View peer, std::array<uint8_t, kDhSize>& shared);

		private:
			std::array<uint8_t, kDhSize> m_secret{}, m_public{};
		};

		// The pairwise keys: key confirmation, key encryption, and the frames' key
		struct PairwiseKeys
		{
			std::array<uint8_t, 16> confirm{}, encrypt{}, frames{};
			~PairwiseKeys() { Wipe(this, sizeof(*this)); }
		};
		PairwiseKeys DerivePairwise(View preShared, View macA, View macB, View nonceA, View nonceB, bool turned = true);

		// CCMP (IEEE 802.11, 12.5.3): AES in CCM with 8 bytes of proof. One thread at a time.
		class Ccmp
		{
		public:
			static constexpr size_t kHeader = 8, kProof = 8;
			Ccmp() = default;
			~Ccmp() { Clear(); }
			Ccmp(const Ccmp&) = delete;
			Ccmp& operator=(const Ccmp&) = delete;
			bool Set(const std::array<uint8_t, 16>& key);
			void Clear();
			bool Ready() const { return m_seal != nullptr; }
			// header: the frame's 802.11 header. out: body.size() + 16 bytes, the CCMP header first.
			bool Seal(View header, uint64_t number, View body, uint8_t* out);
			// sealed: what follows the 802.11 header. body: sealed.size() - 16 bytes.
			bool Open(View header, View sealed, uint8_t* body, uint64_t& number);

		private:
			evp_cipher_ctx_st* m_seal = nullptr;
			evp_cipher_ctx_st* m_open = nullptr;
		};
	}
}
