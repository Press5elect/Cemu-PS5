// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - see LinkKeys.h. From the protocols' own descriptions (Wi-Fi Simple Configuration 1.0h; IEEE 802.11-2012,
// 11.6) and what is known of the Wii U's changes: the key both sides derive is turned left by three bytes, and the RSN
// element names Nintendo's a4:c0:e1 for CCMP and for the pre-shared key.
#include "gamepad/LinkKeys.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace ps5::gamepad
{
	namespace
	{
		constexpr uint8_t kStart = 1, kNack = 3, kMsg = 4, kDone = 5, kPartReceived = 6; // WSC's operations
		constexpr uint8_t kMorePieces = 1, kHasLength = 2;
		constexpr uint8_t kM1 = 4, kM2 = 5, kM3 = 7, kM4 = 8, kM5 = 9, kM6 = 10, kM7 = 11, kM8 = 12, kMNack = 14, kMDone = 15;
		constexpr uint8_t kWscMethod[8] = {254, 0x00, 0x37, 0x2a, 0, 0, 0, 1}; // EAP's expanded type, the Wi-Fi Alliance's, WSC
		constexpr uint16_t kWrongPassword = 18, kNoReason = 0;
		constexpr size_t kLargestMessage = 4096;

		constexpr uint16_t kAuthenticator = 0x1005, kConfigError = 0x1009, kCredential = 0x100e, kPasswordId = 0x1012, kEHash1 = 0x1014, kEHash2 = 0x1015, kESecret1 = 0x1016, kESecret2 = 0x1017,
						   kEncrypted = 0x1018, kEnrolleeNonce = 0x101a, kKeyWrap = 0x101e, kMacAddress = 0x1020, kMessageType = 0x1022, kPublicKey = 0x1032, kRegistrarNonce = 0x1039,
						   kRHash1 = 0x103d, kRHash2 = 0x103e, kRSecret1 = 0x103f, kRSecret2 = 0x1040, kVersion = 0x104a;

		uint16_t Big16(const uint8_t* p) { return static_cast<uint16_t>(p[0] << 8 | p[1]); }
		void PutBig16(Bytes& out, uint16_t value)
		{
			out.push_back(static_cast<uint8_t>(value >> 8));
			out.push_back(static_cast<uint8_t>(value));
		}
		void Append(Bytes& out, View data) { out.insert(out.end(), data.begin(), data.end()); }
		std::string Text(const char* format, auto... values)
		{
			char line[240];
			std::snprintf(line, sizeof(line), format, values...);
			return line;
		}
		std::string Printable(View text)
		{
			std::string out;
			for (const uint8_t c : text.first(std::min<size_t>(text.size(), 40)))
				out += c >= 32 && c < 127 ? static_cast<char>(c) : '?';
			return out;
		}
	}

	namespace wps
	{
		const std::array<uint8_t, 16> kUuid = {0x22, 0x21, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x08, 0x09, 0x0a, 0x0b, 0x0c, 0x0d, 0x0e, 0x0f};

		void Put(Bytes& out, uint16_t type, View value)
		{
			PutBig16(out, type);
			PutBig16(out, static_cast<uint16_t>(value.size()));
			Append(out, value);
		}
		void Put8(Bytes& out, uint16_t type, uint8_t value) { Put(out, type, View(&value, 1)); }
		void Put16(Bytes& out, uint16_t type, uint16_t value)
		{
			const uint8_t bytes[2] = {static_cast<uint8_t>(value >> 8), static_cast<uint8_t>(value)};
			Put(out, type, bytes);
		}
		void PutText(Bytes& out, uint16_t type, const std::string& value) { Put(out, type, View(reinterpret_cast<const uint8_t*>(value.data()), value.size())); }

		bool WellFormed(View data)
		{
			while (data.size() >= 4)
			{
				const size_t length = Big16(&data[2]);
				if (data.size() - 4 < length)
					return false;
				data = data.subspan(4 + length);
			}
			return data.empty();
		}
		View Find(View data, uint16_t type)
		{
			while (data.size() >= 4)
			{
				const size_t length = Big16(&data[2]);
				if (data.size() - 4 < length)
					break;
				if (Big16(&data[0]) == type)
					return data.subspan(4, length);
				data = data.subspan(4 + length);
			}
			return {};
		}
		void PutDevice(Bytes& out, const std::string& name)
		{
			static const uint8_t type[8] = {0, 6, 0xa4, 0xc0, 0xe1, 0xf4, 0, 1};
			PutText(out, 0x1021, "Broadcom");
			PutText(out, 0x1023, "SoftAP");
			PutText(out, 0x1024, "0");
			PutText(out, 0x1042, "0");
			Put(out, 0x1054, type);
			PutText(out, 0x1011, name);
		}
	}

	// ---------------------------------------------------------------- pairing

	void Registrar::Wipe()
	{
		for (const std::span<uint8_t> secret : {std::span<uint8_t>(m_authKey), std::span<uint8_t>(m_wrapKey), std::span<uint8_t>(m_half1), std::span<uint8_t>(m_half2), std::span<uint8_t>(m_secret1), std::span<uint8_t>(m_secret2)})
			crypto::Wipe(secret.data(), secret.size());
		if (m_result != Result::Running)
			crypto::Wipe(m_setup.key.data(), m_setup.key.size());
	}

	Bytes Registrar::Request(uint8_t type, View data)
	{
		Bytes packet{1, ++m_id, 0, 0}; // a request
		if (type == 254)
			Append(packet, kWscMethod);
		else
			packet.push_back(type);
		Append(packet, data);
		packet[2] = static_cast<uint8_t>(packet.size() >> 8);
		packet[3] = static_cast<uint8_t>(packet.size());
		return m_last = packet;
	}
	Bytes Registrar::Wsc(uint8_t operation, View message)
	{
		Bytes data{operation, 0};
		Append(data, message);
		if (operation == kMsg)
			m_previous.assign(message.begin(), message.end());
		return Request(254, data);
	}
	Bytes Registrar::End(Result result)
	{
		m_result = result;
		m_await = Await::Nothing;
		Wipe();
		return m_last = Bytes{4, m_id, 0, 4}; // WPS ends with EAP's "failure" when it went well, too
	}
	Bytes Registrar::Refuse(uint16_t error, Result result)
	{
		Bytes message;
		Head(message, kMNack);
		wps::Put(message, kRegistrarNonce, m_nonce);
		wps::Put16(message, kConfigError, error);
		m_after = result;
		m_await = Await::Nack;
		return Wsc(kNack, message);
	}

	Bytes Registrar::Begin()
	{
		uint8_t id = 0;
		(void)crypto::Random(std::span<uint8_t>(&id, 1));
		m_id = id;
		m_result = Result::Running;
		m_await = Await::Identity;
		m_parts.clear();
		return Request(1, {});
	}

	Bytes Registrar::Answer(View eap)
	{
		if (eap.size() < 5 || eap[0] != 2 || eap[1] != m_id || m_await == Await::Nothing)
			return {}; // not an answer to the last request: a repeat
		const size_t length = Big16(&eap[2]);
		if (length < 5 || length > eap.size())
			return {};
		eap = eap.first(length);
		const uint8_t type = eap[4];
		if (type == 3)
		{
			m_log(Text("pairing: the GamePad does not take the method offered (it asks for %u)", length > 5 ? eap[5] : 0u));
			return End(Result::Broken);
		}
		if (m_await == Await::Identity)
		{
			if (type != 1)
				return {};
			const std::string name = Printable(eap.subspan(5));
			m_log("pairing: the GamePad answers as \"" + name + "\"");
			if (name != "WFA-SimpleConfig-Enrollee-1-0")
				return End(Result::Broken);
			m_await = Await::M1;
			return Wsc(kStart, {});
		}
		if (eap.size() < 4 + 8 + 2 || std::memcmp(&eap[4], kWscMethod, 8) != 0)
			return {};
		const uint8_t operation = eap[12], flags = eap[13];
		View data = eap.subspan(14);
		size_t total = 0;
		if (flags & kHasLength)
		{
			if (data.size() < 2)
				return {};
			total = Big16(data.data());
			data = data.subspan(2);
		}
		if (!m_parts.empty())
		{
			if (operation != m_partsOperation || m_parts.size() + data.size() > m_partsSize)
			{
				m_log("pairing: a message in pieces does not fit together");
				return End(Result::Broken);
			}
			Append(m_parts, data);
			if (flags & kMorePieces)
				return Wsc(kPartReceived, {});
			const Bytes whole = std::move(m_parts);
			m_parts.clear();
			return Message(operation, whole);
		}
		if (flags & kMorePieces)
		{
			if (!(flags & kHasLength) || total > kLargestMessage || data.size() > total || data.empty())
				return {};
			m_parts.assign(data.begin(), data.end());
			m_partsSize = total;
			m_partsOperation = operation;
			return Wsc(kPartReceived, {});
		}
		return Message(operation, data);
	}

	Bytes Registrar::Message(uint8_t operation, View message)
	{
		if (m_await == Await::Nack) // whatever it says to our refusal
			return End(m_after);
		if (!wps::WellFormed(message))
		{
			m_log("pairing: a message of the GamePad's is cut off");
			return End(Result::Broken);
		}
		const View kind = wps::Find(message, kMessageType);
		if (operation == kNack || (kind.size() == 1 && kind[0] == kMNack))
		{
			const View error = wps::Find(message, kConfigError);
			const unsigned number = error.size() == 2 ? Big16(error.data()) : 0u;
			// It checks the symbols with M4 (the first two) and with M6 (the last two)
			const bool symbols = number == kWrongPassword || (number == 0 && (m_await == Await::M5 || m_await == Await::M7));
			m_log(Text("pairing: the GamePad stops (its reason %u)%s", number, symbols ? ": the symbols entered are not the ones shown" : ""));
			return End(symbols ? Result::WrongSymbols : Result::Broken);
		}
		if (operation == kDone && m_await == Await::Done)
		{
			m_log("pairing: the GamePad has the network's key");
			return End(Result::Done);
		}
		const uint8_t expected = m_await == Await::M1 ? kM1 : m_await == Await::M3 ? kM3 : m_await == Await::M5 ? kM5 : m_await == Await::M7 ? kM7 : kMDone;
		if (operation != kMsg || kind.size() != 1 || kind[0] != expected)
		{
			m_log(Text("pairing: message %u comes where %u is expected (operation %u)", kind.size() == 1 ? kind[0] : 0u, static_cast<unsigned>(expected), static_cast<unsigned>(operation)));
			return End(Result::Broken);
		}
		if (m_await != Await::M1)
		{
			const View nonce = wps::Find(message, kRegistrarNonce);
			if (!crypto::Same(nonce, m_nonce))
			{
				m_log(Text("pairing: M%u belongs to another conversation", expected - 4u));
				return End(Result::Broken);
			}
			if (!Signed(message))
			{
				m_log(Text("pairing: M%u's proof is wrong: the two sides do not have the same keys", expected - 4u));
				return Refuse(kNoReason, Result::Broken);
			}
		}
		Bytes answer = m_await == Await::M1 ? OnM1(message) : m_await == Await::M3 ? OnM3(message) : m_await == Await::M5 ? OnM5(message) : OnM7(message);
		return answer;
	}

	void Registrar::Head(Bytes& out, uint8_t message) const
	{
		wps::Put8(out, kVersion, 0x10);
		wps::Put8(out, kMessageType, message);
		wps::Put(out, kEnrolleeNonce, m_peerNonce);
	}
	void Registrar::Sign(Bytes& message)
	{
		const auto proof = crypto::HmacSha256(m_authKey, {View(m_previous), View(message)});
		wps::Put(message, kAuthenticator, View(proof).first(8));
	}
	bool Registrar::Signed(View message) const
	{
		if (message.size() < 12 || Big16(&message[message.size() - 12]) != kAuthenticator || Big16(&message[message.size() - 10]) != 8)
			return false;
		const auto proof = crypto::HmacSha256(m_authKey, {View(m_previous), message.first(message.size() - 12)});
		return crypto::Same(View(proof).first(8), message.last(8));
	}
	bool Registrar::Seal(Bytes& message, Bytes& plain)
	{
		const auto proof = crypto::HmacSha256(m_authKey, {View(plain)});
		wps::Put(plain, kKeyWrap, View(proof).first(8));
		const uint8_t pad = static_cast<uint8_t>(16 - plain.size() % 16);
		plain.insert(plain.end(), pad, pad);
		Bytes sealed(16 + plain.size());
		const bool ok = crypto::Random(std::span(sealed).first(16)) && crypto::AesCbc(true, m_wrapKey, View(sealed).first(16), plain, std::span(sealed).subspan(16));
		crypto::Wipe(plain.data(), plain.size());
		wps::Put(message, kEncrypted, sealed);
		return ok;
	}

	Bytes Registrar::OnM1(View message)
	{
		const View nonce = wps::Find(message, kEnrolleeNonce), address = wps::Find(message, kMacAddress), key = wps::Find(message, kPublicKey), password = wps::Find(message, kPasswordId);
		if (nonce.size() != 16 || address.size() != 6 || key.empty() || key.size() > crypto::kDhSize)
		{
			m_log("pairing: M1 lacks what is needed");
			return End(Result::Broken);
		}
		const std::string name = Printable(wps::Find(message, 0x1011)), model = Printable(wps::Find(message, 0x1023));
		m_log("pairing: M1: \"" + name + "\", model \"" + model + "\", password " + (password.size() == 2 ? Text("%u", static_cast<unsigned>(Big16(password.data()))) : "none") +
			  (std::equal(address.begin(), address.end(), m_setup.gamepad.begin()) ? "" : "; it names another address than it sends from"));
		std::copy(nonce.begin(), nonce.end(), m_peerNonce.begin());
		std::copy(key.begin(), key.end(), m_peerPublic.end() - static_cast<ptrdiff_t>(key.size()));
		std::array<uint8_t, crypto::kDhSize> shared{};
		if (!crypto::Random(m_nonce) || !crypto::Random(m_secret1) || !crypto::Random(m_secret2) || !m_exchange.Make() || !m_exchange.Shared(m_peerPublic, shared))
		{
			m_log("pairing: no keys could be made from M1");
			return End(Result::Broken);
		}
		auto exchanged = crypto::Sha256(shared);
		auto base = crypto::HmacSha256(exchanged, {View(m_peerNonce), address, View(m_nonce)});
		crypto::TurnLeft3(base); // the Wii U's
		std::array<uint8_t, 80> keys;
		crypto::WpsKdf(base, "Wi-Fi Easy and Secure Key Derivation", keys);
		std::copy_n(keys.begin(), 32, m_authKey.begin());
		std::copy_n(keys.begin() + 32, 16, m_wrapKey.begin());
		crypto::Wipe(shared.data(), shared.size());
		crypto::Wipe(exchanged.data(), exchanged.size());
		crypto::Wipe(base.data(), base.size());
		crypto::Wipe(keys.data(), keys.size());
		const View pin(reinterpret_cast<const uint8_t*>(m_setup.pin.data()), m_setup.pin.size());
		const size_t half = (pin.size() + 1) / 2;
		auto first = crypto::HmacSha256(m_authKey, {pin.first(half)}), second = crypto::HmacSha256(m_authKey, {pin.subspan(half)});
		std::copy_n(first.begin(), 16, m_half1.begin());
		std::copy_n(second.begin(), 16, m_half2.begin());
		crypto::Wipe(first.data(), first.size());
		crypto::Wipe(second.data(), second.size());

		m_previous.assign(message.begin(), message.end());
		char device[20];
		std::snprintf(device, sizeof(device), "WiiU%02x%02x%02x%02x%02x%02x", m_setup.console[0], m_setup.console[1], m_setup.console[2], m_setup.console[3], m_setup.console[4], m_setup.console[5]);
		Bytes m2;
		Head(m2, kM2);
		wps::Put(m2, kRegistrarNonce, m_nonce);
		wps::Put(m2, 0x1048, wps::kUuid);
		wps::Put(m2, kPublicKey, m_exchange.Public());
		wps::Put16(m2, 0x1004, 0x0023); // open, WPA-PSK, WPA2-PSK
		wps::Put16(m2, 0x1010, 0x000d); // none, TKIP, AES
		wps::Put8(m2, 0x100d, 1);
		wps::Put16(m2, 0x1008, 0x0084); // label, push button
		wps::PutDevice(m2, device);
		wps::Put8(m2, 0x103c, 2); // 5 GHz
		wps::Put16(m2, 0x1002, 0);
		wps::Put16(m2, kConfigError, 0);
		wps::Put16(m2, kPasswordId, password.size() == 2 ? Big16(password.data()) : 0);
		static const uint8_t version[4] = {0x80, 0, 0, 0};
		wps::Put(m2, 0x102d, version);
		Sign(m2);
		m_await = Await::M3;
		return Wsc(kMsg, m2);
	}

	Bytes Registrar::OnM3(View message)
	{
		const View hash1 = wps::Find(message, kEHash1), hash2 = wps::Find(message, kEHash2);
		if (hash1.size() != 32 || hash2.size() != 32)
		{
			m_log("pairing: M3 lacks its hashes");
			return End(Result::Broken);
		}
		std::copy(hash1.begin(), hash1.end(), m_hash1.begin());
		std::copy(hash2.begin(), hash2.end(), m_hash2.begin());
		m_previous.assign(message.begin(), message.end());
		Bytes m4, plain;
		Head(m4, kM4);
		wps::Put(m4, kRHash1, crypto::HmacSha256(m_authKey, {View(m_secret1), View(m_half1), View(m_peerPublic), View(m_exchange.Public())}));
		wps::Put(m4, kRHash2, crypto::HmacSha256(m_authKey, {View(m_secret2), View(m_half2), View(m_peerPublic), View(m_exchange.Public())}));
		wps::Put(plain, kRSecret1, m_secret1);
		if (!Seal(m4, plain))
			return End(Result::Broken);
		Sign(m4);
		m_log("pairing: keys exchanged; the first two symbols are checked");
		m_await = Await::M5;
		return Wsc(kMsg, m4);
	}

	Registrar::Secret Registrar::CheckSecret(View message, uint16_t attribute, View half, const crypto::Hash256& promised) const
	{
		const View sealed = wps::Find(message, kEncrypted);
		if (sealed.size() < 32 || sealed.size() % 16)
			return Secret::Unreadable;
		Bytes plain(sealed.size() - 16);
		if (!crypto::AesCbc(false, m_wrapKey, sealed.first(16), sealed.subspan(16), plain))
			return Secret::Unreadable;
		const uint8_t pad = plain.back();
		if (pad == 0 || pad > 16 || !std::all_of(plain.end() - pad, plain.end(), [&](uint8_t b) { return b == pad; }))
			return Secret::Unreadable;
		const View settings = View(plain).first(plain.size() - pad);
		if (settings.size() < 12 || !wps::WellFormed(settings) || Big16(&settings[settings.size() - 12]) != kKeyWrap || Big16(&settings[settings.size() - 10]) != 8)
			return Secret::Unreadable;
		const auto proof = crypto::HmacSha256(m_authKey, {settings.first(settings.size() - 12)});
		const View secret = wps::Find(settings, attribute);
		if (!crypto::Same(View(proof).first(8), settings.last(8)) || secret.size() != 16)
			return Secret::Unreadable;
		const auto hash = crypto::HmacSha256(m_authKey, {secret, half, View(m_peerPublic), View(m_exchange.Public())});
		return crypto::Same(hash, promised) ? Secret::Right : Secret::Wrong;
	}

	Bytes Registrar::OnM5(View message)
	{
		const Secret secret = CheckSecret(message, kESecret1, m_half1, m_hash1);
		if (secret != Secret::Right)
		{
			m_log(secret == Secret::Wrong ? "pairing: the first two symbols entered are not the ones shown" : "pairing: M5 cannot be read");
			return Refuse(secret == Secret::Wrong ? kWrongPassword : kNoReason, secret == Secret::Wrong ? Result::WrongSymbols : Result::Broken);
		}
		m_previous.assign(message.begin(), message.end());
		Bytes m6, plain;
		Head(m6, kM6);
		wps::Put(plain, kRSecret2, m_secret2);
		if (!Seal(m6, plain))
			return End(Result::Broken);
		Sign(m6);
		m_log("pairing: the first two symbols are right");
		m_await = Await::M7;
		return Wsc(kMsg, m6);
	}

	Bytes Registrar::OnM7(View message)
	{
		const Secret secret = CheckSecret(message, kESecret2, m_half2, m_hash2);
		if (secret != Secret::Right)
		{
			m_log(secret == Secret::Wrong ? "pairing: the last two symbols entered are not the ones shown" : "pairing: M7 cannot be read");
			return Refuse(secret == Secret::Wrong ? kWrongPassword : kNoReason, secret == Secret::Wrong ? Result::WrongSymbols : Result::Broken);
		}
		m_previous.assign(message.begin(), message.end());
		std::string key;
		for (const uint8_t byte : m_setup.key)
			key += Text("%02x", static_cast<unsigned>(byte));
		Bytes m8, plain, credential;
		Head(m8, kM8);
		wps::Put8(credential, 0x1026, 1);
		wps::PutText(credential, 0x1045, m_setup.network);
		wps::Put16(credential, 0x1003, 0x0020); // WPA2-PSK
		wps::Put16(credential, 0x100f, 0x0008); // AES
		wps::PutText(credential, 0x1027, key);
		wps::Put(credential, kMacAddress, m_setup.console);
		wps::Put(plain, kCredential, credential);
		crypto::Wipe(key.data(), key.size());
		crypto::Wipe(credential.data(), credential.size());
		if (!Seal(m8, plain))
			return End(Result::Broken);
		Sign(m8);
		m_log("pairing: all four symbols are right; the network's key is sent");
		m_await = Await::Done;
		return Wsc(kMsg, m8);
	}

	// ---------------------------------------------------------------- connecting

	namespace
	{
		constexpr size_t kKeyFrame = 99; // an EAPOL-Key frame without its key data
		constexpr uint16_t kSha1Aes = 2, kPairwise = 0x0008, kInstall = 0x0040, kAck = 0x0080, kMic = 0x0100, kSecure = 0x0200, kError = 0x0400, kRequest = 0x0800, kSealed = 0x1000;
	}

	Bytes Authenticator::Begin()
	{
		if (!crypto::Random(m_nonce))
		{
			m_result = Result::Broken;
			return {};
		}
		m_step = 1;
		m_firstOfStep = m_counter + 1;
		return Build();
	}
	Bytes Authenticator::Again() { return m_result == Result::Running && m_step ? Build() : Bytes{}; }

	Bytes Authenticator::Build()
	{
		Bytes data;
		if (m_step == 2)
		{
			Bytes plain = m_setup.ours;
			Append(plain, Bytes{0xdd, 22, 0x00, 0x0f, 0xac, 1, 1, 0}); // the group's key, number 1
			Append(plain, m_setup.groupKey);
			if (plain.size() % 8)
			{
				plain.push_back(0xdd);
				plain.resize((plain.size() + 7) / 8 * 8, 0);
			}
			data = crypto::AesWrap(m_keys.encrypt, plain);
			crypto::Wipe(plain.data(), plain.size());
		}
		Bytes frame(kKeyFrame, 0);
		frame[0] = 2; // 802.1X-2004
		frame[1] = 3;
		const size_t body = kKeyFrame - 4 + data.size();
		frame[2] = static_cast<uint8_t>(body >> 8);
		frame[3] = static_cast<uint8_t>(body);
		frame[4] = 2;
		const uint16_t info = m_step == 1 ? (kSha1Aes | kPairwise | kAck) : (kSha1Aes | kPairwise | kInstall | kAck | kMic | kSecure | kSealed);
		frame[5] = static_cast<uint8_t>(info >> 8);
		frame[6] = static_cast<uint8_t>(info);
		frame[8] = 16;
		m_counter++;
		for (int i = 0; i < 8; ++i)
			frame[9 + static_cast<size_t>(i)] = static_cast<uint8_t>(m_counter >> (56 - 8 * i));
		std::copy(m_nonce.begin(), m_nonce.end(), frame.begin() + 17);
		frame[97] = static_cast<uint8_t>(data.size() >> 8);
		frame[98] = static_cast<uint8_t>(data.size());
		Append(frame, data);
		if (m_step == 2)
		{
			const auto proof = crypto::HmacSha1(m_keys.confirm, {View(frame)});
			std::copy_n(proof.begin(), 16, frame.begin() + 81);
		}
		return frame;
	}

	Bytes Authenticator::Ignore(const char* why)
	{
		if (m_ignored++ < 3)
			m_log(Text("connecting: an answer of the GamePad's in the key exchange is not used: %s (after message %s)", why, m_step == 1 ? "1" : "3"));
		return {};
	}

	Bytes Authenticator::Answer(View frame)
	{
		if (m_result == Result::Done || !m_step)
			return {};
		if (frame.size() < kKeyFrame || frame[1] != 3)
			return Ignore("no key frame");
		const size_t length = 4u + Big16(&frame[2]);
		if (length < kKeyFrame || length > frame.size() || frame[4] != 2)
			return Ignore("its length or kind");
		frame = frame.first(length);
		const uint16_t info = Big16(&frame[5]);
		uint64_t counter = 0;
		for (size_t i = 0; i < 8; ++i)
			counter = counter << 8 | frame[9 + i];
		const size_t size = Big16(&frame[97]);
		if (size > frame.size() - kKeyFrame || !(info & kPairwise) || !(info & kMic) || (info & (kAck | kError | kRequest)) || (info & 7) != kSha1Aes)
			return Ignore(Text("its flags are %04x", static_cast<unsigned>(info)).c_str());
		// message 2 once more, after message 3 has gone out: with another number of its own there are other keys
		const bool second = !(info & kSecure), anew = m_step == 2 && second && !std::equal(m_theirNonce.begin(), m_theirNonce.end(), frame.begin() + 17);
		if (m_step == 2 && second && !anew)
			return Ignore("message 2 again, as before");
		if (counter > m_counter || (anew ? counter == 0 || counter >= m_firstOfStep : counter < m_firstOfStep))
			return Ignore("it answers nothing asked in this step");
		Bytes bare(frame.begin(), frame.end());
		std::fill_n(bare.begin() + 81, 16, uint8_t{0});
		const auto fits = [&](const crypto::PairwiseKeys& keys) { return crypto::Same(View(crypto::HmacSha1(keys.confirm, {View(bare)})).first(16), frame.subspan(81, 16)); };
		if (m_step == 1 || anew)
		{
			if (!second)
				return Ignore("message 4 before message 3");
			const crypto::PairwiseKeys keys = crypto::DerivePairwise(m_setup.key, m_setup.console, m_setup.gamepad, m_nonce, frame.subspan(17, 32));
			if (!fits(keys))
			{
				if (anew)
					return Ignore("message 2 again, and its proof is wrong");
				if (m_result != Result::WrongKey)
					m_log("connecting: the GamePad's proof does not fit this pairing's key");
				m_result = Result::WrongKey; // a later, right one still counts
				return {};
			}
			const View data = frame.subspan(kKeyFrame, size);
			if (data.size() < m_setup.theirs.size() || !std::equal(m_setup.theirs.begin(), m_setup.theirs.end(), data.begin()))
			{
				m_log("connecting: the GamePad names another security in message 2 than when it joined");
				m_result = Result::Broken;
				return {};
			}
			if (anew)
				m_log("connecting: the GamePad began the key exchange anew: message 3 again, with the new keys");
			m_result = Result::Running;
			m_keys = keys;
			std::copy_n(frame.begin() + 17, 32, m_theirNonce.begin());
			if (!anew)
			{
				m_step = 2;
				m_firstOfStep = m_counter + 1;
			}
			return Build();
		}
		if (size != 0)
			return Ignore("message 4 with data");
		if (!fits(m_keys))
			return Ignore("message 4's proof is wrong");
		m_step = 3;
		m_result = Result::Done;
		return {};
	}
}
