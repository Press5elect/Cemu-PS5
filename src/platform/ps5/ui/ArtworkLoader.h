// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher's artwork: read and decoded on a worker thread, uploaded on the UI thread.
//
// The worker asks the library for the picture (ILibrary::LoadArt: mount, read, decode), resizes it to the
// size it is drawn at in output pixels (no mip-maps on the GPU side), and hands the pixels over. The UI
// thread uploads at most a few a frame (TextureQueue, research/07 1.4) and keeps an LRU of textures; a
// texture evicted or released goes into the batched delete list. Nothing is written to storage here:
// the console's library keeps the games' covers in a folder (frontend/CoverCache.h).
#pragma once

#include "ui/Image.h"
#include "ui/Library.h"

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace ps5::ui
{
	enum class ArtState : uint8_t
	{
		Loading,
		Ready,
		Missing, // the title has no such picture, or it could not be decoded
	};

	struct ArtView
	{
		ArtState state = ArtState::Loading;
		Texture texture;
	};

	class ArtworkLoader
	{
	public:
		ArtworkLoader() = default;
		~ArtworkLoader();
		ArtworkLoader(const ArtworkLoader&) = delete;
		ArtworkLoader& operator=(const ArtworkLoader&) = delete;

		void Start(ILibrary* library, int capacity);
		void Stop(); // joins the worker; textures are left to ReleaseAll

		// Called once a frame on the UI thread: takes the decoded pictures and uploads within the budget.
		void Pump(ITextureHost& host, TextureQueue& queue, uint64_t frame);
		// What the UI draws for a title's picture; asks for it if it is not there. `w`/`h`: the size it is
		// drawn at, in output pixels.
		ArtView Get(uint64_t titleId, ArtKind kind, int w, int h, uint64_t frame);
		// Every texture to the delete list (screen change, renderer going away before a title starts).
		void ReleaseAll(TextureQueue& queue);
		// Forget pictures of titles no longer listed, or all (rescan).
		void Invalidate(TextureQueue& queue);

		bool Idle() const;
		size_t Resident() const { return m_entries.size(); }
		uint32_t Decoded() const { return m_decoded; }

	private:
		struct Key
		{
			uint64_t value;
			bool operator==(const Key& o) const { return value == o.value; }
		};
		struct KeyHash
		{
			size_t operator()(const Key& k) const { return static_cast<size_t>(k.value ^ (k.value >> 29) * 0x9E3779B97F4A7C15ull); }
		};
		struct Entry
		{
			ArtState state = ArtState::Loading;
			Texture texture;
			uint64_t lastUsed = 0;
			uint32_t generation = 0; // which request a result answers
		};
		struct Job
		{
			Key key;
			uint64_t titleId;
			ArtKind kind;
			int w, h;
			uint32_t generation;
		};
		struct Done
		{
			Key key;
			uint32_t generation;
			bool ok;
			Image image;
		};

		static Key MakeKey(uint64_t titleId, ArtKind kind) { return Key{(titleId << 1) ^ static_cast<uint64_t>(kind)}; }
		void Worker();
		void Evict(TextureQueue& queue, uint64_t frame);

		ILibrary* m_library = nullptr;
		int m_capacity = 96;
		std::unordered_map<Key, Entry, KeyHash> m_entries;
		uint32_t m_nextGeneration = 1;
		uint32_t m_decoded = 0;

		mutable std::mutex m_mutex;
		std::condition_variable m_wake;
		std::deque<Job> m_jobs;
		std::vector<Done> m_done;
		std::vector<Done> m_doneSwap;
		bool m_busy = false;
		bool m_quit = false;
		std::thread m_thread;
	};
}
