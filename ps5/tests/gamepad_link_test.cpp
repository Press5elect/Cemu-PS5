// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the GamePad's access point (src/platform/ps5/gamepad/Link.cpp) against a made-up radio and a made-up GamePad.
// The GamePad here derives its keys and reads its frames with its own code on OpenSSL, not with the link's, so that a
// mistake cannot hide on both sides. Published test vectors come first: a mistake shared with this file would show there.
#include "gamepad/Link.h"
#include "gamepad/LinkCrypto.h"
#include "gamepad/LinkKeys.h"
#include "gamepad/LinkNet.h"
#include "host_check.h"

#include <openssl/bn.h>
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#include <openssl/sha.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <random>
#include <thread>

// The made-up GamePad checks on the radio's thread
static std::recursive_mutex g_checkLock;
#undef CHECK
#define CHECK(cond, ...)                                      \
	do                                                        \
	{                                                         \
		const bool right = static_cast<bool>(cond);           \
		std::lock_guard checking(g_checkLock);                \
		g_checks++;                                           \
		if (!right && ++g_failed <= 30)                       \
		{                                                     \
			std::printf("  FAILED %s:%d: ", __FILE__, __LINE__); \
			std::printf(__VA_ARGS__);                         \
			std::printf("\n");                                \
		}                                                     \
	} while (0)

using namespace ps5::gamepad;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;

namespace
{
	Bytes FromHex(std::string_view text)
	{
		Bytes out;
		int high = -1;
		for (const char c : text)
		{
			const int v = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
			if (v < 0)
				continue;
			if (high < 0)
				high = v;
			else
			{
				out.push_back(static_cast<uint8_t>(high << 4 | v));
				high = -1;
			}
		}
		return out;
	}
	std::string ToHex(View data)
	{
		std::string out;
		char two[3];
		for (const uint8_t b : data)
		{
			std::snprintf(two, 3, "%02x", static_cast<unsigned>(b));
			out += two;
		}
		return out;
	}
	Bytes operator+(Bytes a, const Bytes& b)
	{
		a.insert(a.end(), b.begin(), b.end());
		return a;
	}
	uint16_t Le(const uint8_t* p) { return static_cast<uint16_t>(p[0] | p[1] << 8); }
	uint16_t Be(const uint8_t* p) { return static_cast<uint16_t>(p[0] << 8 | p[1]); }

	const Mac kConsole = {0x34, 0xaf, 0x2c, 0x5f, 0xa6, 0x1c}, kPad = {0x40, 0xd2, 0x8a, 0xab, 0x90, 0x00}, kOther = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55};

	// ---------------------------------------------------------------- a radio that is only memory

	class MadeUpRadio final : public Radio
	{
	public:
		struct Sent
		{
			Bytes frame;
			Rate rate;
			Queue queue;
			bool rts;
		};
		// What a frame of the link's meets on its way: how many times it comes
		std::function<int(const Bytes&)> toPad = [](const Bytes&) { return 1; };
		std::function<int(const Bytes&)> toLink = [](const Bytes&) { return 1; };
		std::function<void(const Sent&)> pad; // on the radio's thread
		std::function<void()> tick;
		int starts = 0;
		bool startFails = false;
		std::atomic<bool> full{false};

		MadeUpRadio() : m_thread([this] { Loop(); }) {}
		~MadeUpRadio() override
		{
			{
				std::lock_guard lock(m_mutex);
				m_quit = true;
			}
			m_wake.notify_all();
			m_thread.join();
		}
		bool Start(const Setup& setup, std::string& error) override
		{
			if (startFails)
			{
				error = "made to fail";
				return false;
			}
			std::lock_guard lock(m_setupLock);
			m_setup = setup;
			starts++;
			return true;
		}
		Mac BurntAddress() const override { return kConsole; }
		bool SetBeacon(View frame, size_t tim, uint16_t interval) override
		{
			std::lock_guard lock(m_mutex);
			m_beacon.assign(frame.begin(), frame.end());
			m_tim = tim;
			(void)interval;
			beacons++;
			return true;
		}
		bool Send(const Transmit& t) override
		{
			if (full)
				return false;
			{
				std::lock_guard lock(m_mutex);
				m_out.push_back({Bytes(t.frame.begin(), t.frame.end()), t.rate, t.queue, t.rts});
			}
			m_wake.notify_all();
			return true;
		}
		uint64_t Tsf(bool& valid) const override
		{
			valid = true;
			return 0x0102030405060708;
		}
		Counts Counted() const override { return {}; }

		void Lose(const char* why) { Copy().lost(why); }
		void Deliver(const Bytes& frame) // to the link, at once on this thread
		{
			const Setup setup = Copy();
			const int times = toLink(frame);
			for (int i = 0; setup.received && i < times; ++i)
			{
				Bytes copy = frame; // of exactly its size: a read beyond it is seen
				if (i && copy.size() > 1)
					copy[1] |= 0x08; // sent again, as when the answer to it was lost
				setup.received({.frame = copy, .signal = -40, .tsf = 0});
			}
		}
		void Post(std::function<void()> work) // on the radio's thread
		{
			{
				std::lock_guard lock(m_mutex);
				m_work.push_back(std::move(work));
			}
			m_wake.notify_all();
		}
		Bytes Beacon(size_t* tim = nullptr) const
		{
			std::lock_guard lock(m_mutex);
			if (tim)
				*tim = m_tim;
			return m_beacon;
		}
		std::atomic<int> beacons{0};

	private:
		Setup Copy()
		{
			std::lock_guard lock(m_setupLock);
			return m_setup;
		}
		void Loop()
		{
			std::unique_lock lock(m_mutex);
			while (!m_quit)
			{
				if (!m_work.empty())
				{
					auto work = std::move(m_work.front());
					m_work.pop_front();
					lock.unlock();
					work();
					lock.lock();
					continue;
				}
				if (!m_out.empty())
				{
					const Sent sent = std::move(m_out.front());
					m_out.pop_front();
					lock.unlock();
					for (int i = toPad(sent.frame); pad && i > 0; --i)
						pad(sent);
					lock.lock();
					continue;
				}
				m_wake.wait_for(lock, 20ms);
			}
		}
		mutable std::mutex m_mutex;
		std::mutex m_setupLock;
		std::condition_variable m_wake;
		bool m_quit = false;
		Setup m_setup;
		Bytes m_beacon;
		size_t m_tim = 0;
		std::deque<Sent> m_out;
		std::deque<std::function<void()>> m_work;
		std::thread m_thread;
	};

	// ---------------------------------------------------------------- a GamePad that is only memory

	Bytes Mac256(const Bytes& key, const Bytes& data)
	{
		Bytes out(32);
		unsigned n = 32;
		HMAC(EVP_sha256(), key.data(), static_cast<int>(key.size()), data.data(), data.size(), out.data(), &n);
		return out;
	}
	Bytes Mac1(const Bytes& key, const Bytes& data)
	{
		Bytes out(20);
		unsigned n = 20;
		HMAC(EVP_sha1(), key.data(), static_cast<int>(key.size()), data.data(), data.size(), out.data(), &n);
		return out;
	}
	Bytes Slice(const Bytes& data, size_t from, size_t size) { return Bytes(data.begin() + static_cast<ptrdiff_t>(from), data.begin() + static_cast<ptrdiff_t>(from + size)); }
	// AES on one block; CCM and key unwrapping are built from it here, as the standards write them down
	void Block(const Bytes& key, const uint8_t* in, uint8_t* out, bool encrypt = true)
	{
		EVP_CIPHER_CTX* c = EVP_CIPHER_CTX_new();
		int n = 0;
		EVP_CipherInit_ex(c, EVP_aes_128_ecb(), nullptr, key.data(), nullptr, encrypt);
		EVP_CIPHER_CTX_set_padding(c, 0);
		EVP_CipherUpdate(c, out, &n, in, 16);
		EVP_CIPHER_CTX_free(c);
	}
	// 802.11's CCM: L 2, M 8. data is changed in place; the proof over the plain bytes is returned
	void CounterMode(const Bytes& key, const Bytes& nonce, uint8_t* data, size_t size, uint8_t* proof)
	{
		uint8_t a[16] = {1}, pad[16];
		std::memcpy(a + 1, nonce.data(), 13);
		a[14] = a[15] = 0;
		Block(key, a, pad);
		for (int i = 0; i < 8; ++i)
			proof[i] ^= pad[i];
		for (size_t at = 0, n = 1; at < size; at += 16, ++n)
		{
			a[14] = static_cast<uint8_t>(n >> 8);
			a[15] = static_cast<uint8_t>(n);
			Block(key, a, pad);
			for (size_t i = 0; i < 16 && at + i < size; ++i)
				data[at + i] ^= pad[i];
		}
	}
	void Chain(const Bytes& key, const Bytes& nonce, const Bytes& aad, const uint8_t* data, size_t size, uint8_t* proof)
	{
		uint8_t x[16];
		uint8_t b[16] = {0x59};
		std::memcpy(b + 1, nonce.data(), 13);
		b[14] = static_cast<uint8_t>(size >> 8);
		b[15] = static_cast<uint8_t>(size);
		Block(key, b, x);
		Bytes head = Bytes{static_cast<uint8_t>(aad.size() >> 8), static_cast<uint8_t>(aad.size())} + aad;
		head.resize((head.size() + 15) / 16 * 16, 0);
		Bytes all = head + Bytes(data, data + size);
		all.resize((all.size() + 15) / 16 * 16, 0);
		for (size_t at = 0; at < all.size(); at += 16)
		{
			for (int i = 0; i < 16; ++i)
				x[i] ^= all[at + static_cast<size_t>(i)];
			uint8_t y[16];
			Block(key, x, y);
			std::memcpy(x, y, 16);
		}
		std::memcpy(proof, x, 8);
	}
	void Bound(const Bytes& header, uint64_t number, Bytes& aad, Bytes& nonce)
	{
		const bool qos = header[0] & 0x80;
		aad = Slice(header, 0, 24);
		aad.erase(aad.begin() + 2, aad.begin() + 4); // no duration
		aad[0] &= 0x8f;
		aad[1] = static_cast<uint8_t>((aad[1] & 0xc7) | 0x40);
		if (qos)
			aad[1] &= 0x7f;
		aad[20] &= 0x0f;
		aad[21] = 0;
		if (qos)
			aad = aad + Bytes{static_cast<uint8_t>(header[24] & 15), 0};
		nonce = Bytes{static_cast<uint8_t>(qos ? header[24] & 15 : 0)} + Slice(header, 10, 6);
		for (int i = 40; i >= 0; i -= 8)
			nonce.push_back(static_cast<uint8_t>(number >> i));
	}

	struct How
	{
		uint8_t tid = 0;
		bool asleep = false, fragment = false, last = true;
		uint8_t part = 0;
		bool plain = false, together = false;
		uint64_t number = 0; // 0: the next
		bool qos = true;
	};

	class MadeUpGamePad
	{
	public:
		MadeUpGamePad(MadeUpRadio& radio, Mac address = kPad) : m_radio(radio), m_address(address)
		{
			radio.pad = [this](const MadeUpRadio::Sent& sent) { Take(sent); };
		}
		virtual ~MadeUpGamePad()
		{
			std::atomic<bool> done{false};
			m_radio.Post([&] {
				m_radio.pad = {};
				done = true;
			});
			while (!done)
				std::this_thread::sleep_for(1ms);
			BN_free(m_x);
		}

		// settings, before anything happens
		std::string pin;
		std::string pairingName, networkName;
		Bytes key; // the network's, 32 bytes
		uint8_t saving = 0; // U-APSD
		size_t pieceSize = 0; // EAP in pieces of so many bytes
		bool mangleHandshake = false, deafToThird = false, comesBack = false;
		int newNonces = 0; // so often message 3 is answered with another message 2
		bool resendOld = false;
		bool answerKeys = true;

		// what came of it
		std::atomic<bool> paired{false}, keyed{false}, addressed{false}, refused{false};
		std::atomic<int> nacked{0}, joins{0}, deauths{0}, auths{0}, handshakes{0}, declined{0}, more{0}, ends{0}, nulls{0}, badFrames{0}, repliesToPing{0}, arps{0};
		std::atomic<Rate> mediaRate{Rate::Mcs6};
		std::atomic<uint32_t> wrongRate{0};
		std::string credentialName;
		Bytes credentialKey;
		std::mutex lock;
		std::vector<std::pair<uint16_t, Bytes>> got; // UDP: port and payload

		void Begin(bool pairing)
		{
			m_pairing = pairing;
			keyed = addressed = false;
			m_tk.clear();
			m_newest.fill(0);
			Bytes body = {0, 0, 1, 0, 0, 0};
			Management(11, body);
		}
		void Post(std::function<void()> work) { m_radio.Post(std::move(work)); }
		void Do(std::function<void()> work) // and wait for it
		{
			std::atomic<bool> done{false};
			m_radio.Post([&] {
				work();
				done = true;
			});
			while (!done)
				std::this_thread::sleep_for(200us);
		}

		void Management(uint8_t kind, const Bytes& body, bool broadcast = false)
		{
			Bytes frame{static_cast<uint8_t>(kind << 4), 0, 0, 0};
			const Bytes all(6, 0xff), ap(kConsole.begin(), kConsole.end());
			frame = frame + (broadcast ? all : ap) + Bytes(m_address.begin(), m_address.end()) + (broadcast ? all : ap);
			PutSequence(frame, 16);
			frame = frame + body;
			Out(frame);
		}
		Bytes Data(const Bytes& body, How how) // body with the LLC header
		{
			Bytes frame{static_cast<uint8_t>(how.qos ? 0x88 : 0x08), static_cast<uint8_t>(1 | (how.asleep ? 0x10 : 0) | (how.last ? 0 : 4)), 0, 0};
			const Bytes ap(kConsole.begin(), kConsole.end());
			frame = frame + ap + Bytes(m_address.begin(), m_address.end()) + ap;
			if (how.part)
				frame = frame + Bytes{static_cast<uint8_t>((m_sequence[how.tid] - 1) << 4 | how.part), static_cast<uint8_t>((m_sequence[how.tid] - 1) >> 4)};
			else
				PutSequence(frame, how.tid);
			if (how.qos)
				frame = frame + Bytes{static_cast<uint8_t>(how.tid | (how.together ? 0x80 : 0)), 0};
			if (how.plain || m_tk.empty())
				return frame + body;
			frame[1] |= 0x40;
			const uint64_t number = how.number ? how.number : ++m_number;
			Bytes aad, nonce, data = body;
			Bound(frame, number, aad, nonce);
			uint8_t proof[8];
			Chain(m_tk, nonce, aad, data.data(), data.size(), proof);
			CounterMode(m_tk, nonce, data.data(), data.size(), proof);
			Bytes head{static_cast<uint8_t>(number), static_cast<uint8_t>(number >> 8), 0, 0x20};
			for (int i = 16; i < 48; i += 8)
				head.push_back(static_cast<uint8_t>(number >> i));
			return frame + head + data + Bytes(proof, proof + 8);
		}
		static Bytes Llc(uint16_t type, const Bytes& payload) { return Bytes{0xaa, 0xaa, 3, 0, 0, 0, static_cast<uint8_t>(type >> 8), static_cast<uint8_t>(type)} + payload; }
		static Bytes Udp(uint16_t from, uint16_t to, const Bytes& payload, uint32_t source = kGamePadIp, uint32_t target = kConsoleIp)
		{
			Bytes ip = {0x45, 0, 0, 0, 0x12, 0x34, 0, 0, 64, 17, 0, 0};
			for (const uint32_t a : {source, target})
				for (int i = 24; i >= 0; i -= 8)
					ip.push_back(static_cast<uint8_t>(a >> i));
			const size_t total = 28 + payload.size();
			ip[2] = static_cast<uint8_t>(total >> 8);
			ip[3] = static_cast<uint8_t>(total);
			FixIp(ip);
			Bytes udp = {static_cast<uint8_t>(from >> 8), static_cast<uint8_t>(from), static_cast<uint8_t>(to >> 8), static_cast<uint8_t>(to), static_cast<uint8_t>((payload.size() + 8) >> 8), static_cast<uint8_t>(payload.size() + 8), 0, 0};
			udp = udp + payload;
			const Bytes pseudo = Slice(ip, 12, 8) + Bytes{0, 17, udp[4], udp[5]} + udp;
			const uint16_t sum = Sum(pseudo);
			udp[6] = static_cast<uint8_t>(sum >> 8);
			udp[7] = static_cast<uint8_t>(sum);
			return ip + udp;
		}
		static void FixIp(Bytes& ip)
		{
			ip[10] = ip[11] = 0;
			const uint16_t sum = Sum(Slice(ip, 0, 20));
			ip[10] = static_cast<uint8_t>(sum >> 8);
			ip[11] = static_cast<uint8_t>(sum);
		}
		static uint16_t Sum(const Bytes& data)
		{
			uint32_t sum = 0;
			for (size_t i = 0; i < data.size(); ++i)
				sum += static_cast<uint32_t>(data[i]) << (i % 2 ? 0 : 8);
			while (sum >> 16)
				sum = (sum & 0xffff) + (sum >> 16);
			return static_cast<uint16_t>(~sum);
		}
		void Say(uint16_t from, uint16_t to, const Bytes& payload, How how = {}) { Out(Data(Llc(0x0800, Udp(from, to, payload)), how)); }
		void Null(bool asleep, uint8_t tid = 0)
		{
			Bytes frame = Data({}, {.tid = tid, .asleep = asleep, .plain = true});
			frame[0] = 0xc8;
			Out(frame);
		}
		void Poll()
		{
			Out(Bytes{0xa4, 0x10, 0x01, 0xc0} + Bytes(kConsole.begin(), kConsole.end()) + Bytes(m_address.begin(), m_address.end()));
		}
		void Dhcp(uint8_t kind, uint32_t wanted = kGamePadIp)
		{
			Bytes request(236, 0);
			request[0] = request[1] = 1;
			request[2] = 6;
			request[4] = 0xab;
			std::copy(m_address.begin(), m_address.end(), request.begin() + 28);
			request = request + Bytes{0x63, 0x82, 0x53, 0x63, 53, 1, kind};
			if (kind == 3)
				request = request + Bytes{50, 4, static_cast<uint8_t>(wanted >> 24), static_cast<uint8_t>(wanted >> 16), static_cast<uint8_t>(wanted >> 8), static_cast<uint8_t>(wanted), 54, 4, 192, 168, 1, 10};
			request.push_back(255);
			Out(Data(Llc(0x0800, Udp(68, 67, request, 0, 0xffffffff)), {}));
		}
		void Out(const Bytes& frame) { m_radio.Deliver(frame); }

	protected: // gamepad_link_hostap_test.cpp has another program's enrollee and supplicant here
		void PutSequence(Bytes& frame, uint8_t which)
		{
			const uint16_t n = static_cast<uint16_t>(m_sequence[which]++ << 4);
			frame.push_back(static_cast<uint8_t>(n));
			frame.push_back(static_cast<uint8_t>(n >> 8));
		}
		void Take(const MadeUpRadio::Sent& sent)
		{
			const Bytes& f = sent.frame;
			CHECK(f.size() >= 24, "a frame of %zu bytes", f.size());
			if (f.size() < 24 || !std::equal(m_address.begin(), m_address.end(), f.begin() + 4))
				return;
			if ((f[0] & 0x0c) == 0)
				TakeManagement(f);
			else
				TakeData(sent);
		}
		void TakeManagement(const Bytes& f)
		{
			switch (f[0] >> 4)
			{
			case 11:
				auths++;
				if (Le(&f[28]) != 0)
				{
					refused = true;
					return;
				}
				{
					Bytes body = {0x11, 0x00, 0x0a, 0x00};
					const std::string& name = m_pairing ? pairingName : networkName;
					body = body + Bytes{0, static_cast<uint8_t>(name.size())} + Bytes(name.begin(), name.end());
					body = body + FromHex("01088c129824b048606c");
					if (!m_pairing)
						body = body + m_rsn;
					body = body + FromHex("2d1a0c0017ff000000000000000000000000000000000000000000000000") + Bytes{0xdd, 7, 0, 0x50, 0xf2, 2, 0, 1, saving};
					Management(0, body);
				}
				break;
			case 1:
			case 3:
				if (Le(&f[26]) != 0)
				{
					refused = true;
					return;
				}
				joins++;
				CHECK(Le(&f[28]) == 0xc001, "the association number %04x", Le(&f[28]));
				break;
			case 12:
				deauths++;
				m_tk.clear();
				keyed = addressed = false;
				if (comesBack)
					Begin(false);
				break;
			case 13:
				if (f.size() >= 33 && f[24] == 3 && f[25] == 1 && Le(&f[27]) == 37)
					declined++;
				break;
			default:
				break;
			}
		}
		void TakeData(const MadeUpRadio::Sent& sent)
		{
			const Bytes& f = sent.frame;
			CHECK((f[1] & 3) == 2, "a frame that does not come from the access point");
			const bool qos = f[0] & 0x80;
			const size_t header = qos ? 26 : 24;
			if (f[1] & 0x20)
				more++;
			if (qos && (f[24] & 0x10))
				ends++;
			if (f[0] & 0x40)
			{
				nulls++;
				return;
			}
			Bytes body = Slice(f, header, f.size() - header);
			if (f[1] & 0x40)
			{
				if (m_tk.empty() || body.size() < 17)
				{
					badFrames++;
					return;
				}
				uint64_t number = body[0] | static_cast<uint64_t>(body[1]) << 8;
				for (size_t i = 0; i < 4; ++i)
					number |= static_cast<uint64_t>(body[4 + i]) << (16 + 8 * i);
				Bytes aad, nonce;
				Bound(f, number, aad, nonce);
				uint8_t proof[8], right[8];
				std::memcpy(proof, &body[body.size() - 8], 8);
				Bytes data = Slice(body, 8, body.size() - 16);
				CounterMode(m_tk, nonce, data.data(), data.size(), proof);
				Chain(m_tk, nonce, aad, data.data(), data.size(), right);
				const uint8_t tid = qos ? f[24] & 15 : 0;
				if (std::memcmp(proof, right, 8) != 0)
				{
					badFrames++;
					return;
				}
				if (number <= m_newest[tid])
					return; // a repeat
				m_newest[tid] = number;
				body = data;
			}
			if (body.size() < 8)
				return;
			const uint16_t type = Be(&body[6]);
			const Bytes payload = Slice(body, 8, body.size() - 8);
			if (type == 0x888e)
			{
				if (payload.size() >= 4 && payload[1] == 0)
					Eap(Slice(payload, 4, Be(&payload[2])));
				else if (payload.size() >= 99 && payload[1] == 3 && answerKeys)
					KeyFrame(payload);
			}
			else if (type == 0x0806)
			{
				if (payload[7] == 2)
					arps++;
				else if (payload[7] == 1 && answerKeys)
				{
					Bytes answer = Slice(payload, 0, 8) + Bytes(m_address.begin(), m_address.end()) + Bytes{192, 168, 1, 11} + Slice(payload, 8, 10);
					answer[7] = 2;
					Out(Data(Llc(0x0806, answer), {}));
				}
			}
			else if (type == 0x0800)
				TakeIp(sent, payload);
		}
		void TakeIp(const MadeUpRadio::Sent& sent, const Bytes& ip)
		{
			CHECK(ip.size() >= 28 && Sum(Slice(ip, 0, 20)) == 0 && Be(&ip[2]) == ip.size(), "the IP header's sum or size");
			if (ip[9] == 1)
			{
				repliesToPing += ip[20] == 0 && Sum(Slice(ip, 20, ip.size() - 20)) == 0;
				return;
			}
			const Bytes pseudo = Slice(ip, 12, 8) + Bytes{0, 17, ip[24], ip[25]} + Slice(ip, 20, ip.size() - 20);
			CHECK(Sum(pseudo) == 0, "the UDP sum");
			const uint16_t port = Be(&ip[22]);
			const Bytes payload = Slice(ip, 28, ip.size() - 28);
			if (port == 68)
			{
				CHECK(payload.size() >= 300 && Slice(payload, 16, 4) == (payload[242] == 6 ? Bytes{0, 0, 0, 0} : Bytes{192, 168, 1, 11}), "the address offered");
				if (payload[242] == 2)
					Dhcp(3);
				else if (payload[242] == 5)
					addressed = true;
				else if (payload[242] == 6)
					refused = true;
				return;
			}
			if (port == 50120 && (sent.rate != mediaRate || !sent.rts || sent.queue != Queue::Video || (sent.frame[24] & 15) != 5))
				wrongRate++;
			std::lock_guard guard(lock);
			got.emplace_back(port, payload);
		}

		// ---- the enrollee of WPS

		static Bytes Attribute(uint16_t type, const Bytes& value)
		{
			return Bytes{static_cast<uint8_t>(type >> 8), static_cast<uint8_t>(type), static_cast<uint8_t>(value.size() >> 8), static_cast<uint8_t>(value.size())} + value;
		}
		static Bytes Get(const Bytes& all, uint16_t type)
		{
			for (size_t at = 0; at + 4 <= all.size(); at += 4u + Be(&all[at + 2]))
				if (Be(&all[at]) == type)
					return Slice(all, at + 4, Be(&all[at + 2]));
			return {};
		}
		void Respond(const Bytes& rest)
		{
			Bytes eap = Bytes{2, m_eapId, 0, 0} + rest;
			eap[2] = static_cast<uint8_t>(eap.size() >> 8);
			eap[3] = static_cast<uint8_t>(eap.size());
			const Bytes eapol = Bytes{1, 0, eap[2], eap[3]} + eap;
			Out(Data(Llc(0x888e, eapol), {.plain = true}));
		}
		void Wsc(uint8_t operation, const Bytes& message)
		{
			const Bytes start = FromHex("fe00372a00000001");
			if (pieceSize && message.size() > pieceSize)
			{
				m_rest = Slice(message, pieceSize, message.size() - pieceSize);
				m_restOperation = operation;
				Respond(start + Bytes{operation, 3, static_cast<uint8_t>(message.size() >> 8), static_cast<uint8_t>(message.size())} + Slice(message, 0, pieceSize));
				return;
			}
			Respond(start + Bytes{operation, 0} + message);
		}
		void SendMessage(Bytes message)
		{
			message = message + Attribute(0x1005, Slice(Mac256(m_auth, m_lastMessage + message), 0, 8));
			m_lastMessage = message;
			Wsc(4, message);
		}
		Bytes Sealed(Bytes plain)
		{
			plain = plain + Attribute(0x101e, Slice(Mac256(m_auth, plain), 0, 8));
			const uint8_t pad = static_cast<uint8_t>(16 - plain.size() % 16);
			plain.insert(plain.end(), pad, pad);
			Bytes out(16, 0x77), block(16, 0x77);
			for (size_t at = 0; at < plain.size(); at += 16)
			{
				for (size_t i = 0; i < 16; ++i)
					block[i] ^= plain[at + i];
				uint8_t next[16];
				Block(m_wrap, block.data(), next);
				block.assign(next, next + 16);
				out = out + block;
			}
			return Attribute(0x1018, out);
		}
		Bytes Unsealed(const Bytes& sealed)
		{
			Bytes out;
			for (size_t at = 16; at + 16 <= sealed.size(); at += 16)
			{
				uint8_t plain[16];
				Block(m_wrap, &sealed[at], plain, false);
				for (size_t i = 0; i < 16; ++i)
					out.push_back(plain[i] ^ sealed[at - 16 + i]);
			}
			if (out.empty() || out.back() > 16)
				return {};
			out.resize(out.size() - out.back());
			CHECK(out.size() > 12 && Slice(Mac256(m_auth, Slice(out, 0, out.size() - 12)), 0, 8) == Slice(out, out.size() - 8, 8), "the proof of the encrypted settings");
			return out;
		}
		void Nack(uint16_t error)
		{
			nacked++;
			Wsc(3, Attribute(0x104a, {0x10}) + Attribute(0x1022, {14}) + Attribute(0x101a, m_nonce) + Attribute(0x1039, m_theirNonce) + Attribute(0x1009, {static_cast<uint8_t>(error >> 8), static_cast<uint8_t>(error)}));
		}
		virtual void Eap(const Bytes& eap)
		{
			if (eap.size() < 4)
				return;
			if (eap[0] == 4)
				return; // the end
			m_eapId = eap[1];
			if (eap[4] == 1)
			{
				Respond(Bytes{1} + [] { const std::string s = "WFA-SimpleConfig-Enrollee-1-0"; return Bytes(s.begin(), s.end()); }());
				return;
			}
			CHECK(eap.size() >= 14 && Slice(eap, 4, 8) == FromHex("fe00372a00000001"), "the EAP method");
			const uint8_t operation = eap[12];
			const Bytes message = Slice(eap, 14, eap.size() - 14);
			if (operation == 6)
			{
				if (!m_rest.empty())
				{
					const size_t n = std::min(pieceSize, m_rest.size());
					const Bytes part = Slice(m_rest, 0, n);
					m_rest.erase(m_rest.begin(), m_rest.begin() + static_cast<ptrdiff_t>(n));
					Respond(FromHex("fe00372a00000001") + Bytes{m_restOperation, static_cast<uint8_t>(m_rest.empty() ? 0 : 1)} + part);
				}
				return;
			}
			if (operation == 1)
			{
				M1();
				return;
			}
			if (operation == 3)
			{
				CHECK(Get(message, 0x1009) == (Bytes{0, 18}), "the link's reason %s", ToHex(Get(message, 0x1009)).c_str());
				refused = true;
				Nack(0);
				return;
			}
			const Bytes kind = Get(message, 0x1022);
			if (kind.size() != 1)
				return;
			if (kind[0] == 5)
				M2(message);
			else
			{
				// a repeat of the link's: the answer that was given
				if (message == m_theirLast)
				{
					Wsc(4, m_lastMessage);
					return;
				}
				CHECK(Slice(message, message.size() - 8, 8) == Slice(Mac256(m_auth, m_lastMessage + Slice(message, 0, message.size() - 12)), 0, 8), "message %u's proof", kind[0]);
				m_theirLast = message;
				m_lastMessage = message;
				if (kind[0] == 8)
					M4(message);
				else if (kind[0] == 10)
					M6(message);
				else if (kind[0] == 12)
					M8(message);
			}
		}
		void M1()
		{
			m_nonce.assign(16, 0);
			RAND_bytes(m_nonce.data(), 16);
			BN_CTX* c = BN_CTX_new();
			BIGNUM *p = BN_get_rfc3526_prime_1536(nullptr), *g = BN_new(), *y = BN_new();
			BN_free(m_x);
			m_x = BN_new();
			BN_rand(m_x, 1530, -1, 0);
			BN_set_word(g, 2);
			BN_mod_exp(y, g, m_x, p, c);
			m_public.assign(192, 0);
			BN_bn2binpad(y, m_public.data(), 192);
			BN_free(p);
			BN_free(g);
			BN_free(y);
			BN_CTX_free(c);
			const std::string name = "WiiUGamePad";
			m_lastMessage = Attribute(0x104a, {0x10}) + Attribute(0x1022, {4}) + Attribute(0x1047, Bytes(16, 9)) + Attribute(0x1020, Bytes(m_address.begin(), m_address.end())) + Attribute(0x101a, m_nonce) +
							Attribute(0x1032, m_public) + Attribute(0x1011, Bytes(name.begin(), name.end())) + Attribute(0x1012, {0, 0});
			Wsc(4, m_lastMessage);
		}
		void M2(const Bytes& message)
		{
			if (message == m_theirLast)
			{
				Wsc(4, m_lastMessage);
				return;
			}
			CHECK(Get(message, 0x101a) == m_nonce, "M2's nonce");
			m_theirNonce = Get(message, 0x1039);
			m_theirPublic = Get(message, 0x1032);
			BN_CTX* c = BN_CTX_new();
			BIGNUM *p = BN_get_rfc3526_prime_1536(nullptr), *y = BN_bin2bn(m_theirPublic.data(), static_cast<int>(m_theirPublic.size()), nullptr), *z = BN_new();
			BN_mod_exp(z, y, m_x, p, c);
			Bytes shared(192);
			BN_bn2binpad(z, shared.data(), 192);
			BN_free(p);
			BN_free(y);
			BN_free(z);
			BN_CTX_free(c);
			Bytes hashed(32);
			SHA256(shared.data(), 192, hashed.data());
			Bytes k = Mac256(hashed, m_nonce + Bytes(m_address.begin(), m_address.end()) + m_theirNonce);
			k = Slice(k, 3, 29) + Slice(k, 0, 3);
			const std::string label = "Wi-Fi Easy and Secure Key Derivation";
			Bytes keys;
			for (uint8_t i = 1; i <= 3; ++i)
				keys = keys + Mac256(k, Bytes{0, 0, 0, i} + Bytes(label.begin(), label.end()) + Bytes{0, 0, 2, 0x80});
			m_auth = Slice(keys, 0, 32);
			m_wrap = Slice(keys, 32, 16);
			CHECK(Slice(message, message.size() - 8, 8) == Slice(Mac256(m_auth, m_lastMessage + Slice(message, 0, message.size() - 12)), 0, 8), "M2's proof");
			m_theirLast = message;
			m_lastMessage = message;
			m_half1 = Slice(Mac256(m_auth, Bytes(pin.begin(), pin.begin() + 4)), 0, 16);
			m_half2 = Slice(Mac256(m_auth, Bytes(pin.begin() + 4, pin.end())), 0, 16);
			SendMessage(Attribute(0x104a, {0x10}) + Attribute(0x1022, {7}) + Attribute(0x1039, m_theirNonce) + Attribute(0x1014, Mac256(m_auth, Bytes(16, 0x31) + m_half1 + m_public + m_theirPublic)) +
						Attribute(0x1015, Mac256(m_auth, Bytes(16, 0x32) + m_half2 + m_public + m_theirPublic)));
		}
		void M4(const Bytes& message)
		{
			m_hash1 = Get(message, 0x103d);
			m_hash2 = Get(message, 0x103e);
			const Bytes secret = Get(Unsealed(Get(message, 0x1018)), 0x103f);
			if (!lenient && Mac256(m_auth, secret + m_half1 + m_public + m_theirPublic) != m_hash1)
			{
				Nack(18);
				return;
			}
			SendMessage(Attribute(0x104a, {0x10}) + Attribute(0x1022, {9}) + Attribute(0x1039, m_theirNonce) + Sealed(Attribute(0x1016, Bytes(16, 0x31))));
		}
		void M6(const Bytes& message)
		{
			const Bytes secret = Get(Unsealed(Get(message, 0x1018)), 0x1040);
			if (!lenient && Mac256(m_auth, secret + m_half2 + m_public + m_theirPublic) != m_hash2)
			{
				Nack(18);
				return;
			}
			SendMessage(Attribute(0x104a, {0x10}) + Attribute(0x1022, {11}) + Attribute(0x1039, m_theirNonce) + Sealed(Attribute(0x1017, Bytes(16, 0x32))));
		}
		void M8(const Bytes& message)
		{
			const Bytes credential = Get(Unsealed(Get(message, 0x1018)), 0x100e);
			const Bytes name = Get(credential, 0x1045), text = Get(credential, 0x1027);
			CHECK(Get(credential, 0x1003) == (Bytes{0, 0x20}) && Get(credential, 0x100f) == (Bytes{0, 8}), "the credential's kind");
			credentialName.assign(name.begin(), name.end());
			credentialKey = FromHex(std::string(text.begin(), text.end()));
			paired = true;
			Wsc(5, Attribute(0x104a, {0x10}) + Attribute(0x1022, {15}) + Attribute(0x101a, m_nonce) + Attribute(0x1039, m_theirNonce));
		}

		// ---- the supplicant of WPA2

		virtual void KeyFrame(const Bytes& f)
		{
			const uint16_t info = Be(&f[5]);
			const Bytes counter = Slice(f, 9, 8), nonce = Slice(f, 17, 32);
			const auto answer = [&](uint16_t flags, const Bytes& ours, const Bytes& data) {
				Bytes out(99, 0);
				out[0] = 1;
				out[1] = 3;
				out[2] = static_cast<uint8_t>((95 + data.size()) >> 8);
				out[3] = static_cast<uint8_t>(95 + data.size());
				out[4] = 2;
				out[5] = static_cast<uint8_t>(flags >> 8);
				out[6] = static_cast<uint8_t>(flags);
				std::copy(counter.begin(), counter.end(), out.begin() + 9);
				std::copy(ours.begin(), ours.end(), out.begin() + 17);
				out[98] = static_cast<uint8_t>(data.size());
				out = out + data;
				Bytes proof = Mac1(m_kck, out);
				if (mangleHandshake)
					proof[3] ^= 1;
				std::copy_n(proof.begin(), 16, out.begin() + 81);
				Out(Data(Llc(0x888e, out), {.tid = 7}));
			};
			if (!(info & 0x100)) // message 1
			{
				if (m_nonceS.empty() || nonce != m_nonceA)
				{
					m_nonceS.assign(32, 0);
					RAND_bytes(m_nonceS.data(), 32);
				}
				m_nonceA = nonce;
				const Bytes ap(kConsole.begin(), kConsole.end()), me(m_address.begin(), m_address.end());
				Bytes data = std::min(ap, me) + std::max(ap, me) + std::min(m_nonceA, m_nonceS) + std::max(m_nonceA, m_nonceS), keys;
				const std::string label = "Pairwise key expansion";
				for (uint8_t i = 0; i < 3; ++i)
					keys = keys + Mac1(key, Bytes(label.begin(), label.end()) + Bytes{0} + data + Bytes{i});
				keys.resize(48);
				keys = Slice(keys, 3, 45) + Slice(keys, 0, 3);
				m_kck = Slice(keys, 0, 16);
				m_kek = Slice(keys, 16, 16);
				m_newTk = Slice(keys, 32, 16);
				answer(0x010a, m_nonceS, m_rsn);
				return;
			}
			Bytes bare = f;
			std::fill_n(bare.begin() + 81, 16, uint8_t{0});
			CHECK(Slice(Mac1(m_kck, bare), 0, 16) == Slice(f, 81, 16), "message 3's proof");
			if (deafToThird)
				return;
			if (newNonces > 0)
			{
				newNonces--;
				m_nonceS.clear();
				Bytes first = f;
				first[5] = 0;
				first[6] = 0x8a;
				first[16]--; // it answers message 1
				KeyFrame(first);
				return;
			}
			CHECK(info == 0x13ca, "message 3's kind %04x", info);
			// unwrap (RFC 3394, 2.2.2)
			const Bytes wrapped = Slice(f, 99, Be(&f[97]));
			const size_t n = wrapped.size() / 8 - 1;
			Bytes a = Slice(wrapped, 0, 8), r = Slice(wrapped, 8, n * 8);
			for (int j = 5; j >= 0; --j)
				for (size_t i = n; i >= 1; --i)
				{
					Bytes in = a + Slice(r, (i - 1) * 8, 8);
					in[7] ^= static_cast<uint8_t>(n * static_cast<size_t>(j) + i);
					uint8_t out[16];
					Block(m_kek, in.data(), out, false);
					a.assign(out, out + 8);
					std::copy(out + 8, out + 16, r.begin() + static_cast<ptrdiff_t>((i - 1) * 8));
				}
			CHECK(a == Bytes(8, 0xa6), "message 3's key data");
			CHECK(Slice(r, 0, 22) == m_rsn && r[22] == 0xdd && Slice(r, 24, 4) == FromHex("000fac01"), "message 3's elements %s", ToHex(r).substr(0, 64).c_str());
			handshakes++;
			m_tk.clear(); // message 4 goes out unprotected
			answer(0x030a, Bytes(32, 0), {});
			if (mangleHandshake)
				return;
			m_tk = m_newTk;
			used.push_back(m_tk);
			keyed = true;
			Dhcp(1);
		}

	public:
		bool lenient = false; // it goes on although the console does not know the symbols
		Bytes m_tk;
		std::vector<Bytes> used; // the keys of the frames so far
		uint64_t m_number = 0;

	protected:
		MadeUpRadio& m_radio;
		Mac m_address;
		bool m_pairing = false;
		std::array<uint16_t, 17> m_sequence{};
		std::array<uint64_t, 16> m_newest{};
		uint8_t m_eapId = 0, m_restOperation = 0;
		Bytes m_nonce, m_theirNonce, m_public, m_theirPublic, m_auth, m_wrap, m_half1, m_half2, m_hash1, m_hash2, m_lastMessage, m_theirLast, m_rest;
		BIGNUM* m_x = nullptr;
		Bytes m_nonceA, m_nonceS, m_kck, m_kek, m_newTk;
		const Bytes m_rsn = FromHex("30140100a4c0e1040100a4c0e1040100a4c0e1020c00");
	};

	// ---------------------------------------------------------------- the owner

	struct Owner
	{
		std::mutex lock;
		std::vector<std::pair<Link::State, std::string>> states;
		std::vector<Bytes> datagrams;
		std::string log;
		Pairing pairing;
		std::atomic<int> events{0}, inside{0}, overlaps{0};
		std::atomic<Link*> link{nullptr};

		Link::Events Events()
		{
			Link::Events e;
			e.state = [this](Link::State s, const char* d) {
				Entered in(*this);
				std::lock_guard g(lock);
				states.emplace_back(s, d);
			};
			e.paired = [this](const Pairing& p) {
				Entered in(*this);
				std::lock_guard g(lock);
				pairing = p;
			};
			e.datagram = [this](uint16_t from, uint16_t to, View payload) {
				Entered in(*this);
				if (to == 50022 && link) // sending from an event
					(*link).Send(to, from, payload, false);
				std::lock_guard g(lock);
				datagrams.emplace_back(payload.begin(), payload.end());
			};
			e.log = [this](const char* line) {
				std::lock_guard g(lock);
				log += line;
				log += '\n';
			};
			return e;
		}
		struct Entered
		{
			Owner& o;
			explicit Entered(Owner& owner) : o(owner)
			{
				o.events++;
				if (o.inside++)
					o.overlaps++;
			}
			~Entered() { o.inside--; }
		};
		std::string Last()
		{
			std::lock_guard g(lock);
			return states.empty() ? "" : states.back().second;
		}
		bool Saw(Link::State s)
		{
			std::lock_guard g(lock);
			return std::any_of(states.begin(), states.end(), [&](const auto& x) { return x.first == s; });
		}
		size_t Count()
		{
			std::lock_guard g(lock);
			return datagrams.size();
		}
	};
	template<typename F>
	bool Until(F condition, std::chrono::milliseconds time = 8000ms)
	{
		for (const auto end = Clock::now() + time; Clock::now() < end; std::this_thread::sleep_for(2ms))
			if (condition())
				return true;
		return condition();
	}

	const std::string kPairingName = "WiiU34af2c5fa6134af2c5fa61c_STA1", kNetwork = "WiiU34af2c5fa61c", kPin = "01305678"; // 0x1c: 0 1 3 0
	std::array<uint8_t, 32> TestKey()
	{
		std::array<uint8_t, 32> key;
		for (size_t i = 0; i < 32; ++i)
			key[i] = static_cast<uint8_t>(0xc1 + i * 7);
		return key;
	}
	void Prepare(MadeUpGamePad& pad)
	{
		pad.pin = kPin;
		pad.pairingName = kPairingName;
		pad.networkName = kNetwork;
		const auto key = TestKey();
		pad.key.assign(key.begin(), key.end());
	}

	// ---------------------------------------------------------------- published vectors, and the beacons

	void Vectors()
	{
		// IEEE 802.11-2012, M.6.4: CCMP
		{
			std::array<uint8_t, 16> key;
			const Bytes k = FromHex("c97c1f67ce371185514a8a19f2bdd52f");
			std::copy(k.begin(), k.end(), key.begin());
			const Bytes header = FromHex("08 48 c3 2c 0f d2 e1 28 a5 7c 50 30 f1 84 44 08 ab ae a5 b8 fc ba 80 33");
			const Bytes plain = FromHex("f8 ba 1a 55 d0 2f 85 ae 96 7b b6 2f b6 cd a8 eb 7e 78 a0 50");
			const Bytes sealed = FromHex("0c e7 00 20 76 97 03 b5 f3 d0 a2 fe 9a 3d bf 23 42 a6 43 e4 32 46 e8 0c 3c 04 d0 19 78 45 ce 0b 16 f9 76 23");
			crypto::Ccmp c;
			CHECK(c.Set(key), "a key");
			Bytes out(plain.size() + 16);
			CHECK(c.Seal(header, 0xb5039776e70cULL, plain, out.data()) && out == sealed, "CCMP seals: %s", ToHex(out).c_str());
			Bytes back(plain.size());
			uint64_t number = 0;
			CHECK(c.Open(header, sealed, back.data(), number) && back == plain && number == 0xb5039776e70cULL, "CCMP opens");
			for (size_t i = 0; i < sealed.size(); ++i)
			{
				Bytes bad = sealed;
				bad[i] ^= 0x10;
				if (i == 2 || i == 3)
					continue; // reserved, and the key's number
				CHECK(!c.Open(header, bad, back.data(), number), "CCMP opens a frame with byte %zu changed", i);
			}
			CHECK(c.Open(header, sealed, back.data(), number), "and the right one after them");
		}
		// IEEE 802.11-2012, M.3.1 (the PRF, from RFC 2202's keys)
		{
			std::array<uint8_t, 64> out;
			const std::string data = "Hi There", jefe = "what do ya want for nothing?";
			crypto::PrfSha1(Bytes(20, 0x0b), "prefix", View(reinterpret_cast<const uint8_t*>(data.data()), data.size()), out);
			CHECK(ToHex(out) == "bcd4c650b30b9684951829e0d75f9d54b862175ed9f00606e17d8da35402ffee75df78c3d31e0f889f012120c0862beb67753e7439ae242edb8373698356cf5a", "the PRF: %s", ToHex(out).c_str());
			const std::string key = "Jefe";
			crypto::PrfSha1(View(reinterpret_cast<const uint8_t*>(key.data()), 4), "prefix", View(reinterpret_cast<const uint8_t*>(jefe.data()), jefe.size()), out);
			CHECK(ToHex(out) == "51f4de5b33f249adf81aeb713a3c20f4fe631446fabdfa58244759ae58ef9009a99abf4eac2ca5fa87e692c440eb40023e7babb206d61de7b92f41529092b8fc", "the PRF, second: %s", ToHex(out).c_str());
		}
		// IEEE 802.11-2012, M.7.1: the pairwise keys, without Nintendo's turn
		{
			const auto keys = crypto::DerivePairwise(FromHex("0dc0d6eb90555ed6419756b9a15ec3e3209b63df707dd508d14581f8982721af"), FromHex("a0a1a1a3a4a5"), FromHex("b0b1b2b3b4b5"),
													 FromHex("c0c1c2c3c4c5c6c7c8c9d0d1d2d3d4d5d6d7d8d9dadbdcdddedfe0e1e2e3e4e5"), FromHex("e0e1e2e3e4e5e6e7e8e9f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff000102030405"), false);
			CHECK(ToHex(keys.frames) == "b2360c79e9710fdd58bea93deaf06599", "the frames' key: %s", ToHex(keys.frames).c_str());
			CHECK(ToHex(keys.confirm) == "379f9852d0199236b94e407ce4c00ec8" && ToHex(keys.encrypt) == "47c9edc01c2c6e5b4910caddfb3e51a7", "KCK, KEK: %s %s", ToHex(keys.confirm).c_str(), ToHex(keys.encrypt).c_str());
		}
		// RFC 3394, 4.1; RFC 4231, 2 (HMAC-SHA-256)
		{
			const Bytes kek = FromHex("000102030405060708090a0b0c0d0e0f"), data = FromHex("00112233445566778899aabbccddeeff");
			const Bytes wrapped = crypto::AesWrap(kek, data);
			CHECK(ToHex(wrapped) == "1fa68b0a8112b447aef34bd8fb5a7b829d3e862371d2cfe5", "the key wrap: %s", ToHex(wrapped).c_str());
			const auto back = crypto::AesUnwrap(kek, wrapped);
			CHECK(back && *back == data, "and back");
			Bytes bad = wrapped;
			bad[9] ^= 1;
			CHECK(!crypto::AesUnwrap(kek, bad), "a changed one");
			const std::string hi = "Hi There";
			CHECK(ToHex(crypto::HmacSha256(Bytes(20, 0x0b), {View(reinterpret_cast<const uint8_t*>(hi.data()), 8)})) == "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7", "HMAC-SHA-256");
		}
		{
			crypto::DiffieHellman a;
			std::array<uint8_t, 192> shared;
			CHECK(a.Make(), "a pair of keys");
			Bytes one(192, 0);
			CHECK(!a.Shared(one, shared), "0 as the other side's key");
			crypto::DiffieHellman b;
			CHECK(b.Make(), "another");
			one[191] = 1;
			CHECK(!b.Shared(one, shared), "1 as the other side's key");
			CHECK(!crypto::DiffieHellman().Shared(Bytes(193, 2), shared), "a key too long");
		}
		CHECK((Symbols(kConsole) == std::array<uint8_t, 4>{0, 1, 3, 0}), "the symbols of 1c");
		CHECK((Symbols({0, 0, 0, 0, 0, 0xe4}) == std::array<uint8_t, 4>{3, 2, 1, 0}), "the symbols of e4");
	}

	void Beacons()
	{
		MadeUpRadio radio;
		Owner owner;
		const auto link = MakeLink(radio, owner.Events());
		std::string error;
		CHECK(link->Pair(kConsole, TestKey(), 30, error), "pairing begins: %s", error.c_str());
		// Bytes taken from the pairing network that a real GamePad joined, sent by another program
		size_t tim = 0;
		const std::string head = "80000000ffffffffffff34af2c5fa61c34af2c5fa61c000000000000000000006400010000205769695533346166326335666136313334616632633566613631635f5354413101088c129824b048606c";
		const std::string tail = "2d1a1c0019ffff0000000000000000000000000000000000000000003d1624080000000000000000000000000000000000000000dd0800904c0700513206dd1fa4c0e1f4104a00011010440001021041000101101200020000105300020084dd09001018020000040000dd180050f2020101820002542f0027a4000043545e0063542f00";
		CHECK(ToHex(radio.Beacon(&tim)) == head + "050400030000" + tail && tim == head.size() / 2, "the pairing beacon: %s", ToHex(radio.Beacon()).c_str());

		std::mutex lock;
		std::vector<std::string> answers;
		radio.pad = [&](const MadeUpRadio::Sent& s) {
			std::lock_guard g(lock);
			answers.push_back(ToHex(s.frame));
		};
		const auto probe = [&](const std::string& name) {
			radio.Deliver(FromHex("40000000ffffffffffff40d28aab9000ffffffffffff1000") + Bytes{0, static_cast<uint8_t>(name.size())} + Bytes(name.begin(), name.end()) + FromHex("01088c129824b048606c"));
		};
		const auto count = [&] {
			std::lock_guard g(lock);
			return answers.size();
		};
		probe(kPairingName);
		CHECK(Until([&] { return count() == 1; }), "an answer to the pairing name");
		CHECK(answers[0].substr(48 + 16) == "6400010000205769695533346166326335666136313334616632633566613631635f5354413101088c129824b048606c2d1a1c0019ffff0000000000000000000000000000000000000000003d1624080000000000000000000000000000000000000000dd05a4c0e1f500dd7ea4c0e1f4104a00011010440001021041000101101200020000105300020084103b00010310470010222102030405060708090a0b0c0d0e0f1021000842726f6164636f6d10230006536f6674415010240001301042000130105400080006a4c0e1f400011011001057696955333461663263356661363163100800020084dd09001018020000040000dd180050f2020101820002542f0027a4000043545e0063542f00",
			  "the pairing answer: %s", answers[0].c_str());
		CHECK(answers[0].substr(48, 16) == "0807060504030201", "its clock");
		probe("");
		CHECK(Until([&] { return count() == 2; }), "an answer to everyone's question while pairing");

		CHECK(link->Run({kConsole, kPad, TestKey()}, error), "the network begins: %s", error.c_str());
		CHECK(radio.starts == 1, "the radio is started %d times", radio.starts);
		CHECK(ToHex(radio.Beacon()) == "80000000ffffffffffff34af2c5fa61c34af2c5fa61c000000000000000000006400110000100000000000000000000000000000000001088c129824b048606c050400030000"
									   "30140100a4c0e1040100a4c0e1040100a4c0e1020c002d1a0c0017ff000000000000000000000000000000000000000000003d1624000000000000000000000000000000000000000000dd180050f2020101810002542f0027a4000043545e0063542f00",
			  "the normal beacon: %s", ToHex(radio.Beacon()).c_str());
		probe("");
		probe("Somebody's");
		probe(kPairingName);
		probe(kNetwork);
		CHECK(Until([&] { return count() == 3; }), "an answer to the network's own name");
		std::this_thread::sleep_for(50ms);
		CHECK(count() == 3 && answers[2].find("0010" + ToHex(View(reinterpret_cast<const uint8_t*>(kNetwork.data()), 16))) != std::string::npos, "only to that one: %zu", count());
		CHECK(!link->Run({kOther, kPad, TestKey()}, error) && !error.empty(), "another address on the same radio");
		CHECK(!link->Run({kConsole, {}, TestKey()}, error), "without a pairing");
		link->Stop();
	}

	// ---------------------------------------------------------------- pairing and what follows

	struct Table
	{
		MadeUpRadio radio;
		MadeUpGamePad pad{radio};
		Owner owner;
		std::unique_ptr<Link> link = MakeLink(radio, owner.Events());
		std::string error;
		Table()
		{
			Prepare(pad);
			owner.link = link.get();
		}
		~Table()
		{
			link.reset();
			CHECK(owner.overlaps == 0, "events beside each other: %d", owner.overlaps.load());
			const auto key = TestKey();
			const std::string hex = ToHex(key);
			CHECK(owner.log.find(hex.substr(0, 16)) == std::string::npos && owner.log.find(hex.substr(32, 16)) == std::string::npos, "the key is in the log");
			std::vector<Bytes> used;
			pad.Do([&] { used = pad.used; });
			for (const Bytes& k : used)
				CHECK(owner.log.find(ToHex(k).substr(0, 8)) == std::string::npos, "the frames' key is in the log");
		}
		bool Connect()
		{
			CHECK(link->Run({kConsole, kPad, TestKey()}, error), "it runs: %s", error.c_str());
			pad.Post([this] { pad.Begin(false); });
			const bool ok = Until([&] { return pad.addressed && link->Now() == Link::State::Connected; }, 12000ms);
			CHECK(ok, "connected (keyed %d, address %d): %s", pad.keyed.load(), pad.addressed.load(), owner.log.c_str());
			return ok;
		}
		bool PairUp(std::chrono::milliseconds time = 8000ms)
		{
			CHECK(link->Pair(kConsole, TestKey(), 60, error), "pairing begins: %s", error.c_str());
			pad.Post([this] { pad.Begin(true); });
			return Until([&] { return link->Now() == Link::State::Waiting || link->Now() == Link::State::Failed; }, time) && link->Now() == Link::State::Waiting;
		}
		void BothWays()
		{
			for (int i = 0; i < 2; ++i) // what was on its way has come
				pad.Do([] { std::this_thread::sleep_for(5ms); });
			const size_t before = owner.Count();
			size_t had;
			{
				std::lock_guard g(pad.lock);
				had = pad.got.size();
			}
			for (int i = 0; i < 50; ++i)
			{
				Bytes payload(static_cast<size_t>(i * 34), static_cast<uint8_t>(i)); // up to 1666 bytes
				CHECK(link->Send(50020, 50120, payload, true), "media %d", i);
				CHECK(link->Send(50023, 50123, payload, false), "a command %d", i);
				pad.Post([this, payload] { pad.Say(50123, 50023, payload, {.tid = static_cast<uint8_t>(payload.size() % 2 ? 0 : 7)}); });
			}
			CHECK(Until([&] { return owner.Count() == before + 50; }), "from the GamePad: %zu of 50", owner.Count() - before);
			CHECK(Until([&] {
				std::lock_guard g(pad.lock);
				return pad.got.size() == had + 100;
			}), "to the GamePad");
			// a weak signal: slower, and the GamePad is heard as strongly as the radio says
			pad.mediaRate = Rate::Mcs2;
			CHECK(link->PictureSpeed(3) == -40, "the signal: %d", link->PictureSpeed(3));
			for (int i = 0; i < 5; ++i)
				CHECK(link->Send(50020, 50120, Bytes(900), true), "slower media %d", i);
			CHECK(Until([&] {
				std::lock_guard g(pad.lock);
				return pad.got.size() == had + 105;
			}), "slower to the GamePad");
			pad.mediaRate = Rate::Mcs6;
			link->PictureSpeed(0);
			std::lock_guard g(pad.lock);
			std::lock_guard o(owner.lock);
			for (size_t i = 0; i < 50 && before + i < owner.datagrams.size(); ++i)
				CHECK(owner.datagrams[before + i] == Bytes(i * 34, static_cast<uint8_t>(i)), "datagram %zu", i);
			CHECK(pad.wrongRate == 0 && pad.badFrames == 0, "media at another rate or class: %u; unreadable %d", pad.wrongRate.load(), pad.badFrames.load());
		}
	};

	void PairAndPlay(size_t pieces)
	{
		Table t;
		t.pad.pieceSize = pieces;
		CHECK(t.PairUp(), "pairing: %s", t.owner.log.c_str());
		CHECK(t.pad.paired && t.pad.credentialName == kNetwork && t.pad.credentialKey == t.pad.key, "what the GamePad got: %s", t.pad.credentialName.c_str());
		CHECK(t.owner.pairing.gamepad == kPad && t.owner.pairing.console == kConsole && t.owner.pairing.key == TestKey(), "what is kept");
		CHECK(t.owner.Saw(Link::State::Pairing) && t.owner.Saw(Link::State::Paired) && t.owner.Saw(Link::State::Waiting), "the states told");
		CHECK(Until([&] { return t.pad.deauths == 1; }), "it is let go once: %d", t.pad.deauths.load());
		t.pad.Post([&] { t.pad.Begin(false); });
		CHECK(Until([&] { return t.link->Now() == Link::State::Connected && t.pad.addressed; }), "connected after pairing: %s", t.owner.log.c_str());
		t.BothWays();
		CHECK(!t.link->Send(1, 2, Bytes(1800), true), "a datagram too large");
		// from an event
		t.pad.Do([&] { t.pad.Say(50122, 50022, {1, 2, 3}); });
		CHECK(Until([&] {
			std::lock_guard g(t.pad.lock);
			return !t.pad.got.empty() && t.pad.got.back().first == 50122 && t.pad.got.back().second == (Bytes{1, 2, 3});
		}), "an answer sent from an event");
		CHECK(t.radio.starts == 1, "one start");
	}

	void WrongSymbols()
	{
		for (int which = 0; which < 4; ++which)
		{
			Table t;
			t.pad.lenient = which >= 2; // 0, 1: the GamePad notices; 2, 3: we do
			t.pad.pin = which % 2 ? "01305679" : "01315678";
			CHECK(!t.PairUp() && t.link->Now() == Link::State::Failed, "wrong symbols %d: %s", which, t.owner.log.c_str());
			CHECK(!t.pad.paired, "it got the key");
			CHECK(which < 2 ? t.pad.nacked == 1 : t.pad.refused.load(), "who refused");
			CHECK(t.owner.Last().find("symbols") != std::string::npos, "what the person reads: %s", t.owner.Last().c_str());
			t.pad.pin = kPin;
			t.pad.lenient = false;
			CHECK(t.PairUp(), "the right ones afterwards: %s", t.owner.log.c_str());
			CHECK(t.radio.starts == 1, "one start");
			if (which == 0)
			{
				CHECK(t.Connect(), "and it connects");
				t.BothWays();
			}
		}
	}

	void TimeOver()
	{
		Table t;
		CHECK(t.link->Pair(kConsole, TestKey(), 1, t.error), "begins");
		CHECK(Until([&] { return t.link->Now() == Link::State::Failed; }, 3000ms), "the time is over");
		CHECK(Until([&] { return t.owner.Saw(Link::State::Failed); }) && t.owner.Last().find("SYNC") != std::string::npos, "what is said: %s", t.owner.Last().c_str());
		CHECK(t.Connect(), "and Run afterwards");
	}

	void LostAndRepeated(unsigned seed)
	{
		std::mt19937 random(seed);
		std::mutex lock;
		Table t;
		const auto dice = [&](const Bytes& f) {
			std::lock_guard g(lock);
			if ((f[0] & 0x0c) == 0 && f[0] >> 4 != 12)
				return 1; // joining is repeated by the GamePad's own program, which this one has not
			const unsigned n = random() % 10;
			return n < 2 ? 0 : n < 4 ? 2 : 1;
		};
		t.radio.toPad = dice;
		t.radio.toLink = dice;
		CHECK(t.link->Pair(kConsole, TestKey(), 60, t.error), "begins");
		t.pad.Post([&] { t.pad.Begin(true); });
		// what a person does when it breaks off
		CHECK(Until([&] {
			if (t.pad.deauths && t.link->Now() == Link::State::Pairing)
			{
				t.pad.deauths = 0;
				t.pad.Post([&] { t.pad.Begin(true); });
			}
			return t.link->Now() == Link::State::Waiting || t.link->Now() == Link::State::Failed;
		}, 40000ms) && t.link->Now() == Link::State::Waiting, "pairing with losses, seed %u: %s", seed, t.owner.log.c_str());
		t.pad.Post([&] { t.pad.Begin(false); });
		auto asked = Clock::now();
		int before = t.pad.deauths;
		CHECK(Until([&] {
			if (t.pad.deauths != before && !t.pad.keyed)
			{
				before = t.pad.deauths;
				t.pad.Post([&] { t.pad.Begin(false); });
			}
			if (t.pad.keyed && !t.pad.addressed && Clock::now() - asked > 100ms)
			{
				asked = Clock::now();
				t.pad.Post([&] { t.pad.Dhcp(1); });
			}
			return t.link->Now() == Link::State::Connected && t.pad.addressed;
		}, 40000ms), "connecting with losses, seed %u: %s", seed, t.owner.log.c_str());
		// Datagrams: each at most once, and most of them
		std::atomic<int> sent{0};
		const size_t start = t.owner.Count();
		for (int i = 0; i < 400; ++i)
			t.pad.Post([&, i] {
				t.pad.Say(50123, 50023, {static_cast<uint8_t>(i >> 8), static_cast<uint8_t>(i)});
				sent++;
			});
		CHECK(Until([&] { return sent == 400; }), "sent");
		std::lock_guard g(t.owner.lock);
		std::vector<int> seen(400);
		for (size_t i = start; i < t.owner.datagrams.size(); ++i)
			seen[static_cast<size_t>(Be(t.owner.datagrams[i].data()))]++;
		CHECK(std::all_of(seen.begin(), seen.end(), [](int n) { return n <= 1; }), "one datagram given twice");
		CHECK(t.owner.datagrams.size() - start > 250, "only %zu of 400 came", t.owner.datagrams.size() - start);
	}

	void Reconnect()
	{
		Table t;
		CHECK(t.Connect(), "connects");
		// it leaves and comes back
		t.pad.Post([&] { t.pad.Management(12, {3, 0}); });
		CHECK(Until([&] { return t.link->Now() == Link::State::Waiting; }), "it left");
		CHECK(!t.link->Send(1, 50120, Bytes{1}, true), "nothing is sent to nobody");
		t.pad.Post([&] { t.pad.Begin(false); });
		CHECK(Until([&] { return t.link->Now() == Link::State::Connected && t.pad.addressed; }), "back again: %s", t.owner.log.c_str());
		t.BothWays();
		// it comes back without a word, as after its battery was out
		t.pad.Do([&] { t.pad.Begin(false); });
		CHECK(Until([&] { return t.pad.handshakes == 3 && t.link->Now() == Link::State::Connected && t.pad.addressed; }), "without a word: %s", t.owner.log.c_str());
		t.BothWays();
		{
			std::lock_guard g(t.owner.lock);
			int waits = 0;
			for (const auto& s : t.owner.states)
				waits += s.first == Link::State::Waiting;
			CHECK(waits == 3, "the owner is told of each end: %d", waits);
		}
		// the console was started again: the GamePad still sends with its old key and is told to join
		t.link->Stop();
		CHECK(Until([&] { return t.pad.deauths == 1; }), "Stop says goodbye");
		t.pad.Do([&] { t.pad.m_tk.assign(16, 5); });
		CHECK(t.link->Run({kConsole, kPad, TestKey()}, t.error), "runs");
		t.pad.Do([&] { t.pad.Say(1, 2, {3}); });
		CHECK(Until([&] { return t.pad.deauths == 2; }), "one that thinks it is connected is told");
		t.pad.Post([&] { t.pad.Begin(false); });
		CHECK(Until([&] { return t.link->Now() == Link::State::Connected; }), "and joins");
		CHECK(t.radio.starts == 1, "one start");
	}

	void WrongKey()
	{
		Table t;
		t.pad.key[5] ^= 1;
		CHECK(t.link->Run({kConsole, kPad, TestKey()}, t.error), "runs");
		t.pad.Post([&] { t.pad.Begin(false); });
		CHECK(Until([&] { return t.pad.deauths == 1; }, 12000ms), "it is let go");
		CHECK(Until([&] { return t.owner.Last().find("Pair it again") != std::string::npos; }), "what is said: %s", t.owner.Last().c_str());
		CHECK(t.link->Now() == Link::State::Waiting && !t.pad.keyed, "still waiting");
	}

	// The GamePad takes message 3 for nothing: after the second time the adapter is to be started anew
	void NeverFinished()
	{
		Table t;
		t.pad.deafToThird = t.pad.comesBack = true;
		CHECK(t.link->Run({kConsole, kPad, TestKey()}, t.error), "runs");
		t.pad.Post([&] { t.pad.Begin(false); });
		CHECK(Until([&] { return t.link->Now() == Link::State::Again; }, 15000ms), "it asks for a new start: %s", t.owner.log.c_str());
		CHECK(t.owner.log.find("came to nothing", t.owner.log.find("came to nothing") + 1) != std::string::npos, "after the second: %s", t.owner.log.c_str());
	}

	// It begins the exchange anew in the middle, with another number: message 3 follows with the new keys
	void Anew()
	{
		Table t;
		t.pad.newNonces = 1;
		CHECK(t.Connect(), "connects");
		CHECK(t.owner.log.find("anew") != std::string::npos, "the log says so: %s", t.owner.log.c_str());
		t.BothWays();
	}

	void Strangers()
	{
		Table t;
		CHECK(t.link->Run({kConsole, kOther, TestKey()}, t.error), "runs");
		t.pad.Do([&] { t.pad.Begin(false); });
		CHECK(Until([&] { return t.pad.refused.load(); }) && t.pad.joins == 0, "a GamePad that is not the paired one is turned away");
		CHECK(t.link->Now() == Link::State::Waiting, "and nothing changes");
	}

	void PowerSaving()
	{
		// without U-APSD: the beacon's map, one frame for each question, all of them when it wakes
		{
			Table t;
			CHECK(t.Connect(), "connects");
			const auto map = [&] {
				size_t tim = 0;
				const Bytes b = t.radio.Beacon(&tim);
				return b[tim + 5];
			};
			const auto got = [&] {
				std::lock_guard g(t.pad.lock);
				return t.pad.got.size();
			};
			t.pad.Do([&] { t.pad.Null(true); });
			CHECK(map() == 0, "nothing waits");
			for (uint8_t i = 0; i < 5; ++i)
				CHECK(t.link->Send(1, 50123, Bytes{i}, false), "sent to a sleeping one");
			std::this_thread::sleep_for(30ms);
			CHECK(got() == 0 && map() == 2, "five wait and the beacon says so: %zu %u", got(), map());
			t.pad.Do([&] { t.pad.Poll(); });
			CHECK(Until([&] { return got() == 1; }) && t.pad.more == 1, "one for a question, and more wait");
			t.pad.Do([&] { t.pad.Poll(); });
			t.pad.Do([&] { t.pad.Null(false); });
			CHECK(Until([&] { return got() == 5; }) && map() == 0, "the rest when it wakes");
			{
				std::lock_guard g(t.pad.lock);
				for (size_t i = 0; i < t.pad.got.size(); ++i)
					CHECK(t.pad.got[i].second == Bytes{static_cast<uint8_t>(i)}, "in order");
			}
			t.pad.Do([&] { t.pad.Null(true); });
			t.pad.Do([&] { t.pad.Poll(); });
			CHECK(Until([&] { return t.pad.nulls == 1; }), "a question when nothing waits");
			for (int i = 0; i < 200; ++i)
				t.link->Send(1, 50120, Bytes(1000), true);
			t.pad.Do([&] { t.pad.Null(false); });
			CHECK(Until([&] { return got() == 5 + 64; }), "no more than 64 are kept: %zu", got());
			t.BothWays();
		}
		// with U-APSD in all classes, two frames at a time
		{
			Table t;
			t.pad.saving = 0x2f;
			CHECK(t.Connect(), "connects");
			const auto got = [&] {
				std::lock_guard g(t.pad.lock);
				return t.pad.got.size();
			};
			t.pad.Do([&] { t.pad.Null(true, 5); });
			for (uint8_t i = 0; i < 3; ++i)
				t.link->Send(1, 50120, Bytes{i}, true);
			std::this_thread::sleep_for(20ms);
			CHECK(got() == 0, "they wait");
			const int ends = t.pad.ends;
			t.pad.Do([&] { t.pad.Null(true, 5); });
			CHECK(Until([&] { return got() == 2 && t.pad.ends == ends + 1; }), "two, and the last says so: %zu", got());
			t.pad.Do([&] { t.pad.Null(true, 5); });
			CHECK(Until([&] { return got() == 3 && t.pad.ends == ends + 2; }), "the third");
			t.pad.Do([&] { t.pad.Null(true, 5); });
			CHECK(Until([&] { return t.pad.nulls == 1 && t.pad.ends == ends + 3; }), "nothing: an empty frame ends it");
		}
	}

	void Untrusted()
	{
		Table t;
		CHECK(t.Connect(), "connects");
		const auto expect = [&](size_t more, const char* what) {
			std::this_thread::sleep_for(5ms);
			const size_t now = t.owner.Count();
			CHECK(now == more, "%s: %zu datagrams, not %zu", what, now, more);
		};
		size_t n = t.owner.Count();
		const Bytes ip = MadeUpGamePad::Udp(50123, 50023, {9, 9, 9});
		const Bytes body = MadeUpGamePad::Llc(0x0800, ip);
		Bytes kept;
		t.pad.Do([&] {
			kept = t.pad.Data(body, {});
			t.pad.Out(kept);
		});
		expect(++n, "a right one");
		t.pad.Do([&] { t.pad.Out(kept); });
		expect(n, "the same one again (a replay)");
		t.pad.Do([&] {
			Bytes other = kept;
			other[22] += 0x10; // as another frame
			t.pad.Out(other);
			other[1] |= 8;
			t.pad.Out(other);
		});
		expect(n, "a replay with another sequence number");
		t.pad.Do([&] {
			Bytes retry = t.pad.Data(body, {});
			t.pad.Out(retry);
			retry[1] |= 8;
			t.pad.Out(retry);
		});
		expect(++n, "a repeat over the air");
		t.pad.Do([&] { t.pad.Out(t.pad.Data(body, {.plain = true})); });
		expect(n, "an unprotected one");
		t.pad.Do([&] {
			Bytes bad = t.pad.Data(body, {});
			bad[40] ^= 1;
			t.pad.Out(bad);
		});
		expect(n, "a changed one");
		t.pad.Do([&] {
			// late by a few: taken once; older than the window: not
			const uint64_t now = t.pad.m_number;
			t.pad.Out(t.pad.Data(body, {.number = now + 10}));
			t.pad.Out(t.pad.Data(body, {.number = now + 7}));
			t.pad.Out(t.pad.Data(body, {.number = now + 7}));
			t.pad.Out(t.pad.Data(body, {.number = now + 100}));
			t.pad.Out(t.pad.Data(body, {.number = now + 11}));
			t.pad.m_number = now + 100;
		});
		expect(n += 3, "out of order");
		// fragments of a frame
		t.pad.Do([&] {
			t.pad.Out(t.pad.Data(Slice(body, 0, 20), {.last = false}));
			t.pad.Out(t.pad.Data(Slice(body, 20, body.size() - 20), {.part = 1}));
		});
		expect(++n, "in two fragments");
		t.pad.Do([&] {
			t.pad.Out(t.pad.Data(Slice(body, 0, 20), {.last = false}));
			t.pad.m_number++; // not the next number: not the same frame's
			t.pad.Out(t.pad.Data(Slice(body, 20, body.size() - 20), {.part = 1}));
			t.pad.Out(t.pad.Data(Slice(body, 0, 20), {.last = false}));
			t.pad.Out(t.pad.Data(Slice(body, 20, body.size() - 20), {.part = 1, .plain = true}));
			t.pad.Out(t.pad.Data(Slice(body, 20, body.size() - 20), {.part = 2}));
			for (int i = 0; i < 30; ++i)
				t.pad.Out(t.pad.Data(Bytes(1500, 1), {.last = false, .part = static_cast<uint8_t>(i % 16)}));
		});
		expect(n, "fragments that do not belong together");
		// several frames in one
		t.pad.Do([&] {
			Bytes many;
			for (int i = 0; i < 2; ++i)
			{
				many = many + Bytes(kConsole.begin(), kConsole.end()) + Bytes(kPad.begin(), kPad.end()) + Bytes{static_cast<uint8_t>(body.size() >> 8), static_cast<uint8_t>(body.size())} + body;
				if (!i)
					many.resize((many.size() + 3) / 4 * 4, 0);
			}
			t.pad.Out(t.pad.Data(many, {.together = true}));
		});
		expect(n += 2, "two in one");
		t.pad.Do([&] {
			t.pad.Out(t.pad.Data(body, {.together = true}));
			Bytes one = Bytes(12, 1) + Bytes{0xff, 0xff} + body;
			t.pad.Out(t.pad.Data(one, {.together = true}));
		});
		expect(n, "one that is not several");
		// IP in pieces
		uint8_t which = 0;
		const auto pieces = [&](size_t size, std::vector<int> order) {
			++which;
			const Bytes whole = MadeUpGamePad::Udp(50123, 50023, Bytes(size, 0x42));
			std::vector<Bytes> parts;
			for (size_t at = 20; at < whole.size(); at += 1400)
			{
				const size_t k = std::min<size_t>(1400, whole.size() - at);
				Bytes p = Slice(whole, 0, 20) + Slice(whole, at, k);
				p[2] = static_cast<uint8_t>(p.size() >> 8);
				p[3] = static_cast<uint8_t>(p.size());
				p[4] = which;
				const size_t offset = (at - 20) / 8;
				p[6] = static_cast<uint8_t>((at + k < whole.size() ? 0x20 : 0) | offset >> 8);
				p[7] = static_cast<uint8_t>(offset);
				MadeUpGamePad::FixIp(p);
				parts.push_back(p);
			}
			t.pad.Do([&] {
				for (const int i : order)
					t.pad.Out(t.pad.Data(MadeUpGamePad::Llc(0x0800, parts[static_cast<size_t>(i)]), {}));
			});
		};
		pieces(4000, {0, 1, 2});
		expect(++n, "a datagram in three pieces");
		CHECK(t.owner.datagrams.back() == Bytes(4000, 0x42), "whole");
		pieces(4000, {2, 0, 0, 1});
		expect(++n, "in another order");
		pieces(4000, {0, 2});
		expect(n, "one missing");
		pieces(9000, {0, 1, 2, 3, 4, 5, 6});
		expect(n, "one too large");
		// wrong addresses and sums
		t.pad.Do([&] {
			t.pad.Out(t.pad.Data(MadeUpGamePad::Llc(0x0800, MadeUpGamePad::Udp(1, 50023, {1}, 0xC0A80163)), {}));
			t.pad.Out(t.pad.Data(MadeUpGamePad::Llc(0x0800, MadeUpGamePad::Udp(1, 50023, {1}, kGamePadIp, 0xC0A80163)), {}));
			Bytes bad = ip;
			bad.back() ^= 1;
			t.pad.Out(t.pad.Data(MadeUpGamePad::Llc(0x0800, bad), {}));
			bad = ip;
			bad[8] ^= 1;
			t.pad.Out(t.pad.Data(MadeUpGamePad::Llc(0x0800, bad), {}));
			Bytes none = ip;
			none[26] = none[27] = 0; // no sum at all is allowed
			t.pad.Out(t.pad.Data(MadeUpGamePad::Llc(0x0800, none), {}));
		});
		expect(++n, "wrong addresses and sums");
		// blocks of frames, a ping, ARP
		t.pad.Do([&] {
			t.pad.Management(13, {3, 0, 77, 0x02, 0x10, 0, 0, 0, 0});
			Bytes ping = MadeUpGamePad::Udp(0, 0, {5, 5, 5, 5});
			ping[9] = 1;
			MadeUpGamePad::FixIp(ping);
			const Bytes echo = {8, 0, 0, 0, 0, 1, 0, 1, 5, 5, 5, 5};
			std::copy(echo.begin(), echo.end(), ping.begin() + 20);
			const uint16_t sum = MadeUpGamePad::Sum(echo);
			ping[22] = static_cast<uint8_t>(sum >> 8);
			ping[23] = static_cast<uint8_t>(sum);
			t.pad.Out(t.pad.Data(MadeUpGamePad::Llc(0x0800, ping), {}));
			t.pad.Out(t.pad.Data(MadeUpGamePad::Llc(0x0806, FromHex("000108000604000140d28aab9000c0a8010b000000000000c0a8010a")), {}));
			t.pad.Dhcp(3, 0xC0A80132);
		});
		CHECK(Until([&] { return t.pad.declined == 1 && t.pad.repliesToPing == 1 && t.pad.arps == 1 && t.pad.refused; }), "blocks %d, ping %d, ARP %d, another address %d", t.pad.declined.load(), t.pad.repliesToPing.load(), t.pad.arps.load(), t.pad.refused.load());
		CHECK(t.link->Now() == Link::State::Connected, "still connected");
		t.pad.refused = false;
		t.BothWays();
		CHECK(t.owner.log.find("replays") == std::string::npos, "(the counts come at the end)");
	}

	// Anything at all, in every state: the sanitizers look on
	void Noise(unsigned seed)
	{
		std::mt19937 random(seed);
		const auto shake = [&](Table& t, const std::vector<Bytes>& seeds, int times) {
			for (int i = 0; i < times; ++i)
			{
				Bytes f = seeds[random() % seeds.size()];
				if (random() % 3 == 0)
					f.resize(random() % (f.size() + 1));
				else if (random() % 8 == 0)
					f = f + Bytes(random() % 60, static_cast<uint8_t>(random()));
				for (unsigned k = random() % 6; k && !f.empty(); --k)
				{
					const size_t at = random() % 3 ? random() % f.size() : 24 + random() % 20;
					if (at < f.size())
						f[at] = static_cast<uint8_t>(random());
				}
				t.radio.Deliver(f);
			}
		};
		std::vector<Bytes> seeds;
		std::mutex lock;
		Table t;
		t.radio.toLink = [&](const Bytes& f) {
			std::lock_guard g(lock);
			if (seeds.size() < 60)
				seeds.push_back(f);
			return 1;
		};
		CHECK(t.PairUp(), "pairs");
		t.pad.Post([&] { t.pad.Begin(false); });
		CHECK(Until([&] { return t.link->Now() == Link::State::Connected; }), "connects");
		std::vector<Bytes> all;
		{
			std::lock_guard g(lock);
			all = seeds;
		}
		t.pad.Do([&] {
			t.radio.toLink = [](const Bytes&) { return 1; };
			for (int i = 0; i < 10; ++i)
				t.pad.m_number++, all.push_back(t.pad.Data(MadeUpGamePad::Llc(0x0800, MadeUpGamePad::Udp(68, 67, Bytes(static_cast<size_t>(i * 30), 1))), {}));
		});
		std::string ignored;
		t.pad.answerKeys = false;
		for (int round = 0; round < 6; ++round)
		{
			if (round % 2)
				t.link->Pair(kConsole, TestKey(), 60, ignored);
			else if (round)
				t.link->Run({kConsole, kPad, TestKey()}, ignored);
			t.pad.Do([&] { shake(t, all, 3000); });
		}
		// The protocols by themselves, with everything the proofs would otherwise keep out
		for (int i = 0; i < 300; ++i)
		{
			Registrar r({kConsole, kPad, kPin, kNetwork, TestKey()}, [](const std::string&) {});
			Bytes ask = r.Begin();
			for (int k = 0; k < 12; ++k)
			{
				Bytes answer = Bytes{2, ask.size() > 1 ? ask[1] : uint8_t{0}, 0, 0};
				const unsigned what = random() % 4;
				if (what == 0)
					answer = answer + Bytes{1} + [] { const std::string s = "WFA-SimpleConfig-Enrollee-1-0"; return Bytes(s.begin(), s.end()); }();
				else
				{
					answer = answer + FromHex("fe00372a00000001") + Bytes{static_cast<uint8_t>(random() % 7), static_cast<uint8_t>(random() % 4)};
					for (unsigned n = random() % 8; n; --n)
					{
						const uint16_t type = static_cast<uint16_t>(0x1000 + random() % 0x60);
						const unsigned size = type == 0x1032 ? 192 : type == 0x101a ? 16 : random() % 40;
						answer = answer + Bytes{static_cast<uint8_t>(type >> 8), static_cast<uint8_t>(type), 0, static_cast<uint8_t>(size)} + Bytes(size, static_cast<uint8_t>(random()));
					}
				}
				const size_t size = random() % 9 ? answer.size() : random() % 600;
				answer[2] = static_cast<uint8_t>(size >> 8);
				answer[3] = static_cast<uint8_t>(size);
				const Bytes next = r.Answer(answer);
				if (!next.empty())
					ask = next;
			}
			CHECK(r.Now() != Registrar::Result::Done, "noise is paired");
		}
		net::Reassembly pieces;
		for (int i = 0; i < 20000; ++i)
		{
			Bytes ip = MadeUpGamePad::Udp(1, 2, Bytes(random() % 200, 3));
			ip[6] = static_cast<uint8_t>(random() % 0x24);
			ip[7] = static_cast<uint8_t>(random() % 30);
			MadeUpGamePad::FixIp(ip);
			net::Packet packet;
			net::Udp udp;
			if (pieces.Take(ip, packet, Clock::now()))
				(void)net::ReadUdp(packet, udp);
			Bytes request(random() % 320, 0);
			if (request.size() > 240)
			{
				request[0] = request[1] = 1;
				request[2] = 6;
				std::copy(kPad.begin(), kPad.end(), request.begin() + 28);
				const Bytes magic = {0x63, 0x82, 0x53, 0x63};
				std::copy(magic.begin(), magic.end(), request.begin() + 236);
				for (size_t k = 240; k < request.size(); ++k)
					request[k] = static_cast<uint8_t>(random() % 3 ? random() % 60 : random());
			}
			net::Lease lease;
			(void)net::AnswerDhcp(request, kPad, lease, 1);
		}
	}

	void EndsAndLosses()
	{
		// a radio that does not start
		{
			MadeUpRadio radio;
			radio.startFails = true;
			Owner owner;
			const auto link = MakeLink(radio, owner.Events());
			std::string error;
			CHECK(!link->Pair(kConsole, TestKey(), 5, error) && error == "made to fail", "the reason: %s", error.c_str());
			radio.startFails = false;
			CHECK(link->Pair(kConsole, TestKey(), 5, error), "and once more");
		}
		// the adapter pulled out, while pairing and while connected
		for (int which = 0; which < 2; ++which)
		{
			Table t;
			if (which)
				CHECK(t.Connect(), "connects");
			else
				CHECK(t.link->Pair(kConsole, TestKey(), 60, t.error), "pairs");
			t.radio.Post([&] { t.radio.Lose("it was unplugged"); });
			CHECK(Until([&] { return t.owner.Saw(Link::State::Failed); }), "a lost adapter is told");
			CHECK(t.owner.Last().find("unplugged") != std::string::npos && t.link->Now() == Link::State::Failed, "with the reason: %s", t.owner.Last().c_str());
			CHECK(!t.link->Run({kConsole, kPad, TestKey()}, t.error) && !t.error.empty(), "nothing goes on with it");
			CHECK(!t.link->Send(1, 2, Bytes{3}, true), "nor is anything sent");
		}
		// silence
		{
			Table t;
			CHECK(t.Connect(), "connects");
			t.pad.answerKeys = false; // it answers no question any more
			CHECK(Until([&] { return t.link->Now() == Link::State::Waiting; }, 15000ms), "silence is taken for its absence");
			CHECK(t.owner.Last().find("out of reach") != std::string::npos, "%s", t.owner.Last().c_str());
		}
		// silence, but it answers when asked
		{
			Table t;
			CHECK(t.Connect(), "connects");
			std::this_thread::sleep_for(12s);
			CHECK(t.link->Now() == Link::State::Connected, "a quiet one that answers stays");
			t.BothWays();
		}
		// after Stop no event runs, whatever still comes in; and the link may go before the radio
		{
			MadeUpRadio radio;
			MadeUpGamePad pad(radio);
			Prepare(pad);
			std::atomic<bool> stop{false};
			std::thread chatter;
			{
				Owner owner;
				auto link = MakeLink(radio, owner.Events());
				owner.link = link.get();
				std::string error;
				CHECK(link->Run({kConsole, kPad, TestKey()}, error), "runs");
				pad.Post([&] { pad.Begin(false); });
				CHECK(Until([&] { return link->Now() == Link::State::Connected; }), "connected");
				chatter = std::thread([&] {
					while (!stop)
					{
						pad.Do([&] { pad.Say(50122, 50022, {1}); });
					}
				});
				std::thread sender([&] {
					for (int i = 0; i < 3000; ++i)
						link->Send(1, 50120, Bytes(300), true);
				});
				CHECK(Until([&] { return owner.Count() > 100; }), "datagrams");
				link->Stop();
				const int after = owner.events;
				std::this_thread::sleep_for(100ms);
				CHECK(owner.events == after, "events after Stop: %d", owner.events - after);
				CHECK(link->Now() == Link::State::Off, "off");
				sender.join();
				link->Stop(); // twice does no harm
				owner.link = nullptr;
				link.reset();
			}
			std::this_thread::sleep_for(50ms); // frames for a link that is gone
			radio.Lose("late");
			stop = true;
			chatter.join();
		}
		// a full queue is said to be full, and the key exchange gets over it
		{
			Table t;
			CHECK(t.Connect(), "connects");
			t.radio.full = true;
			CHECK(!t.link->Send(1, 50120, Bytes{1}, true), "a full queue");
			t.radio.full = false;
			CHECK(t.link->Send(1, 50120, Bytes{1}, true), "and then not");
			t.BothWays();
		}
	}
}

int main(int count, char** arguments)
{
	const std::string only = count > 1 ? arguments[1] : "";
	std::vector<std::pair<const char*, std::function<void()>>> tests = {
		{"vectors", Vectors},
		{"beacons", Beacons},
		{"pair", [] { PairAndPlay(0); }},
		{"pair-pieces", [] { PairAndPlay(100); }},
		{"wrong", WrongSymbols},
		{"time", TimeOver},
		{"losses", [] { LostAndRepeated(1); }},
		{"losses-2", [] { LostAndRepeated(2); }},
		{"reconnect", Reconnect},
		{"wrong-key", WrongKey},
		{"strangers", Strangers},
		{"never-finished", NeverFinished},
		{"anew", Anew},
		{"power", PowerSaving},
		{"untrusted", Untrusted},
		{"noise", [] { Noise(7); }},
		{"ends", EndsAndLosses},
	};
	// Mostly waiting: side by side, each with its own radio
	std::vector<std::thread> threads;
	for (const auto& entry : tests)
	{
		if (only.empty() || only == entry.first)
			threads.emplace_back([&entry] {
				const auto start = Clock::now();
				entry.second();
				std::lock_guard checking(g_checkLock);
				std::printf("  %-12s done (%lld ms)\n", entry.first, static_cast<long long>(std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count()));
			});
	}
	for (std::thread& thread : threads)
		thread.join();
	std::printf("gamepad link: %u checks, %u failed\n", g_checks, g_failed);
	return g_failed != 0;
}
