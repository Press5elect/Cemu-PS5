// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - whether the running game is saving. See SaveWatch.h.
#include "saves/SaveWatch.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <mutex>
#include <set>

#include <fcntl.h>
#include <strings.h>
#include <unistd.h>

namespace ps5::savewatch
{
	namespace
	{
		constexpr std::string_view kMounted = "/vol/save/", kStorage = "/vol/storage_mlc01/usr/save/";

		struct File
		{
			std::string path;
			bool changed = false;
		};
		std::mutex s_mutex;
		std::map<const void*, File> s_files; // open to be written
		std::set<std::string> s_changed;	 // since the last save was taken as complete
		std::atomic<uint64_t> s_changes{0};
		std::atomic<int> s_requests{0};

		bool IsIn(std::string_view path, std::string_view folder)
		{
			return path.size() > folder.size() && strncasecmp(path.data(), folder.data(), folder.size()) == 0;
		}

		bool ToDisk(const std::string& path)
		{
			const int fd = open(path.c_str(), O_RDONLY);
			if (fd < 0)
				return true; // removed or renamed since
			const bool ok = fsync(fd) == 0;
			close(fd);
			return ok;
		}

		bool FileOpen()
		{
			std::lock_guard lock(s_mutex);
			return std::ranges::any_of(s_files, [](const auto& f) { return f.second.changed; });
		}
	}

	bool IsSave(std::string_view path)
	{
		return IsIn(path, kMounted) || IsIn(path, kStorage);
	}

	void Opened(const void* file, std::string_view path, bool changed)
	{
		if (!IsSave(path))
			return;
		{
			std::lock_guard lock(s_mutex);
			s_files[file] = {std::string(path), changed};
			if (changed)
				s_changed.emplace(path);
		}
		if (changed)
			s_changes.fetch_add(1);
	}

	bool Watched(const void* file)
	{
		std::lock_guard lock(s_mutex);
		return s_files.contains(file);
	}

	void Wrote(const void* file)
	{
		{
			std::lock_guard lock(s_mutex);
			const auto it = s_files.find(file);
			if (it == s_files.end())
				return;
			it->second.changed = true;
			s_changed.insert(it->second.path);
		}
		s_changes.fetch_add(1);
	}

	void Closed(const void* file)
	{
		{
			std::lock_guard lock(s_mutex);
			const auto it = s_files.find(file);
			if (it == s_files.end())
				return;
			const bool changed = it->second.changed;
			s_files.erase(it);
			if (!changed)
				return;
		}
		s_changes.fetch_add(1);
	}

	void Changed(std::string_view path)
	{
		if (!IsSave(path))
			return;
		{
			std::lock_guard lock(s_mutex);
			s_changed.emplace(path);
		}
		s_changes.fetch_add(1);
	}

	Request::Request(bool save) : m_save(save)
	{
		if (m_save)
			s_requests.fetch_add(1);
	}

	Request::~Request()
	{
		if (m_save)
			s_requests.fetch_sub(1);
	}

	std::string HostPath(std::string_view path, const std::string& mlc, uint64_t titleId)
	{
		if (IsIn(path, kStorage))
			return mlc + "/usr/save/" + std::string(path.substr(kStorage.size()));
		if (!IsIn(path, kMounted))
			return {};
		char folder[64]; // as nn_acp's ACPMountSaveDir
		std::snprintf(folder, sizeof(folder), "/usr/save/%08x/%08x/user/", static_cast<uint32_t>(titleId >> 32) & ~0xCu, static_cast<uint32_t>(titleId));
		return mlc + folder + std::string(path.substr(kMounted.size()));
	}

	Gate::Gate(std::string mlc, uint64_t titleId, std::function<void(const std::string&)> line)
		: m_mlc(std::move(mlc)), m_titleId(titleId), m_line(std::move(line)), m_seen(s_changes.load())
	{
		std::lock_guard lock(s_mutex);
		s_changed.clear();
	}

	Gate::~Gate() = default; // a future of std::async waits for its thread

	bool Gate::Idle()
	{
		return s_requests.load() == 0;
	}

	void Gate::Look(double seconds, bool running)
	{
		const bool idle = Idle(); // before the changes: a request that ends in between has counted its own
		const uint64_t changes = s_changes.load();
		if (running && m_saving)
			m_long += seconds;
		if (changes != m_seen || !idle)
		{
			m_seen = changes;
			m_quiet = 0.0;
			m_saving = true;
		}
		else if (running)
			m_quiet += seconds;
		if (!m_saving)
			return;
		if (m_toDisk.valid())
		{
			if (m_toDisk.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
				return;
			m_line(m_toDisk.get());
			if (m_quiet >= kSettled) // nothing more came meanwhile
			{
				m_saving = m_endless = false;
				m_long = 0.0;
			}
			return;
		}
		if (idle && m_quiet >= (FileOpen() ? kFileOpen : kSettled))
		{
			std::vector<std::string> paths; // each file, and the folder that holds its name
			{
				std::lock_guard lock(s_mutex);
				std::set<std::string> all;
				for (const std::string& path : s_changed)
				{
					const std::string file = HostPath(path, m_mlc, m_titleId);
					all.insert(file);
					all.insert(file.substr(0, file.find_last_of('/')));
				}
				s_changed.clear();
				paths.assign(all.begin(), all.end());
			}
			m_toDisk = std::async(std::launch::async, [paths = std::move(paths), took = m_long - m_quiet] {
				const auto start = std::chrono::steady_clock::now();
				const auto failed = std::ranges::count_if(paths, [](const std::string& path) { return !ToDisk(path); });
				char text[160];
				std::snprintf(text, sizeof(text), "saves: the game saved (%.1f s); on the disk %.0f ms later%s", std::max(0.0, took),
							  std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count(), failed ? ", NOT all of it" : "");
				return std::string(text);
			});
			return;
		}
		if (m_long >= kLongest && !m_endless)
		{
			m_endless = true;
			m_line("saves: the game has written to its save for 30 s without a pause; it can be paused and ended between two writes");
		}
	}
}
