// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the capability dump. See CapabilityDump.h.

#include "vulkan/CapabilityDump.h"

#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanRenderer.h"

#include "diag/bootlog.h"
#include "vulkan/Display.h"
#include "vulkan/Refresh.h"
#include "vulkan/RendererAccess.h"

#include "cemu_ps5_identity.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

uint32_t GetPhysicalCoreCount(); // util/helpers/helpers.cpp (its PS5: hunk)
uint32_t PS5_StartCompileThreads();

namespace
{
	class Text
	{
	public:
		void Line(const char* format, ...) __attribute__((format(printf, 2, 3)))
		{
			char line[512];
			va_list args;
			va_start(args, format);
			std::vsnprintf(line, sizeof(line), format, args);
			va_end(args);
			m_text += line;
			m_text += '\n';
		}
		void Section(const char* name)
		{
			if (!m_text.empty())
				m_text += '\n';
			m_text += "[";
			m_text += name;
			m_text += "]\n";
		}
		const std::string& Get() const { return m_text; }

	private:
		std::string m_text;
	};

	const char* YesNo(bool v)
	{
		return v ? "yes" : "no";
	}

	bool Has(const std::vector<VkExtensionProperties>& list, const char* name)
	{
		return std::any_of(list.begin(), list.end(), [&](const VkExtensionProperties& e) { return std::strcmp(e.extensionName, name) == 0; });
	}

	void Extensions(Text& t, const std::vector<VkExtensionProperties>& list)
	{
		std::vector<std::string> names;
		for (const VkExtensionProperties& e : list)
			names.push_back(std::string(e.extensionName) + " (spec " + std::to_string(e.specVersion) + ")");
		std::sort(names.begin(), names.end());
		for (const std::string& n : names)
			t.Line("%s", n.c_str());
	}

	std::string FormatFeatures(VkFormatFeatureFlags f)
	{
		std::string out;
		auto add = [&](VkFormatFeatureFlags bit, const char* name) {
			if (f & bit)
			{
				if (!out.empty())
					out += ' ';
				out += name;
			}
		};
		add(VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT, "sampled");
		add(VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT, "linear-filter");
		add(VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT, "color-attachment");
		add(VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT, "depth-stencil-attachment");
		add(VK_FORMAT_FEATURE_TRANSFER_SRC_BIT, "transfer-src");
		add(VK_FORMAT_FEATURE_TRANSFER_DST_BIT, "transfer-dst");
		add(VK_FORMAT_FEATURE_BLIT_SRC_BIT, "blit-src");
		add(VK_FORMAT_FEATURE_BLIT_DST_BIT, "blit-dst");
		return out.empty() ? "none" : out;
	}

	const char* PresentModeName(VkPresentModeKHR m)
	{
		switch (m)
		{
		case VK_PRESENT_MODE_IMMEDIATE_KHR: return "immediate";
		case VK_PRESENT_MODE_MAILBOX_KHR: return "mailbox";
		case VK_PRESENT_MODE_FIFO_KHR: return "fifo";
		case VK_PRESENT_MODE_FIFO_RELAXED_KHR: return "fifo-relaxed";
		default: return "other";
		}
	}

	std::string Build(VulkanRenderer& renderer)
	{
		const VkInstance instance = renderer.GetVkInstance();
		const VkPhysicalDevice device = renderer.GetPhysicalDevice();
		Text t;
		t.Line("Cemu-PS5 capability dump (Debug > Capability Dump); ps5/docs/FEASIBILITY.md 3.1");
		t.Line("build: %s", CEMU_PS5_BUILD_IDENTITY);
		t.Line("driver: RADV, PS5_Mesa tree %s (archive sha256 %s)", CEMU_PS5_PIN_MESA, CEMU_PS5_RADV_SHA256);

		// --- the device
		VkPhysicalDeviceDriverProperties driver{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DRIVER_PROPERTIES};
		VkPhysicalDeviceVertexAttributeDivisorPropertiesKHR divisorProps{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_ATTRIBUTE_DIVISOR_PROPERTIES_KHR};
		driver.pNext = &divisorProps;
		VkPhysicalDeviceProperties2 props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
		props.pNext = &driver;
		vkGetPhysicalDeviceProperties2(device, &props);
		const VkPhysicalDeviceProperties& p = props.properties;
		t.Section("device");
		t.Line("name: %s", p.deviceName);
		t.Line("vendor 0x%04x, device 0x%04x, type %d", p.vendorID, p.deviceID, static_cast<int>(p.deviceType));
		t.Line("Vulkan %u.%u.%u", VK_API_VERSION_MAJOR(p.apiVersion), VK_API_VERSION_MINOR(p.apiVersion), VK_API_VERSION_PATCH(p.apiVersion));
		t.Line("driver: %s (%s), version 0x%08x, conformance %u.%u.%u.%u", driver.driverName, driver.driverInfo, p.driverVersion,
			   driver.conformanceVersion.major, driver.conformanceVersion.minor, driver.conformanceVersion.subminor,
			   driver.conformanceVersion.patch);
		t.Line("Cemu's renderer: %s", renderer.GetDeviceName().c_str());

		// --- extensions
		uint32_t count = 0;
		vkEnumerateInstanceExtensionProperties(nullptr, &count, nullptr);
		std::vector<VkExtensionProperties> instanceExtensions(count);
		vkEnumerateInstanceExtensionProperties(nullptr, &count, instanceExtensions.data());
		instanceExtensions.resize(count);
		count = 0;
		vkEnumerateDeviceExtensionProperties(device, nullptr, &count, nullptr);
		std::vector<VkExtensionProperties> deviceExtensions(count);
		vkEnumerateDeviceExtensionProperties(device, nullptr, &count, deviceExtensions.data());
		deviceExtensions.resize(count);

		t.Section("extensions Cemu needs or uses (FEASIBILITY 3.1)");
		struct Wanted
		{
			const char* name;
			bool instance;
			const char* role;
		};
		const Wanted wanted[] = {
			{VK_KHR_SURFACE_EXTENSION_NAME, true, "required"},
			{VK_KHR_DISPLAY_EXTENSION_NAME, true, "required on the console (the display)"},
			{VK_KHR_SWAPCHAIN_EXTENSION_NAME, false, "required"},
			{VK_KHR_SAMPLER_MIRROR_CLAMP_TO_EDGE_EXTENSION_NAME, false, "required"},
			{VK_EXT_PIPELINE_CREATION_CACHE_CONTROL_EXTENSION_NAME, false, "used: asynchronous pipeline compiles"},
			{VK_KHR_PRESENT_WAIT_EXTENSION_NAME, false, "used with present_id: limits queued presents"},
			{VK_KHR_PRESENT_ID_EXTENSION_NAME, false, "used with present_wait"},
			{VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME, false, "used: arbitrary border colours"},
			{VK_EXT_PIPELINE_ROBUSTNESS_EXTENSION_NAME, false, "used: else robustBufferAccess for every pipeline"},
			{VK_KHR_VERTEX_ATTRIBUTE_DIVISOR_EXTENSION_NAME, false, "used: instanced attributes"},
			{VK_EXT_DEPTH_CLIP_ENABLE_EXTENSION_NAME, false, "used"},
			{VK_EXT_DEPTH_RANGE_UNRESTRICTED_EXTENSION_NAME, false, "used"},
			{VK_KHR_SHADER_FLOAT_CONTROLS_EXTENSION_NAME, false, "used: rounding mode"},
			{VK_EXT_ATTACHMENT_FEEDBACK_LOOP_LAYOUT_EXTENSION_NAME, false, "used"},
			{VK_EXT_ATTACHMENT_FEEDBACK_LOOP_DYNAMIC_STATE_EXTENSION_NAME, false, "used"},
			{VK_KHR_SYNCHRONIZATION_2_EXTENSION_NAME, false, "used"},
			{VK_EXT_TRANSFORM_FEEDBACK_EXTENSION_NAME, false, "not needed: streamout uses vertex-stage storage writes"},
		};
		for (const Wanted& w : wanted)
		{
			const bool there = Has(w.instance ? instanceExtensions : deviceExtensions, w.name);
			t.Line("%s: %s (%s)", w.name, there ? "present" : "MISSING", w.role);
		}

		// --- features
		VkPhysicalDeviceCustomBorderColorFeaturesEXT border{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT};
		VkPhysicalDevicePipelineCreationCacheControlFeaturesEXT cacheControl{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_CREATION_CACHE_CONTROL_FEATURES_EXT};
		VkPhysicalDeviceVertexAttributeDivisorFeaturesKHR divisor{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_ATTRIBUTE_DIVISOR_FEATURES_KHR};
		VkPhysicalDevicePresentWaitFeaturesKHR presentWait{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_WAIT_FEATURES_KHR};
		VkPhysicalDevicePresentIdFeaturesKHR presentId{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_FEATURES_KHR};
		VkPhysicalDevicePipelineRobustnessFeaturesEXT robustness{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PIPELINE_ROBUSTNESS_FEATURES_EXT};
		border.pNext = &cacheControl;
		cacheControl.pNext = &divisor;
		divisor.pNext = &presentWait;
		presentWait.pNext = &presentId;
		presentId.pNext = &robustness;
		VkPhysicalDeviceFeatures2 features2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
		features2.pNext = &border;
		vkGetPhysicalDeviceFeatures2(device, &features2);
		const VkPhysicalDeviceFeatures& f = features2.features;

		t.Section("core features Cemu forces (VulkanRenderer.cpp, the logical device)");
		struct Forced
		{
			const char* name;
			VkBool32 there;
		};
		const Forced forced[] = {
			{"independentBlend", f.independentBlend},	   {"samplerAnisotropy", f.samplerAnisotropy}, {"imageCubeArray", f.imageCubeArray},
			{"occlusionQueryPrecise", f.occlusionQueryPrecise}, {"depthClamp", f.depthClamp},				{"depthBiasClamp", f.depthBiasClamp},
		};
		unsigned forcedMissing = 0;
		for (const Forced& x : forced)
		{
			forcedMissing += x.there ? 0 : 1;
			// The device was made with each of these asked for, so a missing one would have failed it;
			// the decision is recorded either way.
			t.Line("%s: %s; decision: %s", x.name, x.there ? "present" : "MISSING",
				   x.there ? "Cemu forces it, kept as upstream has it"
						   : "Cemu forces it: the device could not be made without it (report it; no fallback exists)");
		}
		t.Line("forced features missing: %u of %zu", forcedMissing, sizeof(forced) / sizeof(forced[0]));

		t.Section("core features Cemu takes when offered");
		t.Line("logicOp: %s; decision: %s", YesNo(f.logicOp), f.logicOp ? "used" : "not used; some rendering issues may occur (Cemu's message)");
		t.Line("geometryShader: %s; decision: %s", YesNo(f.geometryShader), f.geometryShader ? "used" : "not used; games with geometry shaders render wrong");
		t.Line("vertexPipelineStoresAndAtomics: %s; decision: %s (streamout)", YesNo(f.vertexPipelineStoresAndAtomics),
			   f.vertexPipelineStoresAndAtomics ? "used" : "not used; games with streamout render wrong");
		t.Line("robustBufferAccess: %s; decision: %s", YesNo(f.robustBufferAccess),
			   robustness.pipelineRobustness ? "off (VK_EXT_pipeline_robustness instead)" : "on (no VK_EXT_pipeline_robustness)");
		t.Line("customBorderColors: %s, customBorderColorWithoutFormat: %s", YesNo(border.customBorderColors), YesNo(border.customBorderColorWithoutFormat));
		t.Line("pipelineCreationCacheControl: %s", YesNo(cacheControl.pipelineCreationCacheControl));
		t.Line("vertexAttributeInstanceRateDivisor: %s, maxVertexAttribDivisor %u, supportsNonZeroFirstInstance %s",
			   YesNo(divisor.vertexAttributeInstanceRateDivisor), divisorProps.maxVertexAttribDivisor, YesNo(divisorProps.supportsNonZeroFirstInstance));
		t.Line("presentWait: %s, presentId: %s", YesNo(presentWait.presentWait), YesNo(presentId.presentId));
		t.Line("pipelineRobustness: %s", YesNo(robustness.pipelineRobustness));
		t.Line("shaderFloat64: %s, shaderInt64: %s, fillModeNonSolid: %s, wideLines: %s, multiViewport: %s", YesNo(f.shaderFloat64),
			   YesNo(f.shaderInt64), YesNo(f.fillModeNonSolid), YesNo(f.wideLines), YesNo(f.multiViewport));

		t.Section("Cemu's decisions on this device (FeatureControl)");
		std::vector<std::string> decisions;
		CemuPS5RendererAccess::DescribeDecisions(renderer, decisions);
		for (const std::string& d : decisions)
			t.Line("%s", d.c_str());

		// --- formats
		t.Section("formats (optimal tiling)");
		const struct
		{
			VkFormat format;
			const char* name;
		} formats[] = {
			{VK_FORMAT_BC1_RGBA_UNORM_BLOCK, "BC1_RGBA_UNORM"}, {VK_FORMAT_BC1_RGBA_SRGB_BLOCK, "BC1_RGBA_SRGB"},
			{VK_FORMAT_BC2_UNORM_BLOCK, "BC2_UNORM"},			 {VK_FORMAT_BC2_SRGB_BLOCK, "BC2_SRGB"},
			{VK_FORMAT_BC3_UNORM_BLOCK, "BC3_UNORM"},			 {VK_FORMAT_BC3_SRGB_BLOCK, "BC3_SRGB"},
			{VK_FORMAT_BC4_UNORM_BLOCK, "BC4_UNORM"},			 {VK_FORMAT_BC4_SNORM_BLOCK, "BC4_SNORM"},
			{VK_FORMAT_BC5_UNORM_BLOCK, "BC5_UNORM"},			 {VK_FORMAT_BC5_SNORM_BLOCK, "BC5_SNORM"},
			{VK_FORMAT_D24_UNORM_S8_UINT, "D24_UNORM_S8_UINT"}, {VK_FORMAT_D32_SFLOAT_S8_UINT, "D32_SFLOAT_S8_UINT"},
			{VK_FORMAT_D32_SFLOAT, "D32_SFLOAT"},				 {VK_FORMAT_D16_UNORM, "D16_UNORM"},
			{VK_FORMAT_B8G8R8A8_UNORM, "B8G8R8A8_UNORM"},		 {VK_FORMAT_R8G8B8A8_UNORM, "R8G8B8A8_UNORM"},
		};
		for (const auto& fmt : formats)
		{
			VkFormatProperties fp{};
			vkGetPhysicalDeviceFormatProperties(device, fmt.format, &fp);
			t.Line("%s: %s", fmt.name, FormatFeatures(fp.optimalTilingFeatures).c_str());
		}
		t.Line("textureCompressionBC: %s (BC1-5 have no fallback in Cemu)", YesNo(f.textureCompressionBC));

		// --- memory
		VkPhysicalDeviceMemoryProperties memory{};
		vkGetPhysicalDeviceMemoryProperties(device, &memory);
		t.Section("memory");
		for (uint32_t i = 0; i < memory.memoryHeapCount; ++i)
			t.Line("heap %u: %llu MiB%s", i, static_cast<unsigned long long>(memory.memoryHeaps[i].size >> 20),
				   (memory.memoryHeaps[i].flags & VK_MEMORY_HEAP_DEVICE_LOCAL_BIT) ? ", device local" : "");
		for (uint32_t i = 0; i < memory.memoryTypeCount; ++i)
		{
			const VkMemoryPropertyFlags fl = memory.memoryTypes[i].propertyFlags;
			t.Line("type %u: heap %u,%s%s%s%s", i, memory.memoryTypes[i].heapIndex, (fl & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT) ? " device-local" : "",
				   (fl & VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT) ? " host-visible" : "", (fl & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) ? " host-coherent" : "",
				   (fl & VK_MEMORY_PROPERTY_HOST_CACHED_BIT) ? " host-cached" : "");
		}

		t.Section("limits Cemu reads");
		t.Line("maxImageDimension2D %u, maxSamplerAnisotropy %.0f, minUniformBufferOffsetAlignment %llu, nonCoherentAtomSize %llu",
			   p.limits.maxImageDimension2D, p.limits.maxSamplerAnisotropy, static_cast<unsigned long long>(p.limits.minUniformBufferOffsetAlignment),
			   static_cast<unsigned long long>(p.limits.nonCoherentAtomSize));
		t.Line("maxBoundDescriptorSets %u, maxPushConstantsSize %u, maxColorAttachments %u, maxVertexInputAttributes %u",
			   p.limits.maxBoundDescriptorSets, p.limits.maxPushConstantsSize, p.limits.maxColorAttachments, p.limits.maxVertexInputAttributes);

		// --- the display
		t.Section("display");
		char modes[256];
		ps5::vulkan::DescribeModes(instance, device, modes, sizeof(modes));
		t.Line("modes: %s", modes);
		{
			const ps5::vulkan::RefreshReport& rate = ps5::vulkan::Refresh();
			t.Line("refresh rate: 120 Hz %s (%s); declared %s (%s, attribute3 0x%lx); granted %s; surface at %u.%02u Hz; VRR %s; flip rate %d",
				   rate.asked ? "asked for" : "not asked for", rate.why, rate.declared ? "yes" : "no",
				   rate.declaration[0] ? rate.declaration : "no declaration given", rate.attribute3, rate.Granted() ? "yes" : "no",
				   rate.surfaceMillihertz / 1000, (rate.surfaceMillihertz % 1000) / 10, rate.Vrr(), rate.flipRate);
		}
		if (CemuPS5RendererAccess::SwapchainImages(renderer) != 0)
		{
			const SwapchainInfoVk& chain = renderer.GetChainInfo(true);
			VkSurfaceCapabilitiesKHR caps{};
			vkGetPhysicalDeviceSurfaceCapabilitiesKHR(device, chain.m_surface, &caps);
			t.Line("surface: %ux%u, images %u to %u", caps.currentExtent.width, caps.currentExtent.height, caps.minImageCount, caps.maxImageCount);
			count = 0;
			vkGetPhysicalDeviceSurfacePresentModesKHR(device, chain.m_surface, &count, nullptr);
			std::vector<VkPresentModeKHR> presentModes(count);
			vkGetPhysicalDeviceSurfacePresentModesKHR(device, chain.m_surface, &count, presentModes.data());
			std::string list;
			for (uint32_t i = 0; i < count; ++i)
				list += std::string(i ? " " : "") + PresentModeName(presentModes[i]);
			t.Line("present modes: %s", list.c_str());
			count = 0;
			vkGetPhysicalDeviceSurfaceFormatsKHR(device, chain.m_surface, &count, nullptr);
			std::vector<VkSurfaceFormatKHR> surfaceFormats(count);
			vkGetPhysicalDeviceSurfaceFormatsKHR(device, chain.m_surface, &count, surfaceFormats.data());
			list.clear();
			for (uint32_t i = 0; i < count; ++i)
				list += std::string(i ? " " : "") + std::to_string(surfaceFormats[i].format) + "/" + std::to_string(surfaceFormats[i].colorSpace);
			t.Line("surface formats (format/colour space): %s", list.c_str());
			t.Line("swapchain: %zu images, format %d, queued presents at most %llu", chain.m_swapchainImages.size(),
				   static_cast<int>(chain.m_surfaceFormat.format), static_cast<unsigned long long>(chain.m_maxQueued));
		}
		else
			t.Line("swapchain: none");

		// --- the extensions in full
		t.Section("instance extensions");
		Extensions(t, instanceExtensions);
		t.Section("device extensions");
		Extensions(t, deviceExtensions);

		t.Section("threads");
		const uint32_t cores = GetPhysicalCoreCount();
		t.Line("cores counted for the compile pools: %u (the PS5: hunk in util/helpers/helpers.cpp)", cores);
		t.Line("shader compile threads: 2; pipeline compile threads: %u; at a title's start: %u for each",
			   std::min(cores <= 2 ? 1u : 2u + (cores - 3u), 8u), PS5_StartCompileThreads());
		return t.Get();
	}
}

namespace ps5::vulkan
{
	bool WriteCapabilityDump(VulkanRenderer& renderer, const char* titleFolder)
	{
		const std::string text = Build(renderer);
		char path[224];
		std::snprintf(path, sizeof(path), "%s/capabilities.txt", titleFolder);
		// Written only when what it says changed.
		if (FILE* old = std::fopen(path, "rb"))
		{
			std::string current;
			char buffer[4096];
			size_t n;
			while ((n = std::fread(buffer, 1, sizeof(buffer), old)) > 0)
				current.append(buffer, n);
			std::fclose(old);
			if (current == text)
			{
				ps5::bootlog::Line("capability dump: %s is already this driver's (%zu bytes); not written", path, text.size());
				return true;
			}
		}
		FILE* file = std::fopen(path, "wb");
		if (!file)
		{
			ps5::bootlog::Line("capability dump: %s could not be written", path);
			return false;
		}
		const bool ok = std::fwrite(text.data(), 1, text.size(), file) == text.size();
		std::fclose(file);
		ps5::bootlog::Line("capability dump: %s %s (%zu bytes)", path, ok ? "written" : "NOT written completely", text.size());
		return ok;
	}
}
