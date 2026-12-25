// Cemu-PS5 - the host tests' checks and a way to ask whether memory can be read or written.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#pragma once

#include <cerrno>
#include <cstdio>
#include <fcntl.h>
#include <unistd.h>

inline unsigned g_checks, g_failed;
#define CHECK(cond, ...)                                                                   \
	do                                                                                     \
	{                                                                                      \
		g_checks++;                                                                        \
		if (!(cond))                                                                       \
		{                                                                                  \
			g_failed++;                                                                    \
			if (g_failed <= 30)                                                            \
			{                                                                              \
				std::printf("  FAILED %s:%d: ", __FILE__, __LINE__);                       \
				std::printf(__VA_ARGS__);                                                  \
				std::printf("\n");                                                         \
			}                                                                              \
		}                                                                                  \
	} while (0)

// Without a signal handler: the kernel answers EFAULT for a buffer the process cannot use.
inline bool CanRead(const void* address)
{
	int fds[2];
	if (pipe(fds) != 0)
		return false;
	const bool ok = write(fds[1], address, 1) == 1;
	close(fds[0]);
	close(fds[1]);
	return ok;
}

inline bool CanWrite(void* address)
{
	const int fd = open("/dev/zero", O_RDONLY);
	if (fd < 0)
		return false;
	// Reading one zero byte over it would change it: keep what was there.
	unsigned char keep = 0;
	const bool readable = CanRead(address);
	if (readable)
		keep = *(volatile unsigned char*)address;
	const bool ok = read(fd, address, 1) == 1;
	if (ok)
		*(volatile unsigned char*)address = keep;
	close(fd);
	return ok;
}

inline int CheckSummary(const char* what)
{
	std::printf("%s: %u checks, %u failed\n", what, g_checks, g_failed);
	return g_failed ? 1 : 0;
}
