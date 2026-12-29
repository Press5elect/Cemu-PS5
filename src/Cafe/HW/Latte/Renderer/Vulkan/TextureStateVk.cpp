// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - save states: the texels of a texture's image, bit for bit, to a buffer and back.
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)

#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanRenderer.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/LatteTextureVk.h"

void VulkanRenderer::PS5_CopyImageRows(std::span<const PS5ImageRows> parts, const VKRMemoryManager::PS5MappedBuffer& buffer, bool toImages)
{
	draw_endRenderPass();
	for (const PS5ImageRows& part : parts)
	{
		LatteTextureVk* const texture = part.texture;
		texture->GetImageObj()->flagForCurrentCommandBuffer();
		const bool is3D = texture->Is3DTexture();
		VkImageSubresourceLayers image{};
		image.aspectMask = texture->GetImageAspect(); // a layout is of both, depth and stencil
		image.mipLevel = part.mip;
		image.baseArrayLayer = is3D ? 0 : part.slice;
		image.layerCount = 1;
		VkBufferImageCopy region{};
		region.bufferOffset = part.offset;
		region.imageSubresource = image;
		region.imageSubresource.aspectMask = part.aspect;
		region.imageOffset = {0, static_cast<sint32>(part.y), is3D ? static_cast<sint32>(part.slice) : 0};
		region.imageExtent = {part.width, part.rows, 1};
		barrier_image<ANY_TRANSFER | IMAGE_READ | IMAGE_WRITE | HOST_WRITE, ANY_TRANSFER>(texture, image, VK_IMAGE_LAYOUT_GENERAL);
		if (toImages)
			vkCmdCopyBufferToImage(m_state.currentCommandBuffer, buffer.buffer, texture->GetImageObj()->m_image, VK_IMAGE_LAYOUT_GENERAL, 1, &region);
		else
			vkCmdCopyImageToBuffer(m_state.currentCommandBuffer, texture->GetImageObj()->m_image, VK_IMAGE_LAYOUT_GENERAL, buffer.buffer, 1, &region);
		barrier_image<ANY_TRANSFER, ANY_TRANSFER | IMAGE_READ | IMAGE_WRITE>(texture, image, texture->GetDefaultLayout());
	}
	if (!toImages)
		barrier_bufferRange<TRANSFER_WRITE, HOST_READ>(buffer.buffer, 0, VK_WHOLE_SIZE);
	WaitCommandBufferFinished(GetCurrentCommandBufferId());
	if (!toImages)
		memoryManager->PS5_InvalidateForHostRead(buffer);
}

void VulkanRenderer::PS5_FinishAll()
{
	// what goes first frees what it held: views, then the images, then their memory
	for (int i = 0; i < 3; i++)
	{
		WaitCommandBufferFinished(GetCurrentCommandBufferId());
		ProcessDestructionQueue();
	}
}
#endif
