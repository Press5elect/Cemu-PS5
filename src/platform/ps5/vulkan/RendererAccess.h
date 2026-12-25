// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - what the launcher's frame loop and the capability dump need of Cemu's VulkanRenderer that
// it keeps private: its frame start (acquire and clear), its command buffer, the ImGui pass, its TV
// ImGui context and what it decided about the device. One friend declaration in VulkanRenderer.h
// (a PS5: hunk) gives this class access; nothing else of the renderer changes.
//
// The frame, on the thread that made the renderer (ARCHITECTURE 4.6):
//   BeginFrame → [ImGui::NewFrame, the launcher's frame: its texture uploads go into the command buffer
//   outside any render pass] → BeginImguiPass → VulkanRenderer::ImguiEnd → [CaptureFrame] →
//   VulkanRenderer::SwapBuffers(true, false).
#pragma once

#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanAPI.h"

#include "ui/Image.h"

#include <cstdint>
#include <string>
#include <vector>

class VulkanRenderer;
struct ImGuiContext;

class CemuPS5RendererAccess
{
public:
	// The next swapchain image acquired and cleared (VulkanRenderer::BeginFrame); false when none was.
	static bool BeginFrame(VulkanRenderer& renderer);
	// ImGui's font texture made if it is not yet (outside the render pass): true when it was made now (the
	// first frame, and the first after a new swapchain), so its upload buffer is in this command buffer.
	static bool FontTexture(VulkanRenderer& renderer);
	// The ImGui render pass begun on the acquired image (VulkanRenderer::ImguiBegin's last steps).
	static void BeginImguiPass(VulkanRenderer& renderer);
	static VkCommandBuffer CommandBuffer(const VulkanRenderer& renderer);
	static ImGuiContext* TVContext(VulkanRenderer& renderer);
	static VkExtent2D Extent(const VulkanRenderer& renderer);
	static uint32_t SwapchainImages(const VulkanRenderer& renderer);
	static VkFormat SwapchainFormat(const VulkanRenderer& renderer);

	// The image just drawn copied to a host buffer (after ImguiEnd, before SwapBuffers); ReadCapture
	// gives its pixels as RGBA once the command buffer has finished. One capture at a time.
	static bool CaptureFrame(VulkanRenderer& renderer);
	static bool ReadCapture(VulkanRenderer& renderer, ps5::ui::Image& out); // waits for the GPU
	static void ReleaseCapture(VulkanRenderer& renderer);

	// What Cemu decided about the device (VulkanRenderer's FeatureControl), as "name: yes/no" lines.
	static void DescribeDecisions(const VulkanRenderer& renderer, std::vector<std::string>& lines);
};

namespace ps5::vulkan
{
	// The launcher's textures on Cemu's ImGui Vulkan backend (RGBA, ImGui_ImplVulkan_GenerateTexture),
	// recorded into the renderer's command buffer. A texture's upload buffer is freed once its copy has
	// run; deletes wait until the frames that drew the texture have finished (no device-wide wait).
	class LauncherTextures final : public ps5::ui::ITextureHost
	{
	public:
		explicit LauncherTextures(VulkanRenderer& renderer) : m_renderer(renderer) {}
		ps5::ui::Texture Create(const ps5::ui::Image& image) override;
		void Destroy(const ps5::ui::Texture& texture) override;
		// Once a frame: what the GPU has finished with is freed.
		void Collect();
		// Everything left freed after a device-wide wait (before the renderer goes).
		void ReleaseAll();

		uint32_t Created() const { return m_created; }
		uint32_t Destroyed() const { return m_destroyed; }
		uint64_t BytesLive() const { return m_bytesLive; }

	private:
		struct Pending
		{
			ImTextureID id;
			uint64_t commandBuffer;
			uint64_t bytes;
		};
		VulkanRenderer& m_renderer;
		std::vector<Pending> m_uploads; // upload buffers still in use
		std::vector<Pending> m_deletes; // textures to delete once their frames are done
		std::vector<Pending> m_live;
		uint32_t m_created = 0, m_destroyed = 0;
		uint64_t m_bytesLive = 0;
	};
}
