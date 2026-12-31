// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - graphics memory made before it is needed (VKRMemoryManager).
//
// The driver clears each block of memory it gets from the console, which takes milliseconds for 128 MiB. Where a
// game's world appears, Cemu needs five or more of them for textures and seven upload buffers within a few pictures,
// and made them on the GPU thread. Here a thread of its own makes them ahead. Whoever finds none makes one as before.
#pragma once

#include <algorithm>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

namespace ps5::vulkan
{
	// Chunk and Buffer are what the renderer gives and takes; the tests use their own (ps5/tests/vulkan/memory_reserve_test.cpp).
	template<typename Chunk, typename Buffer>
	class MemoryReserve
	{
	public:
		struct Source
		{
			std::function<std::optional<Chunk>(uint32_t type)> makeChunk;
			std::function<std::optional<Buffer>()> makeBuffer;
			std::function<void(Chunk&)> freeChunk;
			std::function<void(Buffer&)> freeBuffer;
			std::function<uint64_t()> freeBytes; // what the console has left
		};
		static constexpr size_t kChunks = 4;	 // held ready, made again as they are taken
		static constexpr size_t kBuffers = 7;	 // made once: the renderer keeps those it took
		static constexpr uint64_t kChunkLeast = 3ull << 30;	 // no block is made ahead with less than this free
		static constexpr uint64_t kBufferLeast = 3ull << 29;

		explicit MemoryReserve(Source source) : m_source(std::move(source)) {}
		~MemoryReserve()
		{
			{
				std::lock_guard lock(m_mutex);
				m_end = true;
			}
			m_wake.notify_all();
			if (m_thread.joinable())
				m_thread.join();
			FreeAll();
		}
		MemoryReserve(const MemoryReserve&) = delete;
		MemoryReserve& operator=(const MemoryReserve&) = delete;

		// Textures are made in this memory type: from now on there are chunks of it.
		void WantChunks(uint32_t type)
		{
			std::lock_guard lock(m_mutex);
			if (m_type)
				return; // the type of the first textures is nearly all textures' type
			m_type = type;
			Wake();
		}
		void WantBuffers()
		{
			std::lock_guard lock(m_mutex);
			if (m_wantBuffers)
				return;
			m_wantBuffers = true;
			Wake();
		}
		std::optional<Chunk> TakeChunk(uint32_t type)
		{
			std::lock_guard lock(m_mutex);
			if (m_type != type)
				return std::nullopt;
			return Take(m_chunks);
		}
		std::optional<Buffer> TakeBuffer()
		{
			std::lock_guard lock(m_mutex);
			return Take(m_buffers);
		}
		// Memory ran out: what is held goes back, and nothing more is made ahead. True: something went back.
		bool GiveUp()
		{
			std::unique_lock lock(m_mutex);
			m_off = true;
			m_idle.wait(lock, [this] { return !m_making; });
			const bool any = !m_chunks.empty() || !m_buffers.empty();
			FreeAll();
			return any;
		}

	private:
		template<typename T>
		std::optional<T> Take(std::vector<T>& from)
		{
			std::optional<T> taken;
			if (!from.empty())
			{
				taken = std::move(from.back());
				from.pop_back();
			}
			Wake();
			return taken;
		}
		void Wake()
		{
			m_look = true;
			if (!m_thread.joinable() && !m_off)
				m_thread = std::thread([this] { Run(); });
			m_wake.notify_all();
		}
		void Run()
		{
			std::unique_lock lock(m_mutex);
			while (true)
			{
				m_wake.wait(lock, [this] { return m_end || m_look; });
				if (m_end)
					return;
				m_look = false;
				while (!m_end && !m_off && MakeOne(lock))
					;
			}
		}
		bool MakeOne(std::unique_lock<std::mutex>& lock)
		{
			const bool buffer = m_wantBuffers && m_buffersMade < kBuffers;
			const bool chunk = !buffer && m_type && m_chunks.size() < kChunks;
			if (!buffer && !chunk)
				return false;
			const uint32_t type = m_type.value_or(0);
			m_making = true;
			lock.unlock();
			std::optional<Chunk> newChunk;
			std::optional<Buffer> newBuffer;
			if (m_source.freeBytes() >= (buffer ? kBufferLeast : kChunkLeast))
			{
				if (buffer)
					newBuffer = m_source.makeBuffer();
				else
					newChunk = m_source.makeChunk(type);
			}
			lock.lock();
			m_making = false;
			if (newBuffer)
			{
				m_buffers.push_back(std::move(*newBuffer));
				m_buffersMade++;
			}
			if (newChunk)
				m_chunks.push_back(std::move(*newChunk));
			m_idle.notify_all();
			return newBuffer || newChunk; // else: not enough memory now; the next Take looks again
		}
		void FreeAll()
		{
			for (auto& chunk : m_chunks)
				m_source.freeChunk(chunk);
			for (auto& buffer : m_buffers)
				m_source.freeBuffer(buffer);
			m_chunks.clear();
			m_buffers.clear();
		}

		Source m_source;
		std::mutex m_mutex;
		std::condition_variable m_wake, m_idle;
		std::thread m_thread;
		std::optional<uint32_t> m_type;
		std::vector<Chunk> m_chunks;
		std::vector<Buffer> m_buffers;
		size_t m_buffersMade = 0;
		bool m_wantBuffers = false, m_look = false, m_making = false, m_off = false, m_end = false;
	};
}
