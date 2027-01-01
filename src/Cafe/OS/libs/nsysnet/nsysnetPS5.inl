// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the Wii U's sockets for online play, in place of nsysnet.cpp's calls of the same names (it includes this file).
//
// Two things differ from there:
//   - A socket never blocks on the host. On the console O_NONBLOCK set with fcntl does not take on a socket, so a call that should
//     come back at once would hold a whole emulated core. Each one is made non-blocking as it is made (ps5_socket.h), and a game's
//     blocking call waits as a Wii U thread: the other threads of its core run on.
//   - Whatever a network does is an answer for the game, in the Wii U's own error numbers. A refused connection, a full buffer or a
//     closed handle never ends the title.
// The error numbers are the ones wut's socket layer translates (wut_socket_common.c).

#include "platform/ps5/vfs/ps5_socket.h"

#include "util/helpers/helpers.h" // SetThreadName

#include <poll.h>

namespace
{
	enum PS5GuestError : sint32
	{
		kWuENOBUFS = 1,
		kWuETIMEDOUT = 2,
		kWuEISCONN = 3,
		kWuEOPNOTSUPP = 4,
		kWuECONNABORTED = 5,
		kWuEWOULDBLOCK = 6,
		kWuECONNREFUSED = 7,
		kWuECONNRESET = 8,
		kWuENOTCONN = 9,
		kWuEALREADY = 10,
		kWuEINVAL = 11,
		kWuEMSGSIZE = 12,
		kWuEPIPE = 13,
		kWuEDESTADDRREQ = 14,
		kWuESHUTDOWN = 15,
		kWuENOPROTOOPT = 16,
		kWuENOMEM = 18,
		kWuEADDRNOTAVAIL = 19,
		kWuEADDRINUSE = 20,
		kWuEAFNOSUPPORT = 21,
		kWuEINPROGRESS = 22,
		kWuELOWER = 23,
		kWuENOTSOCK = 24,
		kWuEFAULT = 29,
		kWuENETUNREACH = 30,
		kWuEPROTONOSUPPORT = 31,
		kWuEPROTOTYPE = 32,
		kWuENOTREADY = 43, // socket_lib_init was not called
		kWuEMFILE = 51,
	};

	sint32 PS5_GuestError(int hostError)
	{
		switch (hostError)
		{
		case 0: return 0;
		case ENOBUFS: return kWuENOBUFS;
		case ETIMEDOUT: return kWuETIMEDOUT;
		case EISCONN: return kWuEISCONN;
		case EOPNOTSUPP: return kWuEOPNOTSUPP;
		case ECONNABORTED: return kWuECONNABORTED;
		case EWOULDBLOCK: return kWuEWOULDBLOCK;
		case ECONNREFUSED: return kWuECONNREFUSED;
		case ECONNRESET: return kWuECONNRESET;
		case ENOTCONN: return kWuENOTCONN;
		case EALREADY: return kWuEALREADY;
		case EINVAL: return kWuEINVAL;
		case EMSGSIZE: return kWuEMSGSIZE;
		case EPIPE: return kWuEPIPE;
		case EDESTADDRREQ: return kWuEDESTADDRREQ;
		case ESHUTDOWN: return kWuESHUTDOWN;
		case ENOPROTOOPT: return kWuENOPROTOOPT;
		case ENOMEM: return kWuENOMEM;
		case EADDRNOTAVAIL: return kWuEADDRNOTAVAIL;
		case EACCES: return kWuEADDRNOTAVAIL; // a port a title may not have
		case EADDRINUSE: return kWuEADDRINUSE;
		case EAFNOSUPPORT: return kWuEAFNOSUPPORT;
		case EINPROGRESS: return kWuEINPROGRESS;
		case EBADF: return kWuENOTSOCK;
		case ENOTSOCK: return kWuENOTSOCK;
		case EFAULT: return kWuEFAULT;
		case ENETUNREACH:
		case ENETDOWN:
		case EHOSTDOWN:
		case EHOSTUNREACH: return kWuENETUNREACH;
		case EPROTONOSUPPORT: return kWuEPROTONOSUPPORT;
		case EPROTOTYPE: return kWuEPROTOTYPE;
		case EMFILE:
		case ENFILE: return kWuEMFILE;
		default: return kWuELOWER;
		}
	}

	void PS5_Return(PPCInterpreter_t* hCPU, sint32 result, sint32 guestError = 0)
	{
		_setSockError(guestError);
		osLib_returnFromFunction(hCPU, result);
	}

	// The handle's socket; with none, the call is answered here
	virtualSocket_t* PS5_Socket(PPCInterpreter_t* hCPU, sint32 handle)
	{
		virtualSocket_t* vs = nsysnet_getVirtualSocketObject(handle);
		if (!vs)
			PS5_Return(hCPU, -1, kWuENOTSOCK);
		return vs;
	}

	bool PS5_StillThere(sint32 handle, SOCKET host)
	{
		const virtualSocket_t* vs = nsysnet_getVirtualSocketObject(handle);
		return vs && vs->s == host;
	}

	// How long a game's thread sleeps between two looks: often at first (an answer on its way), then once a millisecond
	struct PS5Pause
	{
		uint64 ns = 200'000;
		void Sleep()
		{
			coreinit::OSSleepTicks(coreinit::EspressoTime::ConvertNsToTimerTicks(ns));
			ns = std::min<uint64>(ns + 100'000, 1'000'000);
		}
	};

	constexpr uint32 kNoLimit = 0xFFFFFFFF;

	// The calling thread waits until the socket has one of `events` (or an error). 0, or the host's error: ETIMEDOUT, EBADF when
	// another thread closed it meanwhile.
	int PS5_WaitFor(sint32 handle, SOCKET host, short events, uint32 limitMs = kNoLimit)
	{
		const uint32 start = GetTickCount();
		PS5Pause pause;
		while (true)
		{
			pollfd look{.fd = host, .events = events};
			if (poll(&look, 1, 0) > 0)
				return look.revents & POLLNVAL ? EBADF : 0;
			if (limitMs != kNoLimit && GetTickCount() - start >= limitMs)
				return ETIMEDOUT;
			pause.Sleep();
			if (!PS5_StillThere(handle, host))
				return EBADF;
		}
	}

	constexpr int PS5_SendFlags()
	{
#if defined(__PROSPERO__)
		return 0; // the socket has SO_NOSIGPIPE
#else
		return MSG_NOSIGNAL;
#endif
	}

	sint32 PS5_OptionValue(const void* optval, sint32 optlen)
	{
		return optval && optlen >= 4 ? (sint32)_swapEndianU32(*(const uint32*)optval) : 0;
	}

	// The console refuses a buffer larger than its limit, where the Wii U has its own: the largest it takes, then
	void PS5_SetBuffer(SOCKET s, int option, sint32 size)
	{
		for (int value = std::clamp(size, 0, 4 * 1024 * 1024); value >= 2048; value /= 2)
			if (setsockopt(s, SOL_SOCKET, option, &value, sizeof(value)) == 0)
				return;
	}

	// ------------------------------------------------------------------ making, options, closing

	void PS5_export_socket(PPCInterpreter_t* hCPU)
	{
		ppcDefineParamS32(family, 0);
		ppcDefineParamS32(type, 1);
		ppcDefineParamS32(protocol, 2);
		cemuLog_log(LogType::Socket, "socket({},{},{})", family, type, protocol);
		if (!sockLibReady)
			return PS5_Return(hCPU, -1, kWuENOTREADY);
		if (family != WU_AF_INET)
			return PS5_Return(hCPU, -1, kWuEAFNOSUPPORT);
		if (type != WU_SOCK_STREAM && type != WU_SOCK_DGRAM)
			return PS5_Return(hCPU, -1, kWuEPROTOTYPE);
		if (protocol != WU_IPPROTO_TCP && protocol != WU_IPPROTO_UDP && protocol != WU_IPPROTO_IP)
			return PS5_Return(hCPU, -1, kWuEPROTONOSUPPORT);
		if (_getFreeSocketHandle() == 0)
		{
			cemuLog_log(LogType::Force, "nsysnet: the title has all 32 sockets in use");
			return PS5_Return(hCPU, -1, kWuEMFILE);
		}
		const SOCKET host = socket(AF_INET, type == WU_SOCK_STREAM ? SOCK_STREAM : SOCK_DGRAM, protocol);
		if (host == INVALID_SOCKET)
		{
			const int hostError = errno;
			cemuLog_log(LogType::Force, "nsysnet: a socket could not be made (error {})", hostError);
			return PS5_Return(hCPU, -1, PS5_GuestError(hostError));
		}
		const WUSOCKET handle = nsysnet_createVirtualSocketFromExistingSocket(host);
		virtualSocket_t* vs = nsysnet_getVirtualSocketObject(handle);
		vs->family = family;
		vs->type = type;
		vs->protocol = protocol;
		PS5_Return(hCPU, handle);
	}

	void PS5_export_shutdown(PPCInterpreter_t* hCPU)
	{
		ppcDefineParamS32(s, 0);
		ppcDefineParamS32(how, 1);
		cemuLog_log(LogType::Socket, "shutdown({},{})", s, how);
		virtualSocket_t* vs = PS5_Socket(hCPU, s);
		if (!vs)
			return;
		if (how < 0 || how > 2)
			return PS5_Return(hCPU, -1, kWuEINVAL);
		const int r = shutdown(vs->s, how);
		const int hostError = errno;
		if (how != 1)
			vs->isShutdownRecv = true;
		if (how != 0)
			vs->isShutdownSend = true;
		// a UDP socket without a connection is ENOTCONN here; both its directions are marked all the same
		if (r != 0 && vs->type != WU_SOCK_DGRAM)
			return PS5_Return(hCPU, -1, PS5_GuestError(hostError));
		PS5_Return(hCPU, 0);
	}

	void PS5_Close(sint32 handle)
	{
		virtualSocket_t* vs = nsysnet_getVirtualSocketObject(handle);
		if (!vs)
			return;
		closesocket(vs->s);
		free(vs);
		virtualSocketTable[handle - 1] = nullptr;
	}

	void PS5_export_socketclose(PPCInterpreter_t* hCPU)
	{
		ppcDefineParamS32(s, 0);
		cemuLog_log(LogType::Socket, "socketclose({})", s);
		if (!PS5_Socket(hCPU, s))
			return;
		PS5_Close(s);
		PS5_Return(hCPU, 0);
	}

	void PS5_export_socketclose_all(PPCInterpreter_t* hCPU)
	{
		for (sint32 handle = 1; handle <= WU_SOCKET_LIMIT; handle++)
			if (const virtualSocket_t* vs = nsysnet_getVirtualSocketObject(handle); vs && !vs->isExternal)
				PS5_Close(handle);
		PS5_Return(hCPU, 0);
	}

	void PS5_export_setsockopt(PPCInterpreter_t* hCPU)
	{
		ppcDefineParamS32(s, 0);
		ppcDefineParamS32(level, 1);
		ppcDefineParamS32(optname, 2);
		ppcDefineParamStr(optval, 3);
		ppcDefineParamS32(optlen, 4);
		cemuLog_log(LogType::Socket, "setsockopt({},0x{:x},0x{:05x},0x{:08x},{})", s, level, optname, hCPU->gpr[6], optlen);
		virtualSocket_t* vs = PS5_Socket(hCPU, s);
		if (!vs)
			return;
		const int value = PS5_OptionValue(hCPU->gpr[6] ? optval : nullptr, optlen);
		const auto set = [&](int hostLevel, int hostOption) {
			if (setsockopt(vs->s, hostLevel, hostOption, &value, sizeof(value)) != 0)
				cemuLog_log(LogType::Socket, "setsockopt: option 0x{:x} was not taken (error {})", optname, errno);
		};
		if (level == WU_SOL_SOCKET)
		{
			switch (optname)
			{
			case WU_SO_REUSEADDR: set(SOL_SOCKET, SO_REUSEADDR); break;
			case WU_SO_KEEPALIVE: set(SOL_SOCKET, SO_KEEPALIVE); break;
			case WU_SO_BROADCAST: set(SOL_SOCKET, SO_BROADCAST); break;
			case WU_SO_OOBINLINE: set(SOL_SOCKET, SO_OOBINLINE); break;
			case WU_SO_LINGER:
				if (hCPU->gpr[6] && optlen >= 8)
				{
					const linger wait{.l_onoff = value, .l_linger = PS5_OptionValue(optval + 4, 4)};
					(void)setsockopt(vs->s, SOL_SOCKET, SO_LINGER, &wait, sizeof(wait));
				}
				break;
			case WU_SO_RCVBUF: PS5_SetBuffer(vs->s, SO_RCVBUF, value); break;
			case WU_SO_SNDBUF: PS5_SetBuffer(vs->s, SO_SNDBUF, value); break;
			// whether the game's calls wait; the host's socket never does
			case WU_SO_NBIO: vs->isNonBlocking = true; break;
			case WU_SO_BIO: vs->isNonBlocking = false; break;
			case WU_SO_NONBLOCK: vs->isNonBlocking = value != 0; break;
			default: cemuLog_log(LogType::Socket, "setsockopt: socket option 0x{:x} is not used here", optname); break;
			}
		}
		else if (level == WU_IPPROTO_TCP)
		{
			if (optname == WU_TCP_NODELAY)
				set(IPPROTO_TCP, TCP_NODELAY);
			else
				cemuLog_log(LogType::Socket, "setsockopt: TCP option 0x{:x} is not used here", optname);
		}
		else if (level == WU_IPPROTO_IP)
		{
			if (optname == WU_IP_TTL)
				set(IPPROTO_IP, IP_TTL);
			else if (optname == WU_IP_TOS)
				set(IPPROTO_IP, IP_TOS);
			else
				cemuLog_log(LogType::Socket, "setsockopt: IP option 0x{:x} is not used here", optname);
		}
		else
			return PS5_Return(hCPU, -1, kWuENOPROTOOPT);
		PS5_Return(hCPU, 0);
	}

	void PS5_export_getsockopt(PPCInterpreter_t* hCPU)
	{
		ppcDefineParamS32(s, 0);
		ppcDefineParamS32(level, 1);
		ppcDefineParamS32(optname, 2);
		ppcDefineParamU32BEPtr(optval, 3);
		ppcDefineParamU32BEPtr(optlen, 4);
		cemuLog_log(LogType::Socket, "getsockopt({},0x{:x},0x{:05x},0x{:08x},0x{:08x})", s, level, optname, hCPU->gpr[6], hCPU->gpr[7]);
		virtualSocket_t* vs = PS5_Socket(hCPU, s);
		if (!vs)
			return;
		if (!hCPU->gpr[6] || !hCPU->gpr[7] || *optlen < 4)
			return PS5_Return(hCPU, -1, kWuEINVAL);
		int value = 0;
		socklen_t size = sizeof(value);
		const auto get = [&](int hostLevel, int hostOption) { return getsockopt(vs->s, hostLevel, hostOption, &value, &size) == 0; };
		if (level == WU_SOL_SOCKET)
		{
			switch (optname)
			{
			case WU_SO_LASTERROR: // how a connection that was not waited for ended
				if (!get(SOL_SOCKET, SO_ERROR))
					value = errno;
				value = PS5_GuestError(value);
				break;
			case WU_SO_REUSEADDR: get(SOL_SOCKET, SO_REUSEADDR); break;
			case WU_SO_KEEPALIVE: get(SOL_SOCKET, SO_KEEPALIVE); break;
			case WU_SO_BROADCAST: get(SOL_SOCKET, SO_BROADCAST); break;
			case WU_SO_RCVBUF: get(SOL_SOCKET, SO_RCVBUF); break;
			case WU_SO_SNDBUF: get(SOL_SOCKET, SO_SNDBUF); break;
			case WU_SO_RXDATA: (void)ioctl(vs->s, FIONREAD, &value); break;
			case WU_SO_TYPE: value = vs->type; break;
			case WU_SO_NBIO:
			case WU_SO_NONBLOCK: value = vs->isNonBlocking ? 1 : 0; break;
			case WU_SO_BIO: value = vs->isNonBlocking ? 0 : 1; break;
			default: cemuLog_log(LogType::Socket, "getsockopt: socket option 0x{:x} is not known here", optname); break;
			}
		}
		else if (level == WU_IPPROTO_TCP && optname == WU_TCP_NODELAY)
			get(IPPROTO_TCP, TCP_NODELAY);
		else
			cemuLog_log(LogType::Socket, "getsockopt: option 0x{:x} of level 0x{:x} is not known here", optname, level);
		*optval = (uint32)value;
		*optlen = 4;
		PS5_Return(hCPU, 0);
	}

	// ------------------------------------------------------------------ addresses and connections

	void PS5_export_bind(PPCInterpreter_t* hCPU)
	{
		ppcDefineParamS32(s, 0);
		ppcDefineParamStructPtr(addr, wu_sockaddr, 1);
		cemuLog_log(LogType::Socket, "bind({},0x{:08x},{})", s, hCPU->gpr[4], hCPU->gpr[5]);
		virtualSocket_t* vs = PS5_Socket(hCPU, s);
		if (!vs)
			return;
		if (!hCPU->gpr[4])
			return PS5_Return(hCPU, -1, kWuEFAULT);
		sockaddr host{};
		sockaddr_guest2host(addr, &host);
		if (bind(vs->s, &host, sizeof(host)) != 0)
		{
			const int hostError = errno;
			cemuLog_log(LogType::Force, "nsysnet: bind to port {} failed (error {})", _swapEndianU16(*(uint16*)addr->sa_data), hostError);
			return PS5_Return(hCPU, -1, PS5_GuestError(hostError));
		}
		PS5_Return(hCPU, 0);
	}

	void PS5_export_listen(PPCInterpreter_t* hCPU)
	{
		ppcDefineParamS32(s, 0);
		ppcDefineParamS32(queueSize, 1);
		cemuLog_log(LogType::Socket, "listen({},{})", s, queueSize);
		virtualSocket_t* vs = PS5_Socket(hCPU, s);
		if (!vs)
			return;
		if (listen(vs->s, queueSize) != 0)
			return PS5_Return(hCPU, -1, PS5_GuestError(errno));
		PS5_Return(hCPU, 0);
	}

	void PS5_export_accept(PPCInterpreter_t* hCPU)
	{
		ppcDefineParamS32(s, 0);
		ppcDefineParamStructPtr(addr, wu_sockaddr, 1);
		ppcDefineParamU32BEPtr(len, 2);
		cemuLog_log(LogType::Socket, "accept({},0x{:08x},0x{:08x})", s, hCPU->gpr[4], hCPU->gpr[5]);
		virtualSocket_t* vs = PS5_Socket(hCPU, s);
		if (!vs)
			return;
		const SOCKET host = vs->s;
		const bool waits = !vs->isNonBlocking;
		while (true)
		{
			if (_getFreeSocketHandle() == 0)
				return PS5_Return(hCPU, -1, kWuEMFILE); // the connection stays in the queue
			sockaddr from{};
			socklen_t fromSize = sizeof(from);
			const SOCKET accepted = accept(host, &from, &fromSize);
			if (accepted != INVALID_SOCKET)
			{
				const WUSOCKET handle = nsysnet_createVirtualSocketFromExistingSocket(accepted);
				virtualSocket_t* made = nsysnet_getVirtualSocketObject(handle);
				made->family = WU_AF_INET;
				made->type = WU_SOCK_STREAM;
				made->protocol = WU_IPPROTO_TCP;
				if (hCPU->gpr[4])
					sockaddr_host2guest(&from, addr);
				if (hCPU->gpr[5])
					*len = sizeof(wu_sockaddr);
				return PS5_Return(hCPU, handle);
			}
			int hostError = errno;
			if (hostError == EINTR)
				continue;
			if (hostError == EWOULDBLOCK && waits)
				hostError = PS5_WaitFor(s, host, POLLIN);
			if (hostError != 0)
				return PS5_Return(hCPU, -1, PS5_GuestError(hostError));
		}
	}

	void PS5_export_connect(PPCInterpreter_t* hCPU)
	{
		ppcDefineParamS32(s, 0);
		ppcDefineParamStructPtr(addr, wu_sockaddr, 1);
		virtualSocket_t* vs = PS5_Socket(hCPU, s);
		if (!vs)
			return;
		if (!hCPU->gpr[4])
			return PS5_Return(hCPU, -1, kWuEFAULT);
		const uint8* a = addr->sa_data;
		cemuLog_log(LogType::Socket, "connect({}) to {}.{}.{}.{}:{}", s, a[2], a[3], a[4], a[5], (a[0] << 8) | a[1]);
		const SOCKET host = vs->s;
		const bool waits = !vs->isNonBlocking;
		sockaddr to{};
		sockaddr_guest2host(addr, &to);
		int hostError = connect(host, &to, sizeof(to)) == 0 ? 0 : errno;
		if (hostError == EINTR || hostError == EWOULDBLOCK)
			hostError = EINPROGRESS;
		if (hostError == EINPROGRESS && waits)
		{
			hostError = PS5_WaitFor(s, host, POLLOUT, 75'000); // as long as a TCP connection is tried for
			socklen_t size = sizeof(hostError);
			if (hostError == 0 && getsockopt(host, SOL_SOCKET, SO_ERROR, &hostError, &size) != 0)
				hostError = errno;
		}
		if (hostError != 0)
			cemuLog_log(LogType::Socket, "connect({}): error {}", s, hostError);
		PS5_Return(hCPU, hostError == 0 ? 0 : -1, PS5_GuestError(hostError));
	}

	void PS5_Name(PPCInterpreter_t* hCPU, int (*ask)(int, sockaddr*, socklen_t*))
	{
		ppcDefineParamS32(s, 0);
		ppcDefineParamStructPtr(addr, wu_sockaddr, 1);
		ppcDefineParamU32BEPtr(len, 2);
		virtualSocket_t* vs = PS5_Socket(hCPU, s);
		if (!vs)
			return;
		if (!hCPU->gpr[4])
			return PS5_Return(hCPU, -1, kWuEFAULT);
		sockaddr host{};
		socklen_t size = sizeof(host);
		if (ask(vs->s, &host, &size) != 0)
			return PS5_Return(hCPU, -1, PS5_GuestError(errno));
		sockaddr_host2guest(&host, addr);
		if (hCPU->gpr[5])
			*len = sizeof(wu_sockaddr);
		PS5_Return(hCPU, 0);
	}
	void PS5_export_getsockname(PPCInterpreter_t* hCPU)
	{
		PS5_Name(hCPU, [](int fd, sockaddr* addr, socklen_t* size) { return getsockname(fd, addr, size); });
	}
	void PS5_export_getpeername(PPCInterpreter_t* hCPU)
	{
		PS5_Name(hCPU, [](int fd, sockaddr* addr, socklen_t* size) { return getpeername(fd, addr, size); });
	}

	// ------------------------------------------------------------------ sending and receiving

	// Returns the bytes sent, or -1 and the guest's error. `to`: a UDP packet's destination, or none.
	sint32 PS5_Send(sint32 handle, const uint8* data, sint32 size, bool waits, const sockaddr* to, sint32& guestError)
	{
		guestError = 0;
		const virtualSocket_t* vs = nsysnet_getVirtualSocketObject(handle);
		if (vs->isShutdownSend)
		{
			guestError = kWuESHUTDOWN;
			return -1;
		}
		const SOCKET host = vs->s;
		const bool stream = vs->type == WU_SOCK_STREAM;
		sint32 sent = 0;
		while (true)
		{
			const ssize_t r = to ? sendto(host, data + sent, size - sent, PS5_SendFlags(), to, sizeof(*to))
								 : send(host, data + sent, size - sent, PS5_SendFlags());
			int hostError = errno;
			if (r >= 0)
			{
				sent += (sint32)r;
				if (sent >= size || !stream || !waits)
					return sent; // a call that waits sends all of it
				continue;
			}
			if (hostError == EINTR)
				continue;
			if (hostError == ENOBUFS) // the network card's queue is full for a moment; poll does not wait for that
			{
				hostError = EWOULDBLOCK;
				if (waits)
				{
					PS5Pause{.ns = 1'000'000}.Sleep();
					hostError = PS5_StillThere(handle, host) ? 0 : EBADF;
				}
			}
			else if (hostError == EWOULDBLOCK && waits)
				hostError = PS5_WaitFor(handle, host, POLLOUT);
			if (hostError == 0)
				continue;
			if (sent > 0)
				return sent;
			guestError = PS5_GuestError(hostError);
			return -1;
		}
	}

	void PS5_export_send(PPCInterpreter_t* hCPU)
	{
		ppcDefineParamS32(s, 0);
		ppcDefineParamUStr(msg, 1);
		ppcDefineParamS32(len, 2);
		ppcDefineParamS32(flags, 3);
		cemuLog_log(LogType::Socket, "send({},0x{:08x},{},0x{:x})", s, hCPU->gpr[4], len, flags);
		virtualSocket_t* vs = PS5_Socket(hCPU, s);
		if (!vs)
			return;
		if (len < 0)
			return PS5_Return(hCPU, -1, kWuEINVAL);
		sint32 guestError;
		const sint32 r = PS5_Send(s, msg, len, !vs->isNonBlocking && !(flags & WU_MSG_DONTWAIT), nullptr, guestError);
		PS5_Return(hCPU, r, guestError);
	}

	void PS5_export_sendto(PPCInterpreter_t* hCPU)
	{
		ppcDefineParamS32(s, 0);
		ppcDefineParamUStr(msg, 1);
		ppcDefineParamS32(len, 2);
		ppcDefineParamS32(flags, 3);
		ppcDefineParamStructPtr(toAddr, wu_sockaddr, 4);
		cemuLog_log(LogType::Socket, "sendto({},0x{:08x},{},0x{:x})", s, hCPU->gpr[4], len, flags);
		virtualSocket_t* vs = PS5_Socket(hCPU, s);
		if (!vs)
			return;
		if (len < 0)
			return PS5_Return(hCPU, -1, kWuEINVAL);
		sockaddr to{};
		if (hCPU->gpr[7])
			_convertSockaddrToHostFormat(toAddr, &to);
		sint32 guestError;
		const sint32 r = PS5_Send(s, msg, len, !vs->isNonBlocking && !(flags & WU_MSG_DONTWAIT), hCPU->gpr[7] ? &to : nullptr, guestError);
		PS5_Return(hCPU, r, guestError);
	}

	// One packet to several addresses. What could not be sent to one of them is lost, as on the way there.
	void PS5_export_sendto_multi(PPCInterpreter_t* hCPU)
	{
		ppcDefineParamS32(s, 0);
		ppcDefineParamUStr(data, 1);
		ppcDefineParamS32(dataLen, 2);
		ppcDefineParamU32(flags, 3);
		ppcDefineParamStructPtr(destinations, wu_sockaddr, 4);
		ppcDefineParamU32(count, 5);
		cemuLog_log(LogType::Socket, "sendto_multi({},0x{:08x},{},0x{:x},{})", s, hCPU->gpr[4], dataLen, flags, count);
		virtualSocket_t* vs = PS5_Socket(hCPU, s);
		if (!vs)
			return;
		if (dataLen < 0 || (count && !hCPU->gpr[7]))
			return PS5_Return(hCPU, -1, kWuEINVAL);
		const bool waits = !vs->isNonBlocking && !(flags & WU_MSG_DONTWAIT);
		bool any = count == 0;
		sint32 guestError = 0;
		for (uint32 i = 0; i < count && nsysnet_getVirtualSocketObject(s); i++)
		{
			sockaddr to{};
			_convertSockaddrToHostFormat(&destinations[i], &to);
			any |= PS5_Send(s, data, dataLen, waits, &to, guestError) >= 0;
		}
		PS5_Return(hCPU, any ? dataLen : -1, any ? 0 : guestError);
	}

	// Several packets, each to its own address
	void PS5_export_sendto_multi_ex(PPCInterpreter_t* hCPU)
	{
		ppcDefineParamS32(s, 0);
		ppcDefineParamU32(flags, 1);
		ppcDefineParamStructPtr(multi, sendtomultiBuffer_t, 2);
		ppcDefineParamU32(num, 3);
		cemuLog_log(LogType::Socket, "sendto_multi_ex({},0x{:x},0x{:08x},{})", s, flags, hCPU->gpr[5], num);
		virtualSocket_t* vs = PS5_Socket(hCPU, s);
		if (!vs)
			return;
		if (!hCPU->gpr[5] || !multi->data || !multi->sendLenArray || !multi->destArray || !multi->resultArray || multi->sendLenArraySize < num ||
			multi->destArraySize < num || multi->resultArrayLen < num)
			return PS5_Return(hCPU, -1, kWuEINVAL);
		const bool waits = !vs->isNonBlocking && !(flags & WU_MSG_DONTWAIT);
		const uint8* data = multi->data.GetPtr();
		uint32 left = multi->dataLen;
		sint32 sum = 0, guestError = 0;
		for (uint32 i = 0; i < num; i++)
		{
			const uint32 size = multi->sendLenArray[i];
			multi->resultArray[i] = 0;
			if (size > left || !nsysnet_getVirtualSocketObject(s))
				continue;
			sockaddr to{};
			_convertSockaddrToHostFormat(&multi->destArray[i], &to);
			const sint32 r = PS5_Send(s, data, (sint32)size, waits, &to, guestError);
			if (r > 0)
			{
				multi->resultArray[i] = (uint32)r;
				sum += r;
			}
			data += size;
			left -= size;
		}
		PS5_Return(hCPU, sum == 0 && guestError ? -1 : sum, sum == 0 ? guestError : 0);
	}

	void PS5_Receive(PPCInterpreter_t* hCPU, bool withAddress)
	{
		ppcDefineParamS32(s, 0);
		ppcDefineParamUStr(msg, 1);
		ppcDefineParamS32(len, 2);
		ppcDefineParamS32(flags, 3);
		ppcDefineParamStructPtr(fromAddr, wu_sockaddr, 4);
		ppcDefineParamU32BEPtr(fromLen, 5);
		const bool wantsAddress = withAddress && hCPU->gpr[7] != 0;
		const bool wantsLength = withAddress && hCPU->gpr[8] != 0;
		cemuLog_log(LogType::Socket, "recv{}({},0x{:08x},{},0x{:x})", withAddress ? "from" : "", s, hCPU->gpr[4], len, flags);
		virtualSocket_t* vs = PS5_Socket(hCPU, s);
		if (!vs)
			return;
		if (len < 0)
			return PS5_Return(hCPU, -1, kWuEINVAL);
		const SOCKET host = vs->s;
		const bool waits = !vs->isNonBlocking && !(flags & WU_MSG_DONTWAIT);
		const int hostFlags = flags & WU_MSG_PEEK ? MSG_PEEK : 0;
		while (true)
		{
			if (withAddress && nsysnet_getVirtualSocketObject(s)->isShutdownRecv)
				return PS5_Return(hCPU, -1, kWuESHUTDOWN);
			sockaddr from{};
			socklen_t fromSize = sizeof(from);
			const ssize_t r = recvfrom(host, msg, len, hostFlags, &from, &fromSize);
			int hostError = errno;
			if (r >= 0)
			{
				if (wantsAddress)
					sockaddr_host2guest(&from, fromAddr);
				if (wantsLength)
					*fromLen = sizeof(wu_sockaddr);
				return PS5_Return(hCPU, (sint32)r);
			}
			if (hostError == EINTR)
				continue;
			if (hostError == EWOULDBLOCK && waits)
			{
				// not one long wait: another thread's shutdown() ends it too
				hostError = PS5_WaitFor(s, host, POLLIN, 20);
				if (hostError == ETIMEDOUT)
					hostError = 0;
			}
			if (hostError != 0)
				return PS5_Return(hCPU, -1, PS5_GuestError(hostError));
		}
	}
	void PS5_export_recv(PPCInterpreter_t* hCPU) { PS5_Receive(hCPU, false); }
	void PS5_export_recvfrom(PPCInterpreter_t* hCPU) { PS5_Receive(hCPU, true); }
	void PS5_export_recvfrom_ex(PPCInterpreter_t* hCPU)
	{
		ppcDefineParamS32(flags, 3);
		ppcDefineParamUStr(extraData, 6);
		ppcDefineParamS32(extraDataLen, 7);
		if ((flags & 0x40) && hCPU->gpr[9] && extraDataLen >= 1)
			extraData[0] = 5; // the packet's TTL, as Cemu answers it
		PS5_Receive(hCPU, true);
	}

	// ------------------------------------------------------------------ select

	void PS5_export_select(PPCInterpreter_t* hCPU)
	{
		ppcDefineParamS32(nfds, 0);
		ppcDefineParamStructPtr(timeout, wu_timeval, 4);
		wu_fd_set* sets[3];
		for (int i = 0; i < 3; i++)
			sets[i] = hCPU->gpr[4 + i] ? (wu_fd_set*)memory_getPointerFromVirtualOffset(hCPU->gpr[4 + i]) : nullptr;
		uint32 asked[3];
		for (int i = 0; i < 3; i++)
			asked[i] = sets[i] ? (uint32)sets[i]->mask : 0;
		cemuLog_log(LogType::Socket, "select({},0x{:08x},0x{:08x},0x{:08x},0x{:08x})", nfds, asked[0], asked[1], asked[2], hCPU->gpr[7]);
		// without a time Cemu doesn't wait
		const uint64 limitMs = hCPU->gpr[7] ? (uint64)_swapEndianU32(timeout->tv_sec) * 1000 + (_swapEndianU32(timeout->tv_usec) + 999) / 1000 : 0;
		constexpr short kEvents[3] = {POLLIN, POLLOUT, POLLPRI};
		constexpr short kAnswers[3] = {POLLIN | POLLHUP | POLLERR, POLLOUT | POLLHUP | POLLERR, POLLPRI};

		const uint32 start = GetTickCount();
		PS5Pause pause;
		while (true)
		{
			pollfd looks[WU_SOCKET_LIMIT];
			sint32 handles[WU_SOCKET_LIMIT];
			nfds_t count = 0;
			for (sint32 handle = 1; handle < std::min<sint32>(nfds, WU_SOCKET_LIMIT); handle++)
			{
				short events = 0;
				for (int i = 0; i < 3; i++)
					if (asked[i] >> handle & 1)
						events |= kEvents[i];
				const virtualSocket_t* vs = events ? nsysnet_getVirtualSocketObject(handle) : nullptr;
				if (!vs)
					continue;
				handles[count] = handle;
				looks[count++] = {.fd = vs->s, .events = events};
			}
			uint32 answer[3] = {};
			sint32 ready = 0;
			if (count && poll(looks, count, 0) > 0)
				for (nfds_t k = 0; k < count; k++)
					for (int i = 0; i < 3; i++)
						if ((asked[i] >> handles[k] & 1) && (looks[k].revents & kAnswers[i]))
						{
							answer[i] |= 1u << handles[k];
							ready++;
						}
			if (ready || GetTickCount() - start >= limitMs)
			{
				for (int i = 0; i < 3; i++)
					if (sets[i])
						sets[i]->mask = answer[i];
				return PS5_Return(hCPU, ready);
			}
			pause.Sleep();
		}
	}

	// ------------------------------------------------------------------ names

	// EAI_*: the Wii U's are BSD's numbers, as the console's are
	sint32 PS5_GuestLookupError(int error)
	{
		if (error == 0)
			return 0;
		if (error == EAI_AGAIN)
			return 2;
		if (error == EAI_FAMILY)
			return 5;
		if (error == EAI_MEMORY)
			return 6;
		if (error == EAI_SERVICE)
			return 9;
		if (error == EAI_FAIL)
			return 4;
		return 8; // not found
	}

	struct PS5Lookup
	{
		std::string node, service; // what is asked; an address is asked as numbers
		bool hasNode = false, hasService = false, reverse = false;
		addrinfo hints{};
		int error = 0;
		std::vector<addrinfo> found; // ai_addr isn't used
		std::vector<sockaddr> addresses;
		std::string name; // reverse
		std::atomic_bool done = false;

		void Ask()
		{
			if (reverse)
			{
				sockaddr_in address{};
				address.sin_family = AF_INET;
				inet_pton(AF_INET, node.c_str(), &address.sin_addr);
				char text[NI_MAXHOST] = {};
				error = getnameinfo((const sockaddr*)&address, sizeof(address), text, sizeof(text), nullptr, 0, NI_NAMEREQD);
				name = error ? "" : text;
				return;
			}
			addrinfo* list = nullptr;
			error = getaddrinfo(hasNode ? node.c_str() : nullptr, hasService ? service.c_str() : nullptr, &hints, &list);
			if (error != 0)
				return;
			for (const addrinfo* entry = list; entry && found.size() < 16; entry = entry->ai_next)
			{
				if (entry->ai_family != AF_INET || entry->ai_addrlen != sizeof(sockaddr))
					continue;
				found.push_back(*entry);
				addresses.push_back(*entry->ai_addr);
			}
			freeaddrinfo(list);
			if (found.empty())
				error = EAI_NONAME;
		}
	};

	// A name server can take seconds: it is asked from a thread of its own, and the game's thread sleeps meanwhile
	void PS5_Ask(const std::shared_ptr<PS5Lookup>& lookup)
	{
		in_addr number;
		if (!lookup->reverse && (!lookup->hasNode || inet_pton(AF_INET, lookup->node.c_str(), &number) == 1))
			return lookup->Ask();
		std::thread([lookup]() {
			SetThreadName("name lookup");
			lookup->Ask();
			lookup->done.store(true, std::memory_order_release);
		}).detach();
		PS5Pause pause;
		while (!lookup->done.load(std::memory_order_acquire))
			pause.Sleep();
	}

	// The lists getaddrinfo gives are of one size, so the ones a game gives back are used again. (Nothing can be given back to the
	// system area, and a game that plays online asks for names as long as it runs.)
	constexpr uint32 kLookupEntries = 16;
	constexpr uint32 kLookupListSize = kLookupEntries * (sizeof(wu_addrinfo) + sizeof(wu_sockaddr));
	std::vector<MPTR> s_ps5LookupLists;
	std::mutex s_ps5LookupMutex;
	sint32 s_ps5LookupError = 0; // h_errno

	void PS5_ForgetLookupLists()
	{
		std::lock_guard lock(s_ps5LookupMutex);
		s_ps5LookupLists.clear();
	}

	void PS5_export_getaddrinfo(PPCInterpreter_t* hCPU)
	{
		ppcDefineParamStr(node, 0);
		ppcDefineParamStr(service, 1);
		ppcDefineParamStructPtr(hints, wu_addrinfo, 2);
		ppcDefineParamMPTR(result, 3);
		auto lookup = std::make_shared<PS5Lookup>();
		if ((lookup->hasNode = hCPU->gpr[3] != 0))
			lookup->node = node;
		if ((lookup->hasService = hCPU->gpr[4] != 0))
			lookup->service = service;
		cemuLog_log(LogType::Socket, "getaddrinfo(\"{}\",\"{}\")", lookup->node, lookup->service);
		if (!result)
			return osLib_returnFromFunction(hCPU, 4);
		memory_writeU32(result, MPTR_NULL);
		lookup->hints.ai_family = AF_INET;
		if (hCPU->gpr[5])
		{
			const sint32 family = _swapEndianU32(hints->ai_family);
			if (family != 0 && family != WU_AF_INET)
				return osLib_returnFromFunction(hCPU, 5);
			lookup->hints.ai_socktype = _swapEndianU32(hints->ai_socktype);
			lookup->hints.ai_protocol = _swapEndianU32(hints->ai_protocol);
			const uint32 flags = _swapEndianU32(hints->ai_flags);
			lookup->hints.ai_flags = (flags & 1 ? AI_PASSIVE : 0) | (flags & 4 ? AI_NUMERICHOST : 0);
		}
		PS5_Ask(lookup);
		if (lookup->error != 0)
		{
			cemuLog_log(LogType::Socket, "getaddrinfo: error {}", lookup->error);
			return osLib_returnFromFunction(hCPU, PS5_GuestLookupError(lookup->error));
		}
		MPTR list = MPTR_NULL;
		{
			std::lock_guard lock(s_ps5LookupMutex);
			if (!s_ps5LookupLists.empty())
			{
				list = s_ps5LookupLists.back();
				s_ps5LookupLists.pop_back();
			}
		}
		if (!list)
			list = coreinit_allocFromSysArea(kLookupListSize, 4);
		auto* entries = (wu_addrinfo*)memory_getPointerFromVirtualOffset(list);
		const MPTR addressList = list + kLookupEntries * sizeof(wu_addrinfo);
		auto* addresses = (wu_sockaddr*)memory_getPointerFromVirtualOffset(addressList);
		memset(entries, 0, kLookupListSize);
		const size_t count = lookup->found.size();
		for (size_t i = 0; i < count; i++)
		{
			const addrinfo& from = lookup->found[i];
			wu_addrinfo& to = entries[i];
			to.ai_flags = _swapEndianU32(from.ai_flags);
			to.ai_family = _swapEndianU32(WU_AF_INET);
			to.ai_socktype = _swapEndianU32(from.ai_socktype);
			to.ai_protocol = _swapEndianU32(from.ai_protocol);
			to.ai_addrlen = _swapEndianU32(sizeof(wu_sockaddr));
			to.ai_addr = _swapEndianU32(addressList + (MPTR)(i * sizeof(wu_sockaddr)));
			to.ai_next = i + 1 < count ? _swapEndianU32(list + (MPTR)((i + 1) * sizeof(wu_addrinfo))) : MPTR_NULL;
			sockaddr_host2guest(&lookup->addresses[i], &addresses[i]);
		}
		memory_writeU32(result, list);
		osLib_returnFromFunction(hCPU, 0);
	}

	void PS5_export_freeaddrinfo(PPCInterpreter_t* hCPU)
	{
		ppcDefineParamMPTR(list, 0);
		if (list)
		{
			std::lock_guard lock(s_ps5LookupMutex);
			if (std::find(s_ps5LookupLists.begin(), s_ps5LookupLists.end(), list) == s_ps5LookupLists.end())
				s_ps5LookupLists.push_back(list);
		}
		osLib_returnFromFunction(hCPU, 0);
	}

	// The one hostent a title has: each call writes it anew, as the Wii U's does
	MPTR PS5_Hostent(const std::string& name, const std::vector<uint32>& addresses)
	{
		strncpy(_staticHostentName.GetPtr(), name.c_str(), 255);
		_staticHostentName.GetPtr()[255] = '\0';
		const size_t count = std::min<size_t>(addresses.size(), 31);
		for (size_t i = 0; i < count; i++)
		{
			_staticHostentEntries.GetPtr()[i].wu_s_addr = addresses[i]; // in the network's order
			_staticHostentPtrList.GetPtr()[i] = _swapEndianU32(memory_getVirtualOffsetFromPointer(_staticHostentEntries.GetPtr() + i));
		}
		_staticHostentPtrList.GetPtr()[count] = MPTR_NULL;
		wu_hostent* hostent = _staticHostent.GetPtr();
		hostent->h_name = _swapEndianU32(_staticHostentName.GetMPTR());
		// no aliases: a list that ends at once
		_staticHostentPtrList.GetPtr()[31] = MPTR_NULL;
		hostent->h_aliases = _swapEndianU32(memory_getVirtualOffsetFromPointer(_staticHostentPtrList.GetPtr() + 31));
		hostent->h_addrType = _swapEndianU32(WU_AF_INET);
		hostent->h_length = _swapEndianU32(sizeof(wu_in_addr));
		hostent->h_addr_list = _swapEndianU32(_staticHostentPtrList.GetMPTR());
		return _staticHostent.GetMPTR();
	}

	void PS5_export_gethostbyname(PPCInterpreter_t* hCPU)
	{
		ppcDefineParamStr(name, 0);
		auto lookup = std::make_shared<PS5Lookup>();
		lookup->hasNode = hCPU->gpr[3] != 0;
		lookup->node = lookup->hasNode ? name : "";
		cemuLog_log(LogType::Socket, "gethostbyname(\"{}\")", lookup->node);
		lookup->hints.ai_family = AF_INET;
		lookup->hints.ai_socktype = SOCK_STREAM;
		if (lookup->node.empty())
			lookup->error = EAI_NONAME;
		else
			PS5_Ask(lookup);
		s_ps5LookupError = lookup->error == 0 ? 0 : lookup->error == EAI_AGAIN ? 2 : 1; // TRY_AGAIN, HOST_NOT_FOUND
		if (lookup->error != 0)
			return osLib_returnFromFunction(hCPU, MPTR_NULL);
		std::vector<uint32> addresses;
		for (const sockaddr& address : lookup->addresses)
			addresses.push_back(((const sockaddr_in*)&address)->sin_addr.s_addr);
		osLib_returnFromFunction(hCPU, PS5_Hostent(lookup->node, addresses));
	}

	std::string PS5_AddressText(const uint8* address)
	{
		return fmt::format("{}.{}.{}.{}", address[0], address[1], address[2], address[3]);
	}

	void PS5_export_gethostbyaddr(PPCInterpreter_t* hCPU)
	{
		ppcDefineParamUStr(address, 0);
		ppcDefineParamS32(len, 1);
		ppcDefineParamS32(type, 2);
		if (!hCPU->gpr[3] || len != 4 || type != WU_AF_INET)
		{
			s_ps5LookupError = 3; // NO_RECOVERY
			return osLib_returnFromFunction(hCPU, MPTR_NULL);
		}
		uint32 number;
		memcpy(&number, address, sizeof(number));
		auto lookup = std::make_shared<PS5Lookup>();
		lookup->reverse = true;
		lookup->node = PS5_AddressText(address);
		PS5_Ask(lookup);
		s_ps5LookupError = lookup->error == 0 ? 0 : 1;
		osLib_returnFromFunction(hCPU, lookup->error == 0 ? PS5_Hostent(lookup->name, {number}) : MPTR_NULL);
	}

	void PS5_export_getnameinfo(PPCInterpreter_t* hCPU)
	{
		ppcDefineParamStructPtr(address, wu_sockaddr, 0);
		ppcDefineParamU32(addressLen, 1);
		ppcDefineParamStr(host, 2);
		ppcDefineParamU32(hostLen, 3);
		ppcDefineParamStr(service, 4);
		ppcDefineParamU32(serviceLen, 5);
		ppcDefineParamS32(flags, 6);
		constexpr sint32 kNumericHost = 2, kNameRequired = 4; // BSD's NI_*
		if (!hCPU->gpr[3] || addressLen < sizeof(wu_sockaddr) || _swapEndianU16(address->sa_family) != WU_AF_INET)
			return osLib_returnFromFunction(hCPU, 5);
		if (hCPU->gpr[7] && serviceLen)
			snprintf(service, serviceLen, "%u", (address->sa_data[0] << 8) | address->sa_data[1]);
		if (!hCPU->gpr[5] || !hostLen)
			return osLib_returnFromFunction(hCPU, 0);
		std::string text = PS5_AddressText(address->sa_data + 2);
		if (!(flags & kNumericHost))
		{
			auto lookup = std::make_shared<PS5Lookup>();
			lookup->reverse = true;
			lookup->node = text;
			PS5_Ask(lookup);
			if (lookup->error == 0)
				text = lookup->name;
			else if (flags & kNameRequired)
				return osLib_returnFromFunction(hCPU, 8);
		}
		snprintf(host, hostLen, "%s", text.c_str());
		osLib_returnFromFunction(hCPU, 0);
	}

	CafeStaticVar<char, 64> s_ps5LookupText{s_nsysnetData};
	CafeStaticVar<uint32be> s_ps5LookupErrorGuest{s_nsysnetData};

	void PS5_export_gai_strerror(PPCInterpreter_t* hCPU)
	{
		ppcDefineParamS32(error, 0);
		static constexpr const char* kTexts[] = {"Success", "Address family for hostname not supported", "Temporary failure in name resolution",
												 "Invalid value for ai_flags", "Non-recoverable failure in name resolution", "ai_family not supported",
												 "Memory allocation failure", "No address associated with hostname", "hostname nor servname provided, or not known",
												 "servname not supported for ai_socktype", "ai_socktype not supported", "System error returned in errno"};
		strncpy(s_ps5LookupText.GetPtr(), error >= 0 && error < (sint32)std::size(kTexts) ? kTexts[error] : "Unknown error", 63);
		osLib_returnFromFunction(hCPU, s_ps5LookupText.GetMPTR());
	}

	void PS5_export_get_h_errno(PPCInterpreter_t* hCPU)
	{
		*s_ps5LookupErrorGuest.GetPtr() = (uint32)s_ps5LookupError;
		osLib_returnFromFunction(hCPU, s_ps5LookupErrorGuest.GetMPTR());
	}

	// Nothing is kept of what was asked, and groups are not joined: there is nothing to do
	void PS5_export_done(PPCInterpreter_t* hCPU) { PS5_Return(hCPU, 0); }

	void PS5_RegisterSockets()
	{
		constexpr std::pair<const char*, void (*)(PPCInterpreter_t*)> kCalls[] = {
			{"socket", PS5_export_socket},
			{"mw_socket", PS5_export_socket},
			{"shutdown", PS5_export_shutdown},
			{"socketclose", PS5_export_socketclose},
			{"socketclose_all", PS5_export_socketclose_all},
			{"setsockopt", PS5_export_setsockopt},
			{"getsockopt", PS5_export_getsockopt},
			{"bind", PS5_export_bind},
			{"listen", PS5_export_listen},
			{"accept", PS5_export_accept},
			{"connect", PS5_export_connect},
			{"send", PS5_export_send},
			{"recv", PS5_export_recv},
			{"select", PS5_export_select},
			{"getsockname", PS5_export_getsockname},
			{"getpeername", PS5_export_getpeername},
			{"recvfrom", PS5_export_recvfrom},
			{"recvfrom_ex", PS5_export_recvfrom_ex},
			{"sendto", PS5_export_sendto},
			{"sendto_multi", PS5_export_sendto_multi},
			{"sendto_multi_ex", PS5_export_sendto_multi_ex},
			{"gethostbyname", PS5_export_gethostbyname},
			{"gethostbyaddr", PS5_export_gethostbyaddr},
			{"getaddrinfo", PS5_export_getaddrinfo},
			{"freeaddrinfo", PS5_export_freeaddrinfo},
			{"getnameinfo", PS5_export_getnameinfo},
			{"gai_strerror", PS5_export_gai_strerror},
			{"get_h_errno", PS5_export_get_h_errno},
			{"clear_resolver_cache", PS5_export_done},
			{"set_multicast_state", PS5_export_done},
		};
		for (const auto& [name, call] : kCalls)
			osLib_addFunction("nsysnet", name, call);
		PS5_ForgetLookupLists();
	}
} // namespace
