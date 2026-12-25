// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the virtual file layer on the PC (memory backend): mounts, positioned reads through
// ps5vfs_reader, a listing read with opendir/readdir, names that would lead out of a share dropped,
// a whole file written and read back, and the report line. No network: the memory backend stands in
// for a share. Run by ps5/tests/run-host-tests.sh.
#include "ps5_vfs.h"
#include "ps5_vfs_internal.h"

#include "../host_check.h"

#include <cstring>
#include <string>
#include <vector>

using namespace ps5vfs;

static std::string MakeData(size_t n)
{
	std::string s;
	s.reserve(n);
	for (size_t i = 0; i < n; i++)
		s.push_back(static_cast<char>((i * 2654435761u) >> 13));
	return s;
}

int main()
{
	// a share with a small file, a large file (past the reader's 256 KiB block), and a nested folder
	const std::string small = "hello world";
	const std::string big = MakeData(900 * 1024);
	Mount("/smb/nas", CreateMemoryBackend({
		{"readme.txt", small},
		{"game.wud", big},
		{"sub/deep.bin", MakeData(4096)},
	}));

	CHECK(ps5vfs_is_virtual("/smb/nas/readme.txt") == 1, "a file on the mount is virtual");
	CHECK(ps5vfs_is_virtual("/smb") == 1, "the parent of the mounts is virtual");
	CHECK(ps5vfs_is_virtual("/data/cemu/keys.txt") == 0, "a real path is not virtual");

	// a positioned read of the small file
	{
		std::unique_ptr<ps5vfs_reader> r = ps5vfs_open_reader("/smb/nas/readme.txt");
		CHECK(r != nullptr, "the small file opens");
		if (r)
		{
			CHECK(r->size() == (int64_t)small.size(), "its size is right");
			char buf[32] = {};
			CHECK(r->read_at(buf, 5, 6) == 5, "a read inside it returns the count");
			CHECK(std::memcmp(buf, "world", 5) == 0, "the bytes at the offset are right");
			CHECK(r->read_at(buf, 32, small.size()) == 0, "a read at the end returns zero");
		}
	}

	// the large file read in pieces that cross block boundaries, compared with the source
	{
		std::unique_ptr<ps5vfs_reader> r = ps5vfs_open_reader("/smb/nas/game.wud");
		CHECK(r != nullptr && r->size() == (int64_t)big.size(), "the large file opens with the right size");
		if (r)
		{
			bool same = true;
			const uint64_t offsets[] = {0, 1000, 256 * 1024 - 10, 256 * 1024, 512 * 1024 + 7, big.size() - 100};
			for (uint64_t off : offsets)
			{
				char buf[600] = {};
				const uint64_t want = std::min<uint64_t>(600, big.size() - off);
				const int64_t got = r->read_at(buf, want, off);
				if (got != (int64_t)want || std::memcmp(buf, big.data() + off, want) != 0)
					same = false;
			}
			CHECK(same, "every positioned read of the large file matches the source");
		}
	}

	// a folder listed with opendir/readdir
	{
		ps5vfs_dir* dir = ps5vfs_opendir("/smb/nas");
		CHECK(dir != nullptr, "the share's root lists");
		int files = 0, dirs = 0;
		ps5vfs_dirent e{};
		while (dir && ps5vfs_readdir(dir, &e) == 1)
		{
			if (e.is_directory)
				dirs++;
			else
				files++;
		}
		if (dir)
			ps5vfs_closedir(dir);
		CHECK(files == 2 && dirs == 1, "two files and one folder (got %d files, %d dirs)", files, dirs);
	}

	// /smb itself lists the mounts
	{
		ps5vfs_dir* dir = ps5vfs_opendir("/smb");
		int count = 0;
		ps5vfs_dirent e{};
		std::string name;
		while (dir && ps5vfs_readdir(dir, &e) == 1)
		{
			count++;
			name = e.name;
		}
		if (dir)
			ps5vfs_closedir(dir);
		CHECK(count == 1 && name == "nas", "the mounts show as one folder \"nas\"");
	}

	// a name that would lead out of a share is dropped (the layer filters opendir entries)
	{
		Mount("/smb/evil", CreateMemoryBackend({
			{"ok.txt", "x"},
			{"../escape", "y"},
			{"a/b", "z"},
		}));
		ps5vfs_dir* dir = ps5vfs_opendir("/smb/evil");
		bool sawEscape = false, sawOk = false;
		ps5vfs_dirent e{};
		while (dir && ps5vfs_readdir(dir, &e) == 1)
		{
			if (std::string(e.name) == "ok.txt")
				sawOk = true;
			if (std::strstr(e.name, "..") || std::strchr(e.name, '/'))
				sawEscape = true;
		}
		if (dir)
			ps5vfs_closedir(dir);
		CHECK(sawOk && !sawEscape, "the normal name is listed and the escaping one dropped");
	}

	// a file that is not there: nullptr with ENOENT
	{
		errno = 0;
		std::unique_ptr<ps5vfs_reader> r = ps5vfs_open_reader("/smb/nas/missing");
		CHECK(r == nullptr && errno == ENOENT, "a missing file is ENOENT");
		errno = 0;
		r = ps5vfs_open_reader("/smb/nas/sub");
		CHECK(r == nullptr && errno == EISDIR, "a folder opened as a reader is EISDIR");
	}

	// the report line names the mounts and the bytes read
	{
		const std::string report = ps5vfs_report();
		CHECK(report.find("mount") != std::string::npos, "the report names the mounts: %s", report.c_str());
		CHECK(report.find("MiB read") != std::string::npos, "the report names the bytes read: %s", report.c_str());
	}

	// the listing cache: a stored listing is found until it is cleared
	{
		ListingCache cache;
		std::vector<Entry> got;
		CHECK(!cache.Find("x", &got), "nothing is cached at the start");
		cache.Store("x", {Entry{"a", false, 10, 0}, Entry{"b", true, 0, 0}});
		CHECK(cache.Find("x", &got) && got.size() == 2, "the stored listing is found");
		Entry entry;
		bool missing = false;
		CHECK(cache.FindEntry("x/a", &entry, &missing) && !entry.is_directory && entry.size == 10, "an entry in it is found");
		CHECK(!cache.FindEntry("x/c", &entry, &missing) && missing, "a name not in the listing is known missing");
		cache.Clear();
		CHECK(!cache.Find("x", &got), "after Clear nothing is cached");
	}

	std::printf("vfs: %u checks, %u failed\n", g_checks, g_failed);
	return g_failed ? 1 : 0;
}
