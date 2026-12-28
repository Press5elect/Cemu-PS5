// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional terms (GPL-3.0 section 7(b)): keep the attributions "OGBox by Press5elect" (the start and the
// requests follow OGBox's ps5/src/platform/ps5_broker.cpp) and "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the title's side of the write helper (WriteHelper.h; the messages: ps5/broker/protocol.hpp).

#include "storage/WriteHelper.h"

#include "diag/bootlog.h"

#include "../../../../ps5/broker/posix.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <mutex>
#include <string>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/time.h>

namespace
{
	constexpr int kHelloMs = 8000;		 // the loader starts the payload: its first answer
	constexpr int kReplyMs = 10000;		 // an answer; 4 MiB take it about 20 ms
	constexpr int kEndMs = 3000;		 // a helper given up on: what it was sent is carried out first
	constexpr double kRetrySeconds = 60; // after a failed start
	constexpr int kMaxStarts = 5;		 // failed ones, then no more in this session

	std::mutex s_mutex;
	std::string s_titleFolder;
	std::string s_root;
	unsigned s_port = 9021;
	int s_socket = -1;
	uint32_t s_sequence = 1;
	double s_nextStart = 0.0;
	int s_failedStarts = 0;
	bool s_unsafe = false; // a helper that did not end: what it still holds could land later
	ps5::writehelper::Totals s_totals{};

	double Seconds()
	{
		timespec ts{};
		clock_gettime(CLOCK_MONOTONIC, &ts);
		return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) / 1e9;
	}

	bool Send(broker::Op op, uint32_t handle, uint64_t offset, uint32_t flags, const void* body, size_t size, uint32_t& sequence)
	{
		broker::Request request;
		request.op = static_cast<uint16_t>(op);
		request.seq = sequence = s_sequence++;
		request.handle = handle;
		request.offset = offset;
		request.length = op == broker::Op::hello ? broker::kVersion : 0;
		request.size = static_cast<uint32_t>(size);
		request.flags = flags;
		return broker::send_all(s_socket, &request, sizeof(request), kReplyMs) &&
			   (size == 0 || broker::send_all(s_socket, body, size, kReplyMs));
	}

	// The answer to one request, its body cut to room (the rest of a longer one would be a protocol error).
	bool Receive(broker::Op op, uint32_t sequence, broker::Reply& reply, void* body, size_t room, int wait)
	{
		return broker::recv_exact(s_socket, &reply, sizeof(reply), wait) && reply.magic == broker::kMagic &&
			   reply.version == broker::kVersion && reply.seq == sequence && reply.op == static_cast<uint16_t>(op) &&
			   reply.size <= room && (reply.size == 0 || broker::recv_exact(s_socket, body, reply.size, kReplyMs));
	}

	bool Call(broker::Op op, uint32_t handle, uint64_t offset, uint32_t flags, const void* data, size_t size, broker::Reply& reply,
			  void* body = nullptr, size_t room = 0, int wait = kReplyMs)
	{
		uint32_t sequence = 0;
		return Send(op, handle, offset, flags, data, size, sequence) && Receive(op, sequence, reply, body, room, wait);
	}

	void Close()
	{
		if (s_socket >= 0)
			close(s_socket);
		s_socket = -1;
	}

	// No more requests: the helper carries out what it got whole, then ends. false: it had not by then.
	bool WaitForItsEnd()
	{
		(void)shutdown(s_socket, SHUT_WR);
		const double until = Seconds() + kEndMs / 1000.0;
		bool ended = false;
		while (!ended && Seconds() < until)
		{
			unsigned char sink[4096];
			pollfd p{s_socket, POLLIN, 0};
			if (poll(&p, 1, 100) <= 0)
				continue;
			const ssize_t got = read(s_socket, sink, sizeof(sink));
			ended = got == 0 || (got < 0 && errno != EINTR && errno != EAGAIN);
		}
		Close();
		return ended;
	}

	// The connection is there and nobody closed it (the helper ends after ten minutes without a request).
	bool Alive()
	{
		if (s_socket < 0)
			return false;
		pollfd p{s_socket, POLLIN, 0};
		if (poll(&p, 1, 0) == 0)
			return true;
		Close();
		return false;
	}

	bool SendPayload(const std::string& elf, std::string& why)
	{
		const int file = open(elf.c_str(), O_RDONLY);
		if (file < 0)
		{
			why = elf + " cannot be opened (" + std::strerror(errno) + ")";
			return false;
		}
		s_socket = socket(AF_INET, SOCK_STREAM, 0);
		const timeval timeout = {5, 0};
		sockaddr_in address{};
		address.sin_family = AF_INET;
		address.sin_port = htons(static_cast<uint16_t>(s_port));
		address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
		if (s_socket >= 0)
		{
			(void)setsockopt(s_socket, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
			(void)setsockopt(s_socket, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout));
		}
		if (s_socket < 0 || connect(s_socket, reinterpret_cast<const sockaddr*>(&address), sizeof(address)) != 0)
		{
			why = std::string("no payload loader at 127.0.0.1:9021 (") + std::strerror(errno) + ")";
			close(file);
			return false;
		}
		const int one = 1, buffer = 4 << 20;
		(void)setsockopt(s_socket, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
		(void)setsockopt(s_socket, SOL_SOCKET, SO_SNDBUF, &buffer, sizeof(buffer));
		static unsigned char chunk[64 << 10];
		ssize_t got;
		bool sent = true;
		while (sent && (got = read(file, chunk, sizeof(chunk))) > 0)
			sent = broker::send_all(s_socket, chunk, static_cast<size_t>(got), 5000);
		close(file);
		if (!sent)
			why = "the payload loader did not take the helper";
		return sent;
	}

	bool Start()
	{
		if (s_unsafe || s_titleFolder.empty() || s_failedStarts >= kMaxStarts || Seconds() < s_nextStart)
			return false;
		std::string why;
		char text[128] = "";
		broker::Reply reply;
		ps5::bootlog::Line("write helper: being started");
		(void)ps5::bootlog::Flush(1.0); // on the disk first: a console that goes down here leaves the line
		const double began = Seconds();
		bool started = SendPayload(s_titleFolder + "/write-helper.elf", why);
		if (started && !(Call(broker::Op::hello, 0, 0, 0, nullptr, 0, reply, text, sizeof(text) - 1, kHelloMs) && reply.error == 0 &&
						 reply.value == broker::kVersion))
		{
			started = false;
			why = "the helper did not answer (it knows firmware 1.00 to 14.42)";
		}
		if (started)
		{
			s_failedStarts = 0;
			ps5::bootlog::Line("write helper: started in %.0f ms (%s): it writes the shader caches", (Seconds() - began) * 1000.0, text);
			return true;
		}
		Close();
		++s_failedStarts;
		s_nextStart = Seconds() + kRetrySeconds;
		ps5::bootlog::Line("write helper: not started: %s; the title writes the shader caches itself", why.c_str());
		return false;
	}

	enum class Result
	{
		Written,
		NotSent, // the title may write: the helper has not touched the file, or has ended
		Unsafe,
	};

	Result ThroughHelper(const char* path, int fd, uint64_t offset, const void* data, size_t size)
	{
		const char* seen = path;
		if (!s_root.empty() && std::strncmp(path, s_root.c_str(), s_root.size()) == 0)
			seen += s_root.size();
		struct stat st{};
		if (std::strncmp(seen, "/data/", 6) != 0 || !broker::path_allowed(seen, std::strlen(seen)) || fstat(fd, &st) != 0)
			return Result::NotSent;
		if (!Alive() && !Start())
			return Result::NotSent;

		broker::Reply reply;
		broker::OpenInfo info;
		const char* step = "open";
		bool talking = Call(broker::Op::open, 0, 0, broker::open_write, seen, std::strlen(seen), reply, &info, sizeof(info));
		int error = talking ? reply.error : 0;
		if (talking && error == 0)
		{
			const uint32_t handle = static_cast<uint32_t>(reply.value);
			// The helper is outside the title's sandbox: the same path must be the same file.
			const bool same = reply.size == sizeof(info) && info.ino == static_cast<uint64_t>(st.st_ino);
			const auto* bytes = static_cast<const unsigned char*>(data);
			step = "write";
			for (size_t done = 0; same && talking && error == 0 && done < size;)
			{
				const size_t n = std::min<size_t>(size - done, size_t(4) << 20);
				talking = Call(broker::Op::write, handle, offset + done, 0, bytes + done, n, reply);
				error = talking ? reply.error : 0;
				done += n;
			}
			const int wrote = error;
			if (talking)
				talking = Call(broker::Op::close, handle, 0, 0, nullptr, 0, reply);
			if (talking && same && wrote == 0)
				return Result::Written;
			if (!same)
				step = "another file has this path outside the sandbox: open";
			error = wrote;
		}
		++s_totals.failures;
		if (talking)
		{
			if (s_totals.failures <= 3)
				ps5::bootlog::Line("write helper: %s: %s failed (%s); the title writes it itself", path, step, std::strerror(error));
			return Result::NotSent;
		}
		const bool ended = WaitForItsEnd();
		s_unsafe = !ended;
		s_nextStart = Seconds() + kRetrySeconds;
		ps5::bootlog::Line("write helper: %s: it stopped answering at the %s; %s", path, step,
						   ended ? "the title writes it itself" : "it did not end either, and is not used again");
		return ended ? Result::NotSent : Result::Unsafe;
	}
}

namespace ps5::writehelper
{
	void SetTitleFolder(const char* titleFolder)
	{
		std::lock_guard lock(s_mutex);
		s_titleFolder = titleFolder ? titleFolder : "";
	}

	bool Write(const char* path, int fd, uint64_t offset, const void* data, size_t size)
	{
		{
			std::lock_guard lock(s_mutex);
			switch (ThroughHelper(path, fd, offset, data, size))
			{
			case Result::Written:
				++s_totals.helperWrites;
				s_totals.helperBytes += size;
				return true;
			case Result::Unsafe:
				return false;
			case Result::NotSent:
				++s_totals.ownWrites;
				s_totals.ownBytes += size;
				break;
			}
		}
		return broker::pwrite_all(fd, data, size, offset, 0, nullptr) == 0;
	}

	Totals Counted()
	{
		std::lock_guard lock(s_mutex);
		return s_totals;
	}

	void SetTestLoader(unsigned port, const char* root)
	{
		std::lock_guard lock(s_mutex);
		Close();
		s_port = port;
		s_root = root ? root : "";
		s_failedStarts = 0;
		s_nextStart = 0.0;
		s_unsafe = false;
	}
}
