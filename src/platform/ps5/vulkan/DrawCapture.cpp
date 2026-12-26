// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Capture Frame. See DrawCapture.h. Everything here but Request, TakeResult and Cancel runs on
// the GPU thread.

#include "vulkan/DrawCapture.h"

#include "Cafe/HW/Latte/Core/FetchShader.h"
#include "Cafe/HW/Latte/Core/Latte.h"
#include "Cafe/HW/Latte/Core/LatteShader.h"
#include "Cafe/HW/Latte/ISA/RegDefines.h"
#include "Cafe/HW/Latte/LegacyShaderDecompiler/LatteDecompiler.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanRenderer.h" // first: Vulkan's types
#include "Cafe/HW/Latte/Renderer/Vulkan/CachedFBOVk.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/LatteTextureViewVk.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/LatteTextureVk.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanPipelineCompiler.h"
#include "Cafe/HW/MMU/MMU.h"
#include "Cemu/Logging/CemuLogging.h"
#include "config/ActiveSettings.h"
#include "util/helpers/helpers.h"

#include <zlib.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

// The renderer's PS5 hunks
extern std::atomic<void (*)()> g_ps5FrameEndHook;									  // LatteRenderTarget.cpp
extern std::atomic<void (*)(LatteTextureView* textureView)> g_ps5TvPictureHook;	  // LatteRenderTarget.cpp
bool PS5_CachedSpirv(RendererShader::ShaderType type, uint64 baseHash, uint64 auxHash, std::vector<uint8>& spirv); // RendererShaderVk.cpp
bool PS5_ActiveShaderSource(LatteConst::ShaderType type, std::string& source, bool& custom, bool& sameHash); // LatteShader.cpp
std::string rectsEmulationGS_source(LatteDecompilerShader* vertexShader, const LatteContextRegister& latteRegister); // VulkanPipelineCompiler.cpp

namespace
{
	constexpr uint64 kFileLimit = 240ull << 20;	   // the most a capture writes
	constexpr uint64 kFlatLimit = 96ull << 20;	   // of it, by draws without a depth test (the screen's passes, whose inputs are whole pictures)
	constexpr uint64 kTextureLimit = 48ull << 20;  // one texture's bytes; its largest mips are left out above it
	constexpr uint32 kBufferLimit = 8u << 20;	   // one vertex, uniform or index buffer's range
	constexpr double kSecondsLimit = 120.0;		   // then draws are still recorded, their inputs no more
	constexpr uint32 kDrawLimit = 30000;		   // draws recorded
	constexpr uint32 kBulk = 16u << 20;			   // the copies' buffer
	constexpr uint32 kProbeArea = 128u << 10;	   // before it: the probes' texels and the uniform variables
	constexpr uint32 kUniformSlot = 16u << 10;	   // each stage's uniform variables there (Cemu's own array is 8 KiB)
	constexpr int kPoints = 9, kTargets = 10;	   // 8 colour targets, depth, stencil
	constexpr uint32 kTexelSlot = 16;
	constexpr uint32 kProbeHalf = kTargets * kPoints * kTexelSlot;	   // the texels before a draw, then those after it
	constexpr uint32 kVarsArea = 2 * kProbeHalf;					   // then the uniform variables
	constexpr uint32 kMarkArea = kVarsArea + 3 * kUniformSlot;		   // then the mark
	constexpr uint8 kMark = 0x5A; // in every byte: a texel no shader is likely to write: 0.35, or 203.25 as a half float
	static_assert(kMarkArea + kTexelSlot <= kProbeArea);
	const char* const kStage[3] = {"vs", "ps", "gs"};

	using Clock = std::chrono::steady_clock;

	std::string Quote(const std::string& text)
	{
		std::string out = "\"";
		for (const char c : text)
		{
			if (c == '"' || c == '\\')
				out += '\\';
			if (static_cast<unsigned char>(c) < 0x20)
				out += fmt::format("\\u{:04x}", static_cast<unsigned>(c));
			else
				out += c;
		}
		return out + "\"";
	}

	// A float as JSON has it; NaN and the infinities, which it has not, as strings
	std::string Num(float v)
	{
		if (std::isnan(v))
			return "\"nan\"";
		if (std::isinf(v))
			return v > 0 ? "\"inf\"" : "\"-inf\"";
		return fmt::format("{:.9g}", v);
	}

	std::string Hex(const uint8* data, size_t size)
	{
		static const char digits[] = "0123456789abcdef";
		std::string out(size * 2, '0');
		for (size_t i = 0; i < size; ++i)
		{
			out[i * 2] = digits[data[i] >> 4];
			out[i * 2 + 1] = digits[data[i] & 15];
		}
		return out;
	}

	// One JSON object, its members in the order they are added
	class Json
	{
	public:
		Json& Raw(const char* name, const std::string& value)
		{
			m_text += m_text.empty() ? "{" : ",";
			m_text += '"';
			m_text += name;
			m_text += "\":";
			m_text += value;
			return *this;
		}
		Json& Str(const char* name, const std::string& value) { return Raw(name, Quote(value)); }
		Json& Int(const char* name, sint64 value) { return Raw(name, std::to_string(value)); }
		Json& Flag(const char* name, bool value) { return Raw(name, value ? "true" : "false"); }
		Json& Float(const char* name, float value) { return Raw(name, Num(value)); }
		Json& Addr(const char* name, uint32 value) { return Raw(name, fmt::format("\"{:08x}\"", value)); }
		std::string Text() const { return m_text.empty() ? "{}" : m_text + "}"; }

	private:
		std::string m_text;
	};

	class List
	{
	public:
		void Add(const std::string& value)
		{
			m_text += m_text.empty() ? "[" : ",";
			m_text += value;
		}
		std::string Text() const { return m_text.empty() ? "[]" : m_text + "]"; }

	private:
		std::string m_text;
	};

	struct Hash128
	{
		uint64 a = 0, b = 0;
		bool operator<(const Hash128& o) const { return a != o.a ? a < o.a : b < o.b; }
	};

	Hash128 HashOf(const uint8* data, size_t size)
	{
		uint64 a = 0x9E3779B97F4A7C15ull ^ size, b = 0xC2B2AE3D27D4EB4Full + size;
		auto mix = [&](uint64 v) {
			a = std::rotl(a ^ v, 27) * 0x9FB21C651E98DF25ull;
			b = (b + v) * 0xBF58476D1CE4E5B9ull;
			b ^= b >> 29;
		};
		size_t i = 0;
		for (; i + 8 <= size; i += 8)
		{
			uint64 v;
			memcpy(&v, data + i, 8);
			mix(v);
		}
		uint64 tail = 0;
		memcpy(&tail, data + i, size - i);
		mix(tail);
		a ^= a >> 32;
		return {a, b};
	}

	// Bytes of a block and its side: 4x4 for the BC formats, else a texel
	uint32 BlockBytes(VkFormat format, VkImageAspectFlags aspect, uint32& side)
	{
		const auto block = ps5::vulkan::BlockOf(format, aspect == VK_IMAGE_ASPECT_STENCIL_BIT ? ps5::vulkan::Aspect::Stencil : ps5::vulkan::Aspect::Whole);
		side = block.side;
		return block.bytes;
	}

	std::string ShaderName(const LatteDecompilerShader* shader)
	{
		return fmt::format("{:016x}_{:016x}", shader->baseHash, shader->auxHash);
	}

	std::mutex s_mutex; // the request and the result
	std::string s_folder;
	bool s_asked = false; // from Request to the result
	bool s_haveResult = false, s_complete = false;
	std::string s_message;
}

class CemuPS5DrawCapture final : public PS5DrawHook
{
public:
	CemuPS5DrawCapture(VulkanRenderer& renderer, std::string folder) : m_r(renderer), m_folder(std::move(folder)) {}

	bool Start();
	void Finish(const char* cutShort);
	void Abandon(); // the renderer is gone: the files are closed as they are
	void Picture(LatteTextureView* view);

	void BeforeDraw(uint8& stageUniformModifiedMask) override;
	void AfterDraw(const PS5CapturedDraw& draw) override;
	void DrawSkipped(uint32 count, const char* why) override;
	void RendererGoes() override;

private:
	struct Target
	{
		LatteTextureVk* texture = nullptr;
		LatteTextureViewVk* view = nullptr;
		const char* name = "";
		int slot = 0; // 0-7 colour, 8 depth, 9 stencil
		VkImageAspectFlags aspect = 0;
		uint32 mip = 0, slice = 0, width = 0, height = 0, bytes = 0;
		const char* note = nullptr; // why its texels are not read
		bool readBefore = false, readAfter = false;
		bool marked = false; // its probe texels are the mark while the draw is drawn
	};
	struct Blob
	{
		uint64 offset = 0;
		uint32 stored = 0, raw = 0;
	};

	static VkBufferImageCopy TexelRegion(const Target& target, int point);
	uint8* Mapped() const { return static_cast<uint8*>(m_buffer.ptr); }
	void Submit() // everything recorded, run and visible to the CPU
	{
		m_r.WaitCommandBufferFinished(m_r.GetCurrentCommandBufferId());
		m_r.memoryManager->PS5_InvalidateForHostRead(m_buffer);
		++m_submits;
	}
	bool Alive() const { return !m_r.m_ps5Faulted; }
	double Seconds() const { return std::chrono::duration<double>(Clock::now() - m_t0).count(); }
	void Line(const Json& json);
	void Leave(const std::string& what, const std::string& why); // recorded as left out

	void FindTargets();
	void CopyProbes(bool after);
	void FindMarkable();
	void WriteTexels(Target& target, const bool* points, bool mark);
	bool Store(const uint8* data, size_t size, Blob& blob, bool flat);
	std::string StoreJson(const uint8* data, size_t size, bool flat); // the blob as JSON, or null
	bool ReadBuffer(VkBuffer buffer, uint64 offset, uint32 size, std::vector<uint8>& out);
	int TextureId(LatteTextureVk* texture);
	int StoreTexture(LatteTextureVk* texture, uint32 firstMip, uint32 mips, uint32 firstSlice, uint32 slices, bool flat, std::string& note);
	void SaveShader(LatteDecompilerShader* shader, int stage);
	Json TargetJson(const Target& target);
	std::string StateJson(LatteDecompilerShader* vertexShader, bool& flat);
	std::string TexturesJson(LatteDecompilerShader* shader, int stage, VkDescriptorSetInfo* set, bool contents, bool flat);
	std::string VertexJson(const PS5CapturedDraw& draw, LatteDecompilerShader* vertexShader, uint32 minIndex, uint32 maxIndex, bool contents, bool flat);
	std::string UniformBuffersJson(LatteDecompilerShader* shader, int stage, bool contents, bool flat);

	VulkanRenderer& m_r;
	std::string m_folder;
	FILE* m_index = nullptr;
	FILE* m_blobs = nullptr;
	bool m_writeFailed = false;
	VKRMemoryManager::PS5MappedBuffer m_buffer;
	Clock::time_point m_t0{};

	std::vector<Target> m_targets;
	uint32 m_vertexOffsets[Latte::GPU_LIMITS::NUM_VERTEX_BUFFERS]{}; // the draw's vertex buffers in the buffer cache
	std::map<Hash128, Blob> m_blobOf; // the same bytes are written once
	std::map<std::pair<LatteTextureVk*, VkImage>, int> m_textureIds;
	std::map<std::string, std::pair<int, std::string>> m_contentOf; // a texture not drawn to: its content's id and note
	std::set<std::string> m_shaders;
	std::set<std::string> m_left; // each thing left out is recorded once
	int m_contents = 0;
	uint32 m_draws = 0, m_touching = 0, m_skipped = 0, m_submits = 0, m_mismatches = 0, m_leftCount = 0;
	uint64 m_blobBytes = 0, m_flatBytes = 0, m_indexBytes = 0, m_sameBytes = 0;
};

namespace
{
	std::unique_ptr<CemuPS5DrawCapture> s_capture; // the GPU thread's

	void Result(const std::string& message, bool complete)
	{
		std::lock_guard lock(s_mutex);
		s_asked = false;
		s_haveResult = true;
		s_complete = complete;
		s_message = message;
	}

	void OnTvPicture(LatteTextureView* view)
	{
		if (s_capture)
			s_capture->Picture(view);
	}

	void OnFrameEnd()
	{
		if (s_capture)
		{
			s_capture->Finish(nullptr);
			return;
		}
		std::string folder;
		{
			std::lock_guard lock(s_mutex);
			folder = s_folder;
		}
		VulkanRenderer* renderer = VulkanRenderer::GetInstance();
		if (!renderer)
			return;
		s_capture = std::make_unique<CemuPS5DrawCapture>(*renderer, folder);
		if (s_capture->Start())
			return;
		s_capture.reset();
		g_ps5FrameEndHook.store(nullptr);
		g_ps5TvPictureHook.store(nullptr);
		Result("The frame could not be captured. The boot log says why.", false);
	}
}

// ---------------------------------------------------------------- files

void CemuPS5DrawCapture::Line(const Json& json)
{
	const std::string text = json.Text() + "\n";
	if (m_index && std::fwrite(text.data(), 1, text.size(), m_index) != text.size())
		m_writeFailed = true;
	m_indexBytes += text.size();
}

void CemuPS5DrawCapture::Leave(const std::string& what, const std::string& why)
{
	++m_leftCount;
	if (!m_left.insert(what + "|" + why).second)
		return;
	Line(Json().Str("type", "left-out").Int("draw", m_draws).Str("what", what).Str("why", why));
	if (m_left.size() <= 20)
		cemuLog_log(LogType::Force, "[capture] left out: {}: {}", what, why);
}

bool CemuPS5DrawCapture::Store(const uint8* data, size_t size, Blob& blob, bool flat)
{
	const Hash128 hash = HashOf(data, size);
	if (const auto it = m_blobOf.find(hash); it != m_blobOf.end() && it->second.raw == size)
	{
		blob = it->second;
		m_sameBytes += size;
		return true;
	}
	std::vector<uint8> packed;
	uLongf stored = 0;
	if (size >= 64)
	{
		packed.resize(compressBound(static_cast<uLong>(size)));
		stored = static_cast<uLongf>(packed.size());
		if (compress2(packed.data(), &stored, data, static_cast<uLong>(size), 1) != Z_OK || stored >= size)
			stored = 0;
	}
	const uint8* bytes = stored ? packed.data() : data;
	const uint64 length = stored ? stored : size;
	if (m_writeFailed || m_blobBytes + m_indexBytes + length > kFileLimit || (flat && m_flatBytes + length > kFlatLimit))
		return false;
	if (std::fwrite(bytes, 1, length, m_blobs) != length)
	{
		m_writeFailed = true;
		return false;
	}
	blob = {m_blobBytes, static_cast<uint32>(length), static_cast<uint32>(size)};
	m_blobBytes += length;
	if (flat)
		m_flatBytes += length;
	m_blobOf.emplace(hash, blob);
	return true;
}

std::string CemuPS5DrawCapture::StoreJson(const uint8* data, size_t size, bool flat)
{
	Blob blob;
	if (!Store(data, size, blob, flat))
	{
		Leave("a buffer's bytes", m_writeFailed ? "the file could not be written" : "the capture's size limit");
		return "null";
	}
	return fmt::format("[{},{},{}]", blob.offset, blob.stored, blob.raw);
}

// ---------------------------------------------------------------- start and end

bool CemuPS5DrawCapture::Start()
{
	m_t0 = Clock::now();
	if (!Alive())
	{
		cemuLog_log(LogType::Force, "[capture] not started: the renderer has stopped on an error");
		return false;
	}
	m_index = std::fopen((m_folder + "/index.jsonl").c_str(), "wb");
	m_blobs = std::fopen((m_folder + "/blobs.bin").c_str(), "wb");
	constexpr VkMemoryPropertyFlags HV = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT, HC = VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, CA = VK_MEMORY_PROPERTY_HOST_CACHED_BIT;
	const bool made = m_index && m_blobs &&
		m_r.memoryManager->PS5_CreateMappedBuffer("frame capture buffer", kProbeArea + kBulk, VK_BUFFER_USAGE_TRANSFER_DST_BIT | VK_BUFFER_USAGE_TRANSFER_SRC_BIT, {HV | HC | CA, HV | CA, HV | HC, HV}, m_buffer);
	if (!made)
	{
		cemuLog_log(LogType::Force, "[capture] not started: {}", !m_index || !m_blobs ? "its files could not be made in " + m_folder : "no memory for its buffer");
		if (m_index)
			std::fclose(m_index);
		if (m_blobs)
			std::fclose(m_blobs);
		return false;
	}
	memset(Mapped(), 0, kProbeArea);
	memset(Mapped() + kMarkArea, kMark, kTexelSlot);
	const VkMappedMemoryRange written{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE, nullptr, m_buffer.memory, 0, VK_WHOLE_SIZE};
	vkFlushMappedMemoryRanges(m_r.GetLogicalDevice(), 1, &written); // for a memory type that is not host-coherent
	std::setvbuf(m_index, nullptr, _IOFBF, 256 << 10);
	std::setvbuf(m_blobs, nullptr, _IOFBF, 1 << 20);
	List fractions;
	for (int i = 0; i < kPoints; ++i)
		fractions.Add(fmt::format("[{:.6f},{:.6f}]", (2 + i % 3) / 6.0, (2 + i / 3) / 6.0));
	Line(Json().Str("type", "capture").Int("version", 1).Str("device", m_r.GetDeviceName()).Int("frame", LatteGPUState.frameCounter)
			 .Raw("points", fractions.Text()).Int("centre", kPoints / 2).Int("fileLimit", kFileLimit).Int("flatLimit", kFlatLimit)
			 .Int("textureLimit", kTextureLimit).Flag("feedbackLoop", m_r.UseAttachmentFeedbackLoop())
			 .Flag("depthClipEnable", m_r.m_featureControl.deviceExtensions.depth_clip_enable)
			 .Flag("asyncCompile", GetConfig().async_compile));
	g_ps5DrawHook = this;
	cemuLog_log(LogType::Force, "[capture] started: frame {} goes to {} (at most {} MiB)", LatteGPUState.frameCounter, m_folder, kFileLimit >> 20);
	return true;
}

void CemuPS5DrawCapture::Finish(const char* cutShort)
{
	g_ps5DrawHook = nullptr;
	g_ps5FrameEndHook.store(nullptr);
	g_ps5TvPictureHook.store(nullptr);
	const double seconds = Seconds();
	const bool faulted = !Alive();
	if (!cutShort && faulted)
		cutShort = "the renderer stopped on an error";
	Json end;
	end.Str("type", "end").Int("draws", m_draws).Int("touching", m_touching).Int("skipped", m_skipped).Int("textures", m_contents)
		.Int("shaders", static_cast<sint64>(m_shaders.size())).Int("uniformMismatches", m_mismatches).Int("leftOut", m_leftCount).Int("submits", m_submits)
		.Float("seconds", static_cast<float>(seconds)).Int("blobBytes", static_cast<sint64>(m_blobBytes)).Flag("complete", !cutShort && !m_writeFailed);
	if (cutShort)
		end.Str("cutShort", cutShort);
	Line(end);
	bool written = !m_writeFailed;
	written = std::fclose(m_index) == 0 && written;
	written = std::fclose(m_blobs) == 0 && written;
	m_index = m_blobs = nullptr;
	if (!faulted)
		Submit(); // nothing in flight writes to the buffer
	m_r.memoryManager->DeleteBuffer(m_buffer.buffer, m_buffer.memory);
	const uint64 total = m_blobBytes + m_indexBytes;
	cemuLog_log(LogType::Force,
		"[capture] {}: {} draws ({} not drawn), {} changed a probe point, {} textures, {} shaders, {} uniform ranges the GPU read otherwise than written, {} things left out",
		cutShort ? fmt::format("cut short ({})", cutShort) : "done", m_draws, m_skipped, m_touching, m_contents, m_shaders.size(), m_mismatches, m_leftCount);
	cemuLog_log(LogType::Force, "[capture] {} bytes in {} ({:.1f} s, {} submits, {} MiB the same as written before){}", total, m_folder, seconds, m_submits,
		m_sameBytes >> 20, written ? "" : "; NOT all of it could be written");
	const bool complete = written && !cutShort;
	Result(complete ? fmt::format("Frame captured: {} draws, {:.1f} MB. It is in {}.", m_draws, total / 1e6, m_folder)
					: fmt::format("The frame's capture is not complete. What there is of it is in {}.", m_folder), complete);
	s_capture.reset(); // this object
}

void CemuPS5DrawCapture::RendererGoes()
{
	Finish("the title ended");
}

void CemuPS5DrawCapture::Abandon()
{
	g_ps5DrawHook = nullptr;
	std::fclose(m_index);
	std::fclose(m_blobs);
	cemuLog_log(LogType::Force, "[capture] cut short: the title ended after {} draws; what there is of it is in {}", m_draws, m_folder);
}

// ---------------------------------------------------------------- the probe points

void CemuPS5DrawCapture::FindTargets()
{
	m_targets.clear();
	static const char* const kNames[8] = {"color0", "color1", "color2", "color3", "color4", "color5", "color6", "color7"};
	CachedFBOVk* fbo = m_r.m_state.activeFBO;
	auto add = [&](LatteTextureView* view, const char* name, int slot, VkImageAspectFlags aspect) {
		Target t;
		t.view = static_cast<LatteTextureViewVk*>(view);
		t.texture = t.view->GetBaseImage();
		t.name = name;
		t.slot = slot;
		t.aspect = aspect;
		t.mip = static_cast<uint32>(view->firstMip);
		t.slice = static_cast<uint32>(view->firstSlice);
		sint32 w = 0, h = 0;
		t.texture->GetEffectiveSize(w, h, view->firstMip);
		t.width = static_cast<uint32>(w);
		t.height = static_cast<uint32>(h);
		uint32 side = 1;
		t.bytes = BlockBytes(t.texture->GetFormat(), aspect, side);
		if (t.bytes == 0 || t.bytes > kTexelSlot || side != 1)
			t.note = "its format's texels are not known here";
		m_targets.push_back(t);
	};
	for (int i = 0; i < 8; ++i)
		if (fbo->colorBuffer[i].texture)
			add(fbo->colorBuffer[i].texture, kNames[i], i, VK_IMAGE_ASPECT_COLOR_BIT);
	if (LatteTextureView* depth = fbo->depthBuffer.texture)
	{
		const VkImageAspectFlags aspect = static_cast<LatteTextureViewVk*>(depth)->GetBaseImage()->GetImageAspect();
		if (aspect & VK_IMAGE_ASPECT_DEPTH_BIT)
			add(depth, "depth", 8, VK_IMAGE_ASPECT_DEPTH_BIT);
		if (aspect & VK_IMAGE_ASPECT_STENCIL_BIT)
			add(depth, "stencil", 9, VK_IMAGE_ASPECT_STENCIL_BIT);
	}
}

// A target's probe point p as a copy of one texel; (2, 3, 4)/6 of the size is always inside the mip
VkBufferImageCopy CemuPS5DrawCapture::TexelRegion(const Target& t, int p)
{
	const bool is3D = t.texture->Is3DTexture();
	VkBufferImageCopy region{};
	region.imageSubresource = {t.aspect, t.mip, is3D ? 0 : t.slice, 1};
	region.imageOffset = {static_cast<sint32>(std::min(t.width * (2 + p % 3) / 6, t.width - 1)), static_cast<sint32>(std::min(t.height * (2 + p / 3) / 6, t.height - 1)),
		is3D ? static_cast<sint32>(t.slice) : 0};
	region.imageExtent = {1, 1, 1};
	return region;
}

// The probe points' texels of every target into the buffer's first (before) or second half of its probe
// slots. Outside a render pass; each image goes to TRANSFER_SRC and back to its own layout, with every
// access before and after it waited for.
void CemuPS5DrawCapture::CopyProbes(bool after)
{
	const uint32 base = after ? kProbeHalf : 0;
	const VkCommandBuffer cmd = m_r.m_state.currentCommandBuffer;
	for (size_t i = 0; i < m_targets.size(); ++i)
	{
		Target& t = m_targets[i];
		if (t.note)
			continue;
		const bool is3D = t.texture->Is3DTexture();
		VkImageSubresourceLayers layers{t.texture->GetImageAspect(), t.mip, is3D ? 0 : t.slice, 1};
		VkImageSubresource resource{layers.aspectMask, layers.mipLevel, layers.baseArrayLayer};
		if (t.texture->GetImageLayout(resource) == VK_IMAGE_LAYOUT_UNDEFINED)
			continue; // never written: it has no content to keep
		VkBufferImageCopy regions[kPoints]{};
		for (int p = 0; p < kPoints; ++p)
		{
			regions[p] = TexelRegion(t, p);
			regions[p].bufferOffset = base + (t.slot * kPoints + p) * kTexelSlot;
		}
		t.texture->GetImageObj()->flagForCurrentCommandBuffer();
		m_r.barrier_image<VulkanRenderer::ANY_TRANSFER | VulkanRenderer::IMAGE_READ | VulkanRenderer::IMAGE_WRITE, VulkanRenderer::TRANSFER_READ>(
			t.texture, layers, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
		vkCmdCopyImageToBuffer(cmd, t.texture->GetImageObj()->m_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_buffer.buffer, kPoints, regions);
		m_r.barrier_image<VulkanRenderer::TRANSFER_READ, VulkanRenderer::ANY_TRANSFER | VulkanRenderer::IMAGE_READ | VulkanRenderer::IMAGE_WRITE>(
			t.texture, layers, t.texture->GetDefaultLayout());
		(after ? t.readAfter : t.readBefore) = true;
	}
	m_r.barrier_bufferRange<VulkanRenderer::TRANSFER_WRITE, VulkanRenderer::HOST_READ | VulkanRenderer::TRANSFER_WRITE>(m_buffer.buffer, base, kProbeHalf);
}

// Black drawn over black changes no texel, and black is what a capture is mostly made for. So where a
// draw's result cannot depend on what is in a colour target (no blending, every channel written, the
// target not read by the draw), its probe texels are given a mark before the draw: a texel that still has
// it after was not drawn to, and gets its own value back; any other was, whatever the draw made of it.
void CemuPS5DrawCapture::FindMarkable()
{
	PipelineCompiler pc;
	bool usesBlendConstants = false;
	pc.InitBlendState(LatteGPUState.contextNew, nullptr, usesBlendConstants, m_r.m_state.activeFBO->GetRenderPassObj());
	for (Target& t : m_targets)
	{
		if (t.slot >= 8 || t.note || !t.readBefore || pc.colorBlending.logicOpEnable)
			continue;
		const auto& blend = pc.colorBlendAttachments[t.slot];
		t.marked = !blend.blendEnable && blend.colorWriteMask == 0xF;
		for (const Target& other : m_targets)
			t.marked &= &other == &t || other.texture != t.texture;
		for (const VkDescriptorSetInfo* set : {m_r.m_state.activeVertexDS, m_r.m_state.activePixelDS, m_r.m_state.activeGeometryDS})
			if (set)
				for (const auto& bound : set->ps5Textures)
					t.marked &= !bound.view || bound.view->GetBaseImage() != t.texture;
	}
}

// The mark, or the texels from before the draw, into a target's points. Outside a render pass.
void CemuPS5DrawCapture::WriteTexels(Target& t, const bool* points, bool mark)
{
	VkBufferImageCopy regions[kPoints]{};
	uint32 count = 0;
	for (int p = 0; p < kPoints; ++p)
	{
		if (points && !points[p])
			continue;
		bool twice = false; // two points of a small target can be one texel
		const VkBufferImageCopy region = TexelRegion(t, p);
		for (uint32 i = 0; i < count; ++i)
			twice |= regions[i].imageOffset.x == region.imageOffset.x && regions[i].imageOffset.y == region.imageOffset.y;
		if (twice)
			continue;
		regions[count] = region;
		regions[count++].bufferOffset = mark ? kMarkArea : (t.slot * kPoints + p) * kTexelSlot;
	}
	if (count == 0)
		return;
	VkImageSubresourceLayers layers = regions[0].imageSubresource;
	t.texture->GetImageObj()->flagForCurrentCommandBuffer();
	m_r.barrier_bufferRange<VulkanRenderer::TRANSFER_WRITE, VulkanRenderer::TRANSFER_READ>(m_buffer.buffer, 0, kProbeArea);
	m_r.barrier_image<VulkanRenderer::ANY_TRANSFER | VulkanRenderer::IMAGE_READ | VulkanRenderer::IMAGE_WRITE, VulkanRenderer::TRANSFER_WRITE>(
		t.texture, layers, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
	vkCmdCopyBufferToImage(m_r.m_state.currentCommandBuffer, m_buffer.buffer, t.texture->GetImageObj()->m_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, count, regions);
	m_r.barrier_image<VulkanRenderer::TRANSFER_WRITE, VulkanRenderer::ANY_TRANSFER | VulkanRenderer::IMAGE_READ | VulkanRenderer::IMAGE_WRITE>(
		t.texture, layers, t.texture->GetDefaultLayout());
	m_r.barrier_bufferRange<VulkanRenderer::TRANSFER_READ, VulkanRenderer::TRANSFER_WRITE>(m_buffer.buffer, 0, kProbeArea); // the next draw's texels go there
}

// ---------------------------------------------------------------- contents read back

bool CemuPS5DrawCapture::ReadBuffer(VkBuffer buffer, uint64 offset, uint32 size, std::vector<uint8>& out)
{
	out.resize(size);
	for (uint32 done = 0; done < size;)
	{
		const uint32 part = std::min(size - done, kBulk);
		m_r.draw_endRenderPass();
		m_r.barrier_bufferRange<VulkanRenderer::ANY_TRANSFER | VulkanRenderer::HOST_WRITE | VulkanRenderer::BUFFER_SHADER_WRITE, VulkanRenderer::TRANSFER_READ>(buffer, offset + done, part);
		const VkBufferCopy region{offset + done, kProbeArea, part};
		vkCmdCopyBuffer(m_r.m_state.currentCommandBuffer, buffer, m_buffer.buffer, 1, &region);
		m_r.barrier_bufferRange<VulkanRenderer::TRANSFER_WRITE, VulkanRenderer::HOST_READ>(m_buffer.buffer, kProbeArea, part);
		Submit();
		if (!Alive())
			return false;
		memcpy(out.data() + done, Mapped() + kProbeArea, part);
		done += part;
	}
	return true;
}

int CemuPS5DrawCapture::TextureId(LatteTextureVk* texture)
{
	return m_textureIds.try_emplace({texture, texture->GetImageObj()->m_image}, static_cast<int>(m_textureIds.size())).first->second;
}

// The mips and slices of an image as the GPU has them, each a blob (a large one in bands of rows).
// Returns the id of the "texture" line, -1 when nothing of it was saved.
int CemuPS5DrawCapture::StoreTexture(LatteTextureVk* texture, uint32 firstMip, uint32 mips, uint32 firstSlice, uint32 slices, bool flat, std::string& note)
{
	const VkFormat format = texture->GetFormat();
	const VkImageAspectFlags imageAspect = texture->GetImageAspect();
	const VkImageAspectFlags aspect = imageAspect & VK_IMAGE_ASPECT_DEPTH_BIT ? VK_IMAGE_ASPECT_DEPTH_BIT : imageAspect; // only depth is ever sampled
	uint32 side = 1;
	const uint32 blockBytes = BlockBytes(format, aspect, side);
	if (blockBytes == 0)
	{
		note = fmt::format("VkFormat {}'s texels are not known here", static_cast<int>(format));
		Leave(fmt::format("texture {}", TextureId(texture)), note);
		return -1;
	}
	// what is not drawn to is read once for each time it is loaded; what is drawn to, at each use (its bytes are written once if they are the same)
	const std::string key = fmt::format("{}:{}:{}:{}:{}:{}", TextureId(texture), firstMip, mips, firstSlice, slices, texture->lastUpdateEventCounter);
	if (!texture->isUpdatedOnGPU)
		if (const auto it = m_contentOf.find(key); it != m_contentOf.end())
		{
			note = it->second.second;
			return it->second.first;
		}
	const bool is3D = texture->Is3DTexture();
	struct Part
	{
		uint32 mip, slice, y, width, height, offset, bytes;
	};
	auto mipSize = [&](uint32 mip, uint32& w, uint32& h, uint32& rowBytes, uint32& rows, uint32& depth) {
		sint32 ew = 0, eh = 0;
		texture->GetEffectiveSize(ew, eh, static_cast<sint32>(mip));
		w = static_cast<uint32>(ew);
		h = static_cast<uint32>(eh);
		rowBytes = (w + side - 1) / side * blockBytes;
		rows = (h + side - 1) / side;
		depth = slices;
		if (is3D)
		{
			const sint32 full = texture->overwriteInfo.hasResolutionOverwrite ? texture->overwriteInfo.depth : texture->depth;
			depth = static_cast<uint32>(std::max(full >> mip, 1));
		}
	};
	// the largest mips left out while the whole is over the limit
	uint32 from = firstMip;
	for (; from < firstMip + mips; ++from)
	{
		uint64 bytes = 0;
		for (uint32 mip = from; mip < firstMip + mips; ++mip)
		{
			uint32 w, h, rowBytes, rows, depth;
			mipSize(mip, w, h, rowBytes, rows, depth);
			bytes += static_cast<uint64>(rowBytes) * rows * depth;
		}
		if (bytes <= kTextureLimit)
			break;
	}
	if (from > firstMip)
	{
		note = fmt::format("mips {} to {} left out: over {} MiB for one texture", firstMip, from - 1, kTextureLimit >> 20);
		Leave(fmt::format("texture {}", TextureId(texture)), note);
	}

	List stored;
	bool any = false, full = false;
	std::vector<Part> batch;
	uint32 used = 0;
	auto flush = [&]() -> bool {
		if (batch.empty())
			return true;
		m_r.barrier_bufferRange<VulkanRenderer::TRANSFER_WRITE, VulkanRenderer::HOST_READ>(m_buffer.buffer, kProbeArea, used);
		Submit();
		if (!Alive())
			return false;
		for (const Part& part : batch)
		{
			Blob blob;
			if (!Store(Mapped() + kProbeArea + part.offset, part.bytes, blob, flat))
			{
				full = true;
				break;
			}
			any = true;
			stored.Add(fmt::format("[{},{},{},{},{},{},{},{}]", part.mip, part.slice, part.y, part.width, part.height, blob.offset, blob.stored, blob.raw));
		}
		batch.clear();
		used = 0;
		return !full;
	};
	m_r.draw_endRenderPass();
	bool go = true;
	for (uint32 mip = from; go && mip < firstMip + mips; ++mip)
	{
		uint32 w, h, rowBytes, rows, depth;
		mipSize(mip, w, h, rowBytes, rows, depth);
		for (uint32 s = 0; go && s < depth; ++s)
		{
			VkImageSubresourceLayers layers{imageAspect, mip, is3D ? 0 : firstSlice + s, 1};
			VkImageSubresource resource{layers.aspectMask, layers.mipLevel, layers.baseArrayLayer};
			if (texture->GetImageLayout(resource) == VK_IMAGE_LAYOUT_UNDEFINED)
			{
				note = fmt::format("mip {} slice {}: never written", mip, firstSlice + s);
				continue;
			}
			const uint32 bandRows = std::max(1u, kBulk / rowBytes);
			for (uint32 row = 0; go && row < rows; row += bandRows)
			{
				const uint32 count = std::min(bandRows, rows - row), bytes = count * rowBytes;
				if (used + bytes > kBulk && !(go = flush()))
					break;
				VkBufferImageCopy region{};
				region.bufferOffset = kProbeArea + used;
				region.imageSubresource = layers;
				region.imageSubresource.aspectMask = aspect;
				region.imageOffset = {0, static_cast<sint32>(row * side), is3D ? static_cast<sint32>(s) : 0};
				region.imageExtent = {w, std::min(count * side, h - row * side), 1}; // a BC mip's last row may be part of a block: its own size
				texture->GetImageObj()->flagForCurrentCommandBuffer();
				m_r.barrier_image<VulkanRenderer::ANY_TRANSFER | VulkanRenderer::IMAGE_READ | VulkanRenderer::IMAGE_WRITE, VulkanRenderer::TRANSFER_READ>(
					texture, layers, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
				vkCmdCopyImageToBuffer(m_r.m_state.currentCommandBuffer, texture->GetImageObj()->m_image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, m_buffer.buffer, 1, &region);
				m_r.barrier_image<VulkanRenderer::TRANSFER_READ, VulkanRenderer::ANY_TRANSFER | VulkanRenderer::IMAGE_READ | VulkanRenderer::IMAGE_WRITE>(
					texture, layers, texture->GetDefaultLayout());
				batch.push_back({mip, is3D ? s : firstSlice + s, row * side, w, region.imageExtent.height, used, bytes});
				used = (used + bytes + 255) & ~255u; // the next image's offset: a multiple of any texel or block
			}
		}
	}
	if (go)
		flush();
	if (full)
	{
		note = "not whole: the capture's size limit";
		Leave(fmt::format("texture {}", TextureId(texture)), "the capture's size limit");
	}
	int id = -1;
	if (any)
	{
		id = m_contents++;
		Json line;
		line.Str("type", "texture").Int("id", id).Int("texture", TextureId(texture)).Addr("addr", texture->physAddress).Raw("format", fmt::format("\"{:#x}\"", static_cast<uint32>(texture->format)))
			.Int("vk", format).Str("aspect", aspect == VK_IMAGE_ASPECT_DEPTH_BIT ? "depth" : "color").Int("block", side).Int("blockBytes", blockBytes);
		sint32 w = 0, h = 0;
		texture->GetEffectiveSize(w, h, 0);
		line.Int("width", w).Int("height", h).Int("depth", texture->depth).Flag("3d", is3D).Int("mips", texture->mipLevels)
			.Raw("range", fmt::format("[{},{},{},{}]", firstMip, mips, firstSlice, slices)).Raw("parts", stored.Text());
		if (!note.empty())
			line.Str("note", note);
		Line(line);
	}
	if (!texture->isUpdatedOnGPU)
		m_contentOf[key] = {id, note};
	return id;
}

void CemuPS5DrawCapture::SaveShader(LatteDecompilerShader* shader, int stage)
{
	if (!shader || !m_shaders.insert(std::string(kStage[stage]) + ShaderName(shader)).second)
		return;
	std::string source;
	bool custom = false, sameHash = false;
	const bool have = PS5_ActiveShaderSource(shader->shaderType, source, custom, sameHash);
	Json line;
	line.Str("type", "shader").Str("stage", kStage[stage]).Str("name", ShaderName(shader)).Flag("graphicPack", custom);
	line.Raw("glsl", have ? StoreJson(reinterpret_cast<const uint8*>(source.data()), source.size(), false) : "null");
	if (have && !sameHash)
		line.Str("note", "made again with another auxiliary hash than the active shader's");
	std::vector<uint8> spirv;
	const auto type = stage == 0 ? RendererShader::ShaderType::kVertex : stage == 1 ? RendererShader::ShaderType::kFragment : RendererShader::ShaderType::kGeometry;
	const bool haveSpirv = !custom && PS5_CachedSpirv(type, shader->baseHash, shader->auxHash, spirv);
	line.Raw("spirv", haveSpirv ? StoreJson(spirv.data(), spirv.size(), false) : "null");
	static const char* const kModes[] = {"none", "remapped", "registers", "buffers"};
	line.Str("uniformMode", shader->uniformMode < std::size(kModes) ? kModes[shader->uniformMode] : "?");
	Line(line);
	if (!have)
		Leave(fmt::format("the GLSL of {} {}", kStage[stage], ShaderName(shader)), "it could not be made again");
}

// ---------------------------------------------------------------- a draw's description

Json CemuPS5DrawCapture::TargetJson(const Target& t)
{
	Json json;
	json.Str("name", t.name).Int("slot", t.slot).Int("texture", TextureId(t.texture)).Addr("addr", t.texture->physAddress).Raw("format", fmt::format("\"{:#x}\"", static_cast<uint32>(t.view->format)))
		.Int("vk", t.texture->GetFormat()).Int("viewVk", t.view->GetFormat()).Int("width", t.width).Int("height", t.height).Int("mip", t.mip).Int("slice", t.slice).Int("bytes", t.bytes);
	if (t.note)
		json.Str("note", t.note);
	return json;
}

// The pipeline's fixed-function state, from the functions Cemu makes its pipelines with
std::string CemuPS5DrawCapture::StateJson(LatteDecompilerShader* vertexShader, bool& flat)
{
	const LatteContextRegister& regs = LatteGPUState.contextNew;
	const auto primitive = regs.VGT_PRIMITIVE_TYPE.get_PRIMITIVE_MODE();
	const bool rect = primitive == Latte::LATTE_VGT_PRIMITIVE_TYPE::E_PRIMITIVE_TYPE::RECTS;
	PipelineCompiler pc;
	pc.InitVertexInputState(regs, vertexShader, LatteSHRC_GetActiveFetchShader());
	pc.InitInputAssemblyState(primitive);
	bool usesDepthBias = false, usesBlendConstants = false;
	pc.InitRasterizerState(regs, &m_r, rect, usesDepthBias);
	pc.InitBlendState(regs, nullptr, usesBlendConstants, m_r.m_state.activeFBO->GetRenderPassObj());
	pc.InitDepthStencilState(regs);
	flat = !pc.depthStencilState.depthTestEnable;

	Json json;
	List attributes, bindings, divisors, blends;
	for (const auto& a : pc.vertexInputAttributeDescription)
		attributes.Add(fmt::format("[{},{},{},{}]", a.location, a.binding, static_cast<int>(a.format), a.offset));
	for (const auto& b : pc.vertexInputBindingDescription)
		bindings.Add(fmt::format("[{},{},{}]", b.binding, b.stride, static_cast<int>(b.inputRate)));
	for (const auto& d : pc.m_vertexInputBindingDivisors)
		divisors.Add(fmt::format("[{},{}]", d.binding, d.divisor));
	json.Raw("attributes", attributes.Text()).Raw("bindings", bindings.Text()).Raw("divisors", divisors.Text());
	json.Int("topology", pc.inputAssembly.topology).Int("restart", pc.inputAssembly.primitiveRestartEnable);
	json.Int("discard", pc.rasterizer.rasterizerDiscardEnable).Int("depthClamp", pc.rasterizer.depthClampEnable).Int("depthClip", pc.rasterizerExt.depthClipEnable)
		.Int("cull", pc.rasterizer.cullMode).Int("frontFace", pc.rasterizer.frontFace).Int("depthBias", usesDepthBias ? 1 : 0);
	json.Raw("depthBiasValues", fmt::format("[{},{},{}]", Num(regs.PA_SU_POLY_OFFSET_FRONT_OFFSET.get_OFFSET()), Num(regs.PA_SU_POLY_OFFSET_CLAMP.get_CLAMP()),
		Num(regs.PA_SU_POLY_OFFSET_FRONT_SCALE.get_SCALE() / 16.0f)));
	for (const auto& b : pc.colorBlendAttachments)
		blends.Add(fmt::format("[{},{},{},{},{},{},{},{}]", b.blendEnable, static_cast<int>(b.srcColorBlendFactor), static_cast<int>(b.dstColorBlendFactor), static_cast<int>(b.colorBlendOp),
			static_cast<int>(b.srcAlphaBlendFactor), static_cast<int>(b.dstAlphaBlendFactor), static_cast<int>(b.alphaBlendOp), b.colorWriteMask));
	json.Raw("blend", blends.Text()).Int("logicOpEnable", pc.colorBlending.logicOpEnable).Int("logicOp", pc.colorBlending.logicOp);
	float blendConstants[4];
	memcpy(blendConstants, LatteGPUState.contextRegister + Latte::REGADDR::CB_BLEND_RED, sizeof(blendConstants));
	json.Raw("blendConstants", fmt::format("[{},{},{},{}]", Num(blendConstants[0]), Num(blendConstants[1]), Num(blendConstants[2]), Num(blendConstants[3])));
	const auto& ds = pc.depthStencilState;
	json.Int("depthTest", ds.depthTestEnable).Int("depthWrite", ds.depthWriteEnable).Int("depthOp", ds.depthCompareOp).Int("stencilTest", ds.stencilTestEnable);
	auto face = [](const VkStencilOpState& s) {
		return fmt::format("[{},{},{},{},{},{},{}]", static_cast<int>(s.failOp), static_cast<int>(s.passOp), static_cast<int>(s.depthFailOp), static_cast<int>(s.compareOp), s.compareMask,
			s.writeMask, s.reference);
	};
	json.Raw("stencilFront", face(ds.front)).Raw("stencilBack", face(ds.back));
	const VkViewport& vp = m_r.m_state.currentViewport;
	const VkRect2D& sc = m_r.m_state.currentScissorRect;
	json.Raw("viewport", fmt::format("[{},{},{},{},{},{}]", Num(vp.x), Num(vp.y), Num(vp.width), Num(vp.height), Num(vp.minDepth), Num(vp.maxDepth)));
	json.Raw("scissor", fmt::format("[{},{},{},{}]", sc.offset.x, sc.offset.y, sc.extent.width, sc.extent.height));
	const VkExtent2D extent = m_r.m_state.activeFBO->GetExtend();
	json.Raw("extent", fmt::format("[{},{}]", extent.width, extent.height));
	return json.Text();
}

std::string CemuPS5DrawCapture::TexturesJson(LatteDecompilerShader* shader, int stage, VkDescriptorSetInfo* set, bool contents, bool flat)
{
	static const uint32 kUnitBase[3] = {LATTE_CEMU_VS_TEX_UNIT_BASE, LATTE_CEMU_PS_TEX_UNIT_BASE, LATTE_CEMU_GS_TEX_UNIT_BASE};
	static const uint32 kWordBase[3] = {Latte::REGADDR::SQ_TEX_RESOURCE_WORD0_N_VS, Latte::REGADDR::SQ_TEX_RESOURCE_WORD0_N_PS, Latte::REGADDR::SQ_TEX_RESOURCE_WORD0_N_GS};
	List list;
	const sint32 count = shader->resourceMapping.getTextureCount();
	for (sint32 i = 0; i < count; ++i)
	{
		const sint32 unit = shader->resourceMapping.getRelativeTextureUnitFromRelativeBindingPoint(static_cast<sint8>(i));
		Json json;
		json.Str("stage", kStage[stage]).Int("unit", unit).Int("set", shader->resourceMapping.setIndex).Int("binding", shader->resourceMapping.getTextureBaseBindingPoint() + i)
			.Int("dim", static_cast<sint64>(shader->textureUnitDim[unit]));
		const VkDescriptorSetInfo::PS5Texture* used = set && static_cast<size_t>(i) < set->ps5Textures.size() ? &set->ps5Textures[i] : nullptr;
		if (!used || !used->view)
		{
			list.Add(json.Str("null", used && used->reason ? used->reason : "no descriptor set").Text());
			continue;
		}
		LatteTextureViewVk* view = used->view;
		LatteTextureVk* texture = view->GetBaseImage();
		const VkImageViewCreateInfo& info = used->viewObj->m_ps5Info;
		sint32 w = 0, h = 0;
		texture->GetEffectiveSize(w, h, 0);
		json.Int("texture", TextureId(texture)).Addr("addr", texture->physAddress).Raw("format", fmt::format("\"{:#x}\"", static_cast<uint32>(view->format))).Int("vk", texture->GetFormat())
			.Int("viewVk", info.format).Int("viewType", info.viewType).Int("width", w).Int("height", h).Int("depth", texture->depth).Int("mips", texture->mipLevels)
			.Raw("range", fmt::format("[{},{},{},{}]", view->firstMip, view->numMip, view->firstSlice, view->numSlice))
			.Raw("swizzle", fmt::format("[{},{},{},{}]", static_cast<int>(info.components.r), static_cast<int>(info.components.g), static_cast<int>(info.components.b), static_cast<int>(info.components.a)))
			.Raw("word4", fmt::format("\"{:08x}\"", LatteGPUState.contextRegister[kWordBase[stage] + unit * 7 + 4]))
			.Flag("gpuWritten", texture->isUpdatedOnGPU).Int("loadedFrame", texture->lastDataUpdateFrameCounter).Int("updatedFrame", texture->lastUpdateFrameCounter);
		if (m_r.m_state.boundTexture[kUnitBase[stage] + unit] != view)
			json.Flag("otherThanBound", true); // the descriptor set names another view than the one bound now
		for (const Target& t : m_targets)
			if (t.texture == texture)
			{
				json.Flag("alsoTarget", true); // its content is the one after the draw
				break;
			}
		const VkSamplerCreateInfo& s = used->sampler;
		json.Raw("sampler", fmt::format("[{},{},{},{},{},{},{},{},{},{},{},{},{},{}]", static_cast<int>(s.magFilter), static_cast<int>(s.minFilter), static_cast<int>(s.mipmapMode),
			static_cast<int>(s.addressModeU), static_cast<int>(s.addressModeV), static_cast<int>(s.addressModeW), Num(s.mipLodBias), s.anisotropyEnable, Num(s.maxAnisotropy),
			s.compareEnable, static_cast<int>(s.compareOp), Num(s.minLod), Num(s.maxLod), static_cast<int>(s.borderColor)));
		if (s.borderColor == VK_BORDER_COLOR_FLOAT_CUSTOM_EXT)
			json.Raw("borderColor", fmt::format("[{},{},{},{}]", Num(used->borderColor[0]), Num(used->borderColor[1]), Num(used->borderColor[2]), Num(used->borderColor[3])));
		if (texture->ps5FirstLevel != 0)
			json.Int("firstLevel", texture->ps5FirstLevel); // the game has no data for the levels before it (LatteTexture_ps5BaselessAddress)
		// the game's own textures are read once each, so also those of the draws that miss every point, for as long as
		// half of the time and of the file are left for the others
		if (contents || (!texture->isUpdatedOnGPU && Seconds() < kSecondsLimit / 2 && m_blobBytes < kFileLimit / 2))
		{
			std::string note;
			const int id = StoreTexture(texture, view->firstMip, view->numMip, view->firstSlice, view->numSlice, flat, note);
			json.Raw("content", id < 0 ? "null" : std::to_string(id));
			if (!note.empty())
				json.Str("note", note);
		}
		list.Add(json.Text());
	}
	return list.Text();
}

// "how many bytes differ, the first" of what the GPU has and the game's memory now, or null when all are the same
static std::string Differs(const std::vector<uint8>& gpu, const uint8* guest)
{
	if (memcmp(gpu.data(), guest, gpu.size()) == 0)
		return "null";
	size_t count = 0, first = 0;
	for (size_t i = 0; i < gpu.size(); ++i)
		if (gpu[i] != guest[i] && count++ == 0)
			first = i;
	return fmt::format("[{},{}]", count, first);
}

std::string CemuPS5DrawCapture::VertexJson(const PS5CapturedDraw& draw, LatteDecompilerShader* vertexShader, uint32 minIndex, uint32 maxIndex, bool contents, bool flat)
{
	List list;
	for (const auto& group : LatteSHRC_GetActiveFetchShader()->bufferGroups)
	{
		const uint32 index = group.attributeBufferIndex;
		const uint32* regs = LatteGPUState.contextRegister + mmSQ_VTX_ATTRIBUTE_BLOCK_START + index * 7;
		const uint32 stride = (regs[2] >> 11) & 0xFFFF;
		const uint32 offset = m_vertexOffsets[index];
		Json json;
		json.Int("binding", index).Addr("addr", regs[0]).Int("size", static_cast<sint64>(regs[1]) + 1).Int("stride", stride).Int("offset", offset);
		if (contents)
		{
			// LatteBufferCache_Sync's range, from the first index used
			const uint32 vertexLast = group.hasVtxIndexAccess ? maxIndex + draw.baseVertex : 0, instanceLast = group.hasInstanceIndexAccess ? draw.baseInstance + draw.instanceCount - 1 : 0;
			const uint32 first = group.hasInstanceIndexAccess ? 0 : (minIndex + draw.baseVertex) * stride;
			const uint64 end = static_cast<uint64>(std::max(vertexLast, instanceLast)) * stride + group.totalAttribRangeSize;
			uint32 size = end > first ? static_cast<uint32>(std::min<uint64>(end - first, kBufferLimit)) : 0;
			std::vector<uint8> bytes;
			if (regs[0] == MPTR_NULL || offset == 0xFFFFFFFF || size == 0)
				json.Str("null", regs[0] == MPTR_NULL ? "no address" : "nothing bound");
			else if (static_cast<uint64>(offset) + first + size > m_r.m_ps5BufferCacheSize)
				json.Str("null", "outside the buffer cache");
			else if (ReadBuffer(m_r.m_bufferCache, static_cast<uint64>(offset) + first, size, bytes))
			{
				if (end - first > size)
					Leave("part of a vertex buffer", "over 8 MiB");
				json.Int("first", first).Raw("data", StoreJson(bytes.data(), bytes.size(), flat)).Raw("guestDiffers", Differs(bytes, memory_getPointerFromPhysicalOffset(regs[0]) + first));
			}
		}
		list.Add(json.Text());
	}
	return list.Text();
}

std::string CemuPS5DrawCapture::UniformBuffersJson(LatteDecompilerShader* shader, int stage, bool contents, bool flat)
{
	static const uint32 kBlock[3] = {mmSQ_VTX_UNIFORM_BLOCK_START, mmSQ_PS_UNIFORM_BLOCK_START, mmSQ_GS_UNIFORM_BLOCK_START};
	List list;
	for (const auto& buffer : shader->list_quickBufferList)
	{
		const uint32 i = buffer.index;
		if (shader->resourceMapping.uniformBuffersBindingPoint[i] < 0)
			continue;
		const uint32* regs = LatteGPUState.contextRegister + kBlock[stage] + i * 7;
		const uint32 offset = m_r.dynamicOffsetInfo.shaderUB[stage].uniformBufferOffset[i];
		const uint32 size = std::min<uint32>(std::min<uint32>(regs[1] + 1, buffer.size), 64u << 10);
		Json json;
		json.Str("stage", kStage[stage]).Int("index", i).Int("set", shader->resourceMapping.setIndex).Int("binding", shader->resourceMapping.uniformBuffersBindingPoint[i])
			.Addr("addr", regs[0]).Int("size", size).Int("offset", offset);
		std::vector<uint8> bytes;
		if (regs[0] == MPTR_NULL || size == 0)
			json.Str("null", "no address");
		else if (contents && static_cast<uint64>(offset) + size <= m_r.m_ps5BufferCacheSize && ReadBuffer(m_r.m_bufferCache, offset, size, bytes))
			json.Raw("data", StoreJson(bytes.data(), bytes.size(), flat)).Raw("guestDiffers", Differs(bytes, memory_getPointerFromPhysicalOffset(regs[0])));
		list.Add(json.Text());
	}
	return list.Text();
}

// ---------------------------------------------------------------- the hooks

void CemuPS5DrawCapture::BeforeDraw(uint8& stageUniformModifiedMask)
{
	if (m_draws >= kDrawLimit || !Alive())
		return;
	m_r.draw_endRenderPass();
	FindTargets();
	CopyProbes(false);
	FindMarkable();
	for (Target& t : m_targets)
		if (t.marked)
			WriteTexels(t, nullptr, true);
	// An earlier draw's submit may have come between this one and its sequence's first: every set is bound
	// again, and kept until this command buffer has run
	stageUniformModifiedMask = 0x7;
	m_r.m_state.descriptorSetsChanged = true;
	for (VkDescriptorSetInfo* set : {m_r.m_state.activeVertexDS, m_r.m_state.activePixelDS, m_r.m_state.activeGeometryDS})
		if (set)
			set->m_vkObjDescriptorSet->flagForCurrentCommandBuffer();
}

void CemuPS5DrawCapture::AfterDraw(const PS5CapturedDraw& draw)
{
	if (m_draws >= kDrawLimit || !Alive())
	{
		if (m_draws >= kDrawLimit)
			Leave("draws", fmt::format("after the first {}", kDrawLimit));
		return;
	}
	auto& state = m_r.m_state;
	for (uint32 i = 0; i < Latte::GPU_LIMITS::NUM_VERTEX_BUFFERS; ++i)
		m_vertexOffsets[i] = state.currentVertexBinding[i].offset;
	const PipelineInfo* pipeline = state.activePipelineInfo;
	LatteDecompilerShader* shaders[3] = {LatteSHRC_GetActiveVertexShader(), LatteSHRC_GetActivePixelShader(), LatteSHRC_GetActiveGeometryShader()};
	VkDescriptorSetInfo* sets[3] = {state.activeVertexDS, state.activePixelDS, state.activeGeometryDS};

	// the points after the draw, and the uniform variables as the GPU reads them
	m_r.draw_endRenderPass();
	CopyProbes(true);
	uint32 varsSize[3]{};
	for (int s = 0; s < 3; ++s)
	{
		if (!shaders[s] || !pipeline->dynamicOffsetInfo.hasUniformVar[s] || shaders[s]->uniform.uniformRangeSize == 0)
			continue;
		varsSize[s] = std::min<uint32>(shaders[s]->uniform.uniformRangeSize, kUniformSlot);
		const VkBufferCopy region{m_r.dynamicOffsetInfo.uniformVarBufferOffset[s], kVarsArea + s * kUniformSlot, varsSize[s]};
		m_r.barrier_bufferRange<VulkanRenderer::HOST_WRITE | VulkanRenderer::ANY_TRANSFER, VulkanRenderer::TRANSFER_READ>(m_r.m_uniformVarBuffer, region.srcOffset, region.size);
		vkCmdCopyBuffer(state.currentCommandBuffer, m_r.m_uniformVarBuffer, m_buffer.buffer, 1, &region);
		m_r.barrier_bufferRange<VulkanRenderer::TRANSFER_WRITE, VulkanRenderer::HOST_READ>(m_buffer.buffer, region.dstOffset, region.size);
	}
	Submit();
	if (!Alive())
		return;

	std::vector<uint8> probes(Mapped(), Mapped() + 2 * kProbeHalf); // the buffer is used again below
	bool colour = false, touched = false, colourTarget = false;
	List values;
	for (Target& t : m_targets)
	{
		colourTarget |= t.slot < 8;
		if (!t.readAfter)
			continue;
		uint8* before = probes.data() + t.slot * kPoints * kTexelSlot;
		uint8* after = before + kProbeHalf;
		// D24's upper byte is undefined in a copy of its depth
		const bool d24 = t.aspect == VK_IMAGE_ASPECT_DEPTH_BIT && (t.texture->GetFormat() == VK_FORMAT_D24_UNORM_S8_UINT || t.texture->GetFormat() == VK_FORMAT_X8_D24_UNORM_PACK32);
		List b, a, drawn;
		bool untouched[kPoints]{};
		bool changed = !t.readBefore; // its first draw
		for (int p = 0; p < kPoints; ++p)
		{
			uint8 *x = before + p * kTexelSlot, *y = after + p * kTexelSlot;
			if (d24)
				x[3] = y[3] = 0;
			if (t.marked)
			{
				uint8 mark[kTexelSlot];
				memset(mark, kMark, sizeof(mark));
				untouched[p] = memcmp(y, mark, t.bytes) == 0;
				if (untouched[p])
					memcpy(y, x, t.bytes);
				changed |= !untouched[p];
				drawn.Add(untouched[p] ? "0" : "1");
			}
			changed |= memcmp(x, y, t.bytes) != 0;
			b.Add("\"" + Hex(x, t.bytes) + "\"");
			a.Add("\"" + Hex(y, t.bytes) + "\"");
		}
		if (t.marked)
			WriteTexels(t, untouched, false);
		if (changed)
			(t.slot < 8 ? colour : touched) = true;
		Json v;
		v.Str("target", t.name).Raw("before", t.readBefore ? b.Text() : "null").Raw("after", a.Text());
		if (t.marked)
			v.Raw("drawn", drawn.Text());
		values.Add(v.Text());
	}
	touched = colour || (touched && colourTarget);

	bool flat = false;
	Json json;
	json.Str("type", "draw").Int("draw", m_draws).Flag("first", draw.isFirst).Flag("touched", touched);
	for (int s = 0; s < 3; ++s)
		if (shaders[s])
		{
			SaveShader(shaders[s], s);
			json.Str(kStage[s], ShaderName(shaders[s]));
		}
	json.Int("primitive", static_cast<sint64>(LatteGPUState.contextNew.VGT_PRIMITIVE_TYPE.get_PRIMITIVE_MODE()));
	json.Int("count", draw.guestCount).Int("hostCount", draw.hostIndexType != Renderer::INDEX_TYPE::NONE ? draw.hostIndexCount : draw.guestCount)
		.Int("indexBytes", draw.hostIndexType == Renderer::INDEX_TYPE::NONE ? 0 : draw.hostIndexType == Renderer::INDEX_TYPE::U16 ? 2 : 4)
		.Int("instances", draw.instanceCount).Int("baseVertex", static_cast<sint32>(draw.baseVertex)).Int("baseInstance", draw.baseInstance);
	List targets;
	for (const Target& t : m_targets)
		targets.Add(TargetJson(t).Text());
	json.Raw("targets", targets.Text()).Raw("state", StateJson(shaders[0], flat));
	if (pipeline->rectEmulationGS)
	{
		const std::string source = rectsEmulationGS_source(shaders[0], LatteGPUState.contextNew);
		json.Raw("rectsGlsl", StoreJson(reinterpret_cast<const uint8*>(source.data()), source.size(), false));
	}
	if (LatteGPUState.contextRegister[mmVGT_STRMOUT_EN] != 0)
		json.Flag("streamout", true);

	// the uniform variables: every draw's, each content written once
	List vars;
	for (int s = 0; s < 3; ++s)
	{
		if (!varsSize[s])
			continue;
		LatteDecompilerShader* shader = shaders[s];
		const uint8* cpu = reinterpret_cast<const uint8*>(draw.uniformVars[s]);
		const std::vector<uint8> gpu(Mapped() + kVarsArea + s * kUniformSlot, Mapped() + kVarsArea + s * kUniformSlot + varsSize[s]);
		Json v;
		v.Str("stage", kStage[s]).Int("set", shader->resourceMapping.setIndex).Int("binding", shader->resourceMapping.uniformVarsBufferBindingPoint).Int("size", varsSize[s])
			.Int("remapped", shader->uniform.loc_remapped).Int("registers", shader->uniform.loc_uniformRegister).Int("registerCount", shader->uniform.count_uniformRegister);
		v.Raw("data", StoreJson(gpu.data(), gpu.size(), flat));
		if (memcmp(gpu.data(), cpu, varsSize[s]) != 0)
		{
			++m_mismatches;
			v.Raw("cpu", StoreJson(cpu, varsSize[s], flat)).Raw("cpuDiffers", Differs(gpu, cpu));
		}
		vars.Add(v.Text());
	}
	json.Raw("uniforms", vars.Text());

	bool contents = touched;
	if (contents && Seconds() > kSecondsLimit)
	{
		contents = false;
		Leave("draws' inputs", fmt::format("after {} s", static_cast<int>(kSecondsLimit)));
	}
	uint32 minIndex = 0, maxIndex = draw.guestCount ? draw.guestCount - 1 : 0;
	if (touched)
	{
		++m_touching;
		json.Raw("probes", values.Text());
		if (draw.indices && draw.hostIndexCount)
		{
			const uint32 size = draw.hostIndexType == Renderer::INDEX_TYPE::U16 ? 2 : 4;
			const uint32 count = std::min(draw.hostIndexCount, kBufferLimit / size);
			const std::vector<uint8> indices(draw.indices, draw.indices + static_cast<size_t>(count) * size);
			minIndex = 0xFFFFFFFF;
			maxIndex = 0;
			for (uint32 i = 0; i < count; ++i)
			{
				uint32 v = 0;
				memcpy(&v, indices.data() + static_cast<size_t>(i) * size, size);
				if (v == (size == 2 ? 0xFFFFu : 0xFFFFFFFFu))
					continue; // a strip's restart
				minIndex = std::min(minIndex, v);
				maxIndex = std::max(maxIndex, v);
			}
			minIndex = std::min(minIndex, maxIndex);
			if (contents)
				json.Raw("indices", StoreJson(indices.data(), indices.size(), flat));
			json.Raw("indexRange", fmt::format("[{},{}]", minIndex, maxIndex));
			if (count < draw.hostIndexCount)
				Leave("part of an index buffer", "over 8 MiB");
		}
	}
	json.Raw("vertexBuffers", VertexJson(draw, shaders[0], minIndex, maxIndex, contents, flat));
	List buffers, textures;
	for (int s = 0; s < 3; ++s)
	{
		if (!shaders[s])
			continue;
		// the stages' lists joined: "[a,b]" and "[c]" are "[a,b,c]"
		for (auto& [text, list] : {std::pair<std::string, List*>{UniformBuffersJson(shaders[s], s, contents, flat), &buffers}, {TexturesJson(shaders[s], s, sets[s], contents, flat), &textures}})
			if (text != "[]")
				list->Add(text.substr(1, text.size() - 2));
	}
	json.Raw("uniformBuffers", buffers.Text()).Raw("textures", textures.Text());
	Line(json);
	++m_draws;

	// The submits above left the command buffer's bindings behind: the vertex buffers the sequence's next
	// draw takes as bound are bound again (the pipeline, the indices and the sets it binds itself)
	for (uint32 i = 0; i < Latte::GPU_LIMITS::NUM_VERTEX_BUFFERS; ++i)
	{
		if (m_vertexOffsets[i] == 0xFFFFFFFF)
			continue;
		const VkDeviceSize offset = m_vertexOffsets[i];
		vkCmdBindVertexBuffers(state.currentCommandBuffer, i, 1, &m_r.m_bufferCache, &offset);
		state.currentVertexBinding[i].offset = m_vertexOffsets[i];
	}
}

void CemuPS5DrawCapture::DrawSkipped(uint32 count, const char* why)
{
	Json json;
	json.Str("type", "draw").Int("draw", m_draws).Str("notDrawn", why).Int("count", count);
	LatteDecompilerShader* shaders[3] = {LatteSHRC_GetActiveVertexShader(), LatteSHRC_GetActivePixelShader(), LatteSHRC_GetActiveGeometryShader()};
	for (int s = 0; s < 3; ++s)
		if (shaders[s])
			json.Str(kStage[s], ShaderName(shaders[s]));
	Line(json);
	++m_draws;
	++m_skipped;
}

void CemuPS5DrawCapture::Picture(LatteTextureView* view)
{
	if (!Alive())
		return;
	std::string note;
	auto* texture = static_cast<LatteTextureViewVk*>(view)->GetBaseImage();
	const int id = StoreTexture(texture, view->firstMip, 1, view->firstSlice, 1, false, note);
	Json json;
	json.Str("type", "picture").Int("afterDraw", m_draws).Int("viewVk", static_cast<LatteTextureViewVk*>(view)->GetFormat()).Raw("content", id < 0 ? "null" : std::to_string(id));
	if (!note.empty())
		json.Str("note", note);
	Line(json);
}

// ---------------------------------------------------------------- the frontend's side

namespace ps5::vulkan::drawcapture
{
	std::string Request(std::string& error)
	{
		std::lock_guard lock(s_mutex);
		if (s_asked)
		{
			error = "a capture is already running";
			return {};
		}
		std::error_code ec;
		const fs::path captures = ActiveSettings::GetUserDataPath("dump/captures");
		fs::create_directories(captures, ec);
		for (int n = 1; n < 10000; ++n)
		{
			const fs::path folder = captures / std::to_string(n);
			if (fs::exists(folder, ec))
				continue;
			if (!fs::create_directory(folder, ec) || ec)
				break;
			s_folder = _pathToUtf8(folder);
			s_asked = true;
			s_haveResult = false;
			g_ps5TvPictureHook.store(&OnTvPicture);
			g_ps5FrameEndHook.store(&OnFrameEnd, std::memory_order_release);
			return s_folder;
		}
		error = "the folder " + _pathToUtf8(captures) + "/<n> could not be made";
		return {};
	}

	bool TakeResult(std::string& message, bool& complete)
	{
		std::lock_guard lock(s_mutex);
		if (!s_haveResult)
			return false;
		s_haveResult = false;
		message = s_message;
		complete = s_complete;
		return true;
	}

	void Cancel()
	{
		g_ps5FrameEndHook.store(nullptr);
		g_ps5TvPictureHook.store(nullptr);
		if (s_capture) // the renderer went without its Shutdown
			s_capture->Abandon();
		s_capture.reset();
		std::lock_guard lock(s_mutex);
		s_asked = false;
		s_haveResult = false;
	}
}
