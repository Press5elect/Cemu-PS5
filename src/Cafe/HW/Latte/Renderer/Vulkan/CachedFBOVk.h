#pragma once

#include "Cafe/HW/Latte/Core/LatteCachedFBO.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/VKRBase.h"

class CachedFBOVk : public LatteCachedFBO
{
public:
	CachedFBOVk(uint64 key, VkDevice device)
		: LatteCachedFBO(key), m_device(device)
	{
		CreateRenderPass();
		CreateFramebuffer();
		InitDynamicRenderingData();
	}

	~CachedFBOVk();

	static inline FSpinlock s_spinlockDependency;

	VKRObjectFramebuffer* GetFramebufferObj() const
	{
		return m_vkrObjFramebuffer;
	}

	VKRObjectRenderPass* GetRenderPassObj() const
	{
		return m_vkrObjRenderPass;
	}

	// for KHR_dynamic_rendering
	VkRenderingInfoKHR* GetRenderingInfo()
	{
		return &m_vkRenderingInfo;
	}


	void TrackDependency(class PipelineInfo* pipelineInfo)
	{
		s_spinlockDependency.lock();
		m_usedByPipelines.emplace_back(pipelineInfo);
		s_spinlockDependency.unlock();
	}

	void RemoveDependency(class PipelineInfo* pipelineInfo)
	{
		s_spinlockDependency.lock();
		vectorRemoveByValue(m_usedByPipelines, pipelineInfo);
		s_spinlockDependency.unlock();
	}

	[[nodiscard]] const VkExtent2D& GetExtend() const { return m_extend;}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	void PS5_FollowLayouts(); // PS5: a new render pass once a texture's layout changed (outside a pass)
	VKRObjectRenderPass* PS5_GetDepthReadPassObj(); // PS5: the render pass for draws that read the depth buffer and don't write it
#endif

	struct RendertargetSelfDependencyMask
	{
		VkImageAspectFlags aspectMaskFlags{}; // aspect flags which are simultaneously sampled and written
		bool hasNonPixelSelfDependency{false};
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		bool ps5ReadsDepth{false}; // PS5: a shader reads the depth buffer, which is in the general layout (not in the flags above)
#endif

		VkImageAspectFlags GetAspectMask() const
		{
			return aspectMaskFlags;
		}

		bool HasSelfDependency() const
		{
			return GetAspectMask() != 0;
		}

		bool HasVertexOrGeometrySelfDependency() const
		{
			return hasNonPixelSelfDependency; // vertex or geometry shader samples texture which is written to
		}
	};

	// checks if any of the sampled textures are output by the FBO
	RendertargetSelfDependencyMask CheckForSelfDependency(VkDescriptorSetInfo* vsDS, VkDescriptorSetInfo* gsDS, VkDescriptorSetInfo* psDS) const;

private:

	void CreateRenderPass();
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	VKRObjectRenderPass* PS5_CreateRenderPass(bool depthReadOnly);
#endif
	void CreateFramebuffer();

	void InitDynamicRenderingData();

	VKRObjectTextureView* GetColorBufferImageView(uint32 index);
	VKRObjectTextureView* GetDepthStencilBufferImageView(bool& hasStencil);

	VkDevice m_device;
	VKRObjectRenderPass* m_vkrObjRenderPass{};
	VKRObjectFramebuffer* m_vkrObjFramebuffer{};

	VkExtent2D m_extend;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	std::array<VkImageLayout, 9> PS5_Layouts() const; // the color buffers', then the depth buffer's
	std::array<VkImageLayout, 9> m_ps5Layouts{}; // those the render pass was made with
	VKRObjectRenderPass* m_ps5DepthReadPass{}; // PS5: made at its first use
	struct PS5Passes
	{
		std::array<VkImageLayout, 9> layouts;
		VKRObjectRenderPass* pass;
		VKRObjectRenderPass* depthReadPass;
	};
	std::vector<PS5Passes> m_ps5OtherPasses; // of layouts the textures had before and can have again
#endif

	// for KHR_dynamic_rendering
	VkRenderingInfoKHR m_vkRenderingInfo;
	VkRenderingAttachmentInfoKHR m_vkColorAttachments[8];
	VkRenderingAttachmentInfoKHR m_vkDepthAttachment;
	VkRenderingAttachmentInfoKHR m_vkStencilAttachment;

	std::vector<class PipelineInfo*> m_usedByPipelines; // PipelineInfo objects which use this renderpass/framebuffer
};
