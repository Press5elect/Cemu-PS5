// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Phone GamePad: the web server and the pictures' JPEG. See PhoneServer.h.

#include "phone/PhoneServer.h"
#include "phone/PhonePage.h"

#include <openssl/evp.h>
#include <openssl/rand.h>
#include <turbojpeg.h>

#include <algorithm>
#include <arpa/inet.h>
#include <cerrno>
#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#if defined(__PROSPERO__)
void CemuPS5_ThreadNamed(const char* name); // cpu/ThreadLayout.cpp: off the game's cores
#endif

namespace ps5::phone
{
	namespace
	{
		constexpr int kConnections = 8;
		constexpr size_t kHeadMost = 8192;	 // a request's lines
		constexpr size_t kMessageMost = 125; // the page's messages are a few bytes
		constexpr int kSilentMs = 6000;		 // the page says something once a second

		uint64_t NowUs()
		{
			return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
		}

		void NameThread(const char* name)
		{
#if defined(__PROSPERO__)
			CemuPS5_ThreadNamed(name);
#else
			pthread_setname_np(pthread_self(), name);
#endif
		}

		bool Wait(int fd, short events, int ms)
		{
			pollfd p = {fd, events, 0};
			return poll(&p, 1, ms) > 0 && (p.revents & events) != 0;
		}

		// All of it, or false (gone, or nothing taken for two seconds).
		bool SendAll(int fd, const uint8_t* data, size_t size)
		{
			while (size > 0)
			{
				const ssize_t sent = send(fd, data, size, MSG_NOSIGNAL);
				if (sent > 0)
				{
					data += sent;
					size -= static_cast<size_t>(sent);
				}
				else if (sent < 0 && errno == EINTR)
					continue;
				else if (sent < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
				{
					if (!Wait(fd, POLLOUT, 2000))
						return false;
				}
				else
					return false;
			}
			return true;
		}

		void Answer(int fd, const char* status, const char* type, const char* body, size_t size)
		{
			char head[512];
			const int n = std::snprintf(head, sizeof(head),
										"HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\nCache-Control: no-store\r\n"
										"X-Content-Type-Options: nosniff\r\nX-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\nConnection: close\r\n\r\n",
										status, type, size);
			if (SendAll(fd, reinterpret_cast<const uint8_t*>(head), static_cast<size_t>(n)))
				SendAll(fd, reinterpret_cast<const uint8_t*>(body), size);
		}

		void Refuse(int fd, const char* status)
		{
			Answer(fd, status, "text/plain; charset=utf-8", status, std::strlen(status));
		}

		// A header's value, its name in any case; "" when it is not there.
		std::string Header(const std::string& head, const char* name)
		{
			const size_t length = std::strlen(name);
			for (size_t at = head.find("\r\n"); at != std::string::npos; at = head.find("\r\n", at + 2))
			{
				const size_t line = at + 2;
				if (head.size() < line + length + 1 || strncasecmp(head.c_str() + line, name, length) != 0 || head[line + length] != ':')
					continue;
				size_t from = line + length + 1;
				const size_t end = head.find("\r\n", from);
				while (from < end && head[from] == ' ')
					++from;
				return head.substr(from, end == std::string::npos ? std::string::npos : end - from);
			}
			return {};
		}

		// RFC 6455 4.2.2: the answer to the browser's key.
		std::string AcceptValue(const std::string& key)
		{
			const std::string text = key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
			uint8_t digest[EVP_MAX_MD_SIZE];
			unsigned size = 0;
			if (EVP_Digest(text.data(), text.size(), digest, &size, EVP_sha1(), nullptr) != 1)
				return {};
			uint8_t out[64] = {};
			const int n = EVP_EncodeBlock(out, digest, static_cast<int>(size));
			return std::string(reinterpret_cast<char*>(out), static_cast<size_t>(n));
		}

		// The same time whatever differs.
		bool SameKey(const std::string& a, const std::string& b)
		{
			unsigned differ = a.size() != b.size() || b.empty();
			for (size_t i = 0; i < a.size() && i < b.size(); ++i)
				differ |= static_cast<uint8_t>(a[i]) ^ static_cast<uint8_t>(b[i]);
			return differ == 0;
		}

		uint32_t Read32(const uint8_t* p)
		{
			return p[0] | p[1] << 8 | p[2] << 16 | static_cast<uint32_t>(p[3]) << 24;
		}
	}

	struct Server::Connection
	{
		int fd = -1;
		std::mutex sending;
		std::string from;
		std::atomic<bool> closed{false};
		std::atomic<bool> takenOver{false};
		~Connection()
		{
			if (fd >= 0)
				close(fd);
		}
		// Its thread wakes up and ends; the descriptor stays until the last one using it is done.
		void Close()
		{
			if (!closed.exchange(true))
				shutdown(fd, SHUT_RDWR);
		}
	};

	void Server::Say(const char* format, ...)
	{
		char line[400];
		va_list args;
		va_start(args, format);
		std::vsnprintf(line, sizeof(line), format, args);
		va_end(args);
		if (m_log)
			m_log(line);
	}

	bool Server::Listen()
	{
		const int fd = socket(AF_INET, SOCK_STREAM, 0);
		sockaddr_in to{};
		to.sin_family = AF_INET;
		to.sin_port = htons(static_cast<uint16_t>(m_port));
		to.sin_addr.s_addr = htonl(INADDR_ANY);
		const int one = 1;
		if (fd >= 0)
			setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
		if (fd < 0 || bind(fd, reinterpret_cast<const sockaddr*>(&to), sizeof(to)) != 0 || listen(fd, 8) != 0)
		{
			const int error = errno;
			if (fd >= 0)
				close(fd);
			Say("phone: port %d could not be opened (errno %d)", m_port, error);
			return false;
		}
		m_listener.store(fd);
		return true;
	}

	bool Server::Start(int port, const std::string& key)
	{
		Stop();
		m_port = port;
		{
			std::lock_guard lock(m_mutex);
			m_key = key;
		}
		if (!ValidKey(key) || !Listen())
			return false;
		m_quit.store(false);
		{
			std::lock_guard lock(m_statsMutex);
			m_stats = {};
			m_shown = 0;
			m_statsFrom = NowUs();
		}
		m_running.store(true);
		m_accept = std::thread([this] { Accept(); });
		m_encode = std::thread([this] { Encode(); });
		Say("phone: listening on port %d", port);
		return true;
	}

	void Server::Stop()
	{
		if (!m_running.load())
			return;
		m_quit.store(true);
		{
			std::lock_guard lock(m_mutex);
			if (m_phone)
				m_phone->Close();
		}
		{
			std::lock_guard lock(m_pictureMutex);
			m_pictureWait.notify_all();
		}
		m_accept.join();
		m_encode.join();
		if (const int fd = m_listener.exchange(-1); fd >= 0)
			close(fd);
		// every connection's thread looks at m_quit at least every half second
		while (m_handlers.load() > 0)
			usleep(10000);
		Withdraw();
		m_touch.Clear();
		m_running.store(false);
		Say("phone: stopped");
	}

	void Server::SetKey(const std::string& key)
	{
		std::lock_guard lock(m_mutex);
		m_key = key;
		if (m_phone)
			m_phone->Close();
	}

	void Server::SetState(GameState state)
	{
		// the phone's own thread tells it: this one never waits for the network
		std::lock_guard lock(m_mutex);
		if (m_state == state)
			return;
		m_state = state;
		m_fresh = true;
		m_freshSince = NowUs();
		m_seen = state == GameState::Playing;
		if (state != GameState::Playing)
			m_touch.Clear();
	}

	void Server::FirstPicture()
	{
		std::lock_guard lock(m_mutex);
		m_seen = true;
		if (m_state != GameState::NoPicture)
			return;
		m_state = GameState::Playing;
		m_fresh = true;
		m_freshSince = NowUs();
	}

	bool Server::NeedsPicture() const
	{
		return WantPicture() && m_seen.load() && m_fresh.load() && NowUs() - m_freshSince.load() > 200000;
	}

	void Server::Accept()
	{
		NameThread("PhoneServer");
		while (!m_quit.load())
		{
			const int listener = m_listener.load();
			if (listener < 0)
			{
				// The network went away (the console slept) and took the port with it: opened again
				for (int i = 0; i < 10 && !m_quit.load(); ++i)
					usleep(200000);
				if (!m_quit.load())
					Listen();
				continue;
			}
			pollfd wait = {listener, POLLIN, 0};
			const int ready = poll(&wait, 1, 400);
			if (ready == 0 || (ready < 0 && errno == EINTR))
				continue;
			sockaddr_in from{};
			socklen_t size = sizeof(from);
			const int fd = ready > 0 && (wait.revents & POLLIN) ? accept(listener, reinterpret_cast<sockaddr*>(&from), &size) : -1;
			if (fd < 0)
			{
				const int error = errno;
				if (ready > 0 && (wait.revents & POLLIN) && (error == EINTR || error == EAGAIN || error == ECONNABORTED))
					continue;
				Say("phone: the port failed (errno %d); it is opened again", error);
				close(m_listener.exchange(-1));
				continue;
			}
			if (m_handlers.load() >= kConnections)
			{
				close(fd);
				continue;
			}
			auto connection = std::make_shared<Connection>();
			connection->fd = fd;
			char text[INET_ADDRSTRLEN] = "";
			inet_ntop(AF_INET, &from.sin_addr, text, sizeof(text));
			connection->from = text;
			const int one = 1;
			setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
#if defined(SO_NOSIGPIPE)
			setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
			fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
			m_handlers.fetch_add(1);
			std::thread([this, connection]() mutable {
				NameThread("PhonePage");
				Handle(connection);
				connection->Close();
				connection.reset();
				m_handlers.fetch_sub(1);
			}).detach();
		}
	}

	void Server::Handle(const std::shared_ptr<Connection>& connection)
	{
		const int fd = connection->fd;
		std::string head;
		const uint64_t until = NowUs() + 5000000;
		while (head.find("\r\n\r\n") == std::string::npos)
		{
			if (m_quit.load() || NowUs() > until || head.size() > kHeadMost)
				return;
			if (!Wait(fd, POLLIN, 300))
				continue;
			char block[1024];
			const ssize_t got = recv(fd, block, sizeof(block), 0);
			if (got <= 0)
				return;
			head.append(block, static_cast<size_t>(got));
		}
		const size_t end = head.find(' ', 4);
		if (head.compare(0, 4, "GET ") != 0 || end == std::string::npos)
			return Refuse(fd, "405 Method Not Allowed");
		const std::string target = head.substr(4, end - 4);
		if (target == "/")
			return Answer(fd, "200 OK", "text/html; charset=utf-8", kPage, sizeof(kPage) - 1);
		static const std::string kSocket = "/ws?key=";
		if (target.compare(0, kSocket.size(), kSocket) != 0)
			return Refuse(fd, "404 Not Found");
		const std::string answer = AcceptValue(Header(head, "Sec-WebSocket-Key"));
		if (strcasecmp(Header(head, "Upgrade").c_str(), "websocket") != 0 || Header(head, "Sec-WebSocket-Version") != "13" || answer.empty())
			return Refuse(fd, "400 Bad Request");
		const std::string upgrade = "HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: " + answer + "\r\n\r\n";
		if (!SendAll(fd, reinterpret_cast<const uint8_t*>(upgrade.data()), upgrade.size()))
			return;
		bool known;
		{
			std::lock_guard lock(m_mutex);
			known = SameKey(target.substr(kSocket.size()), m_key);
		}
		if (!known)
		{
			// a close the page can tell from a lost connection (4403, its own number)
			const uint8_t code[2] = {4403 >> 8, 4403 & 0xFF};
			Send(*connection, 8, nullptr, 0, code, 2);
			usleep(200000); // a slower answer to someone trying keys
			Say("phone: %s has a wrong or an old key", connection->from.c_str());
			return;
		}
		Phone(connection);
	}

	void Server::Phone(const std::shared_ptr<Connection>& connection)
	{
		std::shared_ptr<Connection> before;
		{
			std::lock_guard lock(m_mutex);
			before = std::move(m_phone);
			m_phone = connection;
			m_fresh = true;
			m_freshSince = NowUs();
			m_onTheWay.store(0);
			{
				std::lock_guard statsLock(m_statsMutex);
				std::fill(std::begin(m_sentAt), std::end(m_sentAt), 0);
			}
			m_touch.Clear();
			m_connected.store(true, std::memory_order_release);
			if (before)
				before->takenOver.store(true);
		}
		Say("phone: %s is the GamePad's screen%s", connection->from.c_str(), before ? " now, in place of another" : "");

		std::vector<uint8_t> in;
		uint64_t heard = NowUs();
		const char* why = "it closed the page";
		int told = -1;
		while (!connection->closed.load())
		{
			if (connection->takenOver.load())
			{
				SendState(*connection, GameState::TakenOver);
				break;
			}
			GameState state;
			{
				std::lock_guard lock(m_mutex);
				state = m_state;
			}
			if (told != static_cast<int>(state))
			{
				told = static_cast<int>(state);
				SendState(*connection, state);
			}
			if (m_quit.load())
			{
				why = "Phone GamePad was turned off";
				break;
			}
			if (NowUs() - heard > kSilentMs * 1000ull)
			{
				why = "nothing was heard of it";
				break;
			}
			if (!Wait(connection->fd, POLLIN | POLLHUP, 100))
				continue;
			uint8_t block[2048];
			const ssize_t got = recv(connection->fd, block, sizeof(block), 0);
			if (got < 0 && (errno == EAGAIN || errno == EINTR))
				continue;
			if (got <= 0)
				break;
			heard = NowUs();
			in.insert(in.end(), block, block + got);
			size_t at = 0;
			bool good = true, closing = false;
			// RFC 6455 5.2: a browser's frames are masked; the page's messages are whole and short
			while (good && !closing && in.size() - at >= 6)
			{
				const uint8_t* f = in.data() + at;
				const int opcode = f[0] & 15;
				const size_t size = f[1] & 127;
				good = (f[0] & 0xF0) == 0x80 && (f[1] & 128) != 0 && size <= kMessageMost;
				if (!good || in.size() - at < 6 + size)
					break;
				uint8_t body[kMessageMost];
				for (size_t i = 0; i < size; ++i)
					body[i] = f[6 + i] ^ f[2 + (i & 3)];
				at += 6 + size;
				if (opcode == 2)
					Message(*connection, body, size);
				else if (opcode == 9)
					Send(*connection, 10, nullptr, 0, body, size);
				else if (opcode == 8)
				{
					Send(*connection, 8, nullptr, 0, body, std::min<size_t>(size, 2));
					closing = true;
				}
			}
			if (!good)
				why = "it sent something this page does not send";
			if (!good || closing)
				break;
			in.erase(in.begin(), in.begin() + static_cast<ptrdiff_t>(at));
		}
		std::lock_guard lock(m_mutex);
		if (m_phone == connection) // else another took over, and has said so
		{
			m_phone.reset();
			m_connected.store(false, std::memory_order_release);
			m_touch.Clear();
			Say("phone: %s is gone (%s)", connection->from.c_str(), why);
		}
	}

	void Server::Message(Connection& connection, const uint8_t* data, size_t size)
	{
		if (size == 1 && data[0] == 4)
		{
			// the page's "still there" is answered, so it knows of a console that is gone
			const uint8_t alive = 4;
			Send(connection, 2, &alive, 1, nullptr, 0);
			return;
		}
		std::lock_guard lock(m_mutex); // a phone just replaced leaves no touch and no count behind
		if (m_phone.get() != &connection)
			return;
		std::lock_guard statsLock(m_statsMutex);
		if (size == 5 && data[0] == 1)
		{
			if (m_state == GameState::Playing)
				m_touch.Down((data[1] | data[2] << 8) / 65535.f, (data[3] | data[4] << 8) / 65535.f);
			++m_stats.touches;
		}
		else if (size == 1 && data[0] == 2)
		{
			m_touch.Up();
			++m_stats.touches;
		}
		else if (size == 5 && data[0] == 3)
		{
			const uint32_t number = Read32(data + 1);
			if (m_number - number >= 16 || m_sentAt[number % 16] == 0)
				return;
			const double ms = (NowUs() - m_sentAt[number % 16]) / 1000.0;
			m_sentAt[number % 16] = 0;
			m_onTheWay.fetch_sub(1, std::memory_order_acq_rel);
			++m_shown;
			m_stats.shownMs += ms;
			m_stats.shownWorstMs = std::max(m_stats.shownWorstMs, ms);
		}
	}

	bool Server::Send(Connection& connection, int opcode, const uint8_t* head, size_t headSize, const uint8_t* body, size_t bodySize)
	{
		uint8_t start[16 + 16];
		const size_t size = headSize + bodySize;
		size_t n = 0;
		start[n++] = static_cast<uint8_t>(0x80 | opcode);
		if (size < 126)
			start[n++] = static_cast<uint8_t>(size);
		else if (size < 65536)
		{
			start[n++] = 126;
			start[n++] = static_cast<uint8_t>(size >> 8);
			start[n++] = static_cast<uint8_t>(size);
		}
		else
		{
			start[n++] = 127;
			for (int shift = 56; shift >= 0; shift -= 8)
				start[n++] = static_cast<uint8_t>(static_cast<uint64_t>(size) >> shift);
		}
		if (headSize)
			std::memcpy(start + n, head, headSize);
		std::lock_guard lock(connection.sending);
		if (connection.closed.load() || !SendAll(connection.fd, start, n + headSize) || (bodySize && !SendAll(connection.fd, body, bodySize)))
		{
			connection.Close(); // half a message cannot be followed by another
			return false;
		}
		return true;
	}

	void Server::SendState(Connection& connection, GameState state)
	{
		const uint8_t message[2] = {2, static_cast<uint8_t>(state)};
		Send(connection, 2, message, sizeof(message), nullptr, 0);
	}

	void Server::Give(const uint8_t* rgba, int width, int height, std::atomic<bool>* inUse)
	{
		std::lock_guard lock(m_pictureMutex);
		if (m_next.inUse) // one the encoder had no time for: this one is newer
			m_next.inUse->store(false, std::memory_order_release);
		inUse->store(true, std::memory_order_release);
		m_next = {rgba, width, height, inUse, NowUs()};
		m_pictureWait.notify_one();
	}

	void Server::Withdraw()
	{
		std::unique_lock lock(m_pictureMutex);
		if (m_next.inUse)
			m_next.inUse->store(false, std::memory_order_release);
		m_next = {};
		m_pictureWait.wait(lock, [this] { return !m_encoding; });
	}

	void Server::Encode()
	{
		NameThread("PhonePicture");
		tjhandle jpeg = tj3Init(TJINIT_COMPRESS);
		if (!jpeg || tj3Set(jpeg, TJPARAM_QUALITY, kQuality) != 0 || tj3Set(jpeg, TJPARAM_SUBSAMP, TJSAMP_420) != 0 || tj3Set(jpeg, TJPARAM_NOREALLOC, 1) != 0)
			Say("phone: the JPEG encoder could not be made: %s", tj3GetErrorStr(jpeg));
		std::vector<uint8_t> now, last;
		size_t lastSize = 0;
		while (true)
		{
			Picture picture;
			{
				std::unique_lock lock(m_pictureMutex);
				m_pictureWait.wait(lock, [this] { return m_quit.load() || m_next.rgba; });
				if (m_quit.load())
					break;
				picture = m_next;
				m_next = {};
				m_encoding = true;
			}
			const uint64_t from = NowUs();
			now.resize(tj3JPEGBufSize(picture.width, picture.height, TJSAMP_420));
			uint8_t* out = now.data();
			size_t size = now.size();
			const bool made = jpeg && tj3Compress8(jpeg, picture.rgba, picture.width, 0, picture.height, TJPF_RGBX, &out, &size) == 0;
			const double ms = (NowUs() - from) / 1000.0;
			{
				std::lock_guard lock(m_pictureMutex);
				picture.inUse->store(false, std::memory_order_release);
				m_encoding = false;
				m_pictureWait.notify_all();
			}
			std::shared_ptr<Connection> phone;
			uint8_t head[5] = {1};
			{
				std::lock_guard lock(m_mutex);
				if (!made || !m_phone || m_state != GameState::Playing)
					continue;
				const bool same = !m_fresh && size == lastSize && std::memcmp(now.data(), last.data(), size) == 0;
				std::lock_guard statsLock(m_statsMutex);
				m_stats.encodeMs += ms;
				if (same)
				{
					++m_stats.same;
					continue;
				}
				phone = m_phone;
				m_fresh = false;
				const uint32_t number = ++m_number;
				m_sentAt[number % 16] = picture.givenUs;
				m_onTheWay.fetch_add(1, std::memory_order_acq_rel);
				++m_stats.sent;
				m_stats.bytes += size;
				for (int i = 0; i < 4; ++i)
					head[1 + i] = static_cast<uint8_t>(number >> (8 * i));
			}
			Send(*phone, 2, head, sizeof(head), now.data(), size);
			now.swap(last);
			lastSize = size;
		}
		tj3Destroy(jpeg);
	}

	Stats Server::TakeStats()
	{
		std::lock_guard lock(m_statsMutex);
		Stats s = m_stats;
		const uint64_t now = NowUs();
		s.seconds = (now - m_statsFrom) / 1e6;
		if (s.sent + s.same)
			s.encodeMs /= static_cast<double>(s.sent + s.same);
		if (m_shown)
			s.shownMs /= static_cast<double>(m_shown);
		m_stats = {};
		m_shown = 0;
		m_statsFrom = now;
		return s;
	}

	std::string NewKey()
	{
		static const char kLetters[] = "abcdefghjkmnpqrstuvwxyz23456789-"; // 32: every letter as likely as another
		static_assert(sizeof(kLetters) == 33);
		uint8_t random[16];
		if (RAND_bytes(random, sizeof(random)) != 1)
			return {};
		std::string key;
		for (const uint8_t r : random)
			key += kLetters[r & 31];
		return key;
	}

	bool ValidKey(const std::string& key)
	{
		return key.size() == 16 && key.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789-") == std::string::npos;
	}

	std::string LocalAddress()
	{
		// The address the system would send from (after PSSwanStation's netplay.cpp, Press5elect): a UDP socket
		// "connected" to an address beyond the local network sends nothing and has that address. The others
		// are for a network with no way out, where only a local one routes.
		for (const char* far : {"8.8.8.8", "192.168.1.1", "192.168.0.1", "10.0.0.1", "172.16.0.1"})
		{
			sockaddr_in to{};
			to.sin_family = AF_INET;
			to.sin_port = htons(53);
			inet_pton(AF_INET, far, &to.sin_addr);
			const int fd = socket(AF_INET, SOCK_DGRAM, 0);
			if (fd < 0)
				return {};
			sockaddr_in own{};
			socklen_t size = sizeof(own);
			const bool found = connect(fd, reinterpret_cast<const sockaddr*>(&to), sizeof(to)) == 0 && getsockname(fd, reinterpret_cast<sockaddr*>(&own), &size) == 0;
			close(fd);
			const uint32_t number = ntohl(own.sin_addr.s_addr);
			char text[INET_ADDRSTRLEN];
			if (found && number != 0 && number >> 24 != 127 && inet_ntop(AF_INET, &own.sin_addr, text, sizeof(text)))
				return text;
		}
		return {};
	}

	std::string Address(const std::string& ip, int port, const std::string& key)
	{
		return "http://" + ip + ":" + std::to_string(port) + "/#" + key;
	}
}
