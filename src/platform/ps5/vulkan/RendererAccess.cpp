// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher's access to Cemu's VulkanRenderer. See RendererAccess.h.

#include "vulkan/RendererAccess.h"

#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanRenderer.h"
#include "imgui/imgui_impl_vulkan.h"

#include <algorithm>
#include <cstring>

bool CemuPS5RendererAccess::BeginFrame(VulkanRenderer& renderer)
{
	return static_cast<Renderer&>(renderer).BeginFrame(true);
}

bool CemuPS5RendererAccess::FontTexture(VulkanRenderer& renderer)
{
	renderer.draw_endRenderPass();
	renderer.m_state.currentPipeline = VK_NULL_HANDLE;
	const bool made = !ImGui_ImplVulkan_HasFontTexture();
	ImGui_ImplVulkan_CreateFontsTexture(renderer.m_state.currentCommandBuffer);
	return made;
}

void CemuPS5RendererAccess::BeginImguiPass(VulkanRenderer& renderer)
{
	renderer.draw_endRenderPass();
	renderer.m_state.currentPipeline = VK_NULL_HANDLE;
	SwapchainInfoVk& chain = renderer.GetChainInfo(true);
	ImGui_ImplVulkan_NewFrame(renderer.m_state.currentCommandBuffer, chain.m_swapchainFramebuffers[chain.swapchainImageIndex], chain.getExtent());
}

VkCommandBuffer CemuPS5RendererAccess::CommandBuffer(const VulkanRenderer& renderer)
{
	return renderer.m_state.currentCommandBuffer;
}

ImGuiContext* CemuPS5RendererAccess::TVContext(VulkanRenderer& renderer)
{
	return renderer.imguiTVContext;
}

VkExtent2D CemuPS5RendererAccess::Extent(const VulkanRenderer& renderer)
{
	return renderer.IsSwapchainInfoValid(true) ? renderer.GetChainInfo(true).getExtent() : VkExtent2D{0, 0};
}

uint32_t CemuPS5RendererAccess::SwapchainImages(const VulkanRenderer& renderer)
{
	return renderer.IsSwapchainInfoValid(true) ? static_cast<uint32_t>(renderer.GetChainInfo(true).m_swapchainImages.size()) : 0;
}

VkFormat CemuPS5RendererAccess::SwapchainFormat(const VulkanRenderer& renderer)
{
	return renderer.IsSwapchainInfoValid(true) ? renderer.GetChainInfo(true).m_surfaceFormat.format : VK_FORMAT_UNDEFINED;
}

void CemuPS5RendererAccess::DescribeDecisions(const VulkanRenderer& renderer, std::vector<std::string>& lines)
{
	const auto& f = renderer.m_featureControl;
	const auto& e = f.deviceExtensions;
	auto add = [&](const char* name, bool on) { lines.push_back(std::string(name) + ": " + (on ? "used" : "not used")); };
	add("VK_EXT_pipeline_creation_cache_control (asynchronous pipeline compiles)", e.pipeline_creation_cache_control);
	add("VK_EXT_custom_border_color with customBorderColorWithoutFormat", e.custom_border_color_without_format);
	add("VK_KHR_present_wait and VK_KHR_present_id", e.present_wait);
	add("VK_EXT_pipeline_robustness (else robustBufferAccess)", e.pipeline_robustness);
	add("VK_KHR_vertex_attribute_divisor", e.vertex_attribute_divisor);
	add("VK_EXT_depth_clip_enable", e.depth_clip_enable);
	add("VK_EXT_depth_range_unrestricted", e.depth_range_unrestricted);
	add("VK_KHR_shader_float_controls (round to nearest even, 32-bit)", f.shaderFloatControls.shaderRoundingModeRTEFloat32);
	add("VK_KHR_synchronization2", e.synchronization2);
	add("VK_KHR_driver_properties", e.driver_properties);
	add("VK_EXT_external_memory_host", e.external_memory_host);
	add("VK_EXT_attachment_feedback_loop_layout", e.attachment_feedback_loop_layout);
	add("VK_EXT_attachment_feedback_loop_dynamic_state", e.attachment_feedback_loop_dynamic_state);
	add("VK_EXT_filter_cubic", e.cubic_filter);
	add("VK_EXT_pipeline_creation_feedback", e.pipeline_feedback);
	add("VK_EXT_tooling_info", e.tooling_info);
	add("geometryShader", f.geometryShader);
	add("multi-threaded pipeline compiles", !f.disableMultithreadedCompilation);
	lines.push_back("uniform buffer alignment: " + std::to_string(f.limits.minUniformBufferOffsetAlignment) +
					", non-coherent atom: " + std::to_string(f.limits.nonCoherentAtomSize));
	lines.push_back(std::string("D24S8 depth: ") +
					(renderer.m_supportedFormatInfo.fmt_d24_unorm_s8_uint ? "native" : "D32_SFLOAT_S8_UINT in its place (Cemu's fallback)"));
}

namespace ps5::vulkan
{
	ps5::ui::Texture LauncherTextures::Create(const ps5::ui::Image& image)
	{
		if (image.Empty())
			return {};
		ImTextureID id = ImGui_ImplVulkan_GenerateTexture(CemuPS5RendererAccess::CommandBuffer(m_renderer), image.rgba,
																 Vector2i(image.width, image.height));
		if (!id)
			return {};
		const uint64_t bytes = static_cast<uint64_t>(image.width) * image.height * 4;
		const uint64_t cmd = m_renderer.GetCurrentCommandBufferId();
		m_uploads.push_back({id, cmd, bytes});
		m_live.push_back({id, cmd, bytes});
		m_bytesLive += bytes;
		++m_created;
		return ps5::ui::Texture{id, image.width, image.height};
	}

	void LauncherTextures::Destroy(const ps5::ui::Texture& texture)
	{
		if (!texture.Valid())
			return;
		// The current command buffer may still draw it; it is deleted once that one has finished.
		m_deletes.push_back({texture.id, m_renderer.GetCurrentCommandBufferId(), 0});
	}

	void LauncherTextures::Collect()
	{
		auto finished = [&](const Pending& p) { return m_renderer.HasCommandBufferFinished(p.commandBuffer); };
		for (auto it = m_uploads.begin(); it != m_uploads.end();)
		{
			if (!finished(*it))
			{
				++it;
				continue;
			}
			ImGui_ImplVulkan_FreeTextureUpload(it->id);
			it = m_uploads.erase(it);
		}
		for (auto it = m_deletes.begin(); it != m_deletes.end();)
		{
			if (!finished(*it))
			{
				++it;
				continue;
			}
			ImTextureID id = it->id;
			// An upload still pending for it ends with it.
			m_uploads.erase(std::remove_if(m_uploads.begin(), m_uploads.end(), [&](const Pending& p) { return p.id == id; }), m_uploads.end());
			auto live = std::find_if(m_live.begin(), m_live.end(), [&](const Pending& p) { return p.id == id; });
			if (live != m_live.end())
			{
				m_bytesLive -= live->bytes;
				m_live.erase(live);
			}
			ImGui_ImplVulkan_DestroyTexture(id);
			++m_destroyed;
			it = m_deletes.erase(it);
		}
	}

	void LauncherTextures::ReleaseAll()
	{
		// After a device-wide wait every command buffer has finished: everything is freed now.
		m_renderer.WaitDeviceIdle();
		for (const Pending& p : m_uploads)
			ImGui_ImplVulkan_FreeTextureUpload(p.id);
		m_uploads.clear();
		std::vector<ImTextureID> ids;
		for (const Pending& p : m_live)
			ids.push_back(p.id);
		for (const Pending& p : m_deletes)
			if (std::find(ids.begin(), ids.end(), p.id) == ids.end())
				ids.push_back(p.id);
		for (ImTextureID id : ids)
		{
			ImGui_ImplVulkan_DestroyTexture(id);
			++m_destroyed;
		}
		m_deletes.clear();
		m_live.clear();
		m_bytesLive = 0;
	}
}
