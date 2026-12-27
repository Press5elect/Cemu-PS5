// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - files for mods/ and saves/. See Files.h.
#include "mods/Files.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

namespace ps5::mods
{
	std::string Lower(std::string s)
	{
		for (char& c : s)
			if (c >= 'A' && c <= 'Z')
				c = static_cast<char>(c + 32);
		return s;
	}

	// What a PC leaves beside the files it packs.
	bool Litter(const std::string& name)
	{
		const std::string n = Lower(name);
		return name.rfind("._", 0) == 0 || n == "__macosx" || n == ".ds_store" || n == "thumbs.db" || n == "desktop.ini";
	}

	std::string Amount(uint64_t bytes)
	{
		char text[32];
		if (bytes >= 1ull << 30)
			std::snprintf(text, sizeof(text), "%.1f GB", double(bytes) / double(1ull << 30));
		else if (bytes >= 1ull << 20)
			std::snprintf(text, sizeof(text), "%.0f MB", double(bytes) / double(1ull << 20));
		else
			std::snprintf(text, sizeof(text), "%llu KB", static_cast<unsigned long long>((bytes + 1023) / 1024));
		return text;
	}

	std::vector<std::string> Split(const std::string& path)
	{
		std::vector<std::string> parts;
		for (size_t at = 0; at <= path.size();)
		{
			const size_t slash = std::min(path.find('/', at), path.size());
			if (slash > at)
				parts.push_back(path.substr(at, slash - at));
			at = slash + 1;
		}
		return parts;
	}

	std::string Join(const std::vector<std::string>& parts, size_t from, size_t to)
	{
		std::string path;
		for (size_t i = from; i < to; ++i)
			path += (path.empty() ? "" : "/") + parts[i];
		return path;
	}

	// A name every drive takes (exFAT), and one line of mods.txt.
	std::string FolderName(std::string name)
	{
		constexpr size_t kMaxName = 100;
		for (char& c : name)
			if (static_cast<unsigned char>(c) < 32 || std::strchr("<>:\"/\\|?*", c))
				c = '_';
		if (name.size() > kMaxName)
		{
			size_t end = kMaxName;
			while (end > 0 && (static_cast<unsigned char>(name[end]) & 0xc0) == 0x80)
				--end; // not inside a character
			name.resize(end);
		}
		while (!name.empty() && (name.back() == ' ' || name.back() == '.'))
			name.pop_back();
		while (!name.empty() && (name.front() == ' ' || name.front() == '.'))
			name.erase(0, 1);
		return name.empty() ? "Mod" : name;
	}

	bool IsFolder(const std::string& path)
	{
		struct stat st;
		return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
	}

	bool MakeFolders(const std::string& path)
	{
		for (size_t at = 1; at <= path.size(); ++at)
			if (at == path.size() || path[at] == '/')
			{
				const std::string part = path.substr(0, at);
				if (!IsFolder(part) && mkdir(part.c_str(), 0777) != 0 && errno != EEXIST)
					return false;
			}
		return IsFolder(path);
	}

	// A link is taken away, not followed.
	bool RemoveAll(const std::string& path)
	{
		struct stat st;
		if (lstat(path.c_str(), &st) != 0)
			return errno == ENOENT;
		if (!S_ISDIR(st.st_mode))
			return unlink(path.c_str()) == 0;
		std::vector<std::string> names;
		if (DIR* dir = opendir(path.c_str()))
		{
			while (const dirent* e = readdir(dir))
				if (std::strcmp(e->d_name, ".") && std::strcmp(e->d_name, ".."))
					names.push_back(e->d_name);
			closedir(dir);
		}
		for (const std::string& name : names)
			RemoveAll(path + "/" + name);
		return rmdir(path.c_str()) == 0;
	}

	namespace
	{
		class HostReader final : public Reader
		{
		public:
			explicit HostReader(int fd) : m_fd(fd)
			{
				struct stat st;
				m_size = fstat(fd, &st) == 0 ? static_cast<uint64_t>(st.st_size) : 0;
			}
			~HostReader() override { close(m_fd); }
			uint64_t Size() const override { return m_size; }
			bool Read(void* out, size_t size, uint64_t offset) override
			{
				for (size_t at = 0; at < size;)
				{
					const ssize_t n = pread(m_fd, static_cast<char*>(out) + at, size - at, static_cast<off_t>(offset + at));
					if (n <= 0)
						return false;
					at += static_cast<size_t>(n);
				}
				return true;
			}

		private:
			int m_fd;
			uint64_t m_size = 0;
		};
	}

	Files HostFiles()
	{
		Files files;
		files.list = [](const std::string& path, std::vector<FileEntry>& out) {
			DIR* dir = opendir(path.c_str());
			if (!dir)
				return false;
			while (const dirent* e = readdir(dir))
			{
				struct stat st;
				if (std::strcmp(e->d_name, ".") && std::strcmp(e->d_name, "..") && stat((path + "/" + e->d_name).c_str(), &st) == 0)
					out.push_back({e->d_name, S_ISDIR(st.st_mode), S_ISDIR(st.st_mode) ? 0 : static_cast<uint64_t>(st.st_size)});
			}
			closedir(dir);
			return true;
		};
		files.open = [](const std::string& path) -> std::unique_ptr<Reader> {
			const int fd = open(path.c_str(), O_RDONLY);
			if (fd < 0)
				return nullptr;
			return std::make_unique<HostReader>(fd);
		};
		files.write = [](const char*, int fd, uint64_t offset, const void* data, size_t size) {
			for (size_t at = 0; at < size;)
			{
				const ssize_t n = pwrite(fd, static_cast<const char*>(data) + at, size - at, static_cast<off_t>(offset + at));
				if (n <= 0)
					return false;
				at += static_cast<size_t>(n);
			}
			return true;
		};
		files.replace = [](const std::string& from, const std::string& to) { return std::rename(from.c_str(), to.c_str()) == 0; };
		files.free = [](const std::string& path, uint64_t& bytes) {
			struct statvfs s;
			if (statvfs(path.c_str(), &s) != 0)
				return false;
			bytes = static_cast<uint64_t>(s.f_bavail) * static_cast<uint64_t>(s.f_frsize);
			return true;
		};
		return files;
	}
}
