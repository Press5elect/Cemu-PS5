// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the console's display for Cemu's VulkanRenderer: a VK_KHR_display plane surface on one of
// VideoOut's modes (PS5_Mesa src/vulkan/wsi/wsi_common_videoout.c; ps5-homebrew vulkan-on-radv).
//
// The driver offers one display and one plane, and the modes 3840x2160, 2560x1440 and 1920x1080 at
// 59.94 Hz; at 119.88 Hz as well when the title asked for 120 Hz before VideoOut opened and the output
// took that mode (vulkan/Refresh.h: param.json declares it, Graphics > Refresh Rate asks for it). A
// surface is made at 119.88 Hz when 120 Hz was asked for and the driver lists it, at 59.94 Hz otherwise
// (logged). A surface is only the choice of a mode: its size is the mode's (currentExtent), FIFO is the
// only present mode, and 2 to 5 images. VideoOut is opened once and stays open, at the rate decided
// then; the buffers of a size are registered once and kept, so going back to a size costs nothing.
// Making a surface for another mode is how the output changes size (RISKS R05): SwapchainInfoVk makes a
// new surface when the size it wants is not its surface's (a PS5: hunk in SwapchainInfoVk::Create).
#pragma once

#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanAPI.h"

#include <cstdint>

// The surface for the mode of width x height, at 119.88 Hz when 120 Hz was asked for and is listed, at
// 59.94 Hz otherwise (VulkanRenderer::CreateFramebufferSurface and SwapchainInfoVk::Create, PS5: hunks).
// Logged, with the rate noted for vulkan/Refresh.h; throws std::runtime_error when there is none.
VkSurfaceKHR CemuPS5_CreateDisplaySurface(VkInstance instance, int32_t width, int32_t height);

namespace ps5::vulkan
{
	// The output sizes the launcher offers (Graphics > Display Resolution), by choice.
	struct OutputSize
	{
		int width;
		int height;
		const char* name;
	};
	OutputSize OutputSizeFor(int choice); // 0: 2160p, 1: 1440p, 2: 1080p; anything else: 2160p

	// The modes the driver reports, as text ("3840x2160@119.88 3840x2160@59.94 ..."), for the boot log
	// and the capability dump. False when the display could not be read.
	bool DescribeModes(VkInstance instance, VkPhysicalDevice device, char* out, size_t size);

	// How many display surfaces were made (the boot log and the self-test's recreate check).
	uint32_t SurfacesMade();
}
