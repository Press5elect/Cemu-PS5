// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the GPU's part of a save state (ps5/docs/research/08-save-states.md): bringing it to rest, its registers,
// what it has drawn, and dropping what it has cached when another state's memory takes the place of the one it was made from.
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)

#include "Cafe/HW/Latte/Core/LatteSaveState.h"
#include "Cafe/HW/Latte/Renderer/Renderer.h"
#include "Cafe/HW/Latte/Core/Latte.h"
#include "Cafe/HW/Latte/Core/LatteAsyncCommands.h"
#include "Cafe/HW/Latte/Core/LatteBufferCache.h"
#include "Cafe/HW/Latte/Core/LatteDraw.h"
#include "Cafe/HW/Latte/Core/LatteIndices.h"
#include "Cafe/HW/Latte/Core/LatteQueryObject.h"
#include "Cafe/HW/Latte/Core/LatteShader.h"
#include "Cafe/HW/Latte/Core/LatteTexture.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanRenderer.h"
#include "Cafe/HW/MMU/MMU.h"
#include "Cafe/SaveState/StateStream.h"

#include <zstd.h>

bool LatteQuery_ps5AnyOpen();
void LatteQuery_ps5State(PS5StateStream& s);
size_t LatteQuery_ps5DropAll();
size_t LatteTextureReadback_ps5DropAll();
size_t LatteAsyncCommands_ps5DropAll();
bool LatteBufferCache_ps5AnyStreamout();
void LatteBufferCache_ps5StreamoutToMemory(const uint8* buffer);
std::array<LatteTextureView*, 3> LatteRenderTarget_ps5KeptViews();
void LatteRenderTarget_ps5KeepViews(const std::array<LatteTextureView*, 3>& views);
void LatteTexture_GatherTextureRelations(LatteTexture* texture);
extern bool conditionalRenderActive;
extern MPTR _tempIndexArrayMPTR;
extern uint64 _textureUpdateEventCounter;
extern sint32 s_ps5NewFirstLevel;

namespace LatteSaveState
{
	std::string Rest()
	{
		LatteAsyncCommands_checkAndExecute();
		if (LatteQuery_ps5AnyOpen())
			return "the GPU is counting the pixels of an object";
		LatteTextureReadback_UpdateFinishedTransfers(true);
		LatteQuery_UpdateFinishedQueriesForceFinishAll();
		if (LatteBufferCache_ps5AnyStreamout())
		{
			const uint8* const buffer = VulkanRenderer::GetInstance()->PS5_FinishAndReadBufferCache();
			if (!buffer)
				return "the vertices the GPU has written cannot be read here";
			LatteBufferCache_ps5StreamoutToMemory(buffer);
		}
		return {};
	}

	void Forget()
	{
		VulkanRenderer::GetInstance()->PS5_FinishAndReadBufferCache();
		LatteTextureReadback_ps5DropAll();
		LatteQuery_ps5DropAll();
		LatteAsyncCommands_ps5DropAll();
		LatteIndices_invalidateAll();
		LatteBufferCache_UnloadAll();
		LatteTC_UnloadAllTextures();
		LatteSHRC_ResetCachedShaderHash();
	}

	// ---- what the GPU has drawn ----

	namespace
	{
		// A texture of Cemu's cache. (No gaps: two states of the same moment are the same to the byte.)
		struct SavedTexture
		{
			uint64 lastWrite, lastUpdate;
			MPTR address, mipAddress;
			uint32 dim, format, tileMode, width, height, depth, pitch, mips, swizzle, isDepth;
			uint32 swizzleDrawn, hash, firstLevel;
			uint32 flags;
			// its image, which a community patch can have made larger
			uint32 imageFormat, imageAspects, imageWidth, imageHeight, imageDepth, imageMips;
		};
		static_assert(sizeof(SavedTexture) == 2 * 8 + 22 * 4);
		enum : uint32
		{
			Drawn = 1,			   // the GPU wrote it: its texels are in the state. Else it is made from the memory
			LightHash = 2,
			FromOthers = 4,		   // another texture in the same memory is newer
			ReadLate = 8,
			SeenThisPicture = 16,  // its memory was looked at for changes in this picture
			Invalidated = 32,
		};

		// what a screen keeps showing: a part of a texture of the state
		struct SavedView
		{
			sint32 texture; // -1: none
			uint32 dim, format;
			sint32 firstMip, mips, firstSlice, slices;
		};

		SavedTexture Describe(const LatteTexture* texture)
		{
			const auto* const image = static_cast<const LatteTextureVk*>(texture);
			SavedTexture saved{};
			saved.lastWrite = texture->lastWriteEventCounter;
			saved.lastUpdate = texture->lastUpdateEventCounter;
			saved.address = texture->physAddress;
			saved.mipAddress = texture->physMipAddress;
			saved.dim = static_cast<uint32>(texture->dim);
			saved.format = static_cast<uint32>(texture->format);
			saved.tileMode = static_cast<uint32>(texture->tileMode);
			saved.width = texture->width;
			saved.height = texture->height;
			saved.depth = texture->depth;
			saved.pitch = texture->pitch;
			saved.mips = texture->mipLevels;
			saved.swizzle = texture->swizzle;
			saved.isDepth = texture->isDepth;
			saved.swizzleDrawn = texture->lastRenderTargetSwizzle;
			saved.hash = texture->texDataHash2;
			saved.firstLevel = texture->ps5FirstLevel;
			saved.flags = (texture->isUpdatedOnGPU ? Drawn : 0) | (texture->useLightHash ? LightHash : 0) | (texture->reloadFromDynamicTextures ? FromOthers : 0) |
						  (texture->ps5ReadbackTooEarly ? ReadLate : 0) | (texture->lastDataUpdateFrameCounter == LatteGPUState.frameCounter ? SeenThisPicture : 0) |
						  (texture->forceInvalidate ? Invalidated : 0);
			saved.imageFormat = image->GetFormat();
			saved.imageAspects = image->GetImageAspect();
			sint32 width, height;
			texture->GetEffectiveSize(width, height, 0);
			saved.imageWidth = width;
			saved.imageHeight = height;
			saved.imageDepth = texture->overwriteInfo.hasResolutionOverwrite ? std::max(texture->overwriteInfo.depth, 1) : texture->depth;
			saved.imageMips = std::min(texture->mipLevels, texture->maxPossibleMipLevels);
			return saved;
		}

		LatteTexture* Make(const SavedTexture& saved)
		{
			MPTR address = saved.address;
			if (LatteTexture_ps5IsBaseless(address))
			{
				address = (address & 0x7FF) | LatteTexture_ps5BaselessAddress(saved.mipAddress);
				s_ps5NewFirstLevel = saved.firstLevel;
			}
			LatteTexture* const texture = LatteTexture_CreateTexture(static_cast<Latte::E_DIM>(saved.dim), address, saved.mipAddress, static_cast<Latte::E_GX2SURFFMT>(saved.format), saved.width,
																	 saved.height, saved.depth, saved.pitch, saved.mips, saved.swizzle, static_cast<Latte::E_HWTILEMODE>(saved.tileMode), saved.isDepth != 0)
											  ->baseTexture;
			LatteTexture_GatherTextureRelations(texture);
			return texture;
		}

		void SetTracking(LatteTexture* texture, const SavedTexture& saved)
		{
			texture->lastWriteEventCounter = saved.lastWrite;
			texture->lastUpdateEventCounter = saved.lastUpdate;
			texture->lastRenderTargetSwizzle = saved.swizzleDrawn;
			texture->texDataHash2 = saved.hash;
			texture->ps5FirstLevel = saved.firstLevel;
			texture->isUpdatedOnGPU = saved.flags & Drawn;
			texture->useLightHash = saved.flags & LightHash;
			texture->reloadFromDynamicTextures = saved.flags & FromOthers;
			texture->ps5ReadbackTooEarly = saved.flags & ReadLate;
			texture->lastDataUpdateFrameCounter = LatteGPUState.frameCounter - (saved.flags & SeenThisPicture ? 0 : 1);
			texture->forceInvalidate = saved.flags & Invalidated;
		}

		// The texels go in pieces of whole rows, each compressed for itself, and in batches as large as the buffer.
		constexpr uint32 kPiece = 4 * 1024 * 1024;

		struct Piece
		{
			VulkanRenderer::PS5ImageRows rows;
			uint32 bytes;
			uint32 texel, row;			   // bytes of one, and of a row of them
			std::vector<uint8> packed;	   // saving
			std::span<const uint8> source; // loading
		};

		// Pictures compress better as differences: each byte less what its neighbours to the left and above let expect, and the
		// first bytes of all texels together, then the second ones. In a game's scenes that left 60 to 66% of the size.
		void ToDifferences(const Piece& piece, const uint8* data, uint8* out)
		{
			const uint32 texel = piece.texel, row = piece.row, perRow = row / texel, rows = piece.bytes / row;
			for (uint32 k = 0; k < texel; k++)
			{
				uint8* to = out + static_cast<size_t>(k) * perRow * rows;
				for (uint32 y = 0; y < rows; y++)
				{
					const uint8* from = data + static_cast<size_t>(y) * row + k;
					uint8 left = 0, aboveLeft = 0;
					for (uint32 x = 0; x < perRow; x++, from += texel)
					{
						const uint8 above = y ? *(from - row) : 0;
						*to++ = static_cast<uint8>(*from - left - above + aboveLeft);
						left = *from;
						aboveLeft = above;
					}
				}
			}
		}

		void FromDifferences(const Piece& piece, const uint8* data, uint8* out)
		{
			const uint32 texel = piece.texel, row = piece.row, perRow = row / texel, rows = piece.bytes / row;
			std::vector<uint8> last(perRow); // the row above: `out` is the GPU's memory, slow to read
			for (uint32 k = 0; k < texel; k++)
			{
				const uint8* from = data + static_cast<size_t>(k) * perRow * rows;
				std::ranges::fill(last, 0);
				for (uint32 y = 0; y < rows; y++)
				{
					uint8* to = out + static_cast<size_t>(y) * row + k;
					uint8 left = 0, aboveLeft = 0;
					for (uint32 x = 0; x < perRow; x++, to += texel)
					{
						const uint8 above = last[x];
						left = static_cast<uint8>(*from++ + left + above - aboveLeft);
						*to = last[x] = left;
						aboveLeft = above;
					}
				}
			}
		}

		// the pieces of one image of a texture
		void AddPieces(std::vector<Piece>& pieces, LatteTextureVk* texture, const SavedTexture& saved, uint32 mip, uint32 slice)
		{
			const uint32 width = std::max(saved.imageWidth >> mip, 1u), height = std::max(saved.imageHeight >> mip, 1u);
			for (const auto [aspect, kind] : {std::pair(VK_IMAGE_ASPECT_COLOR_BIT, ps5::vulkan::Aspect::Whole), std::pair(VK_IMAGE_ASPECT_DEPTH_BIT, ps5::vulkan::Aspect::Depth),
											  std::pair(VK_IMAGE_ASPECT_STENCIL_BIT, ps5::vulkan::Aspect::Stencil)})
			{
				if (!(saved.imageAspects & aspect))
					continue;
				const ps5::vulkan::TexelBlock block = ps5::vulkan::BlockOf(saved.imageFormat, kind);
				const uint32 rowBytes = ps5::vulkan::BytesOfCopy(block, width, 1);
				const uint32 rows = std::max(kPiece / rowBytes, 1u) * block.side;
				for (uint32 y = 0; y < height; y += rows)
				{
					const uint32 count = std::min(rows, height - y);
					pieces.push_back({{texture, aspect, mip, slice, y, width, count, 0}, static_cast<uint32>(ps5::vulkan::BytesOfCopy(block, width, count)), block.bytes, rowBytes, {}, {}});
				}
			}
		}

		class Transfer
		{
		  public:
			Transfer()
			{
				for (const VkDeviceSize size : {64, 16, 8})
					if (m_memory->PS5_CreateMappedBuffer("save state pictures", size * 1024 * 1024, VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
														 {VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
														  VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT},
														 m_buffer))
					{
						m_size = size * 1024 * 1024;
						return;
					}
			}
			~Transfer()
			{
				if (m_size)
					m_memory->DeleteBuffer(m_buffer.buffer, m_buffer.memory);
			}
			bool Works() const { return m_size != 0; }

			// in batches: `with` is called for each piece with its bytes in the buffer, on several threads; before the GPU's
			// copies to the images, after its copies from them
			template<typename T>
			void Run(std::vector<Piece>& pieces, bool toImages, const T& with)
			{
				for (size_t begin = 0, end = 0; begin < pieces.size(); begin = end)
				{
					std::vector<VulkanRenderer::PS5ImageRows> batch;
					for (VkDeviceSize used = 0; end < pieces.size() && used + pieces[end].bytes <= m_size; end++)
					{
						pieces[end].rows.offset = used;
						batch.push_back(pieces[end].rows);
						used += (pieces[end].bytes + 15) & ~15u; // (no texel is larger)
					}
					cemu_assert(end > begin);
					const auto onAll = [&] {
						PS5StateOnAllCores(end - begin, [&](size_t i) {
							Piece& piece = pieces[begin + i];
							with(piece, static_cast<uint8*>(m_buffer.ptr) + piece.rows.offset);
						});
					};
					if (toImages)
						onAll();
					VulkanRenderer::GetInstance()->PS5_CopyImageRows(batch, m_buffer, toImages);
					if (!toImages)
						onAll();
				}
			}

		  private:
			VKRMemoryManager* const m_memory = VulkanRenderer::GetInstance()->GetMemoryManager();
			VKRMemoryManager::PS5MappedBuffer m_buffer;
			VkDeviceSize m_size = 0;
		};

		uint32 SlicesOf(const SavedTexture& saved, uint32 mip)
		{
			return saved.dim == static_cast<uint32>(Latte::E_DIM::DIM_3D) ? std::max(saved.imageDepth >> mip, 1u) : std::min(saved.depth, saved.imageDepth);
		}

		// The images that hold something, one byte each: a level or a slice that was never written has no texels.
		std::vector<uint8> WrittenImages(LatteTextureVk* texture, const SavedTexture& saved)
		{
			std::vector<uint8> written;
			for (uint32 mip = 0; mip < saved.imageMips; mip++)
				for (uint32 slice = 0; slice < SlicesOf(saved, mip); slice++)
				{
					VkImageSubresource image{saved.imageAspects, mip, texture->Is3DTexture() ? 0 : slice};
					written.push_back(texture->GetImageLayout(image) != VK_IMAGE_LAYOUT_UNDEFINED);
				}
			return written;
		}

		void SavePictures(PS5StateStream& s)
		{
			const auto kept = LatteRenderTarget_ps5KeptViews();
			std::vector<LatteTexture*> textures;
			for (LatteTexture* const texture : LatteTexture::GetAllTextures())
				if (texture && texture->isDataDefined &&
					(texture->isUpdatedOnGPU || std::ranges::any_of(kept, [&](const LatteTextureView* view) { return view && view->baseTexture == texture; })))
					textures.push_back(texture);
			std::ranges::sort(textures, {}, &LatteTexture::ps5Made);

			s.Pod(_textureUpdateEventCounter);
			uint32 count = textures.size();
			s.Pod(count);
			std::vector<Piece> pieces;
			for (LatteTexture* const texture : textures)
			{
				SavedTexture saved = Describe(texture);
				s.Pod(saved);
				std::vector<uint64> updates;
				for (sint32 i = 0; i < texture->GetSliceMipArraySize(); i++)
					updates.push_back(texture->sliceMipInfo[i].lastDynamicUpdate);
				s.Vector(updates);
				if (!(saved.flags & Drawn))
					continue;
				auto* const image = static_cast<LatteTextureVk*>(texture);
				std::vector<uint8> written = WrittenImages(image, saved);
				s.Vector(written);
				size_t i = 0;
				for (uint32 mip = 0; mip < saved.imageMips; mip++)
					for (uint32 slice = 0; slice < SlicesOf(saved, mip); slice++)
						if (written[i++])
							AddPieces(pieces, image, saved, mip, slice);
			}
			for (const LatteTextureView* const view : kept)
			{
				SavedView saved{-1};
				if (view)
				{
					const auto it = std::ranges::find(textures, view->baseTexture);
					if (it != textures.end())
						saved = {static_cast<sint32>(it - textures.begin()), static_cast<uint32>(view->dim), static_cast<uint32>(view->format), view->firstMip, view->numMip, view->firstSlice, view->numSlice};
				}
				s.Pod(saved);
			}

			Transfer transfer;
			if (!transfer.Works())
				return s.Fail("there is not enough memory for what the GPU has drawn");
			transfer.Run(pieces, false, [](Piece& piece, const uint8* data) {
				std::vector<uint8> differences(piece.bytes);
				ToDifferences(piece, data, differences.data());
				piece.packed.resize(ZSTD_compressBound(piece.bytes));
				const size_t size = ZSTD_compress(piece.packed.data(), piece.packed.size(), differences.data(), piece.bytes, 3);
				cemu_assert(!ZSTD_isError(size));
				piece.packed.resize(size);
				piece.packed.shrink_to_fit();
			});
			size_t total = 0;
			uint64 full = 0;
			for (const Piece& piece : pieces)
			{
				total += sizeof(uint32) + piece.packed.size();
				full += piece.bytes;
			}
			s.Data().reserve(s.Data().size() + total);
			for (Piece& piece : pieces)
			{
				uint32 size = piece.packed.size();
				s.Pod(size);
				s.Raw(piece.packed.data(), size);
				std::vector<uint8>().swap(piece.packed);
			}
			cemuLog_log(LogType::Force, "Save state: {} textures the GPU has drawn, {:.1f} MiB, {:.1f} MiB packed", textures.size(), full / 1048576.0, total / 1048576.0);
		}

		void LoadPictures(PS5StateStream& s)
		{
			VulkanRenderer* const renderer = VulkanRenderer::GetInstance();
			renderer->PS5_FinishAll(); // the memory of the textures that Forget() dropped is free: there is none for both
			uint64 events = 0;
			s.Pod(events);
			uint32 count = 0;
			s.Pod(count);
			std::vector<std::pair<LatteTexture*, SavedTexture>> textures;
			std::vector<std::vector<uint64>> updates;
			std::vector<Piece> pieces;
			uint32 others = 0;
			for (uint32 n = 0; n < count && s.Why().empty(); n++)
			{
				SavedTexture saved;
				s.Pod(saved);
				s.Vector(updates.emplace_back());
				LatteTexture* const texture = Make(saved);
				textures.emplace_back(texture, saved);
				if (n % 16 == 15)
					renderer->SubmitCommandBuffer();
				if (!(saved.flags & Drawn))
					continue;
				std::vector<uint8> written;
				s.Vector(written);
				// (another image than it was: only with another driver. Its texels stay the memory's)
				const SavedTexture made = Describe(texture);
				const bool same = made.imageFormat == saved.imageFormat && made.imageAspects == saved.imageAspects && made.imageWidth == saved.imageWidth && made.imageHeight == saved.imageHeight &&
								  made.imageDepth == saved.imageDepth && made.imageMips == saved.imageMips;
				others += !same;
				size_t i = 0;
				for (uint32 mip = 0; mip < saved.imageMips; mip++)
					for (uint32 slice = 0; slice < SlicesOf(saved, mip); slice++)
						if (i < written.size() && written[i++])
							AddPieces(pieces, same ? static_cast<LatteTextureVk*>(texture) : nullptr, saved, mip, slice);
			}
			// after all are made: making one marks others
			for (size_t n = 0; n < textures.size(); n++)
			{
				SetTracking(textures[n].first, textures[n].second);
				for (size_t i = 0; i < updates[n].size() && i < static_cast<size_t>(textures[n].first->GetSliceMipArraySize()); i++)
					textures[n].first->sliceMipInfo[i].lastDynamicUpdate = updates[n][i];
			}
			_textureUpdateEventCounter = events;

			std::array<LatteTextureView*, 3> kept{};
			for (LatteTextureView*& view : kept)
			{
				SavedView saved{};
				s.Pod(saved);
				if (saved.texture >= 0 && static_cast<size_t>(saved.texture) < textures.size())
					view = textures[saved.texture].first->GetOrCreateView(static_cast<Latte::E_DIM>(saved.dim), static_cast<Latte::E_GX2SURFFMT>(saved.format), saved.firstMip, saved.mips, saved.firstSlice, saved.slices);
			}
			LatteRenderTarget_ps5KeepViews(kept);

			for (Piece& piece : pieces)
			{
				uint32 size = 0;
				s.Pod(size);
				piece.source = s.Take(size);
			}
			if (!s.Why().empty())
				return;
			std::erase_if(pieces, [](const Piece& piece) { return !piece.rows.texture; });
			Transfer transfer;
			if (!transfer.Works() || others)
				cemuLog_log(LogType::Force, "Save state: {} textures the GPU had drawn start from the memory", transfer.Works() ? others : textures.size());
			if (!transfer.Works())
				return;
			std::atomic_bool right{true};
			transfer.Run(pieces, true, [&right](Piece& piece, uint8* data) {
				std::vector<uint8> differences(piece.bytes);
				if (ZSTD_decompress(differences.data(), piece.bytes, piece.source.data(), piece.source.size()) == piece.bytes)
					FromDifferences(piece, differences.data(), data);
				else
					right = false;
			});
			if (!right)
				s.Fail("a texture in it has another size");
		}
	} // namespace

	void Pictures(PS5StateStream& s)
	{
		if (s.Loading())
			LoadPictures(s);
		else
			SavePictures(s);
	}

	// ---- the registers ----

	void State(PS5StateStream& s)
	{
		LatteGPUState_t& gpu = LatteGPUState;
		s.Pod(gpu.contextRegister);
		s.Pod(gpu.contextRegisterShadowAddr);
		s.Pod(gpu.contextControl0);
		s.Pod(gpu.contextControl1);
		uint64 flips = gpu.flipRequestCount;
		s.Pod(flips);
		gpu.flipRequestCount = flips;
		s.Pod(gpu.sharedAreaAddr);
		gpu.sharedArea = gpu.sharedAreaAddr ? (gx2GPUSharedArea_t*)memory_getPointerFromVirtualOffset(gpu.sharedAreaAddr) : nullptr;
		s.Pod(gpu.tvBufferUsesSRGB);
		s.Pod(gpu.drcBufferUsesSRGB);
		s.Pod(gpu.tvGamma);
		s.Pod(gpu.drcGamma);
		for (auto& screen : gpu.osScreen.screen)
		{
			s.Pod(screen.isEnabled);
			s.Pod(screen.physPtr);
			uint32 requests = screen.flipRequestCount;
			s.Pod(requests);
			if (s.Loading())
			{
				screen.flipExecuteCount = requests - (requests != 0); // its last picture is shown again
				screen.flipRequestCount = requests;
			}
		}
		s.Pod(conditionalRenderActive);
		s.Pod(_tempIndexArrayMPTR);
		LatteQuery_ps5State(s);
		// Last: a GPU thread that waits for GX2Init goes on with it
		uint32 inits = gpu.gx2InitCalled;
		s.Pod(inits);
		std::atomic_thread_fence(std::memory_order_seq_cst);
		stdx::atomic_ref<uint32>(gpu.gx2InitCalled).store(inits);
	}
} // namespace LatteSaveState
#endif
