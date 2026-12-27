// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - how mods/ and saves/ reach files: a mod may come from a network share, and what is written goes through
// the console's rules for writes. The console's are made in frontend/ModServices.cpp; HostFiles are the
// system's own, for the PC test.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace ps5::mods
{
	struct FileEntry
	{
		std::string name;
		bool folder = false;
		uint64_t size = 0;
	};

	class Reader
	{
	public:
		virtual ~Reader() = default;
		virtual uint64_t Size() const = 0;
		// All of `size` bytes at `offset`, or false.
		virtual bool Read(void* out, size_t size, uint64_t offset) = 0;
	};

	struct Files
	{
		// A folder's entries; false when it cannot be read.
		std::function<bool(const std::string& path, std::vector<FileEntry>& out)> list;
		std::function<std::unique_ptr<Reader>(const std::string& path)> open; // nullptr: no such file
		// `size` bytes at `offset` in `path`, which `fd` has open.
		std::function<bool(const char* path, int fd, uint64_t offset, const void* data, size_t size)> write;
		std::function<bool(const std::string& from, const std::string& to)> replace; // a file put over another
		std::function<bool(const std::string& path, uint64_t& bytes)> free;
		// What is wrong with a .cemod package that was copied, "" when it can be used for this game.
		std::function<std::string(const std::string& path, uint64_t titleId)> checkPackage;
	};
	Files HostFiles();

	std::string Lower(std::string s); // ASCII only
	// What a PC leaves beside the files it packs.
	bool Litter(const std::string& name);
	std::string Amount(uint64_t bytes); // "12 MB"
	std::vector<std::string> Split(const std::string& path);
	std::string Join(const std::vector<std::string>& parts, size_t from, size_t to);
	// A name every drive takes (exFAT), of one line.
	std::string FolderName(std::string name);
	bool IsFolder(const std::string& path);
	bool MakeFolders(const std::string& path);
	// A link is taken away, not followed.
	bool RemoveAll(const std::string& path);
}
