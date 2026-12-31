// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - see LinkCrypto.h.
#include "gamepad/LinkCrypto.h"

#include <openssl/bn.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/sha.h>

#include <algorithm>
#include <cstring>
#include <memory>

namespace ps5::gamepad::crypto
{
	namespace
	{
		struct Free
		{
			void operator()(EVP_CIPHER_CTX* p) const { EVP_CIPHER_CTX_free(p); }
			void operator()(BIGNUM* p) const { BN_clear_free(p); }
			void operator()(BN_CTX* p) const { BN_CTX_free(p); }
		};
		using CipherContext = std::unique_ptr<EVP_CIPHER_CTX, Free>;
		using Number = std::unique_ptr<BIGNUM, Free>;
		using NumberContext = std::unique_ptr<BN_CTX, Free>;

		template<size_t Size>
		std::array<uint8_t, Size> Hmac(const EVP_MD* hash, View key, std::initializer_list<View> parts)
		{
			std::array<uint8_t, Size> out{};
			Bytes all;
			size_t total = 0;
			for (const View& part : parts)
				total += part.size();
			all.reserve(total);
			for (const View& part : parts)
				all.insert(all.end(), part.begin(), part.end());
			unsigned length = 0;
			static const uint8_t none = 0;
			HMAC(hash, key.empty() ? &none : key.data(), static_cast<int>(key.size()), all.empty() ? &none : all.data(), all.size(), out.data(), &length);
			Wipe(all.data(), all.size());
			return out;
		}
	}

	bool Random(std::span<uint8_t> out) { return RAND_bytes(out.data(), static_cast<int>(out.size())) == 1; }
	void Wipe(void* data, size_t size)
	{
		if (size)
			OPENSSL_cleanse(data, size);
	}
	bool Same(View a, View b) { return a.size() == b.size() && CRYPTO_memcmp(a.data(), b.data(), a.size()) == 0; }

	Hash256 Sha256(View data)
	{
		Hash256 out;
		SHA256(data.data(), data.size(), out.data());
		return out;
	}
	Hash256 HmacSha256(View key, std::initializer_list<View> parts) { return Hmac<32>(EVP_sha256(), key, parts); }
	std::array<uint8_t, 20> HmacSha1(View key, std::initializer_list<View> parts) { return Hmac<20>(EVP_sha1(), key, parts); }

	void PrfSha1(View key, std::string_view label, View data, std::span<uint8_t> out)
	{
		const View name(reinterpret_cast<const uint8_t*>(label.data()), label.size());
		const uint8_t zero = 0;
		for (uint8_t i = 0; !out.empty(); ++i)
		{
			auto block = HmacSha1(key, {name, View(&zero, 1), data, View(&i, 1)});
			const size_t part = std::min(out.size(), block.size());
			std::memcpy(out.data(), block.data(), part);
			Wipe(block.data(), block.size());
			out = out.subspan(part);
		}
	}

	void WpsKdf(View key, std::string_view label, std::span<uint8_t> out)
	{
		const View name(reinterpret_cast<const uint8_t*>(label.data()), label.size());
		const uint32_t bits = static_cast<uint32_t>(out.size() * 8);
		const uint8_t size[4] = {static_cast<uint8_t>(bits >> 24), static_cast<uint8_t>(bits >> 16), static_cast<uint8_t>(bits >> 8), static_cast<uint8_t>(bits)};
		for (uint8_t i = 1; !out.empty(); ++i)
		{
			const uint8_t number[4] = {0, 0, 0, i};
			auto block = HmacSha256(key, {View(number), name, View(size)});
			const size_t part = std::min(out.size(), block.size());
			std::memcpy(out.data(), block.data(), part);
			Wipe(block.data(), block.size());
			out = out.subspan(part);
		}
	}

	void TurnLeft3(std::span<uint8_t> data)
	{
		if (data.size() > 3)
			std::rotate(data.begin(), data.begin() + 3, data.end());
	}

	bool AesCbc(bool encrypt, const std::array<uint8_t, 16>& key, View iv, View in, std::span<uint8_t> out)
	{
		if (iv.size() != 16 || in.empty() || in.size() % 16 || out.size() != in.size())
			return false;
		const CipherContext context(EVP_CIPHER_CTX_new());
		int length = 0;
		return context && EVP_CipherInit_ex(context.get(), EVP_aes_128_cbc(), nullptr, key.data(), iv.data(), encrypt) == 1 &&
			   EVP_CIPHER_CTX_set_padding(context.get(), 0) == 1 &&
			   EVP_CipherUpdate(context.get(), out.data(), &length, in.data(), static_cast<int>(in.size())) == 1 && length == static_cast<int>(in.size());
	}

	namespace
	{
		std::optional<Bytes> Wrap(bool wrap, View key, View data)
		{
			if (key.size() != 16 || data.size() % 8 || data.size() < (wrap ? 16u : 24u) || data.size() > 4096)
				return std::nullopt;
			const CipherContext context(EVP_CIPHER_CTX_new());
			if (!context)
				return std::nullopt;
			EVP_CIPHER_CTX_set_flags(context.get(), EVP_CIPHER_CTX_FLAG_WRAP_ALLOW);
			Bytes out(data.size() + 16);
			int length = 0;
			if (EVP_CipherInit_ex(context.get(), EVP_aes_128_wrap(), nullptr, key.data(), nullptr, wrap) != 1 ||
				EVP_CipherUpdate(context.get(), out.data(), &length, data.data(), static_cast<int>(data.size())) != 1 || length != static_cast<int>(wrap ? data.size() + 8 : data.size() - 8))
			{
				Wipe(out.data(), out.size());
				return std::nullopt;
			}
			out.resize(static_cast<size_t>(length));
			return out;
		}
	}
	Bytes AesWrap(View key, View data) { return Wrap(true, key, data).value_or(Bytes{}); }
	std::optional<Bytes> AesUnwrap(View key, View data) { return Wrap(false, key, data); }

	bool DiffieHellman::Make()
	{
		const NumberContext context(BN_CTX_new());
		const Number prime(BN_get_rfc3526_prime_1536(nullptr)), base(BN_new()), result(BN_new());
		if (!context || !prime || !base || !result || !Random(m_secret))
			return false;
		m_secret[0] = 0; // below the prime
		m_secret[1] |= 0x80;
		const Number secret(BN_bin2bn(m_secret.data(), static_cast<int>(m_secret.size()), nullptr));
		if (!secret || !BN_set_word(base.get(), 2))
			return false;
		BN_set_flags(secret.get(), BN_FLG_CONSTTIME);
		return BN_mod_exp(result.get(), base.get(), secret.get(), prime.get(), context.get()) == 1 &&
			   BN_bn2binpad(result.get(), m_public.data(), static_cast<int>(m_public.size())) == static_cast<int>(m_public.size());
	}

	bool DiffieHellman::Shared(View peer, std::array<uint8_t, kDhSize>& shared)
	{
		if (peer.empty() || peer.size() > kDhSize)
			return false;
		const NumberContext context(BN_CTX_new());
		const Number prime(BN_get_rfc3526_prime_1536(nullptr)), result(BN_new());
		const Number other(BN_bin2bn(peer.data(), static_cast<int>(peer.size()), nullptr)), secret(BN_bin2bn(m_secret.data(), static_cast<int>(m_secret.size()), nullptr));
		Wipe(m_secret.data(), m_secret.size());
		if (!context || !prime || !result || !other || !secret || BN_is_zero(secret.get()))
			return false;
		// 0, 1, p-1 and beyond give a secret anyone knows
		const Number last(BN_dup(prime.get()));
		if (!last || !BN_sub_word(last.get(), 1) || BN_is_zero(other.get()) || BN_is_one(other.get()) || BN_cmp(other.get(), last.get()) >= 0)
			return false;
		BN_set_flags(secret.get(), BN_FLG_CONSTTIME);
		return BN_mod_exp(result.get(), other.get(), secret.get(), prime.get(), context.get()) == 1 &&
			   BN_bn2binpad(result.get(), shared.data(), static_cast<int>(shared.size())) == static_cast<int>(shared.size());
	}

	PairwiseKeys DerivePairwise(View preShared, View macA, View macB, View nonceA, View nonceB, bool turned)
	{
		std::array<uint8_t, 76> data{};
		std::array<uint8_t, 48> out{};
		PairwiseKeys keys;
		if (macA.size() != 6 || macB.size() != 6 || nonceA.size() != 32 || nonceB.size() != 32)
			return keys;
		if (std::memcmp(macA.data(), macB.data(), 6) > 0)
			std::swap(macA, macB);
		if (std::memcmp(nonceA.data(), nonceB.data(), 32) > 0)
			std::swap(nonceA, nonceB);
		std::memcpy(&data[0], macA.data(), 6);
		std::memcpy(&data[6], macB.data(), 6);
		std::memcpy(&data[12], nonceA.data(), 32);
		std::memcpy(&data[44], nonceB.data(), 32);
		PrfSha1(preShared, "Pairwise key expansion", data, out);
		if (turned)
			TurnLeft3(out);
		std::memcpy(keys.confirm.data(), &out[0], 16);
		std::memcpy(keys.encrypt.data(), &out[16], 16);
		std::memcpy(keys.frames.data(), &out[32], 16);
		Wipe(out.data(), out.size());
		return keys;
	}

	// ---------------------------------------------------------------- CCMP

	namespace
	{
		// The header as both sides see it whatever a repeat or power saving changed in it, and the nonce
		struct Bound
		{
			uint8_t data[32]{};
			size_t size = 0;
			uint8_t nonce[13]{};
		};
		bool Bind(View header, uint64_t number, Bound& bound)
		{
			if (header.size() < 24 || (header[0] & 0x0c) != 0x08 || (header[1] & 3) == 3)
				return false;
			const bool qos = (header[0] & 0x80) != 0;
			if (header.size() < (qos ? 26u : 24u))
				return false;
			bound.data[0] = header[0] & 0x8f;
			bound.data[1] = (header[1] & (qos ? 0x47 : 0xc7)) | 0x40;
			std::memcpy(&bound.data[2], &header[4], 18);
			bound.data[20] = header[22] & 0x0f;
			bound.data[21] = 0;
			bound.size = 22;
			const uint8_t priority = qos ? header[24] & 0x0f : 0;
			if (qos)
			{
				bound.data[22] = priority;
				bound.data[23] = 0;
				bound.size = 24;
			}
			bound.nonce[0] = priority;
			std::memcpy(&bound.nonce[1], &header[10], 6);
			for (int i = 0; i < 6; ++i)
				bound.nonce[7 + i] = static_cast<uint8_t>(number >> (40 - 8 * i));
			return true;
		}
	}

	bool Ccmp::Set(const std::array<uint8_t, 16>& key)
	{
		Clear();
		const auto make = [&](bool seal) -> evp_cipher_ctx_st* {
			CipherContext context(EVP_CIPHER_CTX_new());
			if (!context || EVP_CipherInit_ex(context.get(), EVP_aes_128_ccm(), nullptr, nullptr, nullptr, seal) != 1 ||
				EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_CCM_SET_IVLEN, 13, nullptr) != 1 ||
				EVP_CIPHER_CTX_ctrl(context.get(), EVP_CTRL_CCM_SET_TAG, kProof, nullptr) != 1 ||
				EVP_CipherInit_ex(context.get(), nullptr, nullptr, key.data(), nullptr, seal) != 1)
				return nullptr;
			return context.release();
		};
		m_seal = make(true);
		m_open = make(false);
		if (m_seal && m_open)
			return true;
		Clear();
		return false;
	}

	void Ccmp::Clear()
	{
		EVP_CIPHER_CTX_free(m_seal);
		EVP_CIPHER_CTX_free(m_open);
		m_seal = m_open = nullptr;
	}

	bool Ccmp::Seal(View header, uint64_t number, View body, uint8_t* out)
	{
		Bound bound;
		if (!m_seal || body.empty() || !Bind(header, number, bound))
			return false;
		out[0] = static_cast<uint8_t>(number);
		out[1] = static_cast<uint8_t>(number >> 8);
		out[2] = 0;
		out[3] = 0x20; // key 0
		for (int i = 0; i < 4; ++i)
			out[4 + i] = static_cast<uint8_t>(number >> (16 + 8 * i));
		int length = 0;
		return EVP_EncryptInit_ex(m_seal, nullptr, nullptr, nullptr, bound.nonce) == 1 &&
			   EVP_EncryptUpdate(m_seal, nullptr, &length, nullptr, static_cast<int>(body.size())) == 1 &&
			   EVP_EncryptUpdate(m_seal, nullptr, &length, bound.data, static_cast<int>(bound.size)) == 1 &&
			   EVP_EncryptUpdate(m_seal, out + kHeader, &length, body.data(), static_cast<int>(body.size())) == 1 &&
			   EVP_CIPHER_CTX_ctrl(m_seal, EVP_CTRL_CCM_GET_TAG, kProof, out + kHeader + body.size()) == 1;
	}

	bool Ccmp::Open(View header, View sealed, uint8_t* body, uint64_t& number)
	{
		if (!m_open || sealed.size() <= kHeader + kProof || (sealed[3] & 0xe0) != 0x20)
			return false;
		number = sealed[0] | static_cast<uint64_t>(sealed[1]) << 8;
		for (int i = 0; i < 4; ++i)
			number |= static_cast<uint64_t>(sealed[4 + i]) << (16 + 8 * i);
		Bound bound;
		if (!Bind(header, number, bound))
			return false;
		const size_t size = sealed.size() - kHeader - kProof;
		uint8_t proof[kProof];
		std::memcpy(proof, sealed.data() + kHeader + size, kProof);
		int length = 0;
		return EVP_CIPHER_CTX_ctrl(m_open, EVP_CTRL_CCM_SET_TAG, kProof, proof) == 1 &&
			   EVP_DecryptInit_ex(m_open, nullptr, nullptr, nullptr, bound.nonce) == 1 &&
			   EVP_DecryptUpdate(m_open, nullptr, &length, nullptr, static_cast<int>(size)) == 1 &&
			   EVP_DecryptUpdate(m_open, nullptr, &length, bound.data, static_cast<int>(bound.size)) == 1 &&
			   EVP_DecryptUpdate(m_open, body, &length, sealed.data() + kHeader, static_cast<int>(size)) == 1;
	}
}
