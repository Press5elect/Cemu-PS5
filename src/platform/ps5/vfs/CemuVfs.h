// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - what Cemu's file access asks of the virtual file layer (ps5_vfs.h). A path on a network
// share (/smb/<name>/...) is not a path the system knows: std::filesystem and std::fstream fail on it.
// The few places Cemu reaches game data through (FileStream, the title list's scan, TitleInfo's
// format check, ZArchive, the host file device) ask here first when ps5::vfs::IsVirtual says so;
// every other path goes on as before. Read-only: games are read from a share, never written.
//
// Also here: a file replaced on a USB drive (exFAT) without renaming onto it (Crux2's move-aside:
// on exFAT a rename onto an existing file can report success and keep the old one).
#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

class ps5vfs_reader;
class ZArchiveReader;

namespace ps5::vfs
{
	// Whether the path is the layer's (at or under a mount point, or /smb itself). Cheap when nothing is mounted.
	bool IsVirtual(const std::filesystem::path& path);

	struct Entry
	{
		std::filesystem::path path; // the folder's path / the name
		std::string name;
		bool isDirectory = false;
		uint64_t size = 0;
	};

	// stat: false when it is not there (or the share does not answer).
	bool Stat(const std::filesystem::path& path, bool* isDirectory, uint64_t* size);
	bool Exists(const std::filesystem::path& path);
	bool IsDirectory(const std::filesystem::path& path);
	bool IsRegularFile(const std::filesystem::path& path);
	// The folder's entries (names that could lead out of it dropped by the layer); false and ec when it cannot be listed.
	bool List(const std::filesystem::path& folder, std::vector<Entry>& out, std::error_code& ec);
	// Any folder, virtual or not: its entries, the walk ending quietly where the system reports an error (a USB drive
	// pulled during the scan, a name exFAT holds that cannot be looked at) instead of throwing as a
	// std::filesystem::directory_iterator's ++ does. False and ec when the folder cannot be opened.
	bool ListFolder(const std::filesystem::path& folder, std::vector<Entry>& out, std::error_code& ec);
	// The entries by name, without regard to ASCII case: the order a disc's file table and an NTFS folder have, which
	// some titles rely on (the first entry taken as the file they opened before). The console's file systems, SMB and
	// NFS give none: libsmb2 and libnfs even turn the server's round.
	void SortByName(std::vector<Entry>& entries);
	// exists / is_directory / is_regular_file for any path (std::filesystem's with an error_code for a real one).
	bool AnyExists(const std::filesystem::path& path);
	bool AnyIsDirectory(const std::filesystem::path& path);
	bool AnyIsRegularFile(const std::filesystem::path& path);
	// A file opened for positioned reads; the name matched without regard to case when it is not there as given
	// (Cemu's findPathCI does the same for local paths). nullptr when it is not a file.
	std::unique_ptr<ps5vfs_reader> OpenReader(const std::filesystem::path& path);
	// A .wua on a share (ZArchiveReader::OpenFromCallback, ps5/patches/ZArchive). nullptr when it cannot be read.
	ZArchiveReader* OpenZArchive(const std::filesystem::path& path);
	// The whole file, for the system files picked in the settings; false when it cannot be read.
	bool ReadWholeFile(const std::filesystem::path& path, std::vector<uint8_t>& out, uint64_t maxSize);

	// Whether files under the path are replaced by moving the old one aside first (USB drives: /mnt/usbN, /mnt/extN).
	bool NeedsMoveAside(const std::filesystem::path& path);
	// `from` renamed to `to`, replacing it. On a drive NeedsMoveAside names: `to` moved to `to`.old first, `from`
	// renamed into place and checked there (it is there and `from` is gone), then .old removed, or put back on failure.
	// Elsewhere a plain rename. False with ec.
	bool ReplaceFile(const std::filesystem::path& from, const std::filesystem::path& to, std::error_code& ec);
}
