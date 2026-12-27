// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the games' saves in the MLC. See Saves.h.
#include "saves/Saves.h"

#include "mods/ZipFile.h"
#include "saves/ZipWriter.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <map>
#include <set>
#include <sstream>

#include <fcntl.h>
#include <pugixml.hpp>
#include <sys/stat.h>
#include <unistd.h>

namespace ps5::saves
{
	using namespace ps5::mods;

	namespace
	{
		constexpr int kMaxDepth = 24;
		constexpr size_t kMaxFiles = 20000;			 // more is no save: a drive's top folder, a game
		constexpr uint64_t kMaxBytes = 4000ull << 20; // the Wii U itself had 32 GB for everything
		constexpr uint64_t kSpare = 16ull << 20;
		constexpr const char* kWork = "/.cemu-ps5";
		constexpr const char* kMark = "cemu_meta"; // PC Cemu's, in the ZIP files it exports
		constexpr const char* kTooMuch = "This is too large for a save. Choose the save's own folder or ZIP file.";
		constexpr const char* kStopped = "Writing stopped: the drive is full or was taken out.";
		constexpr const char* kUnreadable = "This could not be read.";

		bool HexName(const std::string& name, size_t digits, uint64_t& value)
		{
			if (name.size() != digits || name.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos)
				return false;
			value = std::strtoull(name.c_str(), nullptr, 16);
			return true;
		}

		bool AccountName(const std::string& name, uint32_t& account)
		{
			uint64_t value = 0;
			if (!HexName(name, 8, value) || value < kFirstAccount)
				return false;
			account = static_cast<uint32_t>(value);
			return true;
		}

		std::string NameOf(uint32_t account)
		{
			char text[12];
			std::snprintf(text, sizeof(text), "%08x", account);
			return account == kCommon ? "common" : text;
		}

		// "<title ID>" or "<high half>/<low half>" on a path.
		std::set<uint64_t> TitlesOn(const std::vector<std::string>& parts)
		{
			std::set<uint64_t> titles;
			for (size_t i = 0; i < parts.size(); ++i)
			{
				uint64_t a = 0, b = 0;
				if (HexName(parts[i], 16, a) && (a >> 32) == 0x00050000)
					titles.insert(a);
				else if (i + 1 < parts.size() && HexName(parts[i], 8, a) && a == 0x00050000 && HexName(parts[i + 1], 8, b))
					titles.insert(a << 32 | b);
			}
			return titles;
		}

		bool Unsafe(const std::string& name)
		{
			if (name.empty() || name[0] == '/' || name.find('\0') != std::string::npos)
				return true;
			const std::vector<std::string> parts = Split(name);
			return parts.empty() || std::any_of(parts.begin(), parts.end(), [](const std::string& p) { return p == ".." || p == "." || p.find(':') != std::string::npos; });
		}

		std::string CountOf(size_t n) { return std::to_string(n) + (n == 1 ? " file" : " files"); }

		// A file being written: closed, and synced when it is whole.
		class Output
		{
		public:
			explicit Output(const std::string& path) : m_fd(open(path.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0666)) {}
			~Output()
			{
				if (m_fd >= 0)
					close(m_fd);
			}
			int Fd() const { return m_fd; }
			bool Finish()
			{
				const bool synced = fsync(m_fd) == 0;
				const bool closed = close(m_fd) == 0;
				m_fd = -1;
				return synced && closed;
			}

		private:
			int m_fd;
		};
	}

	// Where the files come from: a drive, or a ZIP file.
	struct Store::Source
	{
		std::string path;
		bool zip = false;
		ZipFile file;
		// The file's bytes in order; false with `error` when they cannot be read, without one when `take` stopped it.
		bool Read(const Files& files, const Item& item, const std::function<bool(const uint8_t*, size_t)>& take, std::string& error) const
		{
			if (zip)
				return file.Extract(file.Items()[item.entry], take, error);
			const auto from = files.open(item.path);
			if (!from || from->Size() != item.size)
			{
				error = kUnreadable;
				return false;
			}
			std::vector<uint8_t> block(static_cast<size_t>(std::min<uint64_t>(std::max<uint64_t>(item.size, 1), 1u << 20)));
			for (uint64_t at = 0; at < item.size;)
			{
				const size_t part = static_cast<size_t>(std::min<uint64_t>(item.size - at, block.size()));
				if (!from->Read(block.data(), part, at))
				{
					error = kUnreadable;
					return false;
				}
				if (!take(block.data(), part))
					return false;
				at += part;
			}
			return true;
		}
	};

	std::string Store::Folder(uint64_t titleId) const
	{
		char text[40];
		std::snprintf(text, sizeof(text), "/usr/save/%08x/%08x", static_cast<uint32_t>(titleId >> 32), static_cast<uint32_t>(titleId));
		return m_mlc + text;
	}

	// Everything below `folder`, folders too: a game may look for one it made. False: something could not be read, or it is too much.
	bool Store::Walk(const std::string& folder, const std::string& below, std::vector<Item>& out, int depth) const
	{
		std::vector<FileEntry> entries;
		if (depth > kMaxDepth || !m_files.list(folder, entries))
			return false;
		std::sort(entries.begin(), entries.end(), [](const FileEntry& a, const FileEntry& b) { return a.name < b.name; });
		for (const FileEntry& e : entries)
		{
			if (out.size() >= kMaxFiles)
				return false;
			const std::string path = folder + "/" + e.name;
			out.push_back({below + e.name + (e.folder ? "/" : ""), path, e.folder ? 0 : e.size, 0});
			if (e.folder && !Walk(path, below + e.name + "/", out, depth + 1))
				return false;
		}
		return true;
	}

	// What an ended app left: a save moved aside and not replaced goes back.
	void Store::Recover(const std::string& folder) const
	{
		const std::string work = folder + kWork, old = work + "/old";
		if (!IsFolder(work))
			return;
		std::vector<FileEntry> entries;
		if (IsFolder(old) && m_files.list(old, entries))
			for (const FileEntry& e : entries)
				if (!IsFolder(folder + "/user/" + e.name) && std::rename((old + "/" + e.name).c_str(), (folder + "/user/" + e.name).c_str()) != 0)
					return; // it stays where it is
		RemoveAll(work);
	}

	std::vector<Save> Store::List(uint64_t titleId) const
	{
		std::vector<Save> saves;
		const std::string folder = Folder(titleId);
		Recover(folder);
		std::vector<FileEntry> entries;
		m_files.list(folder + "/user", entries);
		for (const FileEntry& e : entries)
		{
			Save save;
			if (!e.folder || (e.name != "common" && !AccountName(e.name, save.account)))
				continue;
			std::vector<Item> items;
			Walk(folder + "/user/" + e.name, std::string(), items, 0);
			for (const Item& item : items)
			{
				struct stat st;
				if (item.name.back() == '/' || stat(item.path.c_str(), &st) != 0)
					continue;
				++save.files;
				save.bytes += item.size;
				save.changed = std::max<int64_t>(save.changed, st.st_mtime);
			}
			if (save.account != kCommon || save.files > 0)
				saves.push_back(save);
		}
		std::sort(saves.begin(), saves.end(), [](const Save& a, const Save& b) { return a.account - 1 < b.account - 1; }); // the shared one last
		return saves;
	}

	// ------------------------------------------------------------------ writing one

	// The save's own description, which the lists of saves need, and the shared folder: made by the game's start otherwise.
	void Store::Meta(uint64_t titleId) const
	{
		const std::string folder = Folder(titleId);
		MakeFolders(folder + "/user/common");
		if (!m_meta || !MakeFolders(folder + "/meta"))
			return;
		for (const char* name : {"meta.xml", "iconTex.tga"})
		{
			const std::string path = folder + "/meta/" + name;
			struct stat st;
			std::vector<uint8_t> data;
			if (stat(path.c_str(), &st) == 0 || !m_meta(titleId, name, data) || data.empty())
				continue;
			Output out(path);
			if (out.Fd() < 0 || !m_files.write(path.c_str(), out.Fd(), 0, data.data(), data.size()) || !out.Finish())
				unlink(path.c_str());
		}
	}

	// meta/saveinfo.xml, when the save has one (a console's has; Cemu makes none): the accounts with a save, as PC Cemu keeps it.
	void Store::SaveInfo(uint64_t titleId, uint32_t account, bool there, int64_t now) const
	{
		const std::string path = Folder(titleId) + "/meta/saveinfo.xml", copy = path + ".new";
		pugi::xml_document doc;
		if (account == kCommon || !doc.load_file(path.c_str()))
			return;
		pugi::xml_node info = doc.child("info");
		if (!info)
			return;
		const std::string id = NameOf(account);
		pugi::xml_node node = info.find_child([&](const pugi::xml_node& n) { return Lower(n.attribute("persistentId").as_string()) == id; });
		if (there == static_cast<bool>(node))
			return;
		if (there)
		{
			node = info.append_child("account");
			node.append_attribute("persistentId").set_value(id.c_str());
			char time[20];
			std::snprintf(time, sizeof(time), "%016llx", static_cast<unsigned long long>(std::max<int64_t>(now - 946684800, 0))); // seconds since 2000
			node.append_child("timestamp").text().set(time);
		}
		else
			info.remove_child(node);
		std::ostringstream text;
		doc.save(text);
		const std::string data = text.str();
		unlink(copy.c_str());
		Output out(copy);
		if (out.Fd() < 0 || !m_files.write(copy.c_str(), out.Fd(), 0, data.data(), data.size()) || !out.Finish() || !m_files.replace(copy, path))
			unlink(copy.c_str());
	}

	Result Store::Place(uint64_t titleId, uint32_t account, const Source& source, const std::vector<Item>& items, int64_t now, std::atomic<float>& progress,
						const std::atomic<bool>& cancel) const
	{
		const std::string folder = Folder(titleId), work = folder + kWork, made = work + "/new", old = work + "/old";
		const std::string target = folder + "/user/" + NameOf(account), aside = old + "/" + NameOf(account);
		Result result;
		const bool wasThere = IsFolder(folder);
		const auto fail = [&](std::string message) {
			RemoveAll(work);
			if (!wasThere)
				RemoveAll(folder);
			result = {};
			result.message = std::move(message);
			return result;
		};
		for (const Item& item : items)
		{
			result.bytes += item.size;
			result.files += item.name.back() != '/';
		}
		Recover(folder);
		if (IsFolder(work) || !MakeFolders(made) || !MakeFolders(old) || !MakeFolders(folder + "/user"))
		{
			result = {};
			result.message = "The folder of the saves (mlc01) cannot be written to.";
			return result;
		}
		uint64_t space = 0;
		if (m_files.free(work, space) && space < result.bytes + kSpare)
			return fail("There is not enough space: it needs " + Amount(result.bytes + kSpare) + ", and " + Amount(space) + " are free.");

		uint64_t done = 0;
		for (const Item& item : items)
		{
			if (cancel.load())
				return fail("Cancelled. Nothing was changed.");
			const std::string path = made + "/" + item.name;
			if (item.name.back() == '/')
			{
				if (!MakeFolders(path.substr(0, path.size() - 1)))
					return fail(kStopped);
				continue;
			}
			if (!MakeFolders(path.substr(0, path.rfind('/'))))
				return fail(kStopped);
			Output out(path);
			std::string error;
			uint64_t at = 0;
			bool wrote = out.Fd() >= 0;
			const bool read = wrote && source.Read(m_files, item, [&](const uint8_t* data, size_t size) {
				if (cancel.load())
					return false;
				wrote = m_files.write(path.c_str(), out.Fd(), at, data, size);
				at += size;
				done += size;
				progress.store(static_cast<float>(double(done) / double(std::max<uint64_t>(result.bytes, 1))));
				return wrote;
			}, error);
			if (!wrote)
				return fail(kStopped);
			if (!read)
				return fail(cancel.load() ? "Cancelled. Nothing was changed." : error.empty() ? kUnreadable : error);
			if (!out.Finish())
				return fail(kStopped);
		}

		// whole: the one that was there steps aside for it
		const bool replaced = IsFolder(target);
		if (replaced && std::rename(target.c_str(), aside.c_str()) != 0)
			return fail("The save that is there could not be replaced.");
		if (std::rename(made.c_str(), target.c_str()) != 0)
		{
			if (replaced && std::rename(aside.c_str(), target.c_str()) != 0)
			{
				result = {};
				result.message = "The save could not be put in its place. The one before is kept and comes back when this page is opened again.";
				return result;
			}
			return fail("The save could not be put in its place. Nothing was changed.");
		}
		RemoveAll(work);
		Meta(titleId);
		SaveInfo(titleId, account, true, now);
		result.ok = true;
		return result;
	}

	Result Store::Copy(uint64_t titleId, uint32_t from, uint32_t to, std::atomic<float>& progress, const std::atomic<bool>& cancel) const
	{
		Result result;
		progress.store(0.f);
		std::vector<Item> items;
		if (from == to || !Walk(Folder(titleId) + "/user/" + NameOf(from), std::string(), items, 0))
		{
			result.message = "The save could not be read.";
			return result;
		}
		struct timespec now{};
		clock_gettime(CLOCK_REALTIME, &now);
		result = Place(titleId, to, Source{}, items, now.tv_sec, progress, cancel);
		if (result.ok)
			result.message = "The save was copied.";
		return result;
	}

	Result Store::Delete(uint64_t titleId, uint32_t account) const
	{
		Result result;
		const std::string folder = Folder(titleId), work = folder + kWork, target = folder + "/user/" + NameOf(account);
		result.message = "The save could not be deleted.";
		Recover(folder);
		if (IsFolder(work) || !IsFolder(target) || !MakeFolders(work) || std::rename(target.c_str(), (work + "/deleted").c_str()) != 0)
			return result;
		std::vector<Item> left;
		const bool readable = Walk(folder + "/user", std::string(), left, 0);
		if (readable && std::all_of(left.begin(), left.end(), [](const Item& item) { return item.name.back() == '/'; }))
			result.ok = RemoveAll(folder);
		else
		{
			result.ok = RemoveAll(work);
			SaveInfo(titleId, account, false, 0);
		}
		result.message = result.ok ? "The save was deleted." : "Some of the save's files could not be deleted.";
		return result;
	}

	// ------------------------------------------------------------------ to a ZIP file

	Result Store::Export(uint64_t titleId, uint32_t account, const std::string& folder, const std::string& name, int64_t now, std::atomic<float>& progress,
						 const std::atomic<bool>& cancel) const
	{
		Result result;
		progress.store(0.f);
		const std::string base = folder + "/" + FolderName(name), part = base + ".zip.part";
		bool made = false;
		const auto fail = [&](std::string message) {
			if (made)
				unlink(part.c_str());
			result = {};
			result.message = std::move(message);
			return result;
		};
		std::vector<Item> items;
		if (!Walk(Folder(titleId) + "/user/" + NameOf(account), std::string(), items, 0))
			return fail("The save could not be read.");
		uint64_t total = 0, space = 0;
		for (const Item& item : items)
			total += item.size;
		if (total > kMaxBytes)
			return fail("This save is too large for a ZIP file.");
		if (m_files.free(folder, space) && space < total + kSpare)
			return fail("There is not enough space: it needs " + Amount(total + kSpare) + ", and " + Amount(space) + " are free.");
		unlink(part.c_str()); // of one cut short
		Output out(part);
		if (out.Fd() < 0)
			return fail("This folder cannot be written to. Choose one on the console or on a USB drive.");
		made = true;
		ZipWriter zip(m_files, part, out.Fd(), now);
		const Source source{};
		uint64_t done = 0;
		for (const Item& item : items)
		{
			if (cancel.load())
				return fail("Cancelled. Nothing was exported.");
			if (item.name.back() == '/')
			{
				if (!zip.Folder(item.name))
					return fail(kStopped);
				continue;
			}
			std::string error;
			bool wrote = zip.Begin(item.name);
			const bool read = wrote && source.Read(m_files, item, [&](const uint8_t* data, size_t size) {
				if (cancel.load())
					return false;
				wrote = zip.Write(data, size);
				done += size;
				progress.store(static_cast<float>(double(done) / double(std::max<uint64_t>(total, 1))));
				return wrote;
			}, error);
			if (!wrote)
				return fail(kStopped);
			if (!read)
				return fail(cancel.load() ? "Cancelled. Nothing was exported." : "The save could not be read.");
			if (!zip.End())
				return fail(kStopped);
			++result.files;
		}
		char mark[40]; // PC Cemu's "titleId = {:#016x}"
		const int length = std::snprintf(mark, sizeof(mark), "titleId = 0x%014llx", static_cast<unsigned long long>(titleId));
		if (!zip.Begin(kMark) || !zip.Write(reinterpret_cast<const uint8_t*>(mark), static_cast<size_t>(length)) || !zip.End() || !zip.Finish() || !out.Finish())
			return fail(kStopped);
		std::string path = base + ".zip";
		struct stat st;
		for (int n = 2; stat(path.c_str(), &st) == 0; ++n)
			path = base + " (" + std::to_string(n) + ").zip";
		if (std::rename(part.c_str(), path.c_str()) != 0)
			return fail(kStopped);
		result.ok = true;
		result.bytes = total;
		result.message = "Exported to " + path + ".";
		return result;
	}

	// ------------------------------------------------------------------ from a ZIP file or a folder

	// `items`, everything there is, becomes the files for `account`. The answer is what is wrong with it, "" for nothing.
	std::string Store::FindSave(uint64_t titleId, uint32_t account, bool anyGame, Source& source, std::vector<Item>& items, Result& result) const
	{
		constexpr const char* kNone = "No save was found in it. Choose the ZIP file of an exported save, or the folder with the save's files.";
		std::string top; // where the files start, "" or with a '/'
		std::set<uint64_t> titles;

		// PC Cemu's mark
		const Item* mark = nullptr;
		for (const Item& item : items)
			if (item.name.substr(item.name.rfind('/') + 1) == kMark && item.size > 0 && item.size < 256 && (!mark || item.name.size() < mark->name.size()))
				mark = &item;
		if (mark)
		{
			std::string text, error;
			source.Read(m_files, *mark, [&](const uint8_t* data, size_t size) { text.append(reinterpret_cast<const char*>(data), size); return true; }, error);
			const size_t at = text.find("0x");
			if (const uint64_t id = text.rfind("titleId", 0) == 0 && at != std::string::npos ? std::strtoull(text.c_str() + at, nullptr, 16) : 0)
				titles.insert(id);
			top = mark->name.substr(0, mark->name.size() - std::string(kMark).size());
		}
		else
		{
			// the games' ids on the way to the files; with several games' saves, this one's
			titles = TitlesOn(Split(source.path));
			std::vector<std::set<uint64_t>> of(items.size());
			std::set<uint64_t> inside;
			for (size_t i = 0; i < items.size(); ++i)
			{
				of[i] = TitlesOn(Split(items[i].name));
				inside.insert(of[i].begin(), of[i].end());
			}
			if (inside.count(titleId))
			{
				std::vector<Item> mine;
				for (size_t i = 0; i < items.size(); ++i)
					if (of[i].count(titleId))
						mine.push_back(std::move(items[i]));
				items = std::move(mine);
				titles = {titleId};
			}
			else if (inside.size() > 1)
				return "These saves are of other games.";
			else if (!inside.empty())
				titles = inside;

			// accounts' folders, as a console keeps them
			std::map<std::string, std::set<uint32_t>> found; // the folder above them
			const bool onlyShared = !items.empty() && std::all_of(items.begin(), items.end(), [](const Item& item) { return Lower(item.name).rfind("common/", 0) == 0; });
			for (const Item& item : items)
			{
				const std::vector<std::string> parts = Split(item.name);
				const size_t folders = parts.size() - (item.name.back() == '/' ? 0 : 1);
				for (size_t k = 0; k < folders; ++k)
				{
					uint32_t id = kCommon;
					if (AccountName(parts[k], id) || (Lower(parts[k]) == "common" && (k > 0 ? Lower(parts[k - 1]) == "user" : onlyShared)))
					{
						found[Join(parts, 0, k)].insert(id);
						break;
					}
				}
			}
			if (found.size() > 1)
				return "There is more than one save in it. Choose the folder of one of them.";
			if (!found.empty())
			{
				const std::string above = found.begin()->first.empty() ? "" : found.begin()->first + "/";
				std::set<uint32_t> ids = found.begin()->second;
				const bool shared = std::any_of(items.begin(), items.end(), [&](const Item& item) { return item.name.rfind(above + "common/", 0) == 0 && item.name.back() != '/'; });
				ids.erase(kCommon);
				if (account == kCommon)
				{
					if (!shared)
						return "There are no files shared by all accounts in it.";
					top = above + "common/";
				}
				else if (ids.empty())
					return "Only files shared by all accounts are in it. Import it with Shared by All Accounts.";
				else if (ids.count(account) || ids.size() == 1)
				{
					char name[12];
					std::snprintf(name, sizeof(name), "%08x", ids.count(account) ? account : *ids.begin());
					// as it is written there
					for (const Item& item : items)
						if (item.name.size() > above.size() + 8 && item.name[above.size() + 8] == '/' && item.name.rfind(above, 0) == 0 && Lower(item.name.substr(above.size(), 8)) == name)
						{
							top = item.name.substr(0, above.size() + 9);
							break;
						}
					if (shared)
						result.message = " It also has files shared by all accounts: import it once more with Shared by All Accounts to have those too.";
				}
				else
					return "It has the saves of several accounts. Choose the folder of one of them.";
			}
			else if (source.zip)
			{
				// one folder around everything: the packer's, when a save of this game has what is in it at its top
				std::set<std::string> outer, inner, known;
				for (const Item& item : items)
				{
					const std::vector<std::string> parts = Split(item.name);
					outer.insert(parts[0] + (parts.size() > 1 || item.name.back() == '/' ? "/" : ""));
					if (parts.size() > 1)
						inner.insert(parts[1]);
				}
				std::vector<FileEntry> users, there;
				m_files.list(Folder(titleId) + "/user", users);
				for (const FileEntry& user : users)
				{
					there.clear();
					if (user.folder && m_files.list(Folder(titleId) + "/user/" + user.name, there))
						for (const FileEntry& e : there)
							known.insert(e.name);
				}
				if (outer.size() == 1 && outer.begin()->back() == '/' && !known.count(outer.begin()->substr(0, outer.begin()->size() - 1)) &&
					std::any_of(inner.begin(), inner.end(), [&](const std::string& name) { return known.count(name) != 0; }))
					top = *outer.begin();
			}
		}

		std::vector<Item> files;
		std::set<std::string> tops;
		for (Item& item : items)
		{
			if (item.name.size() <= top.size() || item.name.rfind(top, 0) != 0)
				continue;
			item.name.erase(0, top.size());
			if (item.name == kMark)
				continue;
			tops.insert(Lower(item.name.substr(0, item.name.find('/'))));
			files.push_back(std::move(item));
		}
		items = std::move(files);
		if (!source.zip && std::any_of(tops.begin(), tops.end(), [](const std::string& name) { return name.size() > 4 && name.substr(name.size() - 4) == ".zip"; }))
			return "There are ZIP files in this folder. Choose the ZIP file itself.";
		if (tops.count("code") && tops.count("content") && tops.count("meta"))
			return "This is a game, not a save.";
		if (std::all_of(items.begin(), items.end(), [](const Item& item) { return item.name.back() == '/'; }))
			return kNone;
		if (!anyGame && !titles.empty() && !titles.count(titleId))
		{
			char text[200];
			std::snprintf(text, sizeof(text), "This save is of another game, or of the same game from another region: its title ID is %016llX, and this game's is %016llX.",
						  static_cast<unsigned long long>(*titles.begin()), static_cast<unsigned long long>(titleId));
			result.otherGame = true;
			return text;
		}
		return std::string();
	}

	Result Store::Import(uint64_t titleId, uint32_t account, const std::string& path, bool anyGame, int64_t now, std::atomic<float>& progress,
						 const std::atomic<bool>& cancel) const
	{
		Result result;
		progress.store(0.f);
		const auto fail = [&](std::string message) {
			result.message = std::move(message);
			return result;
		};
		Source source;
		source.path = path;
		std::vector<Item> items;
		std::vector<FileEntry> entries;
		if (m_files.list(path, entries))
		{
			if (!Walk(path, std::string(), items, 0))
				return fail(items.size() >= kMaxFiles ? kTooMuch : kUnreadable);
		}
		else
		{
			source.zip = true;
			auto file = m_files.open(path);
			std::string error;
			if (!file)
				return fail(kUnreadable);
			if (!source.file.Open(std::move(file), error))
				return fail(error);
			const std::vector<ZipItem>& all = source.file.Items();
			for (size_t i = 0; i < all.size(); ++i)
			{
				if (Unsafe(all[i].name))
					return fail("The ZIP file is not safe to unpack: a name in it leads out of the save's folder.");
				items.push_back({all[i].name, std::string(), all[i].size, i});
			}
		}
		std::erase_if(items, [](const Item& item) {
			const std::vector<std::string> parts = Split(item.name);
			return std::any_of(parts.begin(), parts.end(), [](const std::string& p) { return Litter(p); });
		});
		if (const std::string wrong = FindSave(titleId, account, anyGame, source, items, result); !wrong.empty())
			return fail(wrong);
		const std::string more = result.message;
		uint64_t total = 0;
		for (const Item& item : items)
			total = item.size > kMaxBytes ? kMaxBytes + 1 : std::min(total + item.size, kMaxBytes + 1);
		if (items.size() > kMaxFiles || total > kMaxBytes)
			return fail(kTooMuch);
		result = Place(titleId, account, source, items, now, progress, cancel);
		if (result.ok)
			result.message = "The save was imported: " + CountOf(result.files) + ", " + Amount(result.bytes) + "." + more;
		return result;
	}
}
