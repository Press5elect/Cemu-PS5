// Cemu-PS5 - a save put in place only when it reached the disk whole (src/platform/ps5/storage/SaveFile.cpp), on the PC.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// What is checked, as XMLConfig::Save uses it (src/config/XMLConfig.h's PS5 hunk): a save whose bytes
// did not all reach the disk (written to /dev/full: fflush fails) or that its writer called failed
// leaves the file there as it was and removes the temporary file; a save that worked replaces the
// file and keeps the one it replaced as <file>.bak; a rename that fails is a failed save.
#include "host_check.h"
#include "storage/SaveFile.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

#include <sys/stat.h>
#include <unistd.h>

using ps5::storage::FinishSave;

namespace
{
	std::string Read(const std::string& path)
	{
		std::ifstream in(path, std::ios::binary);
		if (!in)
			return "(none)";
		std::stringstream text;
		text << in.rdbuf();
		return text.str();
	}
	bool Exists(const std::string& path)
	{
		struct stat st;
		return stat(path.c_str(), &st) == 0;
	}
	FILE* Temporary(const std::string& path, const char* text)
	{
		FILE* file = std::fopen(path.c_str(), "wb");
		if (file)
			std::fputs(text, file);
		return file;
	}
}

int main()
{
	char folder[] = "/tmp/cemu-ps5-save-file-XXXXXX";
	CHECK(mkdtemp(folder) != nullptr, "a folder for the test");
	const std::string target = std::string(folder) + "/settings.xml";
	const std::string backup = target + ".bak";
	const std::string temporary = target + "_123.tmp";

	// The first save: no file to keep.
	CHECK(FinishSave(Temporary(temporary, "one"), true, temporary.c_str(), target.c_str()), "the first save");
	CHECK(Read(target) == "one" && !Exists(backup) && !Exists(temporary), "settings.xml is the first: %s", Read(target).c_str());
	// The second keeps the first as .bak.
	CHECK(FinishSave(Temporary(temporary, "two"), true, temporary.c_str(), target.c_str()), "the second save");
	CHECK(Read(target) == "two" && Read(backup) == "one" && !Exists(temporary), "two, and one kept: %s, %s", Read(target).c_str(),
		  Read(backup).c_str());

	// The disk is full: the bytes stay in the stream's buffer until fflush, which fails.
	{
		FILE* full = std::fopen("/dev/full", "wb");
		CHECK(full != nullptr, "/dev/full");
		FILE* placeholder = Temporary(temporary, "cut"); // the temporary file a real save would have made
		std::fclose(placeholder);
		std::string block(20000, 'x');
		std::fwrite(block.data(), 1, 100, full); // buffered: no error yet
		CHECK(!FinishSave(full, true, temporary.c_str(), target.c_str()), "a save to a full disk fails");
		CHECK(Read(target) == "two" && Read(backup) == "one" && !Exists(temporary), "the full disk: settings.xml %s, .bak %s, temporary %s",
			  Read(target).c_str(), Read(backup).c_str(), Exists(temporary) ? "left" : "removed");
	}
	// The stream's error flag (a write that failed earlier) fails the save too.
	{
		FILE* full = std::fopen("/dev/full", "wb");
		setvbuf(full, nullptr, _IONBF, 0);
		std::fputs("x", full); // unbuffered: fails now, sets the error flag
		FILE* placeholder = Temporary(temporary, "cut");
		std::fclose(placeholder);
		CHECK(!FinishSave(full, true, temporary.c_str(), target.c_str()), "a stream with its error flag set fails");
		CHECK(Read(target) == "two" && !Exists(temporary), "the error flag: settings.xml %s", Read(target).c_str());
	}
	// The writer said it failed.
	CHECK(!FinishSave(Temporary(temporary, "three"), false, temporary.c_str(), target.c_str()), "the writer's failure fails the save");
	CHECK(Read(target) == "two" && Read(backup) == "one" && !Exists(temporary), "the writer's failure: %s", Read(target).c_str());

	// The rename fails (the target's folder is not there): a failed save, the temporary file removed.
	const std::string nowhere = std::string(folder) + "/missing/settings.xml";
	CHECK(!FinishSave(Temporary(temporary, "four"), true, temporary.c_str(), nowhere.c_str()), "a rename that fails fails the save");
	CHECK(!Exists(temporary) && Read(target) == "two" && Read(backup) == "one", "the rename's failure: the temporary removed");

	CHECK(!FinishSave(nullptr, true, temporary.c_str(), target.c_str()), "no file: not saved");

	unlink(target.c_str());
	unlink(backup.c_str());
	rmdir(folder);
	return CheckSummary("save file");
}
