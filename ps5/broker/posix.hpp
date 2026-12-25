/*
 * Cemu-PS5 - the write helper's file and socket work, shared by the payload (ps5/broker/payload) and
 * the title's side (src/platform/ps5/storage/WriteHelper.cpp).
 * SPDX-FileCopyrightText: 2026 Press5elect
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Additional terms (GPL-3.0 section 7(b)): keep the attributions "OGBox by Press5elect" (this file comes
 * from OGBox, Press5elect/OGBox, ps5/broker) and "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
 *
 * POSIX only (the console's FreeBSD libc in the payload and the title; the PC test's libc).
 */
#pragma once

#include "protocol.hpp"

#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef MSG_NOSIGNAL
#define MSG_NOSIGNAL 0
#endif
#ifndef O_DIRECT
#define O_DIRECT 0
#endif

namespace broker
{
// ---- the socket

// All of it, or false (an error, EOF, or nothing for timeout_ms: errno ETIMEDOUT then).
inline bool recv_exact(int fd, void *data, std::size_t size, int timeout_ms) noexcept
{
    return transfer(static_cast<unsigned char *>(data), size, [fd, timeout_ms](unsigned char *bytes, std::size_t n) -> long {
        for (;;)
        {
            pollfd p{fd, POLLIN, 0};
            const int ready = poll(&p, 1, timeout_ms);
            if (ready < 0 && errno == EINTR)
                continue;
            if (ready == 0)
                errno = ETIMEDOUT;
            if (ready <= 0)
                return -1;
            const ssize_t got = read(fd, bytes, n);
            if (got < 0 && (errno == EINTR || errno == EAGAIN))
                continue;
            if (got == 0)
                errno = ECONNRESET;
            return static_cast<long>(got);
        }
    });
}

inline bool send_all(int fd, const void *data, std::size_t size, int timeout_ms) noexcept
{
    return transfer(static_cast<const unsigned char *>(data), size, [fd, timeout_ms](const unsigned char *bytes, std::size_t n) -> long {
        for (;;)
        {
            pollfd p{fd, POLLOUT, 0};
            const int ready = poll(&p, 1, timeout_ms);
            if (ready < 0 && errno == EINTR)
                continue;
            if (ready == 0)
                errno = ETIMEDOUT;
            if (ready <= 0)
                return -1;
            ssize_t sent = send(fd, bytes, n, MSG_NOSIGNAL);
            if (sent < 0 && errno == ENOTSOCK)
                sent = write(fd, bytes, n); // (a pipe in a test)
            if (sent < 0 && (errno == EINTR || errno == EAGAIN))
                continue;
            return static_cast<long>(sent);
        }
    });
}

// ---- files

// pwrite until all is written: a short pwrite goes on from where it stopped. cap (> 0, the PC
// test's) makes every call write at most that many bytes. 0, or the errno; *done the bytes written.
inline int pwrite_all(int fd, const void *data, std::size_t size, std::uint64_t offset, std::size_t cap,
                      std::size_t *done) noexcept
{
    const auto *bytes = static_cast<const unsigned char *>(data);
    std::size_t at = 0;
    int error = 0;
    while (at < size)
    {
        std::size_t n = size - at;
        if (cap != 0 && n > cap)
            n = cap;
        const ssize_t wrote = pwrite(fd, bytes + at, n, static_cast<off_t>(offset + at));
        if (wrote < 0 && errno == EINTR)
            continue;
        if (wrote <= 0)
        {
            error = wrote < 0 ? errno : EIO;
            break;
        }
        at += static_cast<std::size_t>(wrote);
    }
    if (done)
        *done = at;
    return error;
}

// pread until size or EOF. 0, or the errno; *done the bytes read.
inline int pread_all(int fd, void *data, std::size_t size, std::uint64_t offset, std::size_t *done) noexcept
{
    auto *bytes = static_cast<unsigned char *>(data);
    std::size_t at = 0;
    int error = 0;
    while (at < size)
    {
        const ssize_t got = pread(fd, bytes + at, size - at, static_cast<off_t>(offset + at));
        if (got < 0 && errno == EINTR)
            continue;
        if (got < 0)
            error = errno;
        if (got <= 0)
            break;
        at += static_cast<std::size_t>(got);
    }
    if (done)
        *done = at;
    return error;
}

// OpenFlags to the system's; O_DIRECT left out again when the file system refuses it (*direct
// says which). 0, or the errno.
inline int open_file(const char *path, std::uint32_t flags, int *fd, bool *direct) noexcept
{
    int mode = (flags & open_write) ? ((flags & open_read) ? O_RDWR : O_WRONLY) : O_RDONLY;
    if (flags & open_create)
        mode |= O_CREAT;
    if (flags & open_truncate)
        mode |= O_TRUNC;
    *direct = false;
    if ((flags & open_direct) && O_DIRECT != 0)
    {
        *fd = open(path, mode | O_DIRECT, 0666);
        if (*fd >= 0)
        {
            *direct = true;
            return 0;
        }
        if (errno != EINVAL)
            return errno;
    }
    *fd = open(path, mode, 0666);
    return *fd >= 0 ? 0 : errno;
}

// A write refused only because of O_DIRECT (EINVAL: its alignment): go on without it.
inline bool drop_direct(int fd) noexcept
{
    const int now = fcntl(fd, F_GETFL);
    return O_DIRECT != 0 && now >= 0 && (now & O_DIRECT) && fcntl(fd, F_SETFL, now & ~O_DIRECT) == 0;
}

inline void *aligned_buffer(std::size_t size) noexcept
{
    void *p = nullptr;
    if (posix_memalign(&p, 65536, size < 65536 ? 65536 : size) != 0)
        return nullptr;
    return p;
}
} // namespace broker
