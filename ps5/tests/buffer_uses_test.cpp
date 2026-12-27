// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// The PC's test of vulkan/BufferUses.h: a buffer of the test's own is changed and read by made-up draws in random order,
// on a model of the GPU that runs the command buffers late, in order. Whatever way BufferUses gives for new data, each
// draw must read what was there when it was recorded.

#include "vulkan/BufferUses.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <random>

using ps5::vulkan::BufferUses;
using Way = BufferUses::Way;

namespace
{
	constexpr uint32_t kSize = 48 * 1024;
	struct Command
	{
		bool draw;
		uint32_t offset;
		std::vector<uint8_t> bytes; // a copy's data, or what the draw must find
	};
	struct CommandBuffer
	{
		std::vector<Command> ahead, commands;
	};
} // namespace

int main()
{
	std::mt19937 engine(5);
	const auto random = [&engine] { return static_cast<uint32_t>(engine()); };
	std::vector<uint8_t> gpu(kSize), now(kSize); // what the GPU's buffer holds, and what draws recorded now must find
	uint64_t ways[3]{}, draws = 0, wrong = 0;
	for (int round = 0; round < 40; ++round)
	{
		BufferUses uses;
		uses.Init(kSize);
		std::fill(gpu.begin(), gpu.end(), 0);
		std::fill(now.begin(), now.end(), 0);
		std::deque<CommandBuffer> pending(1); // the last one is being recorded
		uint64_t recording = 0, finished = 0;
		uint32_t boundOffset = 0, boundSize = 0;
		uint64_t boundIn = ~0ull;
		const auto range = [&](uint32_t& offset, uint32_t& size) {
			size = 1 + random() % (random() % 8 ? 700 : 9000);
			offset = random() % (kSize - size);
		};
		for (int step = 0; step < 6000; ++step)
		{
			uint32_t offset, size;
			range(offset, size);
			switch (random() % 8)
			{
			case 0: // the command buffer is submitted
				pending.emplace_back();
				++recording;
				break;
			case 1: // the GPU runs the oldest one
				if (pending.size() < 2)
					break;
				for (auto* list : {&pending.front().ahead, &pending.front().commands})
					for (const Command& c : *list)
						if (!c.draw)
							std::memcpy(gpu.data() + c.offset, c.bytes.data(), c.bytes.size());
						else
							wrong += std::memcmp(gpu.data() + c.offset, c.bytes.data(), c.bytes.size()) != 0;
				pending.pop_front();
				++finished;
				break;
			case 2:
			case 3:
			case 4: // a draw with buffers of its own
				boundOffset = offset, boundSize = size, boundIn = recording;
				uses.Use(offset, size, recording);
				pending.back().commands.push_back({true, offset, {now.begin() + offset, now.begin() + offset + size}});
				++draws;
				break;
			case 5: // a draw that goes on with the last one's
				if (boundIn == ~0ull)
					break;
				if (boundIn != recording)
					uses.UsesUnknown(recording);
				pending.back().commands.push_back({true, boundOffset, {now.begin() + boundOffset, now.begin() + boundOffset + boundSize}});
				++draws;
				break;
			default: // new data
				std::vector<uint8_t> data(size);
				for (uint8_t& b : data)
					b = static_cast<uint8_t>(random());
				std::memcpy(now.data() + offset, data.data(), size);
				const Way way = uses.WayFor(offset, size, recording, finished);
				++ways[static_cast<size_t>(way)];
				if (way == Way::Direct)
					std::memcpy(gpu.data() + offset, data.data(), size);
				else
				{
					uses.Use(offset, size, recording);
					(way == Way::Ahead ? pending.back().ahead : pending.back().commands).push_back({false, offset, std::move(data)});
				}
			}
		}
	}
	std::printf("buffer uses: %llu draws, %llu read something else; new data: %llu written, %llu ahead, %llu between\n", static_cast<unsigned long long>(draws),
				static_cast<unsigned long long>(wrong), static_cast<unsigned long long>(ways[0]), static_cast<unsigned long long>(ways[1]), static_cast<unsigned long long>(ways[2]));
	return wrong || !ways[0] || !ways[1] || !ways[2] || !draws ? EXIT_FAILURE : EXIT_SUCCESS;
}
