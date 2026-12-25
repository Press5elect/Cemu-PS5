// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Phone GamePad: the GamePad's picture read back from the GPU for the phone.
//
// The picture is scaled to the GamePad's own 854x480 on the GPU (a graphic pack may render it larger) and
// copied to memory the CPU reads, in the command buffer the game's own drawing goes into: nothing is
// submitted, and nothing waited for, that would not be anyway. When that command buffer is seen finished,
// the picture goes to the phone's encoder thread. No picture is taken without a phone that can take one, or
// while all kSlots are in use.
//
// The colours are the ones the TV would show: a blit reads an sRGB picture as linear light and writes an
// sRGB one encoded, as Cemu's output shader does with drcBufferUsesSRGB (RendererOuputShader.cpp). The
// game's own gamma (GX2SetDRCGamma) is not applied.
#pragma once

#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanRenderer.h"

#include "phone/PhoneServer.h"
#include "vulkan/PadPictureHook.h"

#include <atomic>

class CemuPS5PadCapture final : public PS5PadPictureHook
{
public:
	explicit CemuPS5PadCapture(ps5::phone::Server& server) : m_server(server) {}
	bool Wanted(bool again) override;
	void Picture(LatteTextureView* view) override;
	void Finished() override;
	void RendererGoes() override;
	uint64_t Taken() const { return m_taken.load(); }

private:
	static constexpr int kSlots = 4;
	struct Slot
	{
		VKRMemoryManager::PS5MappedBuffer buffer;
		uint64_t commandBuffer = 0;
		bool recorded = false;			// the copy is in a command buffer that has not finished
		std::atomic<bool> inUse{false}; // the encoder reads it
	};
	struct Target
	{
		VkImage image = VK_NULL_HANDLE;
		VkDeviceMemory memory = VK_NULL_HANDLE;
	};
	bool Make(VulkanRenderer& vk, bool srgb);

	ps5::phone::Server& m_server;
	Slot m_slots[kSlots];
	Target m_targets[2]; // linear, sRGB
	bool m_failed = false;
	std::atomic<uint64_t> m_taken{0};
};
