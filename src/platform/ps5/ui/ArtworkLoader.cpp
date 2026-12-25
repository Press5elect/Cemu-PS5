// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher's artwork (ArtworkLoader.h).

#include "ui/ArtworkLoader.h"

#include <algorithm>

namespace ps5::ui
{
	ArtworkLoader::~ArtworkLoader()
	{
		Stop();
	}

	void ArtworkLoader::Start(ILibrary* library, int capacity)
	{
		Stop();
		m_library = library;
		m_capacity = std::max(16, capacity);
		m_entries.reserve(static_cast<size_t>(m_capacity) * 2);
		m_done.reserve(16);
		m_doneSwap.reserve(16);
		m_quit = false;
		m_thread = std::thread([this] { Worker(); });
	}

	void ArtworkLoader::Stop()
	{
		if (!m_thread.joinable())
			return;
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			m_quit = true;
			m_jobs.clear();
		}
		m_wake.notify_all();
		m_thread.join();
	}

	void ArtworkLoader::Worker()
	{
		for (;;)
		{
			Job job;
			{
				std::unique_lock<std::mutex> lock(m_mutex);
				m_wake.wait(lock, [this] { return m_quit || !m_jobs.empty(); });
				if (m_quit)
					return;
				// Newest first: the title the person just moved to matters more than the ones scrolled past.
				job = m_jobs.back();
				m_jobs.pop_back();
				m_busy = true;
			}
			Done done;
			done.key = job.key;
			done.generation = job.generation;
			Image decoded;
			done.ok = m_library && m_library->LoadArt(job.titleId, job.kind, decoded) && !decoded.Empty();
			if (done.ok)
			{
				if (decoded.width != job.w || decoded.height != job.h)
					Resize(decoded, job.w, job.h, done.image);
				else
					done.image = std::move(decoded);
			}
			std::lock_guard<std::mutex> lock(m_mutex);
			m_done.push_back(std::move(done));
			m_busy = false;
		}
	}

	bool ArtworkLoader::Idle() const
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		return m_jobs.empty() && !m_busy && m_done.empty();
	}

	void ArtworkLoader::Pump(ITextureHost& host, TextureQueue& queue, uint64_t frame)
	{
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			if (m_done.empty() && m_doneSwap.empty())
				return;
			// Results not uploaded last frame (budget) stay at the front.
			for (Done& d : m_done)
				m_doneSwap.push_back(std::move(d));
			m_done.clear();
		}
		size_t used = 0;
		for (; used < m_doneSwap.size(); ++used)
		{
			Done& d = m_doneSwap[used];
			auto it = m_entries.find(d.key);
			if (it == m_entries.end() || it->second.generation != d.generation)
				continue; // forgotten meanwhile
			if (!d.ok)
			{
				it->second.state = ArtState::Missing;
				continue;
			}
			if (!queue.CanUpload())
				break;
			it->second.texture = queue.Upload(host, d.image);
			it->second.state = it->second.texture.Valid() ? ArtState::Ready : ArtState::Missing;
			++m_decoded;
		}
		m_doneSwap.erase(m_doneSwap.begin(), m_doneSwap.begin() + static_cast<std::ptrdiff_t>(used));
		Evict(queue, frame);
	}

	ArtView ArtworkLoader::Get(uint64_t titleId, ArtKind kind, int w, int h, uint64_t frame)
	{
		const Key key = MakeKey(titleId, kind);
		auto it = m_entries.find(key);
		if (it != m_entries.end())
		{
			it->second.lastUsed = frame;
			return ArtView{it->second.state, it->second.texture};
		}
		Entry entry;
		entry.lastUsed = frame;
		entry.generation = m_nextGeneration++;
		m_entries.emplace(key, entry);
		{
			std::lock_guard<std::mutex> lock(m_mutex);
			m_jobs.push_back(Job{key, titleId, kind, std::max(1, w), std::max(1, h), entry.generation});
		}
		m_wake.notify_one();
		return ArtView{};
	}

	void ArtworkLoader::Evict(TextureQueue& queue, uint64_t frame)
	{
		while (m_entries.size() > static_cast<size_t>(m_capacity))
		{
			auto oldest = m_entries.end();
			for (auto it = m_entries.begin(); it != m_entries.end(); ++it)
			{
				if (it->second.lastUsed + 1 >= frame)
					continue; // drawn this frame or the last
				if (oldest == m_entries.end() || it->second.lastUsed < oldest->second.lastUsed)
					oldest = it;
			}
			if (oldest == m_entries.end())
				return;
			queue.Release(oldest->second.texture);
			m_entries.erase(oldest);
		}
	}

	void ArtworkLoader::ReleaseAll(TextureQueue& queue)
	{
		for (auto& [key, entry] : m_entries)
			queue.Release(entry.texture);
		m_entries.clear();
		std::lock_guard<std::mutex> lock(m_mutex);
		m_jobs.clear();
		m_done.clear();
		m_doneSwap.clear();
	}

	void ArtworkLoader::Invalidate(TextureQueue& queue)
	{
		ReleaseAll(queue);
	}
}
