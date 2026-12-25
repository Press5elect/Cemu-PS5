// Cemu-PS5 - the count of what the title writes (src/platform/ps5/storage/WritePolicy.cpp), on the PC.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// What is checked: each file the title writes is put with its writer by its path (the boot log,
// settings, the title list cache, caches, mlc01, keys.txt, the driver's shader cache, diagnostics); bytes written to a regular file are
// counted under the writer its descriptor was opened for; a pipe and standard error are not storage;
// a descriptor's kind is found once and forgotten when it is closed.
#include "host_check.h"
#include "storage/WritePolicy.h"

#include <cstdlib>
#include <fcntl.h>
#include <string>
#include <unistd.h>

using namespace ps5::storage;

int main()
{
	const struct
	{
		const char* path;
		Writer writer;
	} cases[] = {
		{"/data/homebrew/PPSA99250/cemu-boot.log", Writer::BootLog},
		{"/app0/cemu-boot.previous.log", Writer::BootLog},
		{"/data/cemu/config/settings.xml", Writer::Settings},
		{"/data/cemu/config/settings.xml_123.tmp", Writer::Settings},
		{"/data/cemu/config/settings.xml_7.tmp", Writer::Settings},
		{"/data/cemu/title_list_cache.xml__tmp", Writer::TitleList},
		{"/data/cemu/config/controllerProfiles/controller0.xml_42.tmp", Writer::Settings},
		{"/data/cemu/games/notes_.tmp", Writer::Other},
		{"/data/cemu/games/x.tmp", Writer::Other},
		{"/data/cemu/config/controllerProfiles/controller0.xml", Writer::Settings},
		{"/data/cemu/network_services.xml", Writer::Settings},
		{"/data/cemu/title_list_cache.xml", Writer::TitleList},
		{"/data/cemu/cache/shaderCache/transferable/0005000010101c00_shaders.bin", Writer::Cache},
		{"/data/cemu/mlc01/usr/save/00050000/10101c00/user/80000001/game.sav", Writer::Saves},
		{"/data/cemu/mlc01/sys/title/0005001b/1005c000/content/language.txt", Writer::Saves},
		{"/data/cemu/keys.txt", Writer::Keys},
		{"/data/cemu/cache/radv/mesa_shader_cache_db/mesa_cache.db", Writer::DriverCache},
		{"/data/cemu/cache/radv/mesa_shader_cache_db/mesa_cache.idx", Writer::DriverCache},
		{"/data/cemu/cache/shaderCache/driver/vk/0000000000000000.bin", Writer::Cache},
		{"/data/homebrew/PPSA99250/capabilities.txt", Writer::Diagnostics},
		{"/data/homebrew/PPSA99250/cemu-screenshot.png", Writer::Diagnostics},
		{"/data/cemu/games/readme.txt", Writer::Other},
		{nullptr, Writer::Other},
	};
	for (const auto& c : cases)
		CHECK(Classify(c.path) == c.writer, "%s: %s, not %s", c.path ? c.path : "(null)", WriterName(Classify(c.path)), WriterName(c.writer));

	char folder[] = "/tmp/cemu-ps5-write-policy-XXXXXX";
	CHECK(mkdtemp(folder) != nullptr, "a folder for the test");
	const std::string settings = std::string(folder) + "/settings.xml";
	const int fd = open(settings.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
	NoteOpen(fd, settings.c_str());
	CountWrite(fd, 1000);
	CountWrite(fd, 24);
	CHECK(BytesWritten(Writer::Settings) == 1024, "settings: %llu", (unsigned long long)BytesWritten(Writer::Settings));

	int fds[2];
	CHECK(pipe(fds) == 0, "a pipe");
	NoteOpen(fds[1], "/data/cemu/keys.txt");
	CountWrite(fds[1], 4096);
	CountWrite(2, 4096);
	CHECK(BytesWritten(Writer::Keys) == 0, "a pipe is not storage");
	CHECK(BytesWritten() == 1024, "in all: %llu", (unsigned long long)BytesWritten());
	close(fds[0]);
	close(fds[1]);

	// A descriptor not seen opening: its kind is found at its first write (a regular file counts as
	// "other"; a pipe does not count).
	const std::string other = std::string(folder) + "/other.bin";
	const int unseen = open(other.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
	CountWrite(unseen, 10);
	CountWrite(unseen, 6);
	CHECK(BytesWritten(Writer::Other) == 16, "a file not seen opening: %llu", (unsigned long long)BytesWritten(Writer::Other));
	CHECK(pipe(fds) == 0, "a second pipe");
	CountWrite(fds[1], 100);
	CHECK(BytesWritten() == 1040, "a pipe not seen opening is not storage: %llu", (unsigned long long)BytesWritten());

	// What was known is forgotten when the descriptor is closed: the same number as a pipe is not storage.
	NoteClosed(fd);
	close(fd);
	NoteClosed(fds[0]);
	NoteClosed(fds[1]);
	close(fds[0]);
	close(fds[1]);
	CHECK(pipe(fds) == 0, "a third pipe");
	CHECK(fds[0] == fd || fds[1] == fd, "the pipe takes the settings file's number (%d; %d, %d)", fd, fds[0], fds[1]);
	CountWrite(fd, 4096);
	CHECK(BytesWritten(Writer::Settings) == 1024, "a closed file's number reused by a pipe: settings %llu",
		  (unsigned long long)BytesWritten(Writer::Settings));
	close(fds[0]);
	close(fds[1]);
	NoteClosed(unseen);
	close(unseen);
	unlink(other.c_str());
	unlink(settings.c_str());
	rmdir(folder);
	return CheckSummary("write policy");
}
