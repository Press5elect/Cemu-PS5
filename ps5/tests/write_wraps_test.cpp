// Cemu-PS5 - the link wraps of the write count (src/platform/ps5/storage/WriteWraps.cpp), on the PC.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Linked with the title's --wrap list (ps5/tools/link-title.sh; fclose is not in it, as in the
// title, where RADV's recipe wraps it). What is checked: a descriptor number used again never carries
// what was known of the file that had it before. A FILE closed by fclose (unseen) whose number is
// taken by a descriptor made without a wrap (openat or socketpair through syscall, as mkstemp or openat
// are on the console) and written bare; a FILE made on such a number (fdopen); a read-only open on a
// number a file closed without a wrap had; accept on such a number. A duplicate (dup, dup2, fcntl
// F_DUPFD) counts as its original's file.
#include "host_check.h"
#include "storage/WritePolicy.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <sys/un.h>
#include <unistd.h>

using namespace ps5::storage;

namespace
{
	// A descriptor made and closed where no wrap sees it (on the console: mkstemp, openat, libc's own close).
	int UnseenOpen(const std::string& path)
	{
		return static_cast<int>(syscall(SYS_openat, AT_FDCWD, path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666));
	}
	void UnseenClose(int fd)
	{
		syscall(SYS_close, fd);
	}
	unsigned long long Bytes(Writer writer)
	{
		return static_cast<unsigned long long>(BytesWritten(writer));
	}
}

int main()
{
	char folder[] = "/tmp/cemu-ps5-write-wraps-XXXXXX";
	CHECK(mkdtemp(folder) != nullptr, "a folder for the test");
	const std::string settings = std::string(folder) + "/settings.xml";
	const std::string keys = std::string(folder) + "/keys.txt";
	const std::string other = std::string(folder) + "/other.bin";
	char data[4096] = {};

	// fopen, fwrite, fclose (fclose unseen): the number then taken by a file opened without a wrap.
	FILE* file = std::fopen(settings.c_str(), "w");
	CHECK(file != nullptr, "settings.xml opened");
	const int number = fileno(file);
	std::fwrite(data, 1, 100, file);
	std::fclose(file);
	CHECK(Bytes(Writer::Settings) == 100, "settings through a FILE: %llu", Bytes(Writer::Settings));
	int fd = UnseenOpen(other);
	CHECK(fd == number, "the unseen open takes the FILE's number (%d, %d)", fd, number);
	CHECK(write(fd, data, 50) == 50, "a bare write");
	CHECK(Bytes(Writer::Settings) == 100, "a bare write through a closed FILE's number is not settings: %llu", Bytes(Writer::Settings));
	CHECK(Bytes(Writer::Other) == 50, "it is the new file's (other): %llu", Bytes(Writer::Other));
	close(fd);

	// The same with a socket pair made without a wrap: not storage.
	file = std::fopen(keys.c_str(), "w");
	CHECK(file && fileno(file) == number, "keys.txt opened at the same number");
	std::fwrite(data, 1, 10, file);
	std::fclose(file);
	int pair[2];
	CHECK(syscall(SYS_socketpair, AF_UNIX, SOCK_STREAM, 0, pair) == 0 && pair[0] == number, "an unseen socket pair at the number (%d)", pair[0]);
	const unsigned long long before = static_cast<unsigned long long>(BytesWritten());
	CHECK(write(pair[0], data, 1000) == 1000, "written to the socket");
	CHECK(Bytes(Writer::Keys) == 10, "keys.txt: %llu", Bytes(Writer::Keys));
	CHECK(static_cast<unsigned long long>(BytesWritten()) == before, "the socket is not storage");
	UnseenClose(pair[0]);
	UnseenClose(pair[1]);

	// fdopen on a number a closed FILE had: the new FILE's bytes are its own file's.
	file = std::fopen(settings.c_str(), "w");
	CHECK(file && fileno(file) == number, "settings.xml opened again at the number");
	std::fclose(file);
	fd = UnseenOpen(other);
	FILE* adopted = fdopen(fd, "w");
	CHECK(adopted != nullptr && fd == number, "fdopen at the number (%d)", fd);
	std::fwrite(data, 1, 7, adopted);
	std::fflush(adopted);
	CHECK(Bytes(Writer::Settings) == 100, "fdopen's FILE is not settings: %llu", Bytes(Writer::Settings));
	CHECK(Bytes(Writer::Other) == 57, "it is other: %llu", Bytes(Writer::Other));
	std::fclose(adopted);

	// A read-only open forgets what the number's last holder was (a file closed without a wrap).
	fd = open(settings.c_str(), O_WRONLY | O_TRUNC);
	CHECK(fd == number, "settings.xml opened bare at the number");
	UnseenClose(fd);
	fd = open(settings.c_str(), O_RDONLY);
	CHECK(fd == number, "read only at the number");
	UnseenClose(fd);
	fd = UnseenOpen(other);
	CHECK(write(fd, data, 3) == 3, "a bare write");
	CHECK(Bytes(Writer::Settings) == 100 && Bytes(Writer::Other) == 60, "after a read-only open: settings %llu, other %llu",
		  Bytes(Writer::Settings), Bytes(Writer::Other));
	close(fd);

	// accept on a number a file closed without a wrap had: a socket, not storage.
	const std::string socketPath = std::string(folder) + "/s";
	const int listener = socket(AF_UNIX, SOCK_STREAM, 0);
	sockaddr_un address{};
	address.sun_family = AF_UNIX;
	std::snprintf(address.sun_path, sizeof(address.sun_path), "%s", socketPath.c_str());
	CHECK(bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0 && listen(listener, 1) == 0, "a listening socket");
	const int client = socket(AF_UNIX, SOCK_STREAM, 0);
	CHECK(connect(client, reinterpret_cast<sockaddr*>(&address), sizeof(address)) == 0, "connected");
	fd = open(settings.c_str(), O_WRONLY | O_TRUNC);
	const int stale = fd;
	UnseenClose(fd);
	const int connection = accept(listener, nullptr, nullptr);
	CHECK(connection == stale, "accept at the number a file had (%d, %d)", connection, stale);
	const unsigned long long beforeSocket = static_cast<unsigned long long>(BytesWritten());
	CHECK(write(connection, data, 64) == 64, "written to the connection");
	CHECK(static_cast<unsigned long long>(BytesWritten()) == beforeSocket, "a connection is not storage");
	close(connection);
	close(client);
	close(listener);

	// Duplicates count as the original's file.
	fd = open(keys.c_str(), O_WRONLY | O_APPEND);
	const int copy = dup(fd);
	CHECK(write(copy, data, 5) == 5, "through dup");
	CHECK(dup2(fd, 100) == 100 && write(100, data, 5) == 5, "through dup2");
	const int above = fcntl(fd, F_DUPFD, 200);
	CHECK(above >= 200 && write(above, data, 5) == 5, "through fcntl F_DUPFD");
	const int cloexec = fcntl(fd, F_DUPFD_CLOEXEC, 300);
	CHECK(cloexec >= 300 && write(cloexec, data, 5) == 5, "through fcntl F_DUPFD_CLOEXEC");
	CHECK(fcntl(fd, F_GETFL) & O_APPEND, "fcntl's other commands answer as before");
	CHECK(Bytes(Writer::Keys) == 30, "duplicates of keys.txt: %llu", Bytes(Writer::Keys));
	// dup2 over a number a FILE had: the copy's file.
	file = std::fopen(settings.c_str(), "w");
	const int fileNumber = fileno(file);
	std::fclose(file);
	CHECK(dup2(fd, fileNumber) == fileNumber && write(fileNumber, data, 1) == 1, "dup2 over a closed FILE's number");
	CHECK(Bytes(Writer::Keys) == 31 && Bytes(Writer::Settings) == 100, "keys %llu, settings %llu", Bytes(Writer::Keys), Bytes(Writer::Settings));
	for (int n : {fd, copy, 100, above, cloexec, fileNumber})
		close(n);

	unlink(socketPath.c_str());
	unlink(settings.c_str());
	unlink(keys.c_str());
	unlink(other.c_str());
	rmdir(folder);
	return CheckSummary("write wraps");
}
