#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanRenderer.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanPipelineCompiler.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanPipelineStableCache.h"
#include "Cafe/HW/Latte/Core/LatteShader.h"
#include "Cafe/HW/Latte/Core/LattePerformanceMonitor.h"
#include "Cafe/HW/Latte/Core/LatteCachedFBO.h"
#include "Cafe/OS/libs/gx2/GX2.h"
#include "config/ActiveSettings.h"
#include "util/helpers/Serializer.h"
#include "Cafe/HW/Latte/Common/RegisterSerializer.h"
#include "Cemu/FileCache/FileCache.h"
#include "Cafe/HW/Latte/Core/LatteShaderCache.h"
#include "util/helpers/helpers.h"
#include <openssl/sha.h>
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
#include "Cafe/HW/Latte/Core/ShaderCacheStatsPS5.h" // PS5: the boot log's [cache] lines
#include "Cafe/HW/Latte/Core/FetchShader.h"
#endif

struct
{
	uint32 pipelineLoadIndex;
	uint32 pipelineMaxFileIndex;
	
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	uint32 ps5OffsetsLoadIndex; // PS5: the same for m_ps5OffsetsCache
	uint32 ps5OffsetsMaxFileIndex;
#endif

	std::atomic_uint32_t pipelinesQueued;
	std::atomic_uint32_t pipelinesLoaded;
}g_vkCacheState;

VulkanPipelineStableCache g_vkPipelineStableCacheInstance;

VulkanPipelineStableCache& VulkanPipelineStableCache::GetInstance()
{
	return g_vkPipelineStableCacheInstance;
}

uint32 VulkanPipelineStableCache::BeginLoading(uint64 cacheTitleId)
{
	std::error_code ec;
	fs::create_directories(ActiveSettings::GetCachePath("shaderCache/transferable"), ec);
	const auto pathCacheFile = ActiveSettings::GetCachePath("shaderCache/transferable/{:016x}_vkpipeline.bin", cacheTitleId);
	
	// init cache loader state
	g_vkCacheState.pipelineLoadIndex = 0;
	g_vkCacheState.pipelineMaxFileIndex = 0;
	g_vkCacheState.pipelinesLoaded = 0;
	g_vkCacheState.pipelinesQueued = 0;
	
	// start async compilation threads
	m_compilationCount.store(0);	
	m_compilationQueue.clear();

	// get core count
	uint32 cpuCoreCount = GetPhysicalCoreCount();
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	m_numCompilationThreads = PS5_StartCompileThreads();
#else
	m_numCompilationThreads = std::clamp(cpuCoreCount, 1u, 8u);
#endif
	if (VulkanRenderer::GetInstance()->GetDisableMultithreadedCompilation())
		m_numCompilationThreads = 1;

	for (uint32 i = 0; i < m_numCompilationThreads; i++)
	{
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		m_ps5LiveThreads++;
#endif
		std::thread compileThread(&VulkanPipelineStableCache::CompilerThread, this);
		compileThread.detach();
	}

	// open cache file or create it
	cemu_assert_debug(s_cache == nullptr);
	s_cache = FileCache::Open(pathCacheFile, true, LatteShaderCache_getPipelineCacheExtraVersion(cacheTitleId));
	if (!s_cache)
	{
		cemuLog_log(LogType::Force, "Failed to open or create Vulkan pipeline cache file: {}", _pathToUtf8(pathCacheFile));
		return 0;
	}
	else
	{
		s_cache->UseCompression(false);
		g_vkCacheState.pipelineMaxFileIndex = s_cache->GetMaximumFileIndex();
	}
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	const auto offsetsFile = ActiveSettings::GetCachePath("shaderCache/transferable/{:016x}_vkpipeline_offsets.bin", cacheTitleId);
	g_vkCacheState.ps5OffsetsLoadIndex = 0;
	g_vkCacheState.ps5OffsetsMaxFileIndex = 0;
	cemu_assert_debug(m_ps5OffsetsCache == nullptr);
	m_ps5OffsetsCache = FileCache::Open(offsetsFile, true, LatteShaderCache_getPipelineCacheExtraVersion(cacheTitleId));
	if (m_ps5OffsetsCache)
	{
		m_ps5OffsetsCache->UseCompression(false);
		g_vkCacheState.ps5OffsetsMaxFileIndex = m_ps5OffsetsCache->GetMaximumFileIndex();
		cemuLog_log(LogType::Force, "[cache] stored pipelines: {}, and {} with other vertex offsets", s_cache->GetFileCount(), m_ps5OffsetsCache->GetFileCount());
		return s_cache->GetFileCount() + m_ps5OffsetsCache->GetFileCount();
	}
	cemuLog_log(LogType::Force, "Failed to open or create {}", _pathToUtf8(offsetsFile));
#endif
	return s_cache->GetFileCount();
}

bool VulkanPipelineStableCache::UpdateLoading(uint32& pipelinesLoadedTotal, uint32& pipelinesMissingShaders)
{
	pipelinesLoadedTotal = g_vkCacheState.pipelinesLoaded;
	pipelinesMissingShaders = 0;
	while (g_vkCacheState.pipelineLoadIndex <= g_vkCacheState.pipelineMaxFileIndex)
	{
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		// PS5: a pipeline from the driver's cache takes a fraction of a millisecond, so many threads empty 50
		// entries long before 10 ms are over and then have nothing to do
		if (m_compilationQueue.size() >= 1000)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
			return true;
		}
#else
		if (m_compilationQueue.size() >= 50)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
			return true; // queue up to 50 entries at a time
		}
#endif

		uint64 fileNameA, fileNameB;
		std::vector<uint8> fileData;
		if (s_cache->GetFileByIndex(g_vkCacheState.pipelineLoadIndex, &fileNameA, &fileNameB, fileData))
		{
			// queue for async compilation
			g_vkCacheState.pipelinesQueued++;
			m_compilationQueue.push(std::move(fileData));
			g_vkCacheState.pipelineLoadIndex++;
			return true;
		}
		g_vkCacheState.pipelineLoadIndex++;
	}
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	while (m_ps5OffsetsCache && g_vkCacheState.ps5OffsetsLoadIndex <= g_vkCacheState.ps5OffsetsMaxFileIndex)
	{
		if (m_compilationQueue.size() >= 1000)
		{
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
			return true;
		}
		uint64 fileNameA, fileNameB;
		std::vector<uint8> fileData;
		if (m_ps5OffsetsCache->GetFileByIndex(g_vkCacheState.ps5OffsetsLoadIndex++, &fileNameA, &fileNameB, fileData))
		{
			g_vkCacheState.pipelinesQueued++;
			m_compilationQueue.push(std::move(fileData));
			return true;
		}
	}
#endif
	if (g_vkCacheState.pipelinesLoaded != g_vkCacheState.pipelinesQueued)
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
		return true; // pipelines still compiling
	}
	return false; // done
}

void VulkanPipelineStableCache::EndLoading()
{
	// shut down compilation threads
	uint32 threadCount = m_numCompilationThreads;
	m_numCompilationThreads = 0; // signal thread shutdown
	for (uint32 i = 0; i < threadCount; i++)
	{
		m_compilationQueue.push({}); // push empty workload for every thread. Threads then will shutdown after checking for m_numCompilationThreads == 0
	}
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	// PS5: none is left compiling when the Wii U's cores start, or when a stopped title's renderer goes
	while (m_ps5LiveThreads != 0)
	{
		m_compilationQueue.push({}); // also for a thread an earlier, interrupted load left
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
#endif
	// keep cache file open for writing of new pipelines
}

void VulkanPipelineStableCache::Close()
{
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	if (m_ps5LiveThreads != 0)
		EndLoading(); // the GPU thread stopped on an error while it loaded
	// the next title in this process has its own
	m_pipelineIsCachedLock.lock();
	m_pipelineIsCached.clear();
	m_ps5Loaded.clear();
	m_pipelineIsCachedLock.unlock();
#endif
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	delete m_ps5OffsetsCache;
	m_ps5OffsetsCache = nullptr;
#endif
    if(s_cache)
    {
        delete s_cache;
        s_cache = nullptr;
    }
}

struct CachedPipeline
{
	struct ShaderHash
	{
		uint64 baseHash;
		uint64 auxHash;
		bool isPresent{};

		void set(uint64 baseHash, uint64 auxHash)
		{
			this->baseHash = baseHash;
			this->auxHash = auxHash;
			this->isPresent = true;
		}
	};

	ShaderHash vsHash; // includes fetch shader
	ShaderHash gsHash;
	ShaderHash psHash;

	Latte::GPUCompactedRegisterState gpuState;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)

	// PS5: the vertex attributes' offsets in the order of the fetch shader, empty: as the vertex shader's own fetch shader
	std::vector<uint32> ps5Offsets;

	void PS5TakeOffsets(const LatteFetchShader& fetchShader)
	{
		for (const auto& group : fetchShader.bufferGroups)
			for (sint32 i = 0; i < group.attribCount; ++i)
				ps5Offsets.push_back(group.attrib[i].offset);
	}
#endif
};

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: a vertex shader's own fetch shader with other offsets, for one stored pipeline
class PS5FetchShaderWithOffsets
{
public:
	PS5FetchShaderWithOffsets(const LatteFetchShader& own, const std::vector<uint32>& offsets)
	{
		for (const auto& group : own.bufferGroups)
			m_attributes.insert(m_attributes.end(), group.attrib, group.attrib + group.attribCount);
		m_fits = m_attributes.size() == offsets.size();
		if (!m_fits)
			return;
		for (size_t i = 0; i < offsets.size(); ++i)
			m_attributes[i].offset = offsets[i];
		// not a copy of the object: that one is registered, and unregisters itself when it goes
		m_fetchShader.bufferGroups = own.bufferGroups;
		m_fetchShader.key = own.key;
		m_fetchShader.attributeBufferMask = own.attributeBufferMask;
		m_fetchShader.stepRateRegMask = own.stepRateRegMask;
		auto* next = m_attributes.data();
		for (auto& group : m_fetchShader.bufferGroups)
		{
			group.attrib = next;
			next += group.attribCount;
		}
		m_fetchShader.CalculateFetchShaderVkHash();
	}
	bool Fits() const { return m_fits; }
	LatteFetchShader* Get() { return &m_fetchShader; }

private:
	LatteFetchShader m_fetchShader;
	std::vector<LatteParsedFetchShaderAttribute> m_attributes;
	bool m_fits{false};
};
#endif

VkFormat __getColorBufferVkFormat(const uint32 index, const LatteContextRegister& lcr)
{
	Latte::E_GX2SURFFMT colorBufferFormat = LatteMRT::GetColorBufferFormat(index, lcr);
	VulkanRenderer::FormatInfoVK texFormatInfo;
	VulkanRenderer::GetInstance()->GetTextureFormatInfoVK(colorBufferFormat, false, Latte::E_DIM::DIM_2D, 1280, 720, &texFormatInfo);
	return texFormatInfo.vkImageFormat;
}

void __getDepthBufferVkFormat(const LatteContextRegister& lcr, VkFormat& dbFormat, bool& hasStencil)
{
	Latte::E_GX2SURFFMT format = LatteMRT::GetDepthBufferFormat(lcr);
	VulkanRenderer::FormatInfoVK texFormatInfo;
	VulkanRenderer::GetInstance()->GetTextureFormatInfoVK(format, true, Latte::E_DIM::DIM_2D, 1280, 720, &texFormatInfo);
	dbFormat = texFormatInfo.vkImageFormat;
	hasStencil = (texFormatInfo.vkImageAspect & VK_IMAGE_ASPECT_STENCIL_BIT) != 0;
}

// create placeholder renderpass for cached pipeline
VKRObjectRenderPass* __CreateTemporaryRenderPass(const LatteDecompilerShader* pixelShader, const LatteContextRegister& lcr)
{
	VKRObjectRenderPass::AttachmentInfo_t attachmentInfo;

	uint8 cbMask = LatteMRT::GetActiveColorBufferMask(pixelShader, lcr);
	bool dbMask = LatteMRT::GetActiveDepthBufferMask(lcr);

	for (int i = 0; i < 8; ++i)
	{
		if ((cbMask & (1 << i)) == 0)
		{
			attachmentInfo.colorAttachment[i].viewObj = nullptr;
			continue;
		}
		// setup color attachment
		attachmentInfo.colorAttachment[i].viewObj = nullptr;
		attachmentInfo.colorAttachment[i].isPresent = true;
		attachmentInfo.colorAttachment[i].format = __getColorBufferVkFormat(i, lcr);
	}

	// setup depth attachment
	if (dbMask)
	{
		attachmentInfo.depthAttachment.viewObj = nullptr;
		attachmentInfo.depthAttachment.isPresent = true;
		VkFormat dbFormat;
		bool hasStencil;
		__getDepthBufferVkFormat(lcr, dbFormat, hasStencil);
		attachmentInfo.depthAttachment.format = dbFormat;
		attachmentInfo.depthAttachment.hasStencil = hasStencil;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		attachmentInfo.depthAttachment.ps5Layout = VK_IMAGE_LAYOUT_GENERAL; // PS5: a depth buffer's usual one (LatteTextureVk)
#endif
	}
	else
	{
		// no depth attachment
		attachmentInfo.depthAttachment.viewObj = nullptr;
		attachmentInfo.depthAttachment.isPresent = false;
	}

	return new VKRObjectRenderPass(attachmentInfo);
}

void VulkanPipelineStableCache::LoadPipelineFromCache(std::span<uint8> fileData)
{
	static FSpinlock s_spinlockSharedInternal;

	// deserialize file
	LatteContextRegister* lcr = new LatteContextRegister();
	s_spinlockSharedInternal.lock();
	CachedPipeline* cachedPipeline = new CachedPipeline();
	s_spinlockSharedInternal.unlock();

	MemStreamReader streamReader(fileData.data(), fileData.size());
	if (!DeserializePipeline(streamReader, *cachedPipeline))
	{
		// failed to deserialize
		s_spinlockSharedInternal.lock();
		delete lcr;
		delete cachedPipeline;
		s_spinlockSharedInternal.unlock();
		return;
	}
	// restored register view from compacted state
	Latte::LoadGPURegisterState(*lcr, cachedPipeline->gpuState);

	LatteDecompilerShader* vertexShader = nullptr;
	LatteDecompilerShader* geometryShader = nullptr;
	LatteDecompilerShader* pixelShader = nullptr;
	// find vertex shader
	if (cachedPipeline->vsHash.isPresent)
	{
		vertexShader = LatteSHRC_FindVertexShader(cachedPipeline->vsHash.baseHash, cachedPipeline->vsHash.auxHash);
		if (!vertexShader)
		{
			cemuLog_logDebug(LogType::Force, "Vertex shader not found in cache");
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			ps5::cachestats::g_pipelinesWithoutShader++;
#endif
			return;
		}
	}
	// find geometry shader
	if (cachedPipeline->gsHash.isPresent)
	{
		geometryShader = LatteSHRC_FindGeometryShader(cachedPipeline->gsHash.baseHash, cachedPipeline->gsHash.auxHash);
		if (!geometryShader)
		{
			cemuLog_logDebug(LogType::Force, "Geometry shader not found in cache");
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			ps5::cachestats::g_pipelinesWithoutShader++;
#endif
			return;
		}
	}
	// find pixel shader
	if (cachedPipeline->psHash.isPresent)
	{
		pixelShader = LatteSHRC_FindPixelShader(cachedPipeline->psHash.baseHash, cachedPipeline->psHash.auxHash);
		if (!pixelShader)
		{
			cemuLog_logDebug(LogType::Force, "Pixel shader not found in cache");
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			ps5::cachestats::g_pipelinesWithoutShader++;
#endif
			return;
		}
	}
	// create temporary renderpass
	if (!pixelShader)
	{
		cemu_assert_debug(false);
		return;
	}
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	std::optional<PS5FetchShaderWithOffsets> ps5WithOffsets;
	if (!cachedPipeline->ps5Offsets.empty())
	{
		ps5WithOffsets.emplace(*vertexShader->compatibleFetchShader, cachedPipeline->ps5Offsets);
		if (!ps5WithOffsets->Fits())
		{
			cemuLog_log(LogType::Force, "[cache] a stored pipeline's vertex offsets don't fit its vertex shader");
			delete lcr;
			delete cachedPipeline;
			return;
		}
	}
	LatteFetchShader* const fetchShader = ps5WithOffsets ? ps5WithOffsets->Get() : vertexShader->compatibleFetchShader;
#else
	LatteFetchShader* const fetchShader = vertexShader->compatibleFetchShader;
#endif
	auto renderPass = __CreateTemporaryRenderPass(pixelShader, *lcr);
	// create pipeline info
	m_pipelineIsCachedLock.lock();
	PipelineInfo* pipelineInfo = new PipelineInfo(0, 0, fetchShader, vertexShader, pixelShader, geometryShader);
	m_pipelineIsCachedLock.unlock();
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	ps5::cachestats::Made ps5Made;
#endif
	// compile
	{
		PipelineCompiler pipelineCompiler;
		bool requiresRobustBufferAccess = PipelineCompiler::CalcRobustBufferAccessRequirement(vertexShader, pixelShader, geometryShader);
		if (!pipelineCompiler.InitFromCurrentGPUState(pipelineInfo, *lcr, renderPass, requiresRobustBufferAccess))
		{
			s_spinlockSharedInternal.lock();
			delete lcr;
			delete cachedPipeline;
			s_spinlockSharedInternal.unlock();
			return;
		}
		pipelineCompiler.Compile(true, true, false);
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		ps5Made = pipelineCompiler.PS5Made(*lcr, vertexShader);
#endif
	}
	// on success, calculate pipeline hash and flag as present in cache
	uint64 pipelineBaseHash = vertexShader->baseHash;
	uint64 pipelineStateHash = VulkanRenderer::draw_calculateGraphicsPipelineHash(fetchShader, vertexShader, geometryShader, pixelShader, renderPass, *lcr);
	m_pipelineIsCachedLock.lock();
	m_pipelineIsCached.emplace(pipelineBaseHash, pipelineStateHash);
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	m_ps5Loaded.emplace(PipelineHash(pipelineBaseHash, pipelineStateHash), ps5Made);
#endif
	m_pipelineIsCachedLock.unlock();
	// clean up
	s_spinlockSharedInternal.lock();
	delete pipelineInfo;
	delete lcr;
	delete cachedPipeline;
	VulkanRenderer::GetInstance()->ReleaseDestructibleObject(renderPass);
	s_spinlockSharedInternal.unlock();
}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
void VulkanPipelineStableCache::PS5NoteAsked(uint64 baseHash, uint64 pipelineStateHash, uint64 ownFetchShaderHash, const ps5::cachestats::Made& made)
{
	m_pipelineIsCachedLock.lock();
	auto it = m_ps5Loaded.find(PipelineHash(baseHash, pipelineStateHash));
	if (it == m_ps5Loaded.end())
		it = m_ps5Loaded.find(PipelineHash(baseHash, ownFetchShaderHash));
	const bool stored = it != m_ps5Loaded.end();
	const ps5::cachestats::Made as = stored ? it->second : ps5::cachestats::Made{};
	m_pipelineIsCachedLock.unlock();
	ps5::cachestats::Asked(stored, as, made);
}
#endif

bool VulkanPipelineStableCache::HasPipelineCached(uint64 baseHash, uint64 pipelineStateHash)
{
	PipelineHash ph(baseHash, pipelineStateHash);
	return m_pipelineIsCached.find(ph) != m_pipelineIsCached.end();
}

ConcurrentQueue<CachedPipeline*> g_pipelineCachingQueue;

void VulkanPipelineStableCache::AddCurrentStateToCache(uint64 baseHash, uint64 pipelineStateHash)
{
	m_pipelineIsCached.emplace(baseHash, pipelineStateHash);
	if (!m_pipelineCacheStoreThread)
	{
		m_pipelineCacheStoreThread = new std::thread(&VulkanPipelineStableCache::WorkerThread, this);
		m_pipelineCacheStoreThread->detach();
	}
	// fill job structure with cached GPU state
	// for each cached pipeline we store:
	// - Active shaders (referenced by hash)
	// - An almost-complete register state of the GPU (minus some ALU uniform constants which aren't relevant)
	CachedPipeline* job = new CachedPipeline();
	auto vs = LatteSHRC_GetActiveVertexShader();
	auto gs = LatteSHRC_GetActiveGeometryShader();
	auto ps = LatteSHRC_GetActivePixelShader();
	if (vs)
		job->vsHash.set(vs->baseHash, vs->auxHash);
	if (gs)
		job->gsHash.set(gs->baseHash, gs->auxHash);
	if (ps)
		job->psHash.set(ps->baseHash, ps->auxHash);
	Latte::StoreGPURegisterState(LatteGPUState.contextNew, job->gpuState);
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	const LatteFetchShader* fs = LatteSHRC_GetActiveFetchShader();
	if (vs && fs && fs->getVkPipelineHashFragment() != vs->compatibleFetchShader->getVkPipelineHashFragment())
		job->PS5TakeOffsets(*fs);
#endif
	// queue job
	g_pipelineCachingQueue.push(job);
}

bool VulkanPipelineStableCache::SerializePipeline(MemStreamWriter& memWriter, CachedPipeline& cachedPipeline)
{
	memWriter.writeBE<uint8>(0x01); // version
	uint8 presentMask = 0;
	if (cachedPipeline.vsHash.isPresent)
		presentMask |= 1;
	if (cachedPipeline.gsHash.isPresent)
		presentMask |= 2;
	if (cachedPipeline.psHash.isPresent)
		presentMask |= 4;
	memWriter.writeBE<uint8>(presentMask);
	if (cachedPipeline.vsHash.isPresent)
	{
		memWriter.writeBE<uint64>(cachedPipeline.vsHash.baseHash);
		memWriter.writeBE<uint64>(cachedPipeline.vsHash.auxHash);
	}
	if (cachedPipeline.gsHash.isPresent)
	{
		memWriter.writeBE<uint64>(cachedPipeline.gsHash.baseHash);
		memWriter.writeBE<uint64>(cachedPipeline.gsHash.auxHash);
	}
	if (cachedPipeline.psHash.isPresent)
	{
		memWriter.writeBE<uint64>(cachedPipeline.psHash.baseHash);
		memWriter.writeBE<uint64>(cachedPipeline.psHash.auxHash);
	}
	Latte::SerializeRegisterState(cachedPipeline.gpuState, memWriter);
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	if (!cachedPipeline.ps5Offsets.empty()) // PS5: only in m_ps5OffsetsCache
	{
		memWriter.writeBE<uint8>((uint8)cachedPipeline.ps5Offsets.size());
		for (const uint32 offset : cachedPipeline.ps5Offsets)
			memWriter.writeBE<uint32>(offset);
	}
#endif
	return true;
}

bool VulkanPipelineStableCache::DeserializePipeline(MemStreamReader& memReader, CachedPipeline& cachedPipeline)
{
	// version
	if (memReader.readBE<uint8>() != 1)
	{
		cemuLog_log(LogType::Force, "Cached Vulkan pipeline corrupted or has unknown version");
		return false;
	}
	// shader hashes
	uint8 presentMask = memReader.readBE<uint8>();
	if (presentMask & 1)
	{
		uint64 baseHash = memReader.readBE<uint64>();
		uint64 auxHash = memReader.readBE<uint64>();
		cachedPipeline.vsHash.set(baseHash, auxHash);
	}
	if (presentMask & 2)
	{
		uint64 baseHash = memReader.readBE<uint64>();
		uint64 auxHash = memReader.readBE<uint64>();
		cachedPipeline.gsHash.set(baseHash, auxHash);
	}
	if (presentMask & 4)
	{
		uint64 baseHash = memReader.readBE<uint64>();
		uint64 auxHash = memReader.readBE<uint64>();
		cachedPipeline.psHash.set(baseHash, auxHash);
	}
	// deserialize GPU state
	if (!Latte::DeserializeRegisterState(cachedPipeline.gpuState, memReader))
	{
		return false;
	}
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	if (!memReader.isEndOfStream())
	{
		cachedPipeline.ps5Offsets.resize(memReader.readBE<uint8>());
		for (uint32& offset : cachedPipeline.ps5Offsets)
			offset = memReader.readBE<uint32>();
		if (memReader.hasError())
			return false;
	}
#endif
	cemu_assert_debug(!memReader.hasError());
	return true;
}

#if defined(__PROSPERO__)
void CemuPS5_RunBehindGame(bool behind); // platform/ps5/cpu/ThreadLayout.cpp
#endif
int VulkanPipelineStableCache::CompilerThread()
{
	SetThreadName("plCacheCompiler");
#if defined(__PROSPERO__)
	CemuPS5_RunBehindGame(true); // twelve of them: the loading screen, the controllers and the log go first
#endif
	while (m_numCompilationThreads != 0)
	{
		std::vector<uint8> pipelineData = m_compilationQueue.pop();
		if(pipelineData.empty())
			continue;
		LoadPipelineFromCache(pipelineData);
		++g_vkCacheState.pipelinesLoaded;
	}
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	m_ps5LiveThreads--;
#endif
	return 0;
}

void VulkanPipelineStableCache::WorkerThread()
{
	SetThreadName("plCacheWriter");
	while (true)
	{
		CachedPipeline* job;
		g_pipelineCachingQueue.pop(job);
		if (!s_cache)
		{
			delete job;
			continue;
		}
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		FileCache* const cache = !job->ps5Offsets.empty() && m_ps5OffsetsCache ? m_ps5OffsetsCache : s_cache;
		if (cache == s_cache)
			job->ps5Offsets.clear(); // Cemu's own file, in Cemu's own format
#else
		FileCache* const cache = s_cache;
#endif
		// serialize
		MemStreamWriter memWriter(1024 * 4);
		SerializePipeline(memWriter, *job);
		auto blob = memWriter.getResult();
		// file name is derived from data hash
		uint8 hash[SHA256_DIGEST_LENGTH];
		SHA256(blob.data(), blob.size(), hash);
		uint64 nameA = *(uint64be*)(hash + 0);
		uint64 nameB = *(uint64be*)(hash + 8);
		cache->AddFileAsync({ nameA, nameB }, blob.data(), blob.size());
		delete job;
	}
}
