// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - libc functions the title's code needs that no module the title loads exports and the
// platform layer (PS5_PayloadSDK fork, platform/include/ps5platform/libc.h) does not have yet.
// The SDK headers declare them (time.h, unistd.h, sys/socket.h) and the link fails without them:
//
//   timegm             Cemu (CafeSystem.cpp, the console clock's base)
//   pipe2              curl (socketpair.c, its wakeup pipe)
//   sendmmsg, recvmmsg OpenSSL (bss_dgram.c, datagram BIOs; Cemu does not use DTLS)
//   pathconf           libc++ (std::filesystem::current_path sizes its buffer with it); only
//                      libkernel_sys's stub defines it, a module titles do not import
//
// Each is built only on functions the SDK's libkernel stub exports (pipe, fcntl, sendmsg,
// recvmsg) and on gmtime_r, which the title's link binds to the platform layer's ps5_gmtime_r
// (PS5_Vulkan tools/radv-link.sh). They carry a ps5compat_ prefix, as the platform layer's carry
// ps5_: ps5/tools/link-title.sh binds the libc names to them and keeps them local, since a title
// that exported libc names would be refused by the title converter.
//
// They belong in the platform layer: move them there (as ps5_timegm, ps5_pipe2, ps5_sendmmsg,
// ps5_recvmmsg, ps5_pathconf) and drop this file and the bindings in link-title.sh.

#include <cerrno>
#include <cstdint>
#include <ctime>
#include <climits>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

namespace
{
	// Days since 1970-01-01 of a proleptic Gregorian date (Howard Hinnant's days_from_civil).
	int64_t DaysFromCivil(int64_t year, int64_t month, int64_t day)
	{
		year -= month <= 2;
		const int64_t era = (year >= 0 ? year : year - 399) / 400;
		const int64_t yearOfEra = year - era * 400;
		const int64_t dayOfYear = (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1;
		const int64_t dayOfEra = yearOfEra * 365 + yearOfEra / 4 - yearOfEra / 100 + dayOfYear;
		return era * 146097 + dayOfEra - 719468;
	}
}

extern "C"
{

// timegm: struct tm in UTC to seconds since the epoch, out-of-range fields carried over, and the
// struct normalised afterwards as FreeBSD's does (tm_wday and tm_yday filled in).
time_t ps5compat_timegm(struct tm* tm)
{
	if (!tm)
	{
		errno = EINVAL;
		return (time_t)-1;
	}
	int64_t year = (int64_t)tm->tm_year + 1900;
	int64_t month = tm->tm_mon; // 0-based, may be out of range
	year += month / 12;
	month %= 12;
	if (month < 0)
	{
		month += 12;
		year -= 1;
	}
	const int64_t days = DaysFromCivil(year, month + 1, 1) + (int64_t)tm->tm_mday - 1;
	const int64_t seconds = days * 86400 + (int64_t)tm->tm_hour * 3600 + (int64_t)tm->tm_min * 60 + tm->tm_sec;
	const time_t result = (time_t)seconds;
	struct tm normalised;
	if (gmtime_r(&result, &normalised))
		*tm = normalised;
	return result;
}

// pipe2: pipe, then the descriptor flags one at a time (not atomic against a concurrent exec,
// which a title never does).
int ps5compat_pipe2(int fds[2], int flags)
{
	if (flags & ~(O_CLOEXEC | O_NONBLOCK))
	{
		errno = EINVAL;
		return -1;
	}
	if (pipe(fds) != 0)
		return -1;
	for (int i = 0; i < 2; i++)
	{
		if ((flags & O_CLOEXEC) && fcntl(fds[i], F_SETFD, FD_CLOEXEC) == -1)
			goto fail;
		if (flags & O_NONBLOCK)
		{
			const int status = fcntl(fds[i], F_GETFL);
			if (status == -1 || fcntl(fds[i], F_SETFL, status | O_NONBLOCK) == -1)
				goto fail;
		}
	}
	return 0;
fail:
	{
		const int saved = errno;
		close(fds[0]);
		close(fds[1]);
		errno = saved;
	}
	return -1;
}

// sendmmsg: one sendmsg per message; stops at the first that fails and reports the count sent,
// or the error when none was.
ssize_t ps5compat_sendmmsg(int fd, struct mmsghdr* messages, size_t count, int flags)
{
	size_t sent = 0;
	for (; sent < count; sent++)
	{
		const ssize_t length = sendmsg(fd, &messages[sent].msg_hdr, flags);
		if (length < 0)
			return sent > 0 ? (ssize_t)sent : -1;
		messages[sent].msg_len = length;
	}
	return (ssize_t)sent;
}

// recvmmsg: one recvmsg per message; with MSG_WAITFORONE only the first may block. The timeout is
// not applied (FreeBSD checks it only between messages too; OpenSSL passes none).
ssize_t ps5compat_recvmmsg(int fd, struct mmsghdr* messages, size_t count, int flags, const struct timespec* timeout)
{
	(void)timeout;
	size_t received = 0;
	int messageFlags = flags & ~MSG_WAITFORONE;
	for (; received < count; received++)
	{
		const ssize_t length = recvmsg(fd, &messages[received].msg_hdr, messageFlags);
		if (length < 0)
			return received > 0 ? (ssize_t)received : -1;
		messages[received].msg_len = length;
		if (flags & MSG_WAITFORONE)
			messageFlags |= MSG_DONTWAIT;
	}
	return (ssize_t)received;
}

// pathconf: the limits of the console's file systems as FreeBSD's headers state them
// (sys/syslimits.h); the path is not looked at.
long ps5compat_pathconf(const char* path, int name)
{
	(void)path;
	switch (name)
	{
	case _PC_PATH_MAX:
		return PATH_MAX;
	case _PC_NAME_MAX:
		return NAME_MAX;
	case _PC_PIPE_BUF:
		return PIPE_BUF;
	case _PC_LINK_MAX:
		return LINK_MAX;
	default:
		errno = EINVAL;
		return -1;
	}
}

}
