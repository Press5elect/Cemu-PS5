// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the GPU's part of a save state (ps5/docs/research/08-save-states.md): bringing it to rest, its registers,
// and dropping what it has cached when another state's memory takes the place of the one it was made from.
// What it has drawn is not in a state yet: such a texture starts from the memory again.
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)

#include "Cafe/HW/Latte/Core/LatteSaveState.h"
#include "Cafe/HW/Latte/Renderer/Renderer.h"
#include "Cafe/HW/Latte/Core/Latte.h"
#include "Cafe/HW/Latte/Core/LatteAsyncCommands.h"
#include "Cafe/HW/Latte/Core/LatteBufferCache.h"
#include "Cafe/HW/Latte/Core/LatteDraw.h"
#include "Cafe/HW/Latte/Core/LatteIndices.h"
#include "Cafe/HW/Latte/Core/LatteQueryObject.h"
#include "Cafe/HW/Latte/Core/LatteShader.h"
#include "Cafe/HW/Latte/Core/LatteTexture.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanRenderer.h"
#include "Cafe/HW/MMU/MMU.h"
#include "Cafe/SaveState/StateStream.h"

bool LatteQuery_ps5AnyOpen();
void LatteQuery_ps5State(PS5StateStream& s);
size_t LatteQuery_ps5DropAll();
size_t LatteTextureReadback_ps5DropAll();
size_t LatteAsyncCommands_ps5DropAll();
bool LatteBufferCache_ps5AnyStreamout();
void LatteBufferCache_ps5StreamoutToMemory(const uint8* buffer);
extern bool conditionalRenderActive;
extern MPTR _tempIndexArrayMPTR;

namespace LatteSaveState
{
	std::string Rest()
	{
		LatteAsyncCommands_checkAndExecute();
		if (LatteQuery_ps5AnyOpen())
			return "the GPU is counting the pixels of an object";
		LatteTextureReadback_UpdateFinishedTransfers(true);
		LatteQuery_UpdateFinishedQueriesForceFinishAll();
		if (LatteBufferCache_ps5AnyStreamout())
		{
			const uint8* const buffer = VulkanRenderer::GetInstance()->PS5_FinishAndReadBufferCache();
			if (!buffer)
				return "the vertices the GPU has written cannot be read here";
			LatteBufferCache_ps5StreamoutToMemory(buffer);
		}
		return {};
	}

	void Forget()
	{
		VulkanRenderer::GetInstance()->PS5_FinishAndReadBufferCache();
		LatteTextureReadback_ps5DropAll();
		LatteQuery_ps5DropAll();
		LatteAsyncCommands_ps5DropAll();
		LatteIndices_invalidateAll();
		LatteBufferCache_UnloadAll();
		LatteTC_UnloadAllTextures();
		LatteSHRC_ResetCachedShaderHash();
	}

	void State(PS5StateStream& s)
	{
		LatteGPUState_t& gpu = LatteGPUState;
		s.Pod(gpu.contextRegister);
		s.Pod(gpu.contextRegisterShadowAddr);
		s.Pod(gpu.contextControl0);
		s.Pod(gpu.contextControl1);
		uint64 flips = gpu.flipRequestCount;
		s.Pod(flips);
		gpu.flipRequestCount = flips;
		s.Pod(gpu.sharedAreaAddr);
		gpu.sharedArea = gpu.sharedAreaAddr ? (gx2GPUSharedArea_t*)memory_getPointerFromVirtualOffset(gpu.sharedAreaAddr) : nullptr;
		s.Pod(gpu.tvBufferUsesSRGB);
		s.Pod(gpu.drcBufferUsesSRGB);
		s.Pod(gpu.tvGamma);
		s.Pod(gpu.drcGamma);
		for (auto& screen : gpu.osScreen.screen)
		{
			s.Pod(screen.isEnabled);
			s.Pod(screen.physPtr);
			uint32 requests = screen.flipRequestCount;
			s.Pod(requests);
			if (s.Loading())
			{
				screen.flipExecuteCount = requests - (requests != 0); // its last picture is shown again
				screen.flipRequestCount = requests;
			}
		}
		s.Pod(conditionalRenderActive);
		s.Pod(_tempIndexArrayMPTR);
		LatteQuery_ps5State(s);
		// Last: a GPU thread that waits for GX2Init goes on with it
		uint32 inits = gpu.gx2InitCalled;
		s.Pod(inits);
		std::atomic_thread_fence(std::memory_order_seq_cst);
		stdx::atomic_ref<uint32>(gpu.gx2InitCalled).store(inits);
	}
} // namespace LatteSaveState
#endif
