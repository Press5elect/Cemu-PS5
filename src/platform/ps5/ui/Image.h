// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - pictures on the CPU: decode (PNG through libpng, TGA), resize (area average), and the
// launcher's texture interface.
//
// The textures have no mip-maps (Cemu's VulkanRenderer::GenerateTexture, research/07 1.1), so a picture
// drawn much smaller than its size aliases: every picture is resized on the CPU, once, to the size it is
// drawn at in output pixels, before it is uploaded. Resizing is the only change made to the owner's art.
#pragma once

#include "imgui.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ps5::ui
{
	// 8-bit RGBA, rows top to bottom, no padding.
	struct Image
	{
		int width = 0;
		int height = 0;
		std::vector<uint8_t> rgba;

		bool Empty() const { return width <= 0 || height <= 0 || rgba.empty(); }
		void Clear()
		{
			width = height = 0;
			rgba.clear();
			rgba.shrink_to_fit();
		}
	};

	bool DecodePng(const uint8_t* data, size_t size, Image& out, std::string* error = nullptr);
	// Uncompressed or RLE true-colour TGA (types 2 and 10, 24 or 32 bits): the Wii U's meta/iconTex.tga
	// (128x128, 32-bit) and meta/bootTvTex.tga (1280x720, 24-bit) are of these kinds.
	bool DecodeTga(const uint8_t* data, size_t size, Image& out, std::string* error = nullptr);
	// PNG or TGA by content.
	bool DecodeAny(const uint8_t* data, size_t size, Image& out, std::string* error = nullptr);
	bool LoadFile(const std::string& path, std::vector<uint8_t>& out);
	// An RGB PNG of the picture (its alpha dropped): the console's screenshot for the test harness.
	bool WritePngFile(const std::string& path, const Image& image);

	// Area-average resize (box filter over the covered source pixels, alpha weighted): good for the large
	// reductions the logo needs (2172 → ~300 px) and fine for enlargements of small icons.
	void Resize(const Image& in, int width, int height, Image& out);
	// The largest size with the picture's aspect that fits in width x height.
	void FitSize(int srcW, int srcH, int maxW, int maxH, int& outW, int& outH);

	// A texture the renderer holds. `id` is what ImDrawList takes.
	struct Texture
	{
		ImTextureID id = nullptr;
		int width = 0;
		int height = 0;
		bool Valid() const { return id != nullptr; }
	};

	// The renderer's side of textures. Console (M3): Cemu's ImGui Vulkan backend, RGBA, recorded into the
	// renderer's command buffer on its thread during the frame (vulkan/RendererAccess.h, LauncherTextures).
	// PC preview: CPU pixels.
	class ITextureHost
	{
	public:
		virtual ~ITextureHost() = default;
		virtual Texture Create(const Image& image) = 0;
		// The launcher queues deletes and hands them over in one batch (TextureQueue below); the console's
		// host frees each once the frames that drew it have finished.
		virtual void Destroy(const Texture& texture) = 0;
	};

	// Uploads limited per frame (research/07 1.4: at most ~4) and deletes batched.
	class TextureQueue
	{
	public:
		explicit TextureQueue(int uploadsPerFrame = 4) : m_budget(uploadsPerFrame) {}
		void BeginFrame() { m_left = m_budget; }
		bool CanUpload() const { return m_left > 0; }
		Texture Upload(ITextureHost& host, const Image& image)
		{
			--m_left;
			return host.Create(image);
		}
		void Release(const Texture& texture)
		{
			if (texture.Valid())
				m_pending.push_back(texture);
		}
		// Called when the screen changes or the pending list is long: one batch of deletes.
		void Flush(ITextureHost& host, size_t threshold = 0)
		{
			if (m_pending.size() <= threshold)
				return;
			for (const Texture& texture : m_pending)
				host.Destroy(texture);
			m_pending.clear();
		}
		size_t Pending() const { return m_pending.size(); }

	private:
		int m_budget;
		int m_left = 0;
		std::vector<Texture> m_pending;
	};
}
