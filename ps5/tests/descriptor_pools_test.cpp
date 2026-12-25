// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// The PC's test of vulkan/DescriptorPools.h against a Vulkan of this file's own that counts: a freed set's room is used
// again before a pool is added, every set goes back to the pool it came from, and nothing is left at the end.

#include "vulkan/DescriptorPools.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <random>
#include <set>

namespace
{
	int s_checks = 0, s_failed = 0;
#define CHECK(condition)                                                \
	do                                                                  \
	{                                                                   \
		++s_checks;                                                     \
		if (!(condition))                                               \
		{                                                               \
			++s_failed;                                                 \
			std::printf("line %d: %s: not so\n", __LINE__, #condition); \
		}                                                               \
	} while (0)

	struct Pool
	{
		uint32_t room;
		std::set<uint64_t> sets;
	};
	std::map<uint64_t, Pool> s_pools;
	uint64_t s_next = 1;
	uint32_t s_wrong = 0;               // sets freed in a pool they aren't of
	size_t s_mostPools = 1000;          // pools the device has memory for
	VkResult s_allocation = VK_SUCCESS; // an error other than a full pool

	VkResult CreatePool(VkDevice, const VkDescriptorPoolCreateInfo* info, const VkAllocationCallbacks*, VkDescriptorPool* pool)
	{
		if (s_pools.size() == s_mostPools)
			return VK_ERROR_OUT_OF_DEVICE_MEMORY;
		*pool = reinterpret_cast<VkDescriptorPool>(s_next);
		s_pools[s_next++] = {info->maxSets, {}};
		return VK_SUCCESS;
	}

	void DestroyPool(VkDevice, VkDescriptorPool pool, const VkAllocationCallbacks*)
	{
		s_pools.erase(reinterpret_cast<uint64_t>(pool));
	}

	VkResult AllocateSets(VkDevice, const VkDescriptorSetAllocateInfo* info, VkDescriptorSet* set)
	{
		if (s_allocation != VK_SUCCESS)
			return s_allocation;
		Pool& pool = s_pools.at(reinterpret_cast<uint64_t>(info->descriptorPool));
		if (pool.sets.size() == pool.room)
			return s_next % 2 ? VK_ERROR_OUT_OF_POOL_MEMORY : VK_ERROR_FRAGMENTED_POOL;
		*set = reinterpret_cast<VkDescriptorSet>(s_next);
		pool.sets.insert(s_next++);
		return VK_SUCCESS;
	}

	VkResult FreeSets(VkDevice, VkDescriptorPool pool, uint32_t count, const VkDescriptorSet* sets)
	{
		for (uint32_t i = 0; i < count; ++i)
			s_wrong += s_pools.at(reinterpret_cast<uint64_t>(pool)).sets.erase(reinterpret_cast<uint64_t>(sets[i])) != 1;
		return VK_SUCCESS;
	}

	size_t Held()
	{
		size_t held = 0;
		for (const auto& [id, pool] : s_pools)
			held += pool.sets.size();
		return held;
	}
}

// The functions Cemu gets from the driver (VulkanAPI.cpp has them in the emulator).
PFN_vkCreateDescriptorPool vkCreateDescriptorPool = CreatePool;
PFN_vkDestroyDescriptorPool vkDestroyDescriptorPool = DestroyPool;
PFN_vkAllocateDescriptorSets vkAllocateDescriptorSets = AllocateSets;
PFN_vkFreeDescriptorSets vkFreeDescriptorSets = FreeSets;

int main()
{
	const std::array<VkDescriptorPoolSize, 4> descriptors{};
	ps5::vulkan::DescriptorPools pools;
	CHECK(pools.Create(VK_NULL_HANDLE, 10, descriptors));
	CHECK(pools.Pools() == 1 && pools.Sets() == 0);

	std::vector<VkDescriptorSet> sets;
	const auto allocate = [&] {
		VkDescriptorSet set = VK_NULL_HANDLE;
		const VkResult result = pools.Allocate(VK_NULL_HANDLE, set);
		if (result == VK_SUCCESS)
			sets.push_back(set);
		return result;
	};
	const auto free = [&](size_t index) {
		pools.Free(sets[index]);
		sets.erase(sets.begin() + static_cast<ptrdiff_t>(index));
	};

	for (int i = 0; i < 10; ++i)
		CHECK(allocate() == VK_SUCCESS);
	CHECK(pools.Pools() == 1);
	CHECK(allocate() == VK_SUCCESS); // the eleventh
	CHECK(pools.Pools() == 2 && pools.Sets() == 11);
	free(3); // one of the first pool's
	for (int i = 0; i < 9; ++i)
		CHECK(allocate() == VK_SUCCESS); // the second pool's rest
	CHECK(pools.Pools() == 2);
	CHECK(allocate() == VK_SUCCESS); // the place that was freed in the first
	CHECK(pools.Pools() == 2 && pools.Sets() == 20 && Held() == 20);

	// Any order: never more pools than the most sets held at once needed.
	std::mt19937 random(1);
	size_t most = sets.size();
	for (int step = 0; step < 20000; ++step)
	{
		if (sets.empty() || (random() % 100 < 52 && sets.size() < 300))
			CHECK(allocate() == VK_SUCCESS);
		else
			free(random() % sets.size());
		most = std::max(most, sets.size());
		const bool agree = pools.Pools() <= (most + 9) / 10 && pools.Sets() == sets.size() && Held() == sets.size();
		CHECK(agree);
		if (!agree)
			break;
	}
	CHECK(s_wrong == 0);
	pools.Free(reinterpret_cast<VkDescriptorSet>(~uint64_t{0})); // none of theirs
	CHECK(s_wrong == 0 && Held() == sets.size());

	// No memory for another pool, and an error that isn't a full pool: the caller hears of it and nothing is added.
	while (pools.Sets() < pools.Pools() * 10)
		CHECK(allocate() == VK_SUCCESS);
	const size_t before = pools.Pools();
	s_mostPools = before;
	CHECK(allocate() == VK_ERROR_OUT_OF_DEVICE_MEMORY);
	CHECK(pools.Pools() == before);
	s_mostPools = 1000;
	s_allocation = VK_ERROR_OUT_OF_HOST_MEMORY;
	CHECK(allocate() == VK_ERROR_OUT_OF_HOST_MEMORY);
	CHECK(pools.Pools() == before);
	s_allocation = VK_SUCCESS;
	CHECK(allocate() == VK_SUCCESS);

	pools.Destroy();
	CHECK(s_pools.empty() && pools.Pools() == 0 && pools.Sets() == 0);
	std::printf("descriptor pools: %d checks, %d failed\n", s_checks, s_failed);
	return s_failed != 0;
}
