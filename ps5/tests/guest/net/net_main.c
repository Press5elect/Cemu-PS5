// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the Wii U's sockets as a game uses them (nsysnet), against themselves on 127.0.0.1: what a call gives back, in the
// Wii U's own error numbers, and that a call that waits lets the other threads of its core run (run-net-test.py). With "online
// PORT": what a game does to play online, against run-online-test.py's server on that port.
#include "../src/report.h"

#include <coreinit/core.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <netdb.h>
#include <nn/ac.h>
#include <nsysnet/_netdb.h>
#include <nsysnet/_socket.h>

#include <malloc.h>
#include <stdlib.h>
#include <string.h>

#define W(name) RPLWRAP(name)
enum { kTimedOut = 2, kWouldBlock = 6, kRefused = 7, kInvalid = 11, kShutdown = 15, kFamily = 21, kInProgress = 22, kNotSocket = 24, kTooMany = 51 };

int W(sendto_multi)(int socket, const void* data, int size, unsigned flags, const struct sockaddr_in* to, unsigned count);
int W(socketclose_all)(void);

static OSThread s_threads[2];
static uint8_t s_stacks[2][0x8000] __attribute__((aligned(16)));

static void start(int i, int (*call)(int, const char**), int argument) // on this thread's core, less urgent than it
{
	OSCreateThread(&s_threads[i], (OSThreadEntryPointFn)call, argument, NULL, s_stacks[i] + sizeof(s_stacks[i]), sizeof(s_stacks[i]), 17, 1 << OSGetCoreId());
	OSResumeThread(&s_threads[i]);
}
static int end(int i)
{
	int result = -99;
	OSJoinThread(&s_threads[i], &result);
	return result;
}
static void pause_ms(int ms) { OSSleepTicks(OSMillisecondsToTicks(ms)); }
static int ms_since(OSTime from) { return (int)OSTicksToMilliseconds(OSGetTime() - from); }

static struct sockaddr_in at(int port)
{
	struct sockaddr_in address;
	memset(&address, 0, sizeof(address));
	address.sin_family = AF_INET;
	address.sin_port = port;
	address.sin_addr.s_addr = 0x7F000001;
	return address;
}
static int port_of(int s)
{
	struct sockaddr_in address;
	socklen_t size = sizeof(address);
	return W(getsockname)(s, (struct sockaddr*)&address, &size) == 0 && size == 16 ? address.sin_port : 0;
}
static int bound(int type)
{
	const int s = W(socket)(AF_INET, type, 0);
	struct sockaddr_in any = at(0);
	return W(bind)(s, (struct sockaddr*)&any, sizeof(any)) == 0 ? s : -1;
}
static int non_blocking(int s)
{
	int one = 1;
	return W(setsockopt)(s, SOL_SOCKET, SO_NONBLOCK, &one, sizeof(one));
}
static void expect(const char* name, int result, int wanted)
{
	char detail[96];
	__builtin_snprintf(detail, sizeof(detail), "%d, wanted %d; last error %d", result, wanted, W(socketlasterr)());
	gt_check(name, result == wanted, detail);
}
static void fails(const char* name, int result, int error)
{
	const int last = W(socketlasterr)();
	char detail[96];
	__builtin_snprintf(detail, sizeof(detail), "%d with error %d, wanted -1 with %d", result, last, error);
	gt_check(name, result == -1 && last == error, detail);
}
static int select_one(int s, int write, int ms)
{
	nsysnet_fd_set set;
	NSYSNET_FD_ZERO(&set);
	NSYSNET_FD_SET(s, &set);
	struct nsysnet_timeval time = {ms / 1000, (ms % 1000) * 1000};
	const int r = W(select)(s + 1, write ? NULL : &set, write ? &set : NULL, NULL, &time);
	return r == 1 && !NSYSNET_FD_ISSET(s, &set) ? -5 : r;
}
static int option(int s, int name)
{
	int value = -7;
	socklen_t size = sizeof(value);
	return W(getsockopt)(s, SOL_SOCKET, name, &value, &size) == 0 ? value : -8;
}

static volatile int s_turns;
static int count_turns(int argc, const char** argv)
{
	for (s_turns = 0; s_turns >= 0;)
	{
		s_turns = s_turns + 1;
		pause_ms(1);
	}
	return 0;
}
static int send_later(int s, const char** argv) // a packet to the socket itself after 150 ms
{
	pause_ms(150);
	struct sockaddr_in to = at(port_of(s));
	return W(sendto)(s, "late", 4, 0, (struct sockaddr*)&to, sizeof(to));
}
static int close_later(int s, const char** argv)
{
	pause_ms(100);
	return W(socketclose)(s);
}
#define kBig (700 * 1024)
static int serve(int listener, const char** argv) // one connection: takes kBig bytes, answers with their sum, closes
{
	struct sockaddr_in from;
	socklen_t size = sizeof(from);
	const int s = W(accept)(listener, (struct sockaddr*)&from, &size);
	if (s < 0 || from.sin_addr.s_addr != 0x7F000001)
		return -1;
	static uint8_t part[8000];
	int got = 0;
	unsigned sum = 0;
	while (got < kBig)
	{
		const int r = W(recv)(s, part, sizeof(part), 0);
		if (r <= 0)
			return -2;
		for (int i = 0; i < r; ++i)
			sum = sum * 31 + part[i];
		got += r;
	}
	W(send)(s, &sum, sizeof(sum), 0);
	W(socketclose)(s);
	return got;
}

static void udp(void)
{
	const int a = bound(SOCK_DGRAM), b = bound(SOCK_DGRAM);
	char text[32] = {0};
	struct sockaddr_in to = at(port_of(b)), from;
	socklen_t size = sizeof(from);
	gt_check("udp ports", port_of(a) != 0 && port_of(b) != 0 && port_of(a) != port_of(b), "");
	fails("udp nothing there, do not wait", W(recvfrom)(b, text, sizeof(text), MSG_DONTWAIT, NULL, NULL), kWouldBlock);
	expect("udp send", W(sendto)(a, "hello", 5, 0, (struct sockaddr*)&to, sizeof(to)), 5);
	expect("udp readable", select_one(b, 0, 1000), 1);
	expect("udp bytes waiting", option(b, SO_RXDATA) >= 5, 1);
	expect("udp peek", W(recvfrom)(b, text, sizeof(text), MSG_PEEK, NULL, NULL), 5);
	expect("udp receive", W(recvfrom)(b, text, sizeof(text), 0, (struct sockaddr*)&from, &size), 5);
	gt_check("udp sender", !memcmp(text, "hello", 5) && from.sin_family == AF_INET && from.sin_port == port_of(a) && from.sin_addr.s_addr == 0x7F000001, text);

	// a call that waits: the thread of the same core goes on meanwhile
	start(0, count_turns, 0);
	start(1, send_later, b);
	OSTime began = OSGetTime();
	expect("udp wait", W(recvfrom)(b, text, sizeof(text), 0, NULL, NULL), 4);
	const int waited = ms_since(began), turns = s_turns;
	s_turns = -1000000;
	end(0);
	end(1);
	gt_check("udp wait lets others run", waited >= 100 && turns > 20, "");

	struct sockaddr_in both[2] = {at(port_of(a)), at(port_of(b))};
	expect("udp to several", W(sendto_multi)(a, "xyz", 3, 0, both, 2), 3);
	expect("udp to several, the first", W(recvfrom)(a, text, sizeof(text), 0, NULL, NULL), 3);
	expect("udp to several, the second", W(recvfrom)(b, text, sizeof(text), 0, NULL, NULL), 3);

	began = OSGetTime();
	expect("select without an answer", select_one(b, 0, 120), 0);
	gt_check("select's time", ms_since(began) >= 115 && ms_since(began) < 400, "");

	expect("non-blocking is off", option(b, SO_NONBLOCK), 0);
	expect("non-blocking", non_blocking(b), 0);
	expect("non-blocking is on", option(b, SO_NONBLOCK), 1);
	fails("udp nothing there, non-blocking", W(recvfrom)(b, text, sizeof(text), 0, NULL, NULL), kWouldBlock);
	W(shutdown)(b, SHUT_RDWR);
	fails("udp after shutdown", W(recvfrom)(b, text, sizeof(text), 0, NULL, NULL), kShutdown);

	start(0, close_later, a); // closed by another thread in the middle of a wait
	fails("udp closed meanwhile", W(recvfrom)(a, text, sizeof(text), 0, NULL, NULL), kNotSocket);
	end(0);
	W(socketclose)(b);
	fails("udp closed", W(sendto)(b, "x", 1, 0, (struct sockaddr*)&to, sizeof(to)), kNotSocket);
}

static void tcp(void)
{
	const int listener = bound(SOCK_STREAM);
	expect("tcp listen", W(listen)(listener, 4), 0);
	const int port = port_of(listener);
	struct sockaddr_in to = at(port);
	uint8_t* data = (uint8_t*)memalign(0x40, kBig);
	unsigned sum = 0, answer = 0;
	for (int i = 0; i < kBig; ++i)
	{
		data[i] = (uint8_t)(i * 7 + i / 999);
		sum = sum * 31 + data[i];
	}
	int big = 4 * 1024 * 1024; // more than a host may allow
	start(0, serve, listener);
	int s = W(socket)(AF_INET, SOCK_STREAM, IPPROTO_TCP);
	expect("tcp large buffer", W(setsockopt)(s, SOL_SOCKET, SO_SNDBUF, &big, sizeof(big)), 0);
	expect("tcp an option that is not there", W(setsockopt)(s, SOL_SOCKET, 0x7777, &big, sizeof(big)), 0);
	expect("tcp connect", W(connect)(s, (struct sockaddr*)&to, sizeof(to)), 0);
	struct sockaddr_in peer;
	socklen_t size = sizeof(peer);
	expect("tcp peer", W(getpeername)(s, (struct sockaddr*)&peer, &size) == 0 && peer.sin_port == port, 1);
	expect("tcp send all", W(send)(s, data, kBig, 0), kBig);
	expect("tcp answer", W(recv)(s, &answer, sizeof(answer), 0), 4);
	gt_check("tcp sum", sum == answer, "");
	expect("tcp the other side closed", W(recv)(s, &answer, sizeof(answer), 0), 0);
	expect("tcp served", end(0), kBig);
	W(socketclose)(s);

	// without waiting
	start(0, serve, listener);
	s = W(socket)(AF_INET, SOCK_STREAM, 0);
	non_blocking(s);
	const int r = W(connect)(s, (struct sockaddr*)&to, sizeof(to));
	gt_check("tcp connect without waiting", r == 0 || (r == -1 && W(socketlasterr)() == kInProgress), "");
	expect("tcp connected", select_one(s, 1, 2000), 1);
	expect("tcp no error", option(s, SO_ERROR), 0);
	int sent = 0, full = 0;
	while (sent < kBig)
	{
		const int n = W(send)(s, data + sent, kBig - sent, 0);
		if (n > 0)
			sent += n;
		else if (n == -1 && W(socketlasterr)() == kWouldBlock)
		{
			full = 1;
			select_one(s, 1, 1000);
		}
		else
			break;
	}
	expect("tcp sent in parts", sent, kBig);
	(void)full;
	expect("tcp answer there", select_one(s, 0, 3000), 1);
	expect("tcp answer without waiting", W(recv)(s, &answer, sizeof(answer), 0), 4);
	gt_check("tcp sum without waiting", sum == answer, "");
	end(0);
	W(shutdown)(s, SHUT_WR);
	fails("tcp send after shutdown", W(send)(s, data, 10, 0), kShutdown);
	W(socketclose)(s);

	// nobody there
	W(socketclose)(listener);
	s = W(socket)(AF_INET, SOCK_STREAM, 0);
	fails("tcp refused", W(connect)(s, (struct sockaddr*)&to, sizeof(to)), kRefused);
	W(socketclose)(s);
	s = W(socket)(AF_INET, SOCK_STREAM, 0);
	non_blocking(s);
	if (W(connect)(s, (struct sockaddr*)&to, sizeof(to)) == -1 && W(socketlasterr)() == kInProgress)
	{
		expect("tcp refused is seen", select_one(s, 1, 2000), 1);
		expect("tcp refused is why", option(s, SO_ERROR), kRefused);
	}
	W(socketclose)(s);
	free(data);
}

static void names(void)
{
	struct addrinfo hints, *list = NULL;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	for (int i = 0; i < 40; ++i) // given back each time: one list is enough
	{
		const int r = W(getaddrinfo)(i & 1 ? "localhost" : "127.0.0.1", "8080", &hints, &list);
		const struct sockaddr_in* address = r == 0 ? (const struct sockaddr_in*)list->ai_addr : NULL;
		if (i < 2 || r != 0)
			gt_check(i & 1 ? "name" : "address", r == 0 && address->sin_addr.s_addr == 0x7F000001 && address->sin_port == 8080 && list->ai_family == AF_INET &&
							list->ai_addrlen == 16, "");
		static struct addrinfo* first;
		if (i == 0)
			first = list;
		else if (i == 39)
			gt_check("the same list again", list == first, "");
		W(freeaddrinfo)(list);
	}
	const int missing = W(getaddrinfo)("no-such-name.invalid", NULL, &hints, &list);
	gt_check("a name that is not there", missing != 0 && list == NULL && W(gai_strerror)(missing)[0] != 0, W(gai_strerror)(missing));
	struct hostent* host = W(gethostbyname)("localhost");
	gt_check("gethostbyname", host && host->h_length == 4 && *(uint32_t*)host->h_addr_list[0] == 0x7F000001 && !host->h_addr_list[1] && !host->h_aliases[0], "");
	gt_check("gethostbyname, not there", !W(gethostbyname)("no-such-name.invalid") && *W(get_h_errno)() != 0, "");
	struct sockaddr_in address = at(443);
	char name[64] = "", service[16] = "";
	expect("getnameinfo", W(getnameinfo)((struct sockaddr*)&address, sizeof(address), name, sizeof(name), service, sizeof(service), 2), 0);
	gt_check("getnameinfo's text", !strcmp(name, "127.0.0.1") && !strcmp(service, "443"), name);
	const uint32_t number = 0x7F000001;
	(void)W(gethostbyaddr)(&number, 4, AF_INET); // a name or none, as the host has it
	gt_check("gethostbyaddr", W(gethostbyaddr)(&number, 3, AF_INET) == NULL, "");
}

static void wrong(void)
{
	fails("a family that is not there", W(socket)(10, SOCK_STREAM, 0), kFamily);
	fails("a handle that is not there", W(send)(9, "x", 1, 0), kNotSocket);
	fails("handle 0", W(recv)(0, NULL, 0, 0), kNotSocket);
	fails("handle -1", W(socketclose)(-1), kNotSocket);
	int count = 0;
	while (count < 100 && W(socket)(AF_INET, SOCK_DGRAM, 0) > 0)
		++count;
	expect("the sockets a title has", count >= 31 && count <= 32, 1);
	fails("one more", W(socket)(AF_INET, SOCK_DGRAM, 0), kTooMany);
	W(socketclose_all)();
	const int s = W(socket)(AF_INET, SOCK_DGRAM, 0);
	gt_check("again after closing all", s > 0, "");
	W(socketclose)(s);
}

extern int online(int port, const char* kind); // online.c

int main(int argc, char** argv)
{
	socket_lib_init();
	if (argc >= 3 && !strcmp(argv[1], "online"))
		return online(atoi(argv[2]), argc > 3 ? argv[3] : "");
	uint32_t own = 0;
	ACInitialize();
	ACGetAssignedAddress(&own);
	gt_check("the console's address", own != 0 && own >> 24 != 127, "");
	wrong();
	udp();
	tcp();
	names();
	gt_end();
	return 0;
}
