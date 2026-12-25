#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanRenderer.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanTextureReadback.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/LatteTextureVk.h"

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: CopyLimits.h goes by the numbers of Vulkan's formats: a few of them, where its runs begin and end
static_assert(VK_FORMAT_R5G5B5A1_UNORM_PACK16 == 6 && VK_FORMAT_R8G8_UNORM == 16 && VK_FORMAT_R8G8B8A8_UNORM == 37 && VK_FORMAT_R16_UNORM == 70 &&
			  VK_FORMAT_R16G16B16A16_SFLOAT == 97 && VK_FORMAT_R32G32B32A32_SFLOAT == 109 && VK_FORMAT_D16_UNORM == 124 && VK_FORMAT_D32_SFLOAT_S8_UINT == 130 &&
			  VK_FORMAT_BC1_RGBA_SRGB_BLOCK == 134 && VK_FORMAT_BC5_SNORM_BLOCK == 142);

// PS5: what a readback copies of an image: of a depth and stencil image its depth (Vulkan copies one of the two at a time)
static VkImageAspectFlags PS5_ReadbackAspect(const LatteTextureVk* texture)
{
	const VkImageAspectFlags aspect = texture->GetImageAspect();
	return (aspect & VK_IMAGE_ASPECT_DEPTH_BIT) ? VK_IMAGE_ASPECT_DEPTH_BIT : aspect;
}

// PS5: and the bytes that writes, which Cemu, going by the Wii U's format, may put too low
static uint64 PS5_ReadbackBytes(LatteTextureVk* texture, sint32 mip)
{
	return ps5::vulkan::BytesOfCopy(ps5::vulkan::BlockOf(texture->GetFormat()), texture->GetMipWidth(mip), texture->GetMipHeight(mip));
}
#endif

LatteTextureReadbackInfoVk::LatteTextureReadbackInfoVk(VkDevice device, LatteTextureView* textureView)
	: LatteTextureReadbackInfo(textureView, textureView->firstMip), m_device(device)
{
	m_image_size = GetImageSize(textureView);
	m_rowPitch = GetReadbackRowPitch(textureView);
}

LatteTextureReadbackInfoVk::~LatteTextureReadbackInfoVk()
{
}

uint32 LatteTextureReadbackInfoVk::GetImageSize(LatteTextureView* textureView)
{
	auto* baseTexture = (LatteTextureVk*)textureView->baseTexture;
	if (baseTexture->m_isAlternateFormat ||
		(baseTexture->IsCompressedFormat() && Latte::GetHWFormat(baseTexture->format) != Latte::E_HWFMT::HWFMT_BC1))
	{
		cemuLog_logDebug(LogType::Force, "Vulkan does not support readback of texture format 0x{:x}", (uint32)baseTexture->format);
		return 0;
	}
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	// PS5: room for all the copy writes, and nothing read back that is larger than the buffer for it (texture_createReadback)
	const uint64 bytes = std::max<uint64>(LatteTextureReadbackInfo::GetReadbackImageSize(textureView, GetReadbackRowPitch(textureView)), PS5_ReadbackBytes(baseTexture, textureView->firstMip));
	return bytes + 256 <= VulkanRenderer::TEXTURE_READBACK_SIZE ? (uint32)bytes : 0;
#else
	return LatteTextureReadbackInfo::GetReadbackImageSize(textureView, GetReadbackRowPitch(textureView));
#endif
}


void LatteTextureReadbackInfoVk::StartTransfer()
{
	cemu_assert(m_textureView);

	auto* baseTexture = (LatteTextureVk*)m_textureView->baseTexture;
	baseTexture->GetImageObj()->flagForCurrentCommandBuffer();

	cemu_assert_debug(m_textureView->baseTexture->dim != Latte::E_DIM::DIM_3D);

	VkBufferImageCopy region{};
	region.bufferOffset = m_buffer_offset;
	region.bufferRowLength = baseTexture->GetMipWidth(m_firstMip);
	region.bufferImageHeight = baseTexture->GetMipHeight(m_firstMip);

	region.imageSubresource.aspectMask = baseTexture->GetImageAspect();
	region.imageSubresource.baseArrayLayer = m_firstSlice;
	region.imageSubresource.layerCount = 1;
	region.imageSubresource.mipLevel = m_firstMip;

	region.imageOffset = {0,0,0};
	region.imageExtent = {region.bufferRowLength, region.bufferImageHeight, 1};
	if (baseTexture->IsCompressedFormat())
	{
		region.bufferRowLength = (region.bufferRowLength + 3) & ~3u;
		region.bufferImageHeight = (region.bufferImageHeight + 3) & ~3u;
	}

	const auto renderer = VulkanRenderer::GetInstance();
	renderer->draw_endRenderPass();

	renderer->barrier_image<VulkanRenderer::ANY_TRANSFER | VulkanRenderer::IMAGE_WRITE, VulkanRenderer::TRANSFER_READ>(baseTexture, region.imageSubresource, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);

	renderer->barrier_sequentializeTransfer();

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	VkBufferImageCopy copy = region; // PS5: the barriers are for the whole image
	copy.imageSubresource.aspectMask = PS5_ReadbackAspect(baseTexture);
	if (renderer->m_ps5CopySeen({'r', baseTexture->GetFormat(), (sint64)(uint32)baseTexture->format, m_firstMip, region.bufferRowLength, region.bufferImageHeight}))
	{
		const uint64 writes = PS5_ReadbackBytes(baseTexture, m_firstMip);
		cemuLog_log(LogType::Force, "[copy] readback: VkFormat {} aspect {:#x} mip {} {}x{}, {} bytes into a buffer of {} (Wii U format {:#x}){}",
			(int)baseTexture->GetFormat(), copy.imageSubresource.aspectMask, m_firstMip, region.bufferRowLength, region.bufferImageHeight, writes, m_image_size,
			(uint32)baseTexture->format, writes == 0 ? ": a format whose size isn't known here" : "");
	}
	vkCmdCopyImageToBuffer(renderer->getCurrentCommandBuffer(), baseTexture->GetImageObj()->m_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_buffer, 1, &copy);
#else
	vkCmdCopyImageToBuffer(renderer->getCurrentCommandBuffer(), baseTexture->GetImageObj()->m_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_buffer, 1, &region);
#endif

	renderer->barrier_sequentializeTransfer();

	renderer->barrier_image<VulkanRenderer::TRANSFER_READ, VulkanRenderer::ANY_TRANSFER | VulkanRenderer::IMAGE_WRITE>(baseTexture, region.imageSubresource, baseTexture->GetDefaultLayout()); // make sure transfer is finished before image is modified
	renderer->barrier_bufferRange<VulkanRenderer::TRANSFER_WRITE, VulkanRenderer::HOST_READ>(m_buffer, m_buffer_offset, m_image_size); // make sure transfer is finished before result is read

	m_associatedCommandBufferId = renderer->GetCurrentCommandBufferId();
	m_textureView = nullptr;

	// to decrease latency of readbacks make sure that the current command buffer is submitted soon
	renderer->RequestSubmitSoon();
	renderer->RequestSubmitOnIdle();
}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
uint8* LatteTextureReadbackInfoVk::GetData()
{
	VulkanRenderer::GetInstance()->PS5_BeforeReadingTextureReadback();
	return m_buffer_ptr + m_buffer_offset;
}
#endif

bool LatteTextureReadbackInfoVk::IsFinished()
{
	const auto renderer = VulkanRenderer::GetInstance();
	return renderer->HasCommandBufferFinished(m_associatedCommandBufferId);
}

void LatteTextureReadbackInfoVk::ForceFinish()
{
	const auto renderer = VulkanRenderer::GetInstance();
	renderer->WaitCommandBufferFinished(m_associatedCommandBufferId);
}

