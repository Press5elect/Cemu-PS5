// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
//
// vulkan/MemoryReserve.h with memory that is only counted: what is made ahead, taken, made again and given back.
#include "vulkan/MemoryReserve.h"
#include "host_check.h"

#include <atomic>
#include <chrono>

// the condition is its own message; one with a comma goes in twice the brackets
#define OK(...) CHECK((__VA_ARGS__), "%s", #__VA_ARGS__)

namespace
{
	struct Chunk { uint32_t type; int id; };
	struct Buffer { int id; };
	using Reserve = ps5::vulkan::MemoryReserve<Chunk, Buffer>;

	std::atomic<int> s_chunks, s_buffers, s_alive, s_next;
	std::atomic<uint64_t> s_free;

	Reserve::Source Source()
	{
		s_chunks = s_buffers = s_alive = 0;
		s_free = 8ull << 30;
		Reserve::Source source;
		source.makeChunk = [](uint32_t type) -> std::optional<Chunk> { s_chunks++; s_alive++; return Chunk{type, s_next++}; };
		source.makeBuffer = []() -> std::optional<Buffer> { s_buffers++; s_alive++; return Buffer{s_next++}; };
		source.freeChunk = [](Chunk&) { s_alive--; };
		source.freeBuffer = [](Buffer&) { s_alive--; };
		source.freeBytes = [] { return s_free.load(); };
		return source;
	}
	bool Soon(auto condition)
	{
		for (int i = 0; i < 2000; ++i)
		{
			if (condition())
				return true;
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		return false;
	}
}

int main()
{
	{
		Reserve reserve(Source());
		OK(!reserve.TakeChunk(1) && !reserve.TakeBuffer()); // nothing was asked for
		reserve.WantChunks(1);
		OK(Soon([] { return s_chunks == static_cast<int>(Reserve::kChunks); }));
		OK(!reserve.TakeChunk(2)); // another memory type
		// a burst: what is ready comes at once, and it is filled up again
		int got = 0;
		OK(Soon([&] { if (const auto chunk = reserve.TakeChunk(1)) { got++; s_alive--; OK(chunk->type == 1); } return got == 12; }));
		OK(Soon([] { return s_alive == static_cast<int>(Reserve::kChunks); }));
		// the buffers are made once
		reserve.WantBuffers();
		int buffers = 0;
		OK(Soon([&] { if (reserve.TakeBuffer()) { buffers++; s_alive--; } return buffers == static_cast<int>(Reserve::kBuffers); }));
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
		OK(!reserve.TakeBuffer() && s_buffers == static_cast<int>(Reserve::kBuffers));
	}
	OK(s_alive == 0); // the title's end
	{
		Reserve reserve(Source());
		s_free = 2ull << 30; // enough for buffers, not for chunks
		reserve.WantChunks(3);
		reserve.WantBuffers();
		OK(Soon([] { return s_buffers == static_cast<int>(Reserve::kBuffers); }));
		std::this_thread::sleep_for(std::chrono::milliseconds(20));
		OK(s_chunks == 0 && !reserve.TakeChunk(3));
		s_free = 8ull << 30; // another title's memory came back: the next look finds it
		OK(!reserve.TakeChunk(3));
		OK(Soon([] { return s_chunks == static_cast<int>(Reserve::kChunks); }));
	}
	OK(s_alive == 0);
	for (int i = 0; i < 50; ++i)
	{
		Reserve reserve(Source());
		reserve.WantChunks(1);
		reserve.WantBuffers();
		if (i % 2)
			std::this_thread::sleep_for(std::chrono::microseconds(i * 5));
		reserve.GiveUp(); // memory ran out, also while one is being made
		OK(s_alive == 0);
		const int made = s_chunks + s_buffers;
		OK(!reserve.TakeChunk(1) && !reserve.GiveUp());
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
		OK(s_chunks + s_buffers == made);
	}
	OK(s_alive == 0);
	std::printf("memory reserve: %u checks, %u failed\n", g_checks, g_failed);
	return g_failed ? 1 : 0;
}
