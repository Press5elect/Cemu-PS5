/*
 * Cemu-PS5 - the write helper's messages (ps5/broker): what the title and the payload say to each
 * other over the connection the payload loader handed the payload.
 * SPDX-FileCopyrightText: 2026 Press5elect
 * SPDX-License-Identifier: GPL-3.0-or-later
 * Additional terms (GPL-3.0 section 7(b)): keep the attributions "OGBox by Press5elect" (this file comes
 * from OGBox, Press5elect/OGBox, ps5/broker) and "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
 *
 * The console holds a title's writes to its storage back after a burst of about 1.3 GiB
 * (PS5_PayloadSDK platform/docs/PROBE.md, "Sustained writes"); the budget is the process's. The
 * helper is a payload, a process of its own, that does the title's writes for it: OGBox measured
 * 197 MiB/s through it past 2 GiB, where its own writes had fallen to 12 to 32 MiB/s and less.
 * This is OGBox's protocol, version 1, without its benchmark (BENCH, 9, is answered ENOSYS).
 *
 * Fixed-width little-endian frames, no pointers across the socket. Every request has a sequence
 * number and gets one reply, with that number and an errno (0: done); requests on one connection are
 * carried out in the order they were sent. A request is a Request, then `size` bytes of body; a reply
 * is a Reply, then `size` bytes of body.
 *
 *   HELLO     length = the client's version          -> value = the helper's; body = a line of text
 *   OPEN      flags = OpenFlags, body = the path      -> value = a handle; body = OpenInfo
 *   WRITE     handle, offset, body = the bytes        -> value = bytes written (all, or error set)
 *   READ      handle, offset, length                  -> value = bytes read; body = them (short at EOF)
 *   TRUNCATE  handle, length                          -> (ftruncate)
 *   SYNC      handle                                  -> (fsync)
 *   CLOSE     handle
 *   UNLINK    body = the path
 *   QUIT                                              -> the helper answers, then ends
 *   COPY      handle = to, offset = to's offset, length (at most kMaxBody), body = CopyArgs
 *                                                     -> value = bytes copied (short only at from's end,
 *             or with error set)
 *
 * Paths: only under /data/, /mnt/usb<n>/ and /mnt/ext<n>/, and none with a "." or ".." part.
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace broker
{
inline constexpr std::uint32_t kMagic = 0x31524257; // "WBR1"
inline constexpr std::uint16_t kVersion = 1;
inline constexpr std::uint32_t kMaxBody = 64u << 20;      // the largest WRITE (and READ)
inline constexpr std::uint32_t kMaxPath = 1024;
inline constexpr unsigned kMaxHandles = 64;              
inline constexpr std::uint32_t kCopyChunk = 16u << 20;    // COPY's pread and pwrite, at most this a time

enum class Op : std::uint16_t
{
    hello = 1,
    open = 2,
    write = 3,
    read = 4,
    truncate = 5,
    sync = 6,
    close = 7,
    unlink = 8,
    quit = 10,
    copy = 11,
};

// The helper's own open flags (the title's and the host's O_ values differ).
enum OpenFlags : std::uint32_t
{
    open_read = 1,
    open_write = 2,
    open_create = 4,
    open_truncate = 8,
    open_direct = 16, // O_DIRECT, when the file system takes it (else opened without: Reply::flags says)
};

// OPEN's answer's body: the file opened, so the title can tell it is the one it means.
struct OpenInfo
{
    std::uint64_t dev = 0;
    std::uint64_t ino = 0;
};
static_assert(sizeof(OpenInfo) == 16);

// COPY's body: the file it reads (a handle of this connection) and where from.
struct CopyArgs
{
    std::uint32_t from = 0;
    std::uint32_t reserved = 0;
    std::uint64_t from_offset = 0;
};
static_assert(sizeof(CopyArgs) == 16);

struct Request
{
    std::uint32_t magic = kMagic;
    std::uint16_t version = kVersion;
    std::uint16_t op = 0;
    std::uint32_t seq = 0;
    std::uint32_t handle = 0;
    std::uint64_t offset = 0;
    std::uint64_t length = 0;
    std::uint32_t size = 0;  // body bytes after this
    std::uint32_t flags = 0;
};
static_assert(sizeof(Request) == 40);

struct Reply
{
    std::uint32_t magic = kMagic;
    std::uint16_t version = kVersion;
    std::uint16_t op = 0;
    std::uint32_t seq = 0;
    std::int32_t error = 0;  // an errno; 0: done
    std::uint64_t value = 0;
    std::uint32_t size = 0;  // body bytes after this
    std::uint32_t flags = 0; // OPEN: 1 when O_DIRECT is in use
};
static_assert(sizeof(Reply) == 32);

// Paths the helper accepts: under /data/, /mnt/usb<n>/ or /mnt/ext<n>/, absolute, no NUL, no empty,
// "." or ".." part, something after the prefix.
constexpr bool path_allowed(const char *path, std::size_t length) noexcept
{
    if (length < 2 || length > kMaxPath || path[0] != '/')
        return false;
    for (std::size_t i = 0; i < length; i++)
        if (path[i] == '\0')
            return false;
    std::size_t rest = 0;
    const auto starts = [&](const char *prefix) {
        std::size_t n = 0;
        while (prefix[n] != '\0')
            n++;
        if (length < n)
            return std::size_t(0);
        for (std::size_t i = 0; i < n; i++)
            if (path[i] != prefix[i])
                return std::size_t(0);
        return n;
    };
    if (const std::size_t data = starts("/data/"))
        rest = data;
    else
    {
        std::size_t n = starts("/mnt/usb");
        if (n == 0)
            n = starts("/mnt/ext");
        if (n == 0)
            return false;
        std::size_t digits = 0;
        while (n + digits < length && path[n + digits] >= '0' && path[n + digits] <= '9')
            digits++;
        if (digits == 0 || digits > 3 || n + digits >= length || path[n + digits] != '/')
            return false;
        rest = n + digits + 1;
    }
    if (rest >= length)
        return false;
    // every part from the first: not empty, not "." or ".."
    std::size_t start = 1;
    for (std::size_t i = 1; i <= length; i++)
    {
        if (i == length || path[i] == '/')
        {
            const std::size_t n = i - start;
            if (n == 0 && i != length)
                return false;
            if (n == 1 && path[start] == '.')
                return false;
            if (n == 2 && path[start] == '.' && path[start + 1] == '.')
                return false;
            start = i + 1;
        }
    }
    return path[length - 1] != '/';
}

// Both ends use this loop (the elevation helper's): TCP splits frames. false: an error or EOF.
template <typename Byte, typename Operation>
bool transfer(Byte *bytes, std::size_t size, Operation operation) noexcept
{
    while (size != 0)
    {
        const auto count = operation(bytes, size);
        if (count <= 0 || static_cast<std::size_t>(count) > size)
            return false;
        bytes += count;
        size -= static_cast<std::size_t>(count);
    }
    return true;
}
} // namespace broker
