// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional terms (GPL-3.0 section 7(b)): keep the attributions "Cemu-PS5 by Press5elect" and "OGBox by
// Press5elect"; see ps5/notices/NOTICE. After OGBox's ogbox_storage.
//
// Cemu-PS5 - where Cemu keeps its data. See DataFolder.h.
#include "storage/DataFolder.h"

#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fcntl.h>
#include <set>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#if defined(__PROSPERO__)
#include <sys/param.h>
#include <sys/mount.h>
#else
#include <sys/statvfs.h>
#endif

namespace ps5::storage
{
	namespace
	{
		std::string Trim(const std::string& s)
		{
			const size_t a = s.find_first_not_of(" \t\r\n");
			const size_t b = s.find_last_not_of(" \t\r\n");
			return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
		}

		std::string NoSlash(std::string path)
		{
			while (path.size() > 1 && path.back() == '/')
				path.pop_back();
			return path;
		}

		bool Lstat(const std::string& path, struct stat& st) { return lstat(path.c_str(), &st) == 0; }
		bool There(const std::string& path)
		{
			struct stat st;
			return Lstat(path, st);
		}

		bool IsDir(const std::string& path)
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
					if (!IsDir(part) && mkdir(part.c_str(), 0777) != 0 && errno != EEXIST)
						return false;
				}
			return IsDir(path);
		}

		std::vector<std::string> Names(const std::string& folder, bool& read)
		{
			std::vector<std::string> names;
			DIR* dir = opendir(folder.c_str());
			read = dir != nullptr;
			if (!dir)
				return names;
			while (struct dirent* e = readdir(dir))
				if (std::strcmp(e->d_name, ".") && std::strcmp(e->d_name, ".."))
					names.push_back(e->d_name);
			closedir(dir);
			return names;
		}

		uint64_t TreeBytes(const std::string& path)
		{
			struct stat st;
			if (!Lstat(path, st))
				return 0;
			if (!S_ISDIR(st.st_mode))
				return S_ISREG(st.st_mode) ? static_cast<uint64_t>(st.st_size) : 0;
			uint64_t total = 0;
			bool read = false;
			for (const std::string& name : Names(path, read))
				total += TreeBytes(path + "/" + name);
			return total;
		}

		bool RemoveAll(const std::string& path)
		{
			struct stat st;
			if (!Lstat(path, st))
				return errno == ENOENT;
			if (!S_ISDIR(st.st_mode))
				return unlink(path.c_str()) == 0;
			bool read = false;
			for (const std::string& name : Names(path, read))
				RemoveAll(path + "/" + name);
			return rmdir(path.c_str()) == 0;
		}

		std::string Resolved(const std::string& path)
		{
			char buffer[PATH_MAX];
			return realpath(path.c_str(), buffer) ? std::string(buffer) : path;
		}

		bool Within(const std::string& path, const std::string& folder)
		{
			return path == folder || (path.size() > folder.size() && path.compare(0, folder.size(), folder) == 0 && path[folder.size()] == '/');
		}

		// Written whole, flushed to the drive and closed.
		bool WriteFlushed(const std::string& path, const std::string& text, int flags)
		{
			const int fd = open(path.c_str(), O_WRONLY | O_CREAT | flags, 0666);
			if (fd < 0)
				return false;
			size_t at = 0;
			while (at < text.size())
			{
				const ssize_t n = write(fd, text.data() + at, text.size() - at);
				if (n <= 0)
					break;
				at += static_cast<size_t>(n);
			}
			bool ok = at == text.size();
			ok = fsync(fd) == 0 && ok;
			ok = close(fd) == 0 && ok;
			return ok;
		}

		bool ReadText(const std::string& path, std::string& text)
		{
			FILE* f = std::fopen(path.c_str(), "rb");
			if (!f)
				return false;
			char buffer[4096];
			size_t n;
			while ((n = std::fread(buffer, 1, sizeof(buffer), f)) > 0)
				text.append(buffer, n);
			const bool ok = !std::ferror(f);
			std::fclose(f);
			return ok;
		}

		std::vector<std::string> Lines(const std::string& text)
		{
			std::vector<std::string> lines;
			for (size_t at = 0; at < text.size();)
			{
				size_t end = text.find('\n', at);
				if (end == std::string::npos)
					end = text.size();
				lines.push_back(Trim(text.substr(at, end - at)));
				at = end + 1;
			}
			return lines;
		}

		std::string Megabytes(uint64_t bytes)
		{
			char text[32];
			std::snprintf(text, sizeof(text), "%.1f MB", double(bytes) / double(1 << 20));
			return text;
		}

		// A part being copied is marked in the new folder until the move is done: a move begun again goes on
		// with it, and does not take it for data from before.
		std::string CopyingMark(const std::string& part) { return part + ".copying"; }
	}

	// ------------------------------------------------------------------ the choice

	DataFolder::DataFolder(std::string home, Log log, std::string mounts)
		: m_home(NoSlash(std::move(home))), m_mounts(NoSlash(std::move(mounts))), m_log(std::move(log)), m_current(m_home)
	{
	}

	DataFolder::~DataFolder()
	{
		m_cancel.store(true);
		Join();
	}

	void DataFolder::Say(const std::string& line) const
	{
		if (m_log)
			m_log(line);
	}

	const std::vector<const char*>& DataFolder::Parts()
	{
		// everything Cemu keeps under its user data and cache paths that is not listed in DataFolder.h as staying
		static const std::vector<const char*> parts = {
			"mlc01", "saveStates", "nfc", "cache", "covers", "graphicPacks", "mods", "screenshots", "dump", "sdcard", "cafeLibs", "memorySearcher", "resources",
			"keys.txt", "otp.bin", "seeprom.bin", "shareddata.bin",
		};
		return parts;
	}

	std::string DataFolder::ReadNote() const
	{
		std::string text;
		if (ReadText(NotePath(), text))
			for (const std::string& line : Lines(text))
				if (!line.empty() && line[0] == '/')
					return NoSlash(line);
		return std::string();
	}

	std::string DataFolder::Current() const
	{
		std::lock_guard lock(m_mutex);
		return m_current;
	}

	std::string DataFolder::Chosen() const { return ReadNote(); }

	void DataFolder::UseForNow(const std::string& folder)
	{
		std::lock_guard lock(m_mutex);
		m_current = NoSlash(folder);
	}

	std::string DataFolder::FindChosen() const
	{
		const std::string chosen = ReadNote();
		if (chosen.empty() || IsDir(chosen))
			return chosen;
		// a USB drive in another port has another number: the same folder on it, when it holds an MLC and only one does
		const std::string usb = m_mounts + "/usb";
		if (chosen.compare(0, usb.size(), usb) != 0)
			return std::string();
		const size_t slash = chosen.find('/', usb.size());
		if (slash == std::string::npos)
			return std::string();
		std::string found;
		for (int n = 0; n < 8; ++n)
		{
			const std::string other = usb + std::to_string(n) + chosen.substr(slash);
			if (!IsDir(other + "/mlc01"))
				continue;
			if (!found.empty())
				return std::string(); // two: the player says which
			found = other;
		}
		return found;
	}

	DataFolder::Start DataFolder::Begin()
	{
		FinishCutOffMove();
		Start start;
		start.folder = m_home;
		const std::string chosen = ReadNote();
		start.chosen = !chosen.empty();
		if (start.chosen)
		{
			const std::string found = FindChosen();
			if (found.empty())
			{
				start.missing = chosen;
				Say("the data folder " + chosen + " is not there; " + m_home + " is used for now (the choice is kept)");
			}
			else
			{
				start.folder = found;
				Say(found == chosen ? "the data folder is " + chosen : "the data folder " + chosen + " is at " + found + " today (another USB port)");
			}
		}
		else
			Say("no data folder was chosen yet; " + m_home + " is used");
		UseForNow(start.folder);
		return start;
	}

	bool DataFolder::Mounted(const std::string& path)
	{
		struct stat st, up;
		return stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode) && stat((path + "/..").c_str(), &up) == 0 && st.st_dev != up.st_dev;
	}

	bool DataFolder::FreeBytes(const std::string& path, uint64_t& free)
	{
#if defined(__PROSPERO__)
		struct statfs s;
		if (statfs(path.c_str(), &s) != 0 || s.f_bavail < 0)
			return false;
		free = static_cast<uint64_t>(s.f_bavail) * static_cast<uint64_t>(s.f_bsize);
#else
		struct statvfs s;
		if (statvfs(path.c_str(), &s) != 0)
			return false;
		free = static_cast<uint64_t>(s.f_bavail) * static_cast<uint64_t>(s.f_frsize);
#endif
		return true;
	}

	uint64_t DataFolder::Bytes(const std::string& folder) const
	{
		uint64_t total = 0;
		for (const char* part : Parts())
			total += TreeBytes(folder + "/" + part);
		return total;
	}

	bool DataFolder::Writable(const std::string& folder, std::string& why) const
	{
		if (folder.empty() || folder[0] != '/')
		{
			why = "it is not a folder on the console or a drive";
			return false;
		}
		// a path data-folder.txt could not give back as it is
		if (Trim(folder) != folder || folder.find_first_of("\r\n") != std::string::npos)
		{
			why = "its name begins or ends with a space";
			return false;
		}
		// a mount folder without its drive: what is written there is not on a drive
		if (Within(folder, m_mounts))
		{
			const std::string drive = folder.substr(0, folder.find('/', m_mounts.size() + 1));
			if (drive == m_mounts || !Mounted(drive))
			{
				why = "no drive is connected there";
				return false;
			}
		}
		if (!MakeFolders(folder))
		{
			why = std::string("the folder cannot be made (") + std::strerror(errno) + ")";
			return false;
		}
		const std::string probe = folder + "/.cemu-write-test";
		errno = 0;
		const bool wrote = WriteFlushed(probe, "ok", O_TRUNC);
		const int error = errno;
		unlink(probe.c_str());
		if (!wrote)
		{
			why = std::string("Cemu cannot write there (") + std::strerror(error ? error : EIO) + ")";
			return false;
		}
		return true;
	}

	bool DataFolder::Choose(const std::string& path, std::string& why)
	{
		const std::string folder = NoSlash(path);
		if (!Writable(folder, why))
			return false;
		MakeFolders(m_home);
		const std::string note = NotePath(), fresh = note + ".new";
		std::string before;
		const bool hadNote = There(note);
		if (hadNote && !ReadText(note, before))
		{
			why = "data-folder.txt cannot be read";
			return false;
		}
		// written beside it, flushed, put in its place and read back: a move deletes the old copy only then
		auto place = [&](const std::string& text) {
			if (WriteFlushed(fresh, text, O_TRUNC) && std::rename(fresh.c_str(), note.c_str()) == 0)
				return true;
			unlink(fresh.c_str());
			return false;
		};
		const bool placed = place("# The folder Cemu keeps its data in. Change it in Settings > Folders > Data Folder, which moves the data too.\n" + folder + "\n");
		if (!placed || ReadNote() != folder)
		{
			why = "the choice cannot be written to " + note;
			if (placed && (hadNote ? !place(before) : unlink(note.c_str()) != 0))
				Say("data-folder.txt cannot be put back as it was");
			return false;
		}
		UseForNow(folder);
		Say("the data folder is " + folder);
		return true;
	}

	std::string DataFolder::Refusal(const std::string& path) const
	{
		const std::string current = Current();
		const std::string from = Resolved(current), to = Resolved(NoSlash(path));
		if (from == to)
			return "it is the data folder already";
		for (const char* part : Parts())
		{
			if (Within(to, Resolved(current + "/" + part)))
				return std::string("it is inside the data folder's own ") + part + " folder";
			if (Within(from, to + "/" + part))
				return std::string("the data folder is inside its ") + part + " folder";
		}
		return std::string();
	}

	// ------------------------------------------------------------------ the move

	struct DataFolder::Copier
	{
		DataFolder& owner;
		std::string error;
		uint64_t copied = 0;
		unsigned files = 0;
		std::set<std::string> kept;	  // links and other entries that are no files: not copied, left where they are
		std::set<std::string> stayed; // files changed or made in the old folder after they were copied
		std::string notDeleted;
		bool cancelled = false;

		void Say(const std::string& file, uint64_t add)
		{
			std::lock_guard lock(owner.m_mutex);
			owner.m_progress.bytes += add;
			if (!file.empty())
				owner.m_progress.file = file;
		}

		bool Fail(const std::string& path, int code)
		{
			error = path + ": " + (code == ENOSPC ? "the drive is full" : code == EFBIG ? "the file is too large for the drive's format (FAT32: use exFAT)" : std::strerror(code));
			return false;
		}

		bool File(const std::string& from, const std::string& to, const std::string& shown, const struct stat& source)
		{
			// a move begun again: a file the earlier one copied whole (its date is set last) is not copied again
			struct stat there;
			if (Lstat(to, there) && S_ISREG(there.st_mode) && there.st_size == source.st_size &&
				std::llabs(static_cast<long long>(there.st_mtime) - static_cast<long long>(source.st_mtime)) <= 2) // (exFAT keeps dates to 2 s)
			{
				Say(shown, static_cast<uint64_t>(source.st_size));
				copied += static_cast<uint64_t>(source.st_size);
				return true;
			}
			const int in = open(from.c_str(), O_RDONLY);
			if (in < 0)
				return Fail(from, errno);
			const int out = open(to.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
			if (out < 0)
			{
				const int code = errno;
				close(in);
				return Fail(to, code);
			}
			Say(shown, 0);
			static thread_local std::vector<char> buffer(4u << 20);
			bool ok = true;
			uint64_t size = 0;
			while (ok)
			{
				if (owner.m_cancel.load())
				{
					cancelled = true;
					ok = false;
					error = "cancelled";
					break;
				}
				const ssize_t n = read(in, buffer.data(), buffer.size());
				if (n < 0)
					ok = Fail(from, errno);
				if (n <= 0)
					break;
				for (ssize_t done = 0; ok && done < n;)
				{
					const ssize_t w = write(out, buffer.data() + done, static_cast<size_t>(n - done));
					if (w <= 0)
						ok = Fail(to, w < 0 ? errno : ENOSPC);
					else
						done += w;
				}
				if (ok)
				{
					Say(std::string(), static_cast<uint64_t>(n));
					size += static_cast<uint64_t>(n);
				}
			}
			close(in);
			// on the drive before its source is deleted
			if (ok && fsync(out) != 0 && errno != EINVAL && errno != ENOSYS && errno != EOPNOTSUPP)
				ok = Fail(to, errno);
			if (close(out) != 0 && ok)
				ok = Fail(to, errno);
			if (!ok)
				return false;
			copied += size;
			++files;
			struct timeval times[2] = {{source.st_atime, 0}, {source.st_mtime, 0}};
			utimes(to.c_str(), times); // (when it fails, a move begun again copies the file again)
			return true;
		}

		bool Tree(const std::string& from, const std::string& to, const std::string& shown)
		{
			struct stat st;
			if (!Lstat(from, st))
				return errno == ENOENT || Fail(from, errno);
			if (!S_ISDIR(st.st_mode))
			{
				if (S_ISREG(st.st_mode))
					return File(from, to, shown, st);
				kept.insert(from);
				return true;
			}
			if (!IsDir(to) && mkdir(to.c_str(), 0777) != 0)
				return Fail(to, errno);
			bool read = false;
			const std::vector<std::string> names = Names(from, read);
			if (!read)
				return Fail(from, errno);
			for (const std::string& name : names)
				if (!Tree(from + "/" + name, to + "/" + name, shown + "/" + name))
					return false;
			return true;
		}

		// A copy gone on with, made like the data folder: what the data folder no longer has goes (a save
		// deleted since the earlier move would come back).
		bool Prune(const std::string& from, const std::string& to)
		{
			if (!IsDir(to))
				return true;
			bool read = false;
			for (const std::string& name : Names(to, read))
			{
				const std::string f = from + "/" + name, t = to + "/" + name;
				struct stat st;
				if (Lstat(f, st))
				{
					if (S_ISDIR(st.st_mode) && !Prune(f, t))
						return false;
				}
				else if (errno != ENOENT || !RemoveAll(t))
					return Fail(t, errno);
			}
			return read || Fail(to, errno);
		}

		// The old copy deleted, file by file: only what is at the new place, as large.
		void Remove(const std::string& path, const std::string& shown, const std::string& copy)
		{
			struct stat st, there;
			if (kept.count(path) || !Lstat(path, st))
				return;
			if (!S_ISDIR(st.st_mode))
			{
				if (S_ISREG(st.st_mode) && (!Lstat(copy, there) || !S_ISREG(there.st_mode) || there.st_size != st.st_size))
					stayed.insert(path);
				else if (unlink(path.c_str()) == 0)
					Say(shown, S_ISREG(st.st_mode) ? static_cast<uint64_t>(st.st_size) : 0);
				else if (notDeleted.empty())
					notDeleted = path + " (" + std::strerror(errno) + ")";
				return;
			}
			bool read = false;
			for (const std::string& name : Names(path, read))
				Remove(path + "/" + name, shown + "/" + name, copy + "/" + name);
			if (rmdir(path.c_str()) != 0 && !Holds(kept, path) && !Holds(stayed, path) && notDeleted.empty())
				notDeleted = path + " (" + std::strerror(errno) + ")";
		}

		static bool Holds(const std::set<std::string>& set, const std::string& folder)
		{
			const auto it = set.lower_bound(folder + "/");
			return it != set.end() && Within(*it, folder);
		}
	};

	bool DataFolder::Journal(const std::string& line, bool fresh) const
	{
		return WriteFlushed(JournalPath(), line + "\n", fresh ? O_TRUNC : O_APPEND);
	}

	bool DataFolder::StartMove(const std::string& path)
	{
		const std::string to = NoSlash(path), from = Current();
		{
			std::lock_guard lock(m_mutex);
			if (m_progress.running)
				return false;
			m_progress = Progress{};
			m_progress.running = true;
			m_progress.from = from;
			m_progress.to = to;
		}
		Join();
		m_cancel.store(false);
		m_thread = std::thread([this, from, to] {
			std::string why, note;
			const bool ok = Run(from, to, why, note);
			std::lock_guard lock(m_mutex);
			m_progress.running = false;
			m_progress.done = true;
			m_progress.ok = ok;
			m_progress.error = why;
			m_progress.note = note;
		});
		return true;
	}

	DataFolder::Progress DataFolder::GetProgress() const
	{
		std::lock_guard lock(m_mutex);
		return m_progress;
	}

	void DataFolder::Join()
	{
		if (m_thread.joinable())
			m_thread.join();
	}

	bool DataFolder::Run(const std::string& from, const std::string& to, std::string& why, std::string& note)
	{
		if (!Writable(to, why))
			return false;
		why = Refusal(to);
		if (!why.empty())
			return false;
		const uint64_t total = Bytes(from);
		{
			std::lock_guard lock(m_mutex);
			m_progress.total = total;
		}
		struct stat a, b;
		const bool oneDrive = stat(from.c_str(), &a) == 0 && stat(to.c_str(), &b) == 0 && a.st_dev == b.st_dev;
		uint64_t free = 0, already = 0;
		for (const char* part : Parts())
			if (There(CopyingMark(to + "/" + part)))
				already += TreeBytes(to + "/" + part);
		if (!oneDrive && FreeBytes(to, free) && free + already < total)
		{
			why = "there is not enough room: the data is " + Megabytes(total) + ", " + Megabytes(free) + " is free";
			return false;
		}
		Say("moving " + Megabytes(total) + " from " + from + " to " + to + (oneDrive ? " (one drive: renamed)" : " (another drive: copied)"));
		MakeFolders(m_home);
		if (!Journal(from + "\n" + to, true))
		{
			why = std::string("the move's journal cannot be written (") + std::strerror(errno) + ")";
			return false;
		}

		Copier copier{*this, {}, 0, 0, {}, {}, {}, false};
		std::vector<std::string> copied;
		std::vector<std::pair<std::string, std::string>> renamed, asides; // (where it is, where it was)
		const auto t0 = std::time(nullptr);
		bool ok = true;
		for (const char* part : Parts())
		{
			const std::string source = from + "/" + part, target = to + "/" + part, mark = CopyingMark(target);
			if (!There(source))
				continue;
			const bool goesOn = There(mark);
			if (goesOn)
				Say(std::string(part) + ": the copy an earlier move began goes on");
			else if (There(target))
			{
				// the new folder's own data from before: kept beside it
				const std::string aside = target + ".old-" + std::to_string(static_cast<long long>(std::time(nullptr)));
				if (!Journal(std::string("aside ") + part + " " + aside, false) || rename(target.c_str(), aside.c_str()) != 0)
				{
					why = target + " is there already and cannot be put aside (" + std::strerror(errno) + ")";
					ok = false;
					break;
				}
				asides.emplace_back(aside, target);
				Say(std::string(part) + ": the one that was in " + to + " is kept as " + aside);
			}
			if (!goesOn)
			{
				if (!Journal(std::string("rename ") + part, false))
				{
					why = std::string("the move's journal cannot be written (") + std::strerror(errno) + ")";
					ok = false;
					break;
				}
				if (rename(source.c_str(), target.c_str()) == 0)
				{
					renamed.emplace_back(target, source);
					copier.Say(part, TreeBytes(target));
					continue;
				}
				if (errno != EXDEV)
					Say(std::string(part) + " cannot be renamed (" + std::strerror(errno) + "): copied");
				if (!WriteFlushed(mark, "", O_TRUNC))
				{
					why = mark + ": " + std::strerror(errno);
					ok = false;
					break;
				}
			}
			if (!copier.Tree(source, target, part) || (goesOn && !copier.Prune(source, target)))
			{
				why = copier.error;
				ok = false;
				break;
			}
			copied.push_back(part);
		}
		if (ok)
			ok = Choose(to, why);
		if (!ok)
		{
			for (const auto& [is, was] : renamed)
				if (rename(is.c_str(), was.c_str()) != 0)
					Say(is + " cannot be put back (" + std::strerror(errno) + ")");
			for (const auto& [is, was] : asides)
				if (!There(was))
					rename(is.c_str(), was.c_str());
			unlink(JournalPath().c_str());
			if (copier.cancelled)
				why = "cancelled";
			Say("the move stopped: " + why + "; the data folder stays " + from + (copier.files ? " (what was copied is left in " + to + ")" : ""));
			return false;
		}
		unlink(JournalPath().c_str());
		for (const std::string& part : copied)
			unlink(CopyingMark(to + "/" + part).c_str());
		if (!copied.empty())
		{
			{
				std::lock_guard lock(m_mutex);
				m_progress.removing = true;
				m_progress.bytes = 0;
				m_progress.total = copier.copied;
				m_progress.file.clear();
			}
			const double seconds = std::difftime(std::time(nullptr), t0);
			char line[96];
			std::snprintf(line, sizeof(line), "%s in %u files copied in %.0f s", Megabytes(copier.copied).c_str(), copier.files, seconds);
			Say(std::string(line) + "; deleting the old copy in " + from);
			for (const std::string& part : copied)
				copier.Remove(from + "/" + part, part, to + "/" + part);
		}
		if (!copier.notDeleted.empty())
			note = "Not all of the old copy could be deleted: " + copier.notDeleted + ".";
		if (!copier.stayed.empty())
			note += (note.empty() ? "" : " ") + std::to_string(copier.stayed.size()) + " changed during the move and stayed in " + from + ": " + *copier.stayed.begin() + ".";
		if (!copier.kept.empty())
			note += (note.empty() ? "" : " ") + std::to_string(copier.kept.size()) + " links stayed in " + from + ": " + *copier.kept.begin() + ".";
		Say("the data was moved to " + to + (note.empty() ? "" : "; " + note));
		return true;
	}

	void DataFolder::FinishCutOffMove() const
	{
		std::string text;
		if (!There(JournalPath()) || !ReadText(JournalPath(), text))
			return;
		const std::vector<std::string> lines = Lines(text);
		std::string noted = ReadNote();
		if (noted.empty())
			noted = m_home;
		// data-folder.txt still names the old folder: what was renamed goes back, then what was put aside
		if (lines.size() >= 2 && !lines[0].empty() && !lines[1].empty() && noted == lines[0])
		{
			const std::string &from = lines[0], &to = lines[1];
			if (!IsDir(to))
			{
				// its drive is not there now: kept for the start that has it
				Say("a move from " + from + " to " + to + " stopped before its end, and " + to + " is not there now");
				return;
			}
			Say("a move from " + from + " to " + to + " stopped before its end: what it renamed is put back");
			for (size_t i = 2; i < lines.size(); ++i)
			{
				if (lines[i].compare(0, 7, "rename ") != 0)
					continue;
				const std::string part = lines[i].substr(7), source = from + "/" + part, target = to + "/" + part;
				if (part.empty() || part.find('/') != std::string::npos || There(source) || !There(target) || There(CopyingMark(target)))
					continue; // not renamed, or a copy
				Say(rename(target.c_str(), source.c_str()) == 0 ? part + " put back in " + from
															  : part + " cannot be put back (" + std::strerror(errno) + "): it is in " + to);
			}
			for (size_t i = 2; i < lines.size(); ++i)
			{
				if (lines[i].compare(0, 6, "aside ") != 0)
					continue;
				const size_t space = lines[i].find(' ', 6);
				if (space == std::string::npos)
					continue;
				const std::string target = to + "/" + lines[i].substr(6, space - 6), aside = lines[i].substr(space + 1);
				if (Within(aside, to) && aside.compare(0, target.size() + 5, target + ".old-") == 0 && !There(target) && There(aside))
					rename(aside.c_str(), target.c_str());
			}
		}
		unlink(JournalPath().c_str());
	}
}
