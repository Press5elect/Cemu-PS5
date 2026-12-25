// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - deleting Cemu's renderer the way Cemu itself does (LatteThread_Exit).
//
// The renderer's destructor still reaches g_renderer: VKRMemoryManager's texture heap asks
// VulkanRenderer::GetInstance() for the device while it frees its chunks. g_renderer.reset() empties
// the pointer before the destructor runs, so that read went through null (a console run of 8f50990a:
// SIGSEGV at address 0x6b0 in ~VkTextureChunkedHeap when the launcher was quit). Cemu's GPU thread
// deletes the renderer first and empties the pointer after; so does this.
#pragma once

#include "Cafe/HW/Latte/Renderer/Renderer.h"

namespace ps5::frontend
{
	inline void DeleteRenderer()
	{
		Renderer* const renderer = g_renderer.get();
		if (!renderer)
			return;
		delete renderer;
		(void)g_renderer.release();
	}
}
