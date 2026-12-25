// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - what the TV is given, read back: the swapchain image just drawn copied to a host buffer
// (CemuPS5RendererAccess::CaptureFrame, ReadCapture, ReleaseCapture; see RendererAccess.h). Its own file,
// with nothing of the launcher's, so the PC's test host (ps5/tests/guest/host) reads what the TV shows
// with the console's own code.

#include "vulkan/RendererAccess.h"

#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanRenderer.h"

namespace
{
	struct Capture
	{
		VkBuffer buffer = VK_NULL_HANDLE;
		VkDeviceMemory memory = VK_NULL_HANDLE;
		VkExtent2D extent{};
		VkFormat format = VK_FORMAT_UNDEFINED;
		uint64_t commandBuffer = 0;
		bool pending = false;
	} s_capture;
}

bool CemuPS5RendererAccess::CaptureFrame(VulkanRenderer& renderer)
{
	if (s_capture.pending || !renderer.IsSwapchainInfoValid(true))
		return false;
	SwapchainInfoVk& chain = renderer.GetChainInfo(true);
	if (chain.swapchainImageIndex == static_cast<uint32>(-1))
		return false;
	const VkExtent2D extent = chain.getExtent();
	const VkDeviceSize size = static_cast<VkDeviceSize>(extent.width) * extent.height * 4;
	if (!renderer.memoryManager->CreateBuffer(size, VK_BUFFER_USAGE_TRANSFER_DST_BIT,
											  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, s_capture.buffer,
											  s_capture.memory))
		return false; // no host memory for it
	renderer.draw_endRenderPass();
	const VkCommandBuffer cmd = renderer.m_state.currentCommandBuffer;
	const VkImage image = chain.m_swapchainImages[chain.swapchainImageIndex];

	VkImageMemoryBarrier barrier{};
	barrier.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
	barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
	barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
	barrier.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
	barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.image = image;
	barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
	vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

	VkBufferImageCopy region{};
	region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
	region.imageExtent = {extent.width, extent.height, 1};
	vkCmdCopyImageToBuffer(cmd, image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s_capture.buffer, 1, &region);

	barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
	barrier.dstAccessMask = 0;
	barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
	barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
	vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);

	VkBufferMemoryBarrier host{};
	host.sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
	host.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
	host.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
	host.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	host.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	host.buffer = s_capture.buffer;
	host.size = VK_WHOLE_SIZE;
	vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 0, nullptr, 1, &host, 0, nullptr);

	s_capture.extent = extent;
	s_capture.format = chain.m_surfaceFormat.format;
	s_capture.commandBuffer = renderer.GetCurrentCommandBufferId();
	s_capture.pending = true;
	return true;
}

bool CemuPS5RendererAccess::ReadCapture(VulkanRenderer& renderer, ps5::ui::Image& out)
{
	if (!s_capture.pending)
		return false;
	renderer.WaitCommandBufferFinished(s_capture.commandBuffer);
	void* mapped = nullptr;
	const VkDeviceSize size = static_cast<VkDeviceSize>(s_capture.extent.width) * s_capture.extent.height * 4;
	if (vkMapMemory(renderer.m_logicalDevice, s_capture.memory, 0, size, 0, &mapped) != VK_SUCCESS)
		return false;
	out.width = static_cast<int>(s_capture.extent.width);
	out.height = static_cast<int>(s_capture.extent.height);
	out.rgba.resize(static_cast<size_t>(size));
	const uint8_t* in = static_cast<const uint8_t*>(mapped);
	const bool bgra = s_capture.format == VK_FORMAT_B8G8R8A8_UNORM || s_capture.format == VK_FORMAT_B8G8R8A8_SRGB;
	for (size_t i = 0; i < out.rgba.size(); i += 4)
	{
		out.rgba[i + 0] = in[i + (bgra ? 2 : 0)];
		out.rgba[i + 1] = in[i + 1];
		out.rgba[i + 2] = in[i + (bgra ? 0 : 2)];
		out.rgba[i + 3] = 0xFF; // what was shown is opaque
	}
	vkUnmapMemory(renderer.m_logicalDevice, s_capture.memory);
	return true;
}

void CemuPS5RendererAccess::ReleaseCapture(VulkanRenderer& renderer)
{
	if (!s_capture.pending)
		return;
	renderer.WaitCommandBufferFinished(s_capture.commandBuffer);
	renderer.memoryManager->DeleteBuffer(s_capture.buffer, s_capture.memory);
	s_capture = {};
}
