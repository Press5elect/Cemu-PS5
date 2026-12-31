// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Phone GamePad: the GamePad's picture read back from the GPU. See PadCapture.h.

#include "vulkan/PadCapture.h"

#include "Cafe/HW/Latte/Core/Latte.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/LatteTextureViewVk.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/LatteTextureVk.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanAPI.h"

using ps5::phone::kPictureHeight;
using ps5::phone::kPictureWidth;

bool CemuPS5PadCapture::Wanted(bool again)
{
	if (m_failed)
		return false;
	if (!again)
		m_server.PictureSeen(); // the game draws on the GamePad, whether or not a phone is there
	if (again ? !m_server.NeedsPicture() : !m_server.WantPicture())
		return false;
	for (const Slot& slot : m_slots)
		if (!slot.recorded && !slot.inUse.load(std::memory_order_acquire))
			return true;
	return false;
}

bool CemuPS5PadCapture::MakeImage(VulkanRenderer& vk, VkFormat format, uint32_t width, uint32_t height, Target& target)
{
	VkImageCreateInfo image{};
	image.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
	image.imageType = VK_IMAGE_TYPE_2D;
	image.format = format;
	image.extent = {width, height, 1};
	image.mipLevels = image.arrayLayers = 1;
	image.samples = VK_SAMPLE_COUNT_1_BIT;
	image.tiling = VK_IMAGE_TILING_OPTIMAL;
	image.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
	if (vkCreateImage(vk.m_logicalDevice, &image, nullptr, &target.image) != VK_SUCCESS)
		return false;
	VkMemoryRequirements needs;
	vkGetImageMemoryRequirements(vk.m_logicalDevice, target.image, &needs);
	VkMemoryAllocateInfo memory{};
	memory.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
	memory.allocationSize = needs.size;
	if (!vk.memoryManager->FindMemoryType(needs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, memory.memoryTypeIndex) ||
		vkAllocateMemory(vk.m_logicalDevice, &memory, nullptr, &target.memory) != VK_SUCCESS)
		return false;
	return vkBindImageMemory(vk.m_logicalDevice, target.image, target.memory, 0) == VK_SUCCESS;
}

static VkFormat FormatOf(bool srgb)
{
	return srgb ? VK_FORMAT_R8G8B8A8_SRGB : VK_FORMAT_R8G8B8A8_UNORM;
}

bool CemuPS5PadCapture::Make(VulkanRenderer& vk, bool srgb)
{
	if (!MakeImage(vk, FormatOf(srgb), kPictureWidth, kPictureHeight, m_targets[srgb]))
		return false;
	for (Slot& slot : m_slots)
		if (!slot.buffer.buffer &&
			!vk.memoryManager->PS5_CreateMappedBuffer("Phone GamePad picture", kPictureWidth * kPictureHeight * 4, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
													  {VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT}, slot.buffer))
			return false;
	return true;
}

CemuPS5PadCapture::Slot* CemuPS5PadCapture::FreeSlot()
{
	for (Slot& slot : m_slots)
		if (!slot.recorded && !slot.inUse.load(std::memory_order_acquire))
			return &slot;
	return nullptr;
}

void CemuPS5PadCapture::Picture(LatteTextureView* view)
{
	VulkanRenderer& vk = *VulkanRenderer::GetInstance();
	Slot* const slot = FreeSlot();
	auto* viewVk = static_cast<LatteTextureViewVk*>(view);
	auto* texture = viewVk->GetBaseImage();
	if (!slot || view->firstMip != 0 || vk.PS5_Faulted())
		return;
	const bool srgb = LatteGPUState.drcBufferUsesSRGB;
	Target& target = m_targets[srgb];
	if (!target.image && !Make(vk, srgb))
	{
		m_failed = true;
		cemuLog_log(LogType::Force, "[phone] the GamePad's picture cannot be read back: no image or memory for it");
		return;
	}
	int width = 0, height = 0;
	texture->GetEffectiveSize(width, height, 0);
	vk.draw_endRenderPass();
	texture->GetImageObj()->flagForCurrentCommandBuffer();
	const VkCommandBuffer cmd = vk.m_state.currentCommandBuffer;

	VkImageSubresourceLayers source{VK_IMAGE_ASPECT_COLOR_BIT, 0, static_cast<uint32_t>(view->firstSlice), 1};
	vk.barrier_image<VulkanRenderer::IMAGE_WRITE | VulkanRenderer::TRANSFER_WRITE, VulkanRenderer::TRANSFER_READ>(texture, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
	VkImageSubresourceRange whole{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
	vk.barrier_image<VulkanRenderer::TRANSFER_READ, VulkanRenderer::TRANSFER_WRITE>(target.image, whole, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);

	VkImageBlit blit{};
	blit.srcSubresource = source;
	blit.srcOffsets[1] = {width, height, 1};
	blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
	blit.dstOffsets[1] = {kPictureWidth, kPictureHeight, 1};
	vkCmdBlitImage(cmd, texture->GetImageObj()->m_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, target.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit,
				   width == kPictureWidth && height == kPictureHeight ? VK_FILTER_NEAREST : VK_FILTER_LINEAR);

	vk.barrier_image<VulkanRenderer::TRANSFER_READ, VulkanRenderer::TRANSFER_WRITE | VulkanRenderer::IMAGE_WRITE>(texture, source, texture->GetDefaultLayout());
	Read(vk, cmd, target, *slot);
}

// The TV's image, made smaller.
void CemuPS5PadCapture::Screen(VulkanRenderer& vk)
{
	Slot* const slot = FreeSlot();
	if (m_failed || !slot || vk.PS5_Faulted())
		return;
	SwapchainInfoVk& chain = vk.GetChainInfo(true);
	const VkImage screen = chain.m_swapchainImages[chain.swapchainImageIndex];
	const VkFormat format = chain.m_surfaceFormat.format;
	const bool srgb = format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_A8B8G8R8_SRGB_PACK32;
	Target& target = m_targets[srgb];
	Target& half = m_half[srgb];
	constexpr uint32_t kHalfWidth = kPictureWidth * 2, kHalfHeight = kPictureHeight * 2;
	if ((!target.image && !Make(vk, srgb)) || (!half.image && !MakeImage(vk, FormatOf(srgb), kHalfWidth, kHalfHeight, half)))
	{
		m_failed = true;
		cemuLog_log(LogType::Force, "[gamepad] the screen cannot be shown on the GamePad: no image or memory for it");
		return;
	}
	vk.draw_endRenderPass();
	const VkCommandBuffer cmd = vk.m_state.currentCommandBuffer;
	VkImageSubresourceRange whole{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
	const auto smaller = [&](VkImage from, VkExtent2D size, VkImage to, uint32_t width, uint32_t height) {
		vk.barrier_image<VulkanRenderer::TRANSFER_READ, VulkanRenderer::TRANSFER_WRITE>(to, whole, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
		VkImageBlit blit{};
		blit.srcSubresource = blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
		blit.srcOffsets[1] = {static_cast<int32_t>(size.width), static_cast<int32_t>(size.height), 1};
		blit.dstOffsets[1] = {static_cast<int32_t>(width), static_cast<int32_t>(height), 1};
		vkCmdBlitImage(cmd, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
	};
	vk.barrier_image<VulkanRenderer::IMAGE_WRITE | VulkanRenderer::TRANSFER_WRITE, VulkanRenderer::TRANSFER_READ>(screen, whole, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
																												 VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
	smaller(screen, chain.getExtent(), half.image, kHalfWidth, kHalfHeight);
	vk.barrier_image<VulkanRenderer::TRANSFER_READ, VulkanRenderer::TRANSFER_WRITE>(screen, whole, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
	vk.barrier_image<VulkanRenderer::TRANSFER_WRITE, VulkanRenderer::TRANSFER_READ>(half.image, whole, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
	smaller(half.image, {kHalfWidth, kHalfHeight}, target.image, kPictureWidth, kPictureHeight);
	Read(vk, cmd, target, *slot);
}

void CemuPS5PadCapture::Read(VulkanRenderer& vk, VkCommandBuffer cmd, Target& target, Slot& slot)
{
	VkImageSubresourceRange whole{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
	vk.barrier_image<VulkanRenderer::TRANSFER_WRITE, VulkanRenderer::TRANSFER_READ>(target.image, whole, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);

	VkBufferImageCopy copy{};
	copy.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
	copy.imageExtent = {static_cast<uint32_t>(kPictureWidth), static_cast<uint32_t>(kPictureHeight), 1};
	vkCmdCopyImageToBuffer(cmd, target.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, slot.buffer.buffer, 1, &copy);
	VkMemoryBarrier forCpu{};
	forCpu.sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
	forCpu.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	forCpu.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
	vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &forCpu, 0, nullptr, 0, nullptr);

	slot.commandBuffer = vk.GetCurrentCommandBufferId();
	slot.recorded = true;
	m_taken.fetch_add(1);
}

void CemuPS5PadCapture::Finished()
{
	VulkanRenderer& vk = *VulkanRenderer::GetInstance();
	while (true)
	{
		// the oldest first: the encoder keeps the newest it is given
		Slot* next = nullptr;
		for (Slot& slot : m_slots)
			if (slot.recorded && vk.HasCommandBufferFinished(slot.commandBuffer) && (!next || slot.commandBuffer < next->commandBuffer))
				next = &slot;
		if (!next)
			return;
		next->recorded = false;
		vk.memoryManager->PS5_InvalidateForHostRead(next->buffer);
		m_server.Give(static_cast<const uint8_t*>(next->buffer.ptr), kPictureWidth, kPictureHeight, &next->inUse);
	}
}

void CemuPS5PadCapture::RendererGoes()
{
	m_server.Withdraw(); // the encoder lets go of the pictures first
	VulkanRenderer& vk = *VulkanRenderer::GetInstance();
	for (Slot& slot : m_slots)
	{
		slot.recorded = false;
		if (slot.buffer.buffer)
			vkDestroyBuffer(vk.m_logicalDevice, slot.buffer.buffer, nullptr);
		if (slot.buffer.memory)
			vkFreeMemory(vk.m_logicalDevice, slot.buffer.memory, nullptr);
		slot.buffer = {};
	}
	for (auto* const targets : {&m_targets, &m_half})
		for (Target& target : *targets)
		{
			if (target.image)
				vkDestroyImage(vk.m_logicalDevice, target.image, nullptr);
			if (target.memory)
				vkFreeMemory(vk.m_logicalDevice, target.memory, nullptr);
			target = {};
		}
	m_failed = false;
}
