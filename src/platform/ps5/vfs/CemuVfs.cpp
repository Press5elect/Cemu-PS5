// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Cemu's file access on the virtual file layer (CemuVfs.h).
#include "CemuVfs.h"
#include "ps5_vfs.h"

#include <zarchive/zarchivereader.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <sys/stat.h>

namespace ps5::vfs
{
	namespace
	{
		std::string Utf8(const std::filesystem::path& path)
		{
			const auto u8 = path.generic_u8string();
			return std::string(reinterpret_cast<const char*>(u8.data()), u8.size());
		}

		bool EqualNoCase(std::string_view a, std::string_view b)
		{
			if (a.size() != b.size())
				return false;
			for (size_t i = 0; i < a.size(); ++i)
				if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
					return false;
			return true;
		}

		// The path with each part that is not there as written replaced by a name in its folder that differs
		// only in case (an NFS export is case-sensitive; a title's files are asked for in the case the game uses).
		std::string FindNoCase(const std::string& path)
		{
			struct stat st{};
			if (ps5vfs_stat(path.c_str(), &st) == 0)
				return path;
			const size_t slash = path.find_last_of('/');
			if (slash == std::string::npos || slash == 0)
				return path;
			std::string parent = path.substr(0, slash);
			const std::string name = path.substr(slash + 1);
			if (ps5vfs_stat(parent.c_str(), &st) != 0)
				parent = FindNoCase(parent);
			ps5vfs_dir* dir = ps5vfs_opendir(parent.c_str());
			if (!dir)
				return path;
			std::string found;
			ps5vfs_dirent entry{};
			while (ps5vfs_readdir(dir, &entry) == 1)
			{
				if (EqualNoCase(entry.name, name))
				{
					found = entry.name;
					break;
				}
			}
			ps5vfs_closedir(dir);
			return parent + "/" + (found.empty() ? name : found);
		}
	}

	bool IsVirtual(const std::filesystem::path& path)
	{
		return ps5vfs_is_virtual(Utf8(path).c_str()) != 0;
	}

	bool Stat(const std::filesystem::path& path, bool* isDirectory, uint64_t* size)
	{
		struct stat st{};
		if (ps5vfs_stat(Utf8(path).c_str(), &st) != 0)
			return false;
		if (isDirectory)
			*isDirectory = S_ISDIR(st.st_mode);
		if (size)
			*size = static_cast<uint64_t>(st.st_size);
		return true;
	}

	bool Exists(const std::filesystem::path& path)
	{
		return Stat(path, nullptr, nullptr);
	}

	bool IsDirectory(const std::filesystem::path& path)
	{
		bool dir = false;
		return Stat(path, &dir, nullptr) && dir;
	}

	bool IsRegularFile(const std::filesystem::path& path)
	{
		bool dir = true;
		return Stat(path, &dir, nullptr) && !dir;
	}

	bool List(const std::filesystem::path& folder, std::vector<Entry>& out, std::error_code& ec)
	{
		out.clear();
		ec.clear();
		ps5vfs_dir* dir = ps5vfs_opendir(Utf8(folder).c_str());
		if (!dir)
		{
			ec = std::error_code(errno ? errno : ENOENT, std::generic_category());
			return false;
		}
		ps5vfs_dirent entry{};
		while (ps5vfs_readdir(dir, &entry) == 1)
		{
			Entry e;
			e.name = entry.name;
			e.path = folder / std::filesystem::path(reinterpret_cast<const char8_t*>(entry.name));
			e.isDirectory = entry.is_directory != 0;
			e.size = entry.size > 0 ? static_cast<uint64_t>(entry.size) : 0;
			out.push_back(std::move(e));
		}
		ps5vfs_closedir(dir);
		return true;
	}

	bool ListFolder(const std::filesystem::path& folder, std::vector<Entry>& out, std::error_code& ec)
	{
		if (IsVirtual(folder))
			return List(folder, out, ec);
		out.clear();
		ec.clear();
		std::filesystem::directory_iterator it(folder, ec), end;
		if (ec)
			return false;
		while (it != end)
		{
			std::error_code entryEc;
			Entry e;
			e.path = it->path();
			const auto name = e.path.filename().u8string();
			e.name.assign(reinterpret_cast<const char*>(name.data()), name.size());
			e.isDirectory = it->is_directory(entryEc);
			if (!e.isDirectory)
			{
				const bool regular = it->is_regular_file(entryEc);
				const uintmax_t size = regular ? it->file_size(entryEc) : 0;
				e.size = entryEc ? 0 : static_cast<uint64_t>(size);
				if (regular)
					out.push_back(std::move(e));
			}
			else
				out.push_back(std::move(e));
			it.increment(entryEc);
			if (entryEc)
				break;
		}
		return true;
	}

	void SortByName(std::vector<Entry>& entries)
	{
		// capitals, as NTFS compares: "_" comes after the letters
		const auto upper = [](char c) { return static_cast<unsigned char>(c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c); };
		std::sort(entries.begin(), entries.end(), [&](const Entry& a, const Entry& b) {
			const size_t common = std::min(a.name.size(), b.name.size());
			for (size_t i = 0; i < common; i++)
			{
				if (upper(a.name[i]) != upper(b.name[i]))
					return upper(a.name[i]) < upper(b.name[i]);
			}
			if (a.name.size() != b.name.size())
				return a.name.size() < b.name.size();
			return a.name < b.name;
		});
	}

	bool AnyExists(const std::filesystem::path& path)
	{
		if (IsVirtual(path))
			return Exists(path);
		std::error_code ec;
		return std::filesystem::exists(path, ec);
	}

	bool AnyIsDirectory(const std::filesystem::path& path)
	{
		if (IsVirtual(path))
			return IsDirectory(path);
		std::error_code ec;
		return std::filesystem::is_directory(path, ec);
	}

	bool AnyIsRegularFile(const std::filesystem::path& path)
	{
		if (IsVirtual(path))
			return IsRegularFile(path);
		std::error_code ec;
		return std::filesystem::is_regular_file(path, ec);
	}

	std::unique_ptr<ps5vfs_reader> OpenReader(const std::filesystem::path& path)
	{
		const std::string p = Utf8(path);
		std::unique_ptr<ps5vfs_reader> reader = ps5vfs_open_reader(p.c_str());
		if (!reader && errno == ENOENT)
		{
			const std::string other = FindNoCase(p);
			if (other != p)
				reader = ps5vfs_open_reader(other.c_str());
		}
		return reader;
	}

	ZArchiveReader* OpenZArchive(const std::filesystem::path& path)
	{
		std::shared_ptr<ps5vfs_reader> reader = OpenReader(path);
		if (!reader || reader->size() <= 0)
			return nullptr;
		return ZArchiveReader::OpenFromCallback(static_cast<uint64_t>(reader->size()), [reader](uint64_t offset, void* buffer, uint32_t size) {
			return reader->read_at(buffer, size, offset) == static_cast<int64_t>(size);
		});
	}

	bool ReadWholeFile(const std::filesystem::path& path, std::vector<uint8_t>& out, uint64_t maxSize)
	{
		out.clear();
		if (IsVirtual(path))
		{
			std::unique_ptr<ps5vfs_reader> reader = OpenReader(path);
			if (!reader || reader->size() < 0 || static_cast<uint64_t>(reader->size()) > maxSize)
				return false;
			out.resize(static_cast<size_t>(reader->size()));
			return out.empty() || reader->read_at(out.data(), out.size(), 0) == static_cast<int64_t>(out.size());
		}
		FILE* f = std::fopen(Utf8(path).c_str(), "rb");
		if (!f)
			return false;
		struct stat st{};
		if (fstat(fileno(f), &st) != 0 || !S_ISREG(st.st_mode) || static_cast<uint64_t>(st.st_size) > maxSize)
		{
			std::fclose(f);
			return false;
		}
		out.resize(static_cast<size_t>(st.st_size));
		const bool ok = out.empty() || std::fread(out.data(), 1, out.size(), f) == out.size();
		std::fclose(f);
		return ok;
	}

	bool NeedsMoveAside(const std::filesystem::path& path)
	{
		const std::string p = Utf8(path);
		return p.rfind("/mnt/usb", 0) == 0 || p.rfind("/mnt/ext", 0) == 0;
	}

	bool ReplaceFile(const std::filesystem::path& from, const std::filesystem::path& to, std::error_code& ec)
	{
		ec.clear();
		if (!NeedsMoveAside(to))
		{
			std::filesystem::rename(from, to, ec);
			return !ec;
		}
		const std::string src = Utf8(from), dst = Utf8(to), old = dst + ".old";
		struct stat st{};
		if (::stat(src.c_str(), &st) != 0)
		{
			ec = std::error_code(errno, std::generic_category());
			return false;
		}
		const off_t size = st.st_size;
		// a leftover .old goes only when the file is there; when the last run ended between the two renames, .old
		// is the only copy and is put back first
		if (::stat(dst.c_str(), &st) == 0)
			std::remove(old.c_str());
		else
			std::rename(old.c_str(), dst.c_str());
		bool aside = false;
		if (std::rename(dst.c_str(), old.c_str()) == 0)
			aside = true;
		else if (errno != ENOENT)
		{
			ec = std::error_code(errno, std::generic_category());
			return false;
		}
		int why = 0;
		if (std::rename(src.c_str(), dst.c_str()) != 0)
			why = errno;
		else if (::stat(src.c_str(), &st) == 0 || ::stat(dst.c_str(), &st) != 0 || st.st_size != size)
			why = EIO; // the rename reported success but did not happen
		if (why == 0)
		{
			if (aside)
				std::remove(old.c_str());
			return true;
		}
		if (aside)
		{
			std::remove(dst.c_str());
			std::rename(old.c_str(), dst.c_str());
		}
		ec = std::error_code(why, std::generic_category());
		return false;
	}
}
