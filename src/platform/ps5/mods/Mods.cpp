// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a game's mods. See Mods.h.
#include "mods/Mods.h"

#include "mods/ZipFile.h"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <unordered_map>

#include <dirent.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

namespace ps5::mods
{
	namespace
	{
		constexpr int kMaxDepth = 16;	 // folders below a mod's content
		constexpr int kMaxAbove = 8;	 // folders above it, in what is added
		constexpr size_t kMaxName = 100; // a mod's name
		constexpr uint64_t kMaxPackage = 97ull << 20; // a .cemod file

		std::string Lower(std::string s)
		{
			for (char& c : s)
				if (c >= 'A' && c <= 'Z')
					c = static_cast<char>(c + 32);
			return s;
		}

		// content, aoc or code, in any case
		bool PartOf(const std::string& name, ModFile::Part& part)
		{
			const std::string n = Lower(name);
			part = n == "aoc" ? ModFile::Part::Aoc : n == "code" ? ModFile::Part::Code : ModFile::Part::Content;
			return n == "content" || n == "aoc" || n == "code";
		}

		// What a PC leaves beside the files it packs.
		bool Litter(const std::string& name)
		{
			const std::string n = Lower(name);
			return name.rfind("._", 0) == 0 || n == "__macosx" || n == ".ds_store" || n == "thumbs.db" || n == "desktop.ini";
		}

		bool PackageName(const std::string& name) { return name.size() > 6 && Lower(name.substr(name.size() - 6)) == ".cemod"; }

		bool TitleIdName(const std::string& name, uint64_t& id)
		{
			if (name.size() != 16 || name.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
				return false;
			id = std::strtoull(name.c_str(), nullptr, 16);
			return (id >> 32 & 0xffff0000) == 0x00050000;
		}

		std::string Hex(uint64_t id)
		{
			char text[20];
			std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(id));
			return text;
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

		std::string CountOf(size_t n, const char* what) { return std::to_string(n) + " " + what + (n == 1 ? "" : "s"); }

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

	// ------------------------------------------------------------------ the list

	std::string Store::TitleFolder(const std::string& folder, uint64_t titleId) const
	{
		const std::string name = Hex(titleId);
		std::vector<FileEntry> entries;
		m_files.list(folder, entries);
		for (const FileEntry& e : entries)
			if (e.folder && Lower(e.name) == name)
				return folder + "/" + e.name;
		return folder + "/" + name;
	}

	std::vector<Mod> Store::List(uint64_t titleId) const
	{
		std::vector<Mod> found;
		const std::string own = TitleFolder(m_root + "/mods", titleId);
		for (const bool card : {false, true})
		{
			const std::string folder = card ? TitleFolder(m_root + "/sdcard/wiiu/sdcafiine", titleId) : own;
			std::vector<FileEntry> entries;
			m_files.list(folder, entries);
			std::sort(entries.begin(), entries.end(), [](const FileEntry& a, const FileEntry& b) { return Lower(a.name) < Lower(b.name); });
			for (const FileEntry& e : entries)
			{
				ModFile::Part part;
				const bool package = !e.folder && !card && PackageName(e.name);
				if ((!e.folder && !package) || e.name[0] == '.' || Litter(e.name) || PartOf(e.name, part) || e.name.find_first_of("\r\n") != std::string::npos ||
					std::any_of(found.begin(), found.end(), [&](const Mod& m) { return m.name == e.name; }))
					continue;
				found.push_back({e.name, folder + "/" + e.name, !card && !package, card, package});
			}
		}
		if (found.empty())
			return found;

		// the player's order; one that is new comes after them
		const std::string text = ReadText(titleId, "mods.txt");
		std::vector<Mod> ordered;
		for (size_t at = 0; at < text.size();)
		{
			const size_t end = std::min(text.find('\n', at), text.size());
			std::string line = text.substr(at, end - at);
			at = end + 1;
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			const bool on = line.rfind("on ", 0) == 0;
			if (!on && line.rfind("off ", 0) != 0)
				continue;
			const std::string name = line.substr(on ? 3 : 4);
			const auto it = std::find_if(found.begin(), found.end(), [&](const Mod& m) { return m.name == name; });
			if (it == found.end())
				continue;
			it->enabled = on;
			ordered.push_back(std::move(*it));
			found.erase(it);
		}
		ordered.insert(ordered.end(), std::make_move_iterator(found.begin()), std::make_move_iterator(found.end()));
		return ordered;
	}

	bool Store::Save(uint64_t titleId, const std::vector<Mod>& mods, std::string& error)
	{
		std::string text = "# The mods of this game, the first wins. Changed in Cemu PS5: a game's menu > Mods.\n";
		for (const Mod& mod : mods)
			text += (mod.enabled ? "on " : "off ") + mod.name + "\n";
		return WriteText(titleId, "mods.txt", text, error);
	}

	std::string Store::Answers(uint64_t titleId) const { return ReadText(titleId, "cemods.txt"); }

	bool Store::SaveAnswers(uint64_t titleId, const std::string& text, std::string& error)
	{
		return WriteText(titleId, "cemods.txt", text, error);
	}

	std::string Store::ReadText(uint64_t titleId, const char* name) const
	{
		std::string text;
		if (const auto file = m_files.open(TitleFolder(m_root + "/mods", titleId) + "/" + name); file && file->Size() < 1u << 20)
		{
			text.resize(static_cast<size_t>(file->Size()));
			if (!text.empty() && !file->Read(text.data(), text.size(), 0))
				text.clear();
		}
		return text;
	}

	bool Store::WriteText(uint64_t titleId, const char* name, const std::string& text, std::string& error)
	{
		const std::string folder = TitleFolder(m_root + "/mods", titleId), path = folder + "/" + name, fresh = path + ".new";
		error = "The change could not be saved.";
		if (!MakeFolders(folder))
			return false;
		const int fd = open(fresh.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
		if (fd < 0)
			return false;
		bool ok = m_files.write(fresh.c_str(), fd, 0, text.data(), text.size());
		ok = fsync(fd) == 0 && ok;
		ok = close(fd) == 0 && ok;
		if (!ok || !m_files.replace(fresh, path))
		{
			unlink(fresh.c_str());
			return false;
		}
		error.clear();
		return true;
	}

	bool Store::SetEnabled(uint64_t titleId, const std::string& name, bool on, std::string& error)
	{
		std::vector<Mod> mods = List(titleId);
		for (Mod& mod : mods)
			if (mod.name == name)
			{
				mod.enabled = on;
				return Save(titleId, mods, error);
			}
		error = "This mod is not there any more.";
		return false;
	}

	bool Store::Move(uint64_t titleId, const std::string& name, int by, std::string& error)
	{
		std::vector<Mod> mods = List(titleId);
		for (size_t i = 0; i < mods.size(); ++i)
			if (mods[i].name == name)
			{
				const size_t to = by < 0 ? i - 1 : i + 1;
				if (to >= mods.size()) // also i - 1 of the first
					return true;
				std::swap(mods[i], mods[to]);
				return Save(titleId, mods, error);
			}
		error = "This mod is not there any more.";
		return false;
	}

	bool Store::Delete(uint64_t titleId, const std::string& name, std::string& error)
	{
		std::vector<Mod> mods = List(titleId);
		const auto it = std::find_if(mods.begin(), mods.end(), [&](const Mod& m) { return m.name == name; });
		if (it == mods.end())
			return true;
		// out of the list at once, whole: a deletion cut short leaves no half of a mod
		const std::string aside = it->path.substr(0, it->path.rfind('/')) + "/.deleted";
		RemoveAll(aside);
		if (std::rename(it->path.c_str(), aside.c_str()) != 0)
		{
			error = "The mod could not be deleted.";
			return false;
		}
		RemoveAll(aside);
		mods.erase(it);
		Save(titleId, mods, error);
		error.clear();
		return true;
	}

	// ------------------------------------------------------------------ a mod's files

	// The folder that holds content, aoc or code: the mod's own, or the only one below it that does (a mod
	// unpacked by hand often has a folder too many). "" when there is none.
	std::string Store::ModRoot(const std::string& folder, int depth) const
	{
		std::vector<FileEntry> entries;
		m_files.list(folder, entries);
		ModFile::Part part;
		for (const FileEntry& e : entries)
			if (e.folder && PartOf(e.name, part))
				return folder;
		std::string root;
		if (depth < 3)
			for (const FileEntry& e : entries)
				if (e.folder && !Litter(e.name))
				{
					const std::string below = ModRoot(folder + "/" + e.name, depth + 1);
					if (below.empty())
						continue;
					if (!root.empty())
						return std::string(); // two: which one is not known
					root = below;
				}
		return root;
	}

	void Store::Collect(const std::string& folder, const std::string& below, ModFile::Part part, std::vector<ModFile>& out, int depth) const
	{
		std::vector<FileEntry> entries;
		if (depth > kMaxDepth || !m_files.list(folder, entries))
			return;
		for (const FileEntry& e : entries)
		{
			if (Litter(e.name))
				continue;
			if (e.folder)
				Collect(folder + "/" + e.name, below + e.name + "/", part, out, depth + 1);
			else
				out.push_back({part, below + e.name, folder + "/" + e.name, e.size});
		}
	}

	std::vector<ModFile> Store::Contents(const Mod& mod) const
	{
		std::vector<ModFile> files;
		if (mod.package)
			return files;
		const std::string root = ModRoot(mod.path, 0);
		std::vector<FileEntry> entries;
		if (!root.empty())
			m_files.list(root, entries);
		ModFile::Part part;
		for (const FileEntry& e : entries)
			if (e.folder && PartOf(e.name, part))
				Collect(root + "/" + e.name, std::string(), part, files, 0);
		return files;
	}

	std::vector<std::string> Store::Describe(uint64_t titleId, const std::atomic<bool>& cancel) const
	{
		std::vector<std::string> lines;
		const std::vector<Mod> mods = List(titleId);
		std::unordered_map<std::string, size_t> owner; // a file of the game, and the first mod that is on and replaces it
		for (size_t i = 0; i < mods.size() && !cancel.load(); ++i)
		{
			if (mods[i].package)
			{
				lines.emplace_back();
				continue;
			}
			const std::vector<ModFile> files = Contents(mods[i]);
			if (files.empty())
			{
				lines.push_back("This mod changes nothing: there are no files in a content, aoc or code folder in it.");
				continue;
			}
			uint64_t bytes = 0;
			std::map<size_t, size_t> taken; // mods above it, and how many of its files each has
			for (const ModFile& f : files)
			{
				bytes += f.size;
				if (!mods[i].enabled)
					continue;
				const auto [it, mine] = owner.emplace(std::to_string(static_cast<int>(f.part)) + "/" + Lower(f.name), i);
				if (!mine)
					++taken[it->second];
			}
			std::string line = CountOf(files.size(), "file") + ", " + Amount(bytes) + (mods[i].card ? ", on the SD card." : ".");
			for (const auto& [other, count] : taken)
				line += " " + std::to_string(count) + (count == 1 ? " is" : " are") + " replaced by " + mods[other].name + ", which is higher in the list.";
			lines.push_back(line);
		}
		return lines;
	}

	// ------------------------------------------------------------------ adding

	// A mod, or a graphic pack, found in what is added: the folder it is in, and its files.
	struct Store::Work
	{
		struct Item
		{
			size_t source; // the file's place in the ZIP file, or in `paths`
			std::string name;
			uint64_t size;
		};
		struct Found
		{
			std::string name;
			uint64_t title = 0; // of the title folder above it, 0 for none
			bool pack = false, wholeGame = false;
			std::vector<Item> items;
			uint64_t bytes = 0;
		};
		std::map<std::string, Found> found; // by the folder it is in
	};

	AddResult Store::AddPackage(uint64_t titleId, const std::string& source, std::atomic<float>& progress, const std::atomic<bool>& cancel)
	{
		AddResult result;
		const std::string base = source.substr(source.rfind('/') + 1);
		const std::string name = FolderName(base.substr(0, base.size() - 6)) + ".cemod";
		const std::string target = TitleFolder(m_root + "/mods", titleId), aside = m_root + "/mods/.adding", copy = aside + "/package.cemod";
		const auto fail = [&](std::string message) {
			RemoveAll(aside);
			result.message = std::move(message);
			return result;
		};
		for (const Mod& mod : List(titleId))
			if (Lower(mod.name) == Lower(name))
				return fail(mod.name + " is there already. Delete it first to add it again.");
		const auto file = m_files.open(source);
		if (!file)
			return fail("This could not be read.");
		const uint64_t total = file->Size();
		if (total == 0 || total > kMaxPackage)
			return fail("This is not a .cemod package Cemu can use: its size is wrong.");
		RemoveAll(aside); // of one cut short
		uint64_t space = 0;
		if (!MakeFolders(aside) || !MakeFolders(target))
			return fail("The data folder cannot be written to.");
		if (m_files.free(aside, space) && space < total + (64ull << 20))
			return fail("There is not enough space: it needs " + Amount(total) + ", and " + Amount(space) + " are free.");
		const int fd = open(copy.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0666);
		if (fd < 0)
			return fail("The data folder cannot be written to.");
		std::vector<uint8_t> block(static_cast<size_t>(std::min<uint64_t>(total, 4u << 20)));
		std::string error;
		for (uint64_t at = 0; at < total && error.empty() && !cancel.load();)
		{
			const size_t part = static_cast<size_t>(std::min<uint64_t>(total - at, block.size()));
			if (!file->Read(block.data(), part, at))
				error = "This could not be read.";
			else if (!m_files.write(copy.c_str(), fd, at, block.data(), part))
				error = "Writing stopped: the drive is full or was taken out.";
			at += part;
			progress.store(static_cast<float>(double(at) / double(total)));
		}
		const bool synced = fsync(fd) == 0;
		if ((close(fd) != 0 || !synced) && error.empty())
			error = "Writing stopped: the drive is full or was taken out.";
		if (cancel.load())
			return fail("Cancelled. Nothing was added.");
		if (error.empty() && m_files.checkPackage)
			if (const std::string wrong = m_files.checkPackage(copy, titleId); !wrong.empty())
				error = "This mod cannot be used: " + wrong + ".";
		if (error.empty() && std::rename(copy.c_str(), (target + "/" + name).c_str()) != 0)
			error = name + " could not be put in its place.";
		if (!error.empty())
			return fail(error);
		RemoveAll(aside);
		result.ok = true;
		result.files = 1;
		result.bytes = total;
		result.message = name + " is added. It is off: turn it on to see what it asks for.";
		return result;
	}

	AddResult Store::Add(uint64_t titleId, const std::string& source, std::atomic<float>& progress, const std::atomic<bool>& cancel)
	{
		AddResult result;
		progress.store(0.f);
		const auto fail = [&](std::string message) {
			result.message = std::move(message);
			return result;
		};

		// every file there is, by its path from the folder or the ZIP file, with that one's name before it
		std::string base = source.substr(source.rfind('/') + 1);
		ZipFile zip;
		std::vector<std::string> paths;
		std::vector<std::pair<std::string, uint64_t>> all;
		std::vector<FileEntry> top;
		const bool folder = m_files.list(source, top);
		if (!folder && PackageName(base))
			return AddPackage(titleId, source, progress, cancel);
		if (folder)
		{
			std::vector<ModFile> files;
			Collect(source, std::string(), ModFile::Part::Content, files, 0);
			// the content folder itself was chosen: it is the mod's
			ModFile::Part part;
			if (PartOf(base, part))
			{
				const std::string above = source.substr(0, source.rfind('/'));
				base = above.substr(above.rfind('/') + 1) + "/" + base;
			}
			for (ModFile& f : files)
			{
				all.emplace_back(base + "/" + f.name, f.size);
				paths.push_back(std::move(f.path));
			}
		}
		else
		{
			auto file = m_files.open(source);
			if (!file)
				return fail("This could not be read.");
			std::string error;
			if (!zip.Open(std::move(file), error))
				return fail(error);
			if (base.size() > 4 && Lower(base.substr(base.size() - 4)) == ".zip")
				base.resize(base.size() - 4);
			for (const ZipItem& item : zip.Items())
				all.emplace_back(base + "/" + item.name, item.size);
		}

		// where the mods are: the first content, aoc or code folder on a file's path, or a rules.txt beside it
		std::vector<std::vector<std::string>> split;
		split.reserve(all.size());
		std::set<std::string> packs, games;
		for (const auto& [path, size] : all)
		{
			split.push_back(Split(path));
			const std::vector<std::string>& parts = split.back();
			const bool isFolder = path.back() == '/';
			if (isFolder || std::any_of(parts.begin(), parts.end(), [](const std::string& p) { return p == ".." || Litter(p) || p.find(':') != std::string::npos; }))
			{
				split.back().clear(); // a folder, litter, or a name that leads elsewhere
				continue;
			}
			if (Lower(parts.back()) == "rules.txt")
				packs.insert(Join(parts, 0, parts.size() - 1));
			if (parts.size() > 1 && Lower(parts.back()) == "meta.xml" && Lower(parts[parts.size() - 2]) == "meta")
				games.insert(Join(parts, 0, parts.size() - 2));
		}
		Work work;
		for (size_t i = 0; i < all.size(); ++i)
		{
			const std::vector<std::string>& parts = split[i];
			size_t at = parts.size();
			bool pack = false;
			for (size_t k = 0; k < parts.size() && k <= kMaxAbove + 1; ++k)
			{
				ModFile::Part part;
				if (packs.count(Join(parts, 0, k)))
				{
					at = k;
					pack = true;
					break;
				}
				if (k > 0 && k + 1 < parts.size() && PartOf(parts[k], part))
				{
					at = k;
					break;
				}
			}
			if (at == parts.size())
				continue;
			const std::string where = Join(parts, 0, at);
			Work::Found& mod = work.found[where];
			mod.pack = pack;
			mod.wholeGame = games.count(where) != 0;
			std::string name = Join(parts, at, parts.size());
			if (!pack)
				name = Lower(parts[at]) + name.substr(parts[at].size());
			mod.items.push_back({i, name, all[i].second});
			mod.bytes += all[i].second;
			// its name: the folder it is in, or the first one above it that is a name and not a title id
			if (mod.name.empty())
			{
				for (size_t k = at; k-- > 0;)
				{
					uint64_t id;
					if (TitleIdName(parts[k], id))
					{
						mod.title = id;
						continue;
					}
					if (mod.name.empty() && Lower(parts[k]) != "vol")
						mod.name = FolderName(parts[k]);
				}
				if (mod.name.empty())
					mod.name = "Mod";
			}
		}

		if (work.found.empty())
			return fail("No mod was found in it. A mod has a folder called content (or aoc) with the files it replaces.");
		// one for this game among several games' (an SD card's folder): the others stay
		std::set<uint64_t> others;
		bool mine = false;
		for (const auto& [where, mod] : work.found)
			if (mod.title == titleId || mod.title == 0)
				mine = true;
			else
				others.insert(mod.title);
		if (mine)
			std::erase_if(work.found, [&](const auto& it) { return it.second.title != titleId && it.second.title != 0; });
		else if (others.size() > 1)
			return fail("These mods are for other games.");

		uint64_t total = 0;
		std::set<std::string> names;
		const std::vector<Mod> there = List(titleId);
		for (auto& [where, mod] : work.found)
		{
			if (mod.wholeGame)
				return fail("This is a whole game, not a mod.");
			// two of one name, from different folders
			const std::string name = mod.name;
			for (int n = 2; !names.insert((mod.pack ? "p" : "m") + Lower(mod.name)).second; ++n)
				mod.name = name + " (" + std::to_string(n) + ")";
			const bool exists = mod.pack ? IsFolder(m_root + "/graphicPacks/" + mod.name)
										 : std::any_of(there.begin(), there.end(), [&](const Mod& m) { return Lower(m.name) == Lower(mod.name); });
			if (exists)
				return fail(mod.name + " is there already. Delete it first to add it again.");
			total += mod.bytes;
		}
		const std::string target = TitleFolder(m_root + "/mods", titleId);
		const std::string aside = m_root + "/mods/.adding";
		RemoveAll(aside); // of one cut short
		RemoveAll(target + "/.deleted");
		if (!MakeFolders(aside))
			return fail("The data folder cannot be written to.");
		uint64_t space = 0;
		if (m_files.free(aside, space) && space < total + (64ull << 20))
		{
			RemoveAll(aside);
			return fail("There is not enough space: it needs " + Amount(total) + ", and " + Amount(space) + " are free.");
		}

		// copied beside their place, and moved there only when all of it is whole
		std::string error;
		uint64_t done = 0;
		std::vector<uint8_t> block(4u << 20);
		size_t number = 0;
		for (const auto& [where, mod] : work.found)
		{
			const std::string to = aside + "/" + std::to_string(number++);
			std::string made;
			for (const Work::Item& item : mod.items)
			{
				if (cancel.load())
					break;
				const std::string path = to + "/" + item.name;
				const std::string parent = path.substr(0, path.rfind('/'));
				if (parent != made && !MakeFolders(parent))
				{
					error = "A folder could not be made on this drive: " + item.name;
					break;
				}
				made = parent;
				const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0666);
				if (fd < 0)
				{
					// the same name twice, in another case, on a drive that does not tell them apart: the first stays
					if (errno == EEXIST)
						continue;
					error = "A file could not be made on this drive: " + item.name;
					break;
				}
				uint64_t offset = 0;
				const auto put = [&](const uint8_t* data, size_t size) {
					for (size_t at = 0; at < size;)
					{
						const size_t part = std::min<size_t>(size - at, 4u << 20);
						if (cancel.load())
							return false;
						if (!m_files.write(path.c_str(), fd, offset, data + at, part))
						{
							error = "Writing stopped: the drive is full or was taken out.";
							return false;
						}
						at += part;
						offset += part;
						done += part;
						progress.store(total ? static_cast<float>(double(done) / double(total)) : 1.f);
					}
					return true;
				};
				bool ok = true;
				if (folder)
				{
					const auto reader = m_files.open(paths[item.source]);
					ok = reader && reader->Size() == item.size;
					for (uint64_t at = 0; ok && at < item.size;)
					{
						const size_t part = static_cast<size_t>(std::min<uint64_t>(item.size - at, block.size()));
						ok = reader->Read(block.data(), part, at) && put(block.data(), part);
						at += part;
					}
					if (!ok && error.empty())
						error = "A file could not be read: " + item.name;
				}
				else
				{
					std::string why;
					ok = zip.Extract(zip.Items()[item.source], put, why);
					if (!ok && error.empty())
						error = why;
				}
				if (close(fd) != 0 && ok)
				{
					ok = false;
					error = "Writing stopped: the drive is full or was taken out.";
				}
				if (!ok)
					break;
				++result.files;
			}
			if (cancel.load() || !error.empty())
				break;
		}
		size_t mods = 0, packsAdded = 0;
		std::string first;
		if (!cancel.load() && error.empty())
		{
			number = 0;
			for (const auto& [where, mod] : work.found)
			{
				const std::string parent = mod.pack ? m_root + "/graphicPacks" : target;
				if (!MakeFolders(parent) || std::rename((aside + "/" + std::to_string(number++)).c_str(), (parent + "/" + mod.name).c_str()) != 0)
				{
					error = mod.name + " could not be put in its place.";
					break;
				}
				++(mod.pack ? packsAdded : mods);
				if (first.empty())
					first = mod.name;
			}
		}
		RemoveAll(aside);
		result.packs = packsAdded > 0;
		if (cancel.load())
			return fail("Cancelled. Nothing was added.");
		if (!error.empty())
			return fail(error);
		result.ok = true;
		result.bytes = done;
		if (packsAdded > 0 && mods == 0)
			result.message = (packsAdded == 1 ? first + " is a community patch" : "These are " + std::to_string(packsAdded) + " community patches") +
							 ": turn " + (packsAdded == 1 ? "it" : "them") + " on under Community Patches.";
		else
		{
			result.message = (mods + packsAdded == 1 ? first : CountOf(mods, "mod")) + (mods == 1 ? " is added and on." : " are added and on.");
			if (packsAdded > 0)
				result.message += " " + CountOf(packsAdded, "community patch") + (packsAdded == 1 ? "" : "es") + " too.";
			if (!mine)
				result.message += " It was made for another version of the game.";
		}
		return result;
	}
}
