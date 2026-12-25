// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
// The buffer sizes and where they are set are OGBox's (OGBox 0.1.29, ps5/src/platform/ps5_libc.c; keep
// the attribution "OGBox by Press5elect" too).
//
// Cemu-PS5 - large TCP buffers for the shares' connections, and nothing else's.
//
// A TCP connection the console opens gets its default buffers (a small receive window), so a game
// on a share read at about 18 MB/s whatever the link: one window per round trip (OGBox measured
// it). libsmb2 and libnfs both set TCP_NODELAY on a new socket before it connects. Both are built
// with setsockopt renamed to ps5vfs_net_setsockopt (ps5/tools/build-deps.sh, and the PC's
// ps5/tests/vfs/build-host-net.sh), so at that point, and only for their sockets, the receive and
// send buffers are made large as well, before the connection's window is agreed: the largest the
// system takes, from 4 MiB down to 128 KiB. OGBox wraps every setsockopt in the title for this;
// here a game's own sockets (nsysnet) and curl's keep the system's defaults.
#include "ps5_vfs.h"

#include <atomic>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>

#if defined(__PROSPERO__)
// libsmb2's socket.c looks a protocol up by name (getprotobyname("tcp") for the connect, and in its
// unused server path). The console's libc does not export it, so the share layer provides it: the
// values are the well-known ones (RFC 1700). On the PC the system's own is used (not built here).
#include <cstring>
#include <netdb.h>
extern "C" struct protoent* getprotobyname(const char* name)
{
	static char tcpName[] = "tcp";
	static char udpName[] = "udp";
	static struct protoent tcp = {tcpName, nullptr, IPPROTO_TCP};
	static struct protoent udp = {udpName, nullptr, IPPROTO_UDP};
	if (name && std::strcmp(name, "udp") == 0)
		return &udp;
	return &tcp;
}
#endif

namespace
{
	std::atomic<int> s_bufferBytes{-1}; // the size the last connection got (-1: none yet; 0: refused)
	std::atomic<unsigned> s_connections{0};
}

extern "C" int ps5vfs_net_setsockopt(int fd, int level, int name, const void* value, socklen_t length)
{
	const int result = setsockopt(fd, level, name, value, length);
	if (level == IPPROTO_TCP && name == TCP_NODELAY)
	{
		int got = 0;
		for (int size = 4 * 1024 * 1024; size >= 128 * 1024; size /= 2)
		{
			const int rcv = setsockopt(fd, SOL_SOCKET, SO_RCVBUF, &size, sizeof(size));
			const int snd = setsockopt(fd, SOL_SOCKET, SO_SNDBUF, &size, sizeof(size));
			if (rcv == 0 && snd == 0)
			{
				got = size;
				break;
			}
		}
		s_bufferBytes.store(got, std::memory_order_relaxed);
		s_connections.fetch_add(1, std::memory_order_relaxed);
	}
	return result;
}

int ps5vfs_net_buffer_bytes(unsigned* connections)
{
	if (connections)
		*connections = s_connections.load(std::memory_order_relaxed);
	return s_bufferBytes.load(std::memory_order_relaxed);
}
