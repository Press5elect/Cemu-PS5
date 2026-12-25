// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the link wraps that count what the title writes (storage/WritePolicy.h).
// ps5/tools/link-title.sh passes --wrap for each name here; __real_* is the libc's.

#include "storage/WritePolicy.h"

#include <cstdarg>
#include <cstdio>
#include <cwchar>
#include <cstdint>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/uio.h>
#include <unistd.h>

extern "C"
{
	ssize_t __real_write(int fd, const void* data, size_t bytes);
	ssize_t __real_pwrite(int fd, const void* data, size_t bytes, off_t offset);
	ssize_t __real_writev(int fd, const struct iovec* parts, int count);
	size_t __real_fwrite(const void* data, size_t size, size_t count, FILE* file);
	int __real_fputs(const char* text, FILE* file);
	int __real_vfprintf(FILE* file, const char* format, va_list args);
	int __real_open(const char* path, int flags, ...);
	FILE* __real_fopen(const char* path, const char* mode);
	int __real_fputc(int c, FILE* file);
	int __real_putc_unlocked(int c, FILE* file);
	wint_t __real_fputwc(wchar_t c, FILE* file);
	int __real_close(int fd);
	int __real_socket(int domain, int type, int protocol);
	int __real_pipe(int fds[2]);
	FILE* __real_fdopen(int fd, const char* mode);
	int __real_dup(int fd);
	int __real_dup2(int fd, int to);
	int __real_fcntl(int fd, int command, ...);
	int __real_accept(int fd, struct sockaddr* address, socklen_t* length);

	// A character at a time (fmt's print, libpng's and zstd's messages, Mesa's debug output): each
	// is counted as one byte; fputwc as the bytes its UTF-8 form takes (the file's encoding is not
	// known here).
	int __wrap_fputc(int c, FILE* file)
	{
		const int result = __real_fputc(c, file);
		if (result != EOF && file && file != stdout && file != stderr)
			ps5::storage::CountWrite(fileno(file), 1);
		return result;
	}

	int __wrap_putc_unlocked(int c, FILE* file)
	{
		const int result = __real_putc_unlocked(c, file);
		if (result != EOF && file && file != stdout && file != stderr)
			ps5::storage::CountWrite(fileno(file), 1);
		return result;
	}

	wint_t __wrap_fputwc(wchar_t c, FILE* file)
	{
		const wint_t result = __real_fputwc(c, file);
		if (result != WEOF && file && file != stdout && file != stderr)
			ps5::storage::CountWrite(fileno(file), c < 0x80 ? 1 : c < 0x800 ? 2 : c < 0x10000 ? 3 : 4);
		return result;
	}

	ssize_t __wrap_write(int fd, const void* data, size_t bytes)
	{
		const ssize_t written = __real_write(fd, data, bytes);
		if (written > 0)
			ps5::storage::CountWrite(fd, static_cast<uint64_t>(written), true);
		return written;
	}

	ssize_t __wrap_pwrite(int fd, const void* data, size_t bytes, off_t offset)
	{
		const ssize_t written = __real_pwrite(fd, data, bytes, offset);
		if (written > 0)
			ps5::storage::CountWrite(fd, static_cast<uint64_t>(written), true);
		return written;
	}

	ssize_t __wrap_writev(int fd, const struct iovec* parts, int count)
	{
		const ssize_t written = __real_writev(fd, parts, count);
		if (written > 0)
			ps5::storage::CountWrite(fd, static_cast<uint64_t>(written), true);
		return written;
	}

	size_t __wrap_fwrite(const void* data, size_t size, size_t count, FILE* file)
	{
		const size_t items = __real_fwrite(data, size, count, file);
		if (items > 0 && file && file != stdout && file != stderr)
			ps5::storage::CountWrite(fileno(file), static_cast<uint64_t>(items) * size);
		return items;
	}

	int __wrap_fputs(const char* text, FILE* file)
	{
		const int result = __real_fputs(text, file);
		if (result >= 0 && text && file && file != stdout && file != stderr)
		{
			size_t n = 0;
			while (text[n])
				n++;
			ps5::storage::CountWrite(fileno(file), n);
		}
		return result;
	}

	int __wrap_vfprintf(FILE* file, const char* format, va_list args)
	{
		const int written = __real_vfprintf(file, format, args);
		if (written > 0 && file && file != stdout && file != stderr)
			ps5::storage::CountWrite(fileno(file), static_cast<uint64_t>(written));
		return written;
	}

	int __wrap_fprintf(FILE* file, const char* format, ...)
	{
		va_list args;
		va_start(args, format);
		const int written = __wrap_vfprintf(file, format, args);
		va_end(args);
		return written;
	}

	int __wrap_open(const char* path, int flags, ...)
	{
		int mode = 0;
		if (flags & O_CREAT)
		{
			va_list args;
			va_start(args, flags);
			mode = va_arg(args, int);
			va_end(args);
		}
		const int fd = __real_open(path, flags, mode);
		if (fd >= 0 && (flags & (O_WRONLY | O_RDWR)))
			ps5::storage::NoteOpen(fd, path);
		else if (fd >= 0)
			ps5::storage::NoteClosed(fd); // read only: nothing written through it, nothing known of the last holder kept
		return fd;
	}

	// What the count knew of a descriptor is forgotten when it is closed, and set again when a file, a
	// socket, a pipe or a duplicate takes its number. fclose closes a FILE's descriptor inside libc,
	// and it cannot be wrapped here (PS5_Vulkan's link recipe wraps it for the platform's memory
	// streams): a number a FILE had is marked as the FILE's (storage/WritePolicy.h), and a write
	// through the bare number finds it again.
	int __wrap_close(int fd)
	{
		ps5::storage::NoteClosed(fd);
		return __real_close(fd);
	}

	FILE* __wrap_fdopen(int fd, const char* mode)
	{
		FILE* file = __real_fdopen(fd, mode);
		if (file)
			ps5::storage::NoteFileOnDescriptor(fd);
		return file;
	}

	// A duplicate is the same file: it takes what is known of the original.
	int __wrap_dup(int fd)
	{
		const int copy = __real_dup(fd);
		if (copy >= 0)
			ps5::storage::NoteDuplicate(fd, copy);
		return copy;
	}

	int __wrap_dup2(int fd, int to)
	{
		const int copy = __real_dup2(fd, to);
		if (copy >= 0 && copy != fd)
			ps5::storage::NoteDuplicate(fd, copy);
		return copy;
	}

	int __wrap_fcntl(int fd, int command, ...)
	{
		va_list args;
		va_start(args, command);
		const intptr_t argument = va_arg(args, intptr_t); // an int or a pointer, as libc's own fcntl reads it
		va_end(args);
		const int result = __real_fcntl(fd, command, argument);
		if (result >= 0 && (command == F_DUPFD || command == F_DUPFD_CLOEXEC))
			ps5::storage::NoteDuplicate(fd, result);
		return result;
	}

	int __wrap_accept(int fd, struct sockaddr* address, socklen_t* length)
	{
		const int connection = __real_accept(fd, address, length);
		ps5::storage::NoteClosed(connection);
		return connection;
	}

	int __wrap_socket(int domain, int type, int protocol)
	{
		const int fd = __real_socket(domain, type, protocol);
		ps5::storage::NoteClosed(fd);
		return fd;
	}

	int __wrap_pipe(int fds[2])
	{
		const int result = __real_pipe(fds);
		if (result == 0)
		{
			ps5::storage::NoteClosed(fds[0]);
			ps5::storage::NoteClosed(fds[1]);
		}
		return result;
	}

	FILE* __wrap_fopen(const char* path, const char* mode)
	{
		FILE* file = __real_fopen(path, mode);
		if (file && mode && (mode[0] == 'w' || mode[0] == 'a' || (mode[0] && mode[1] == '+') || (mode[0] && mode[1] && mode[2] == '+')))
			ps5::storage::NoteOpen(fileno(file), path, true);
		else if (file)
			ps5::storage::NoteClosed(fileno(file));
		return file;
	}
}
