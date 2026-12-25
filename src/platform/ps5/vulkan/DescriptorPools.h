#pragma once
// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the descriptor sets of Cemu's Vulkan renderer. Cemu makes one pool and allocates from it for as long as the
// game runs. RADV gives a pool the room its creator asked for and no more, and a game with many textures needs more:
// Cemu then ends the title. Here a full pool is followed by another of the same size.
//
// The next set comes from the pool the last one came from. When that is full, the others are asked in turn (sets are
// freed in all of them), then a pool is added. Which pool a set is from is known here, so nobody else has to keep it.
// For the GPU thread alone, as Cemu's own pool.

#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanAPI.h"

#include <array>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace ps5::vulkan
{
	class DescriptorPools
	{
	public:
		// The first pool. Every one has room for `sets` sets with these descriptors. False: Vulkan made none.
		bool Create(VkDevice device, uint32_t sets, const std::array<VkDescriptorPoolSize, 4>& descriptors)
		{
			m_device = device;
			m_setsInPool = sets;
			m_descriptors = descriptors;
			return Add() == VK_SUCCESS;
		}

		VkResult Allocate(VkDescriptorSetLayout layout, VkDescriptorSet& set)
		{
			VkResult result = VK_ERROR_OUT_OF_POOL_MEMORY;
			for (size_t asked = 0; asked < m_pools.size() && Full(result); ++asked, m_current = (m_current + 1) % m_pools.size())
				if (result = From(m_current, layout, set); result == VK_SUCCESS)
					return result;
			if (!Full(result))
				return result;
			if (const VkResult added = Add(); added != VK_SUCCESS)
				return added;
			m_current = m_pools.size() - 1;
			return From(m_current, layout, set);
		}

		void Free(VkDescriptorSet set)
		{
			const auto from = m_from.find(set);
			if (from == m_from.end())
				return;
			vkFreeDescriptorSets(m_device, m_pools[from->second], 1, &set);
			m_from.erase(from);
		}

		// The pools and with them every set there still is.
		void Destroy()
		{
			for (const VkDescriptorPool pool : m_pools)
				vkDestroyDescriptorPool(m_device, pool, nullptr);
			m_pools.clear();
			m_from.clear();
			m_current = 0;
		}

		size_t Pools() const { return m_pools.size(); }
		size_t Sets() const { return m_from.size(); }

	private:
		static bool Full(VkResult result) { return result == VK_ERROR_OUT_OF_POOL_MEMORY || result == VK_ERROR_FRAGMENTED_POOL; }

		VkResult Add()
		{
			VkDescriptorPoolCreateInfo info{};
			info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO;
			info.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
			info.maxSets = m_setsInPool;
			info.poolSizeCount = static_cast<uint32_t>(m_descriptors.size());
			info.pPoolSizes = m_descriptors.data();
			VkDescriptorPool pool = VK_NULL_HANDLE;
			const VkResult result = vkCreateDescriptorPool(m_device, &info, nullptr, &pool);
			if (result == VK_SUCCESS)
				m_pools.push_back(pool);
			return result;
		}

		VkResult From(size_t index, VkDescriptorSetLayout layout, VkDescriptorSet& set)
		{
			VkDescriptorSetAllocateInfo info{};
			info.sType = VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO;
			info.descriptorPool = m_pools[index];
			info.descriptorSetCount = 1;
			info.pSetLayouts = &layout;
			const VkResult result = vkAllocateDescriptorSets(m_device, &info, &set);
			if (result == VK_SUCCESS)
				m_from[set] = static_cast<uint32_t>(index);
			return result;
		}

		VkDevice m_device = VK_NULL_HANDLE;
		uint32_t m_setsInPool = 0;
		std::array<VkDescriptorPoolSize, 4> m_descriptors{};
		std::vector<VkDescriptorPool> m_pools;
		size_t m_current = 0; // the pool the last set came from
		std::unordered_map<VkDescriptorSet, uint32_t> m_from;
	};
}
