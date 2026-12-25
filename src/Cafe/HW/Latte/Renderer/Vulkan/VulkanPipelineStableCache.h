#pragma once
#include "util/helpers/fspinlock.h"
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
#include "Cafe/HW/Latte/Core/ShaderCacheStatsPS5.h"
#include <unordered_map>
#endif

struct VulkanPipelineHash
{
	VulkanPipelineHash() = default;
	VulkanPipelineHash(uint64 h0, uint64 h1) : h0(h0), h1(h1) {};

	uint64 h0;
	uint64 h1;
};

class VulkanPipelineStableCache
{
	struct PipelineHash 
	{
		PipelineHash(uint64 h0, uint64 h1) : h0(h0), h1(h1) {};

		uint64 h0;
		uint64 h1;

		bool operator==(const PipelineHash& r) const
		{
			return h0 == r.h0 && h1 == r.h1;
		}

		struct HashFunc 
		{
			size_t operator()(const PipelineHash& v) const
			{
				static_assert(sizeof(uint64) == sizeof(size_t));
				return v.h0 ^ v.h1;
			}
		};
	};

public:
	static VulkanPipelineStableCache& GetInstance();

	uint32 BeginLoading(uint64 cacheTitleId); // returns count of pipelines stored in cache
	bool UpdateLoading(uint32& pipelinesLoadedTotal, uint32& pipelinesMissingShaders);
	void EndLoading();
	void LoadPipelineFromCache(std::span<uint8> fileData);
    void Close(); // called on title exit

	bool HasPipelineCached(uint64 baseHash, uint64 pipelineStateHash);
	void AddCurrentStateToCache(uint64 baseHash, uint64 pipelineStateHash);

	// pipeline serialization for file
	bool SerializePipeline(class MemStreamWriter& memWriter, struct CachedPipeline& cachedPipeline);
	bool DeserializePipeline(class MemStreamReader& memReader, struct CachedPipeline& cachedPipeline);

private:
	int CompilerThread();
	void WorkerThread();

	std::thread* m_pipelineCacheStoreThread;

	std::unordered_set<PipelineHash, PipelineHash::HashFunc> m_pipelineIsCached;
	FSpinlock m_pipelineIsCachedLock;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	std::unordered_map<PipelineHash, ps5::cachestats::Made, PipelineHash::HashFunc> m_ps5Loaded; // PS5: how the stored pipelines were made

public:
	// PS5: a pipeline the game asks for the first time, under its hash and the one with its vertex shader's own fetch shader
	void PS5NoteAsked(uint64 baseHash, uint64 pipelineStateHash, uint64 ownFetchShaderHash, const ps5::cachestats::Made& made);

private:
#endif
	class FileCache* s_cache;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	// PS5: beside Cemu's file, the pipelines a game uses with other vertex offsets than the ones Cemu knows the vertex
	// shader with (it keeps one fetch shader for each). Cemu's file has no room for the offsets, so it makes these with
	// the wrong ones at a title's start and again when the game draws. An entry is one of Cemu's, then the offsets.
	class FileCache* m_ps5OffsetsCache{nullptr};
#endif

	std::atomic_uint32_t m_numCompilationThreads{ 0 };
	ConcurrentQueue<std::vector<uint8>> m_compilationQueue;
	std::atomic_uint32_t m_compilationCount;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	std::atomic_uint32_t m_ps5LiveThreads{ 0 }; // PS5: EndLoading waits for them
#endif
};