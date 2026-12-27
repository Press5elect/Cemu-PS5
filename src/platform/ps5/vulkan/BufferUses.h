// Cemu-PS5 - which command buffer last used each part of the vertex and uniform buffer.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Cemu brings a changed vertex or uniform buffer up to date with a copy between two draws: the render pass ends, the GPU
// finishes what it draws, copies, and begins the pass again. That is only needed when a draw recorded before still
// needs the old data. Knowing the last command buffer that uses each part, the renderer (VulkanRenderer::bufferCache_upload)
//   - writes the data itself when nothing unfinished uses the part (Direct),
//   - copies ahead of the command buffer being recorded when that one doesn't use it yet (Ahead),
//   - and only otherwise copies between the draws (Between).
// A draw sees the same bytes in all three. Used by the GPU thread alone.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace ps5::vulkan
{
	class BufferUses
	{
	public:
		enum class Way { Direct, Ahead, Between };
		static constexpr uint32_t kPart = 1024; // Cemu's buffer cache keeps, compares and brings up to date pages of this size

		void Init(uint32_t bufferSize)
		{
			m_last.assign((static_cast<size_t>(bufferSize) + kPart - 1) / kPart, 0);
			m_recent.fill({});
			m_carried = 0;
		}

		// The command buffer `id` (they count from 0) reads or writes the range
		void Use(uint32_t offset, uint32_t size, uint64_t id)
		{
			if (size == 0 || m_last.empty())
				return;
			const uint32_t mark = Mark(id);
			Recent& recent = m_recent[(offset / 64) % m_recent.size()]; // most draws read what the draws before read
			if (recent.offset == offset && recent.size >= size && recent.mark == mark)
				return;
			recent = {offset, size, mark};
			const size_t end = End(offset, size);
			for (size_t i = offset / kPart; i < end; i++)
				m_last[i] = mark;
		}

		// How new data gets into the range while `id` is recorded and the first `finished` command buffers are done
		Way WayFor(uint32_t offset, uint32_t size, uint64_t id, uint64_t finished) const
		{
			const uint32_t mark = Mark(id);
			if (m_carried == mark)
				return Way::Between;
			const uint32_t done = static_cast<uint32_t>(finished);
			Way way = m_carried > done ? Way::Ahead : Way::Direct;
			const size_t end = End(offset, size);
			for (size_t i = offset / kPart; i < end; i++)
			{
				if (m_last[i] == mark)
					return Way::Between;
				if (m_last[i] > done)
					way = Way::Ahead;
			}
			return way;
		}

		// A draw of `id` goes on with buffers that were bound while an earlier command buffer was recorded, and which it does not
		// name again: what it uses isn't known. Everything goes between the draws until the next command buffer, and nothing is
		// written directly until `id` is done
		void UsesUnknown(uint64_t id) { m_carried = Mark(id); }

	private:
		struct Recent
		{
			uint32_t offset, size, mark;
		};

		static uint32_t Mark(uint64_t id) { return static_cast<uint32_t>(id) + 1; } // 0: never used
		size_t End(uint32_t offset, uint32_t size) const
		{
			return std::min<size_t>((static_cast<size_t>(offset) + size + kPart - 1) / kPart, m_last.size());
		}

		std::vector<uint32_t> m_last;
		std::array<Recent, 256> m_recent{};
		uint32_t m_carried = 0;
	};
} // namespace ps5::vulkan
