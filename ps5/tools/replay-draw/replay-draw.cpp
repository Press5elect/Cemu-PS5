// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - one draw of a Capture Frame capture, drawn again on the PC's Vulkan driver.
//
//   replay-draw FOLDER
//
// FOLDER is what ps5/tools/read-capture.py --replay writes: draw.txt (one thing a line, its words split by
// spaces; the reader below is the format) and the files it names. read-capture.py also builds this program
// and compares its answer with the console's. The targets are the console's formats and sizes, empty but
// for the probe points, which start with the console's values from before the draw. It prints
//   device NAME
//   samples N               the samples that passed the depth and stencil tests, in the whole target
//   after SLOT HEX x 9      each target's probe points after the draw
//   picture SLOT W H FILE   the whole of a colour target after the draw, raw texels
// or "failed: ..." with exit status 1. REPLAY_VALIDATE=1 turns the Vulkan validation layer on.
#include <vulkan/vulkan.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace
{
	constexpr int kPoints = 9;
	std::string s_folder;

	[[noreturn]] void Fail(const std::string& what)
	{
		std::printf("failed: %s\n", what.c_str());
		std::exit(1);
	}

	void Check(VkResult r, const char* what)
	{
		if (r != VK_SUCCESS)
			Fail(std::string(what) + ": VkResult " + std::to_string(r));
	}

	std::vector<uint8_t> File(const std::string& name)
	{
		std::ifstream f(s_folder + "/" + name, std::ios::binary);
		if (!f)
			Fail("no file " + name);
		return {std::istreambuf_iterator<char>(f), {}};
	}

	struct Target
	{
		uint32_t format = 0, viewFormat = 0, aspect = 0, width = 0, height = 0, bytes = 0;
		std::vector<uint8_t> before;
		int x[kPoints]{}, y[kPoints]{};
	};
	struct Part
	{
		uint32_t mip, slice, y, width, height;
		std::string file;
	};
	struct Image
	{
		uint32_t type = 1, format = 0, width = 1, height = 1, depth = 1, mips = 1, layers = 1, aspect = 1;
		std::vector<Part> parts;
		VkImage image = VK_NULL_HANDLE;
	};
	struct Texture
	{
		uint32_t set, binding;
		int image;
		uint32_t viewType, format, swizzle[4], range[4];
		VkSamplerCreateInfo sampler{};
		float border[4]{};
	};

	VkInstance s_instance;
	VkPhysicalDevice s_physical;
	VkDevice s_device;
	VkQueue s_queue;
	uint32_t s_family = 0;
	VkPhysicalDeviceMemoryProperties s_memory;
	VkCommandBuffer s_cmd;

	VkDeviceMemory Allocate(const VkMemoryRequirements& need, VkMemoryPropertyFlags flags)
	{
		for (uint32_t i = 0; i < s_memory.memoryTypeCount; ++i)
			if ((need.memoryTypeBits >> i & 1) && (s_memory.memoryTypes[i].propertyFlags & flags) == flags)
			{
				const VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr, need.size, i};
				VkDeviceMemory memory;
				Check(vkAllocateMemory(s_device, &info, nullptr, &memory), "vkAllocateMemory");
				return memory;
			}
		Fail("no memory type");
	}

	struct Buffer
	{
		VkBuffer buffer;
		uint8_t* data;
	};
	Buffer MakeBuffer(uint64_t size, VkBufferUsageFlags usage)
	{
		VkBufferCreateInfo info{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
		info.size = std::max<uint64_t>(size, 16);
		info.usage = usage;
		Buffer b{};
		Check(vkCreateBuffer(s_device, &info, nullptr, &b.buffer), "vkCreateBuffer");
		VkMemoryRequirements need;
		vkGetBufferMemoryRequirements(s_device, b.buffer, &need);
		const VkDeviceMemory memory = Allocate(need, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
		Check(vkBindBufferMemory(s_device, b.buffer, memory, 0), "vkBindBufferMemory");
		Check(vkMapMemory(s_device, memory, 0, VK_WHOLE_SIZE, 0, reinterpret_cast<void**>(&b.data)), "vkMapMemory");
		std::memset(b.data, 0, info.size);
		return b;
	}
	Buffer Staging(const std::vector<uint8_t>& bytes, VkBufferUsageFlags usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT, uint64_t at = 0, uint64_t atLeast = 0)
	{
		const Buffer b = MakeBuffer(std::max<uint64_t>(at + bytes.size(), atLeast), usage);
		std::copy(bytes.begin(), bytes.end(), b.data + at);
		return b;
	}

	VkImage MakeImage(const Image& i, VkImageUsageFlags usage)
	{
		VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
		info.imageType = static_cast<VkImageType>(i.type);
		info.format = static_cast<VkFormat>(i.format);
		info.extent = {i.width, i.height, i.depth};
		info.mipLevels = i.mips;
		info.arrayLayers = i.layers;
		info.samples = VK_SAMPLE_COUNT_1_BIT;
		info.usage = usage;
		info.flags = i.aspect == VK_IMAGE_ASPECT_COLOR_BIT ? VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT : 0;
		if (i.type == VK_IMAGE_TYPE_2D && i.width == i.height && i.layers >= 6)
			info.flags |= VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT;
		VkImageFormatProperties can;
		if (vkGetPhysicalDeviceImageFormatProperties(s_physical, info.format, info.imageType, info.tiling, info.usage, info.flags, &can) != VK_SUCCESS)
			Fail("this driver has no VkFormat " + std::to_string(i.format) + " for usage " + std::to_string(usage));
		VkImage image;
		Check(vkCreateImage(s_device, &info, nullptr, &image), "vkCreateImage");
		VkMemoryRequirements need;
		vkGetImageMemoryRequirements(s_device, image, &need);
		Check(vkBindImageMemory(s_device, image, Allocate(need, 0), 0), "vkBindImageMemory");
		return image;
	}

	VkImageView MakeView(VkImage image, uint32_t type, uint32_t format, VkComponentMapping swizzle, VkImageSubresourceRange range)
	{
		VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
		info.image = image;
		info.viewType = static_cast<VkImageViewType>(type);
		info.format = static_cast<VkFormat>(format);
		info.components = swizzle;
		info.subresourceRange = range;
		VkImageView view;
		Check(vkCreateImageView(s_device, &info, nullptr, &view), "vkCreateImageView");
		return view;
	}

	// everything before is done, and seen by everything after
	void Barrier(VkImage image, VkImageAspectFlags aspect, VkImageLayout from, VkImageLayout to)
	{
		VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
		b.srcAccessMask = b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
		b.oldLayout = from;
		b.newLayout = to;
		b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
		b.image = image;
		b.subresourceRange = {aspect, 0, VK_REMAINING_MIP_LEVELS, 0, VK_REMAINING_ARRAY_LAYERS};
		vkCmdPipelineBarrier(s_cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
	}

	bool Has(const std::vector<VkExtensionProperties>& list, const char* name)
	{
		return std::any_of(list.begin(), list.end(), [&](const auto& e) { return std::strcmp(e.extensionName, name) == 0; });
	}

	VkPhysicalDeviceCustomBorderColorFeaturesEXT s_border{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_CUSTOM_BORDER_COLOR_FEATURES_EXT};
	VkPhysicalDeviceDepthClipEnableFeaturesEXT s_clip{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_CLIP_ENABLE_FEATURES_EXT};
	VkPhysicalDeviceVertexAttributeDivisorFeaturesEXT s_divisor{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VERTEX_ATTRIBUTE_DIVISOR_FEATURES_EXT};

	void MakeDevice()
	{
		VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
		app.apiVersion = VK_API_VERSION_1_3;
		VkInstanceCreateInfo info{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
		info.pApplicationInfo = &app;
		const char* layer = "VK_LAYER_KHRONOS_validation";
		if (std::getenv("REPLAY_VALIDATE"))
		{
			info.enabledLayerCount = 1;
			info.ppEnabledLayerNames = &layer;
		}
		Check(vkCreateInstance(&info, nullptr, &s_instance), "vkCreateInstance");
		uint32_t count = 1;
		vkEnumeratePhysicalDevices(s_instance, &count, &s_physical); // the first; VK_ICD_FILENAMES picks another
		if (count == 0)
			Fail("no Vulkan device");
		VkPhysicalDeviceProperties properties;
		vkGetPhysicalDeviceProperties(s_physical, &properties);
		std::printf("device %s\n", properties.deviceName);
		if (properties.apiVersion < VK_API_VERSION_1_3)
			Fail("the driver has no Vulkan 1.3");
		vkGetPhysicalDeviceMemoryProperties(s_physical, &s_memory);
		vkGetPhysicalDeviceQueueFamilyProperties(s_physical, &count, nullptr);
		std::vector<VkQueueFamilyProperties> families(count);
		vkGetPhysicalDeviceQueueFamilyProperties(s_physical, &count, families.data());
		while (s_family < count && !(families[s_family].queueFlags & VK_QUEUE_GRAPHICS_BIT))
			++s_family;
		vkEnumerateDeviceExtensionProperties(s_physical, nullptr, &count, nullptr);
		std::vector<VkExtensionProperties> have(count);
		vkEnumerateDeviceExtensionProperties(s_physical, nullptr, &count, have.data());
		// every feature the driver has
		VkPhysicalDeviceVulkan13Features v13{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES};
		VkPhysicalDeviceVulkan12Features v12{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES, &v13};
		VkPhysicalDeviceVulkan11Features v11{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_1_FEATURES, &v12};
		VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2, &v11};
		std::vector<const char*> extensions;
		auto extension = [&](const char* name, auto& feature) {
			if (!Has(have, name))
				return;
			extensions.push_back(name);
			feature.pNext = v13.pNext;
			v13.pNext = &feature;
		};
		extension(VK_EXT_CUSTOM_BORDER_COLOR_EXTENSION_NAME, s_border);
		extension(VK_EXT_DEPTH_CLIP_ENABLE_EXTENSION_NAME, s_clip);
		extension(VK_EXT_VERTEX_ATTRIBUTE_DIVISOR_EXTENSION_NAME, s_divisor);
		vkGetPhysicalDeviceFeatures2(s_physical, &features);
		const float priority = 1.f;
		VkDeviceQueueCreateInfo queue{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
		queue.queueFamilyIndex = s_family;
		queue.queueCount = 1;
		queue.pQueuePriorities = &priority;
		VkDeviceCreateInfo device{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, &features};
		device.queueCreateInfoCount = 1;
		device.pQueueCreateInfos = &queue;
		device.enabledExtensionCount = static_cast<uint32_t>(extensions.size());
		device.ppEnabledExtensionNames = extensions.data();
		Check(vkCreateDevice(s_physical, &device, nullptr, &s_device), "vkCreateDevice");
		vkGetDeviceQueue(s_device, s_family, 0, &s_queue);
		VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
		pool.queueFamilyIndex = s_family;
		VkCommandPool commands;
		Check(vkCreateCommandPool(s_device, &pool, nullptr, &commands), "vkCreateCommandPool");
		VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, commands, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
		Check(vkAllocateCommandBuffers(s_device, &allocate, &s_cmd), "vkAllocateCommandBuffers");
	}
}

int main(int argc, char** argv)
{
	if (argc != 2)
	{
		std::fprintf(stderr, "usage: replay-draw FOLDER (made by ps5/tools/read-capture.py --replay)\n");
		return 2;
	}
	s_folder = argv[1];
	MakeDevice();

	// ------------------------------------------------ draw.txt
	uint32_t extent[2]{1, 1}, topology = 0, restart = 0, indexBytes = 0, count = 0, instances = 1, baseInstance = 0;
	int32_t baseVertex = 0;
	Buffer index{};
	std::map<int, Target> targets;
	std::map<int, Image> images;
	std::vector<Texture> textures;
	std::map<std::string, std::string> shaders;
	std::vector<VkVertexInputAttributeDescription> attributes;
	std::vector<VkVertexInputBindingDescription> bindings;
	std::vector<VkVertexInputBindingDivisorDescriptionEXT> divisors;
	std::map<uint32_t, Buffer> vertexBuffers;
	std::vector<std::pair<std::pair<uint32_t, uint32_t>, Buffer>> uniforms;
	std::vector<VkPipelineColorBlendAttachmentState> blends;
	VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
	VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
	raster.lineWidth = 1.f;
	VkPipelineRasterizationDepthClipStateCreateInfoEXT clip{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_DEPTH_CLIP_STATE_CREATE_INFO_EXT};
	VkPipelineDepthStencilStateCreateInfo depth{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
	VkViewport viewport{};
	VkRect2D scissor{};

	std::ifstream text(s_folder + "/draw.txt");
	if (!text)
		Fail("no draw.txt");
	for (std::string line; std::getline(text, line);)
	{
		std::istringstream in(line);
		std::string what;
		in >> what;
		auto u = [&] { long long v = 0; in >> v; return static_cast<uint32_t>(v); };
		auto f = [&] { std::string v; in >> v; return std::strtof(v.c_str(), nullptr); }; // nan and inf too
		auto word = [&] { std::string v; in >> v; return v; };
		if (what == "extent")
			extent[0] = u(), extent[1] = u();
		else if (what == "shader")
		{
			const std::string stage = word();
			shaders[stage] = word();
		}
		else if (what == "target")
		{
			Target& t = targets[static_cast<int>(u())];
			t.format = u(), t.viewFormat = u(), t.aspect = u(), t.width = u(), t.height = u(), t.bytes = u();
			for (int p = 0; p < kPoints; ++p)
				t.x[p] = static_cast<int>(u()), t.y[p] = static_cast<int>(u());
			if (const std::string file = word(); file != "-")
				t.before = File(file);
		}
		else if (what == "attribute")
		{
			VkVertexInputAttributeDescription a{};
			a.location = u(), a.binding = u(), a.format = static_cast<VkFormat>(u()), a.offset = u();
			attributes.push_back(a);
		}
		else if (what == "binding")
		{
			VkVertexInputBindingDescription b{};
			b.binding = u(), b.stride = u(), b.inputRate = static_cast<VkVertexInputRate>(u());
			bindings.push_back(b);
		}
		else if (what == "divisor")
		{
			VkVertexInputBindingDivisorDescriptionEXT d{};
			d.binding = u(), d.divisor = u();
			divisors.push_back(d);
		}
		else if (what == "vertices")
		{
			const uint32_t binding = u(), first = u();
			vertexBuffers[binding] = Staging(File(word()), VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, first);
		}
		else if (what == "indices")
		{
			indexBytes = u();
			index = Staging(File(word()), VK_BUFFER_USAGE_INDEX_BUFFER_BIT);
		}
		else if (what == "draw")
			count = u(), instances = u(), baseVertex = static_cast<int32_t>(u()), baseInstance = u();
		else if (what == "topology")
			topology = u(), restart = u();
		else if (what == "raster")
		{
			raster.rasterizerDiscardEnable = u(), raster.depthClampEnable = u(), clip.depthClipEnable = u();
			raster.cullMode = u(), raster.frontFace = static_cast<VkFrontFace>(u());
			raster.depthBiasEnable = u(), raster.depthBiasConstantFactor = f(), raster.depthBiasClamp = f(), raster.depthBiasSlopeFactor = f();
		}
		else if (what == "blend")
		{
			VkPipelineColorBlendAttachmentState b{};
			b.blendEnable = u();
			b.srcColorBlendFactor = static_cast<VkBlendFactor>(u()), b.dstColorBlendFactor = static_cast<VkBlendFactor>(u()), b.colorBlendOp = static_cast<VkBlendOp>(u());
			b.srcAlphaBlendFactor = static_cast<VkBlendFactor>(u()), b.dstAlphaBlendFactor = static_cast<VkBlendFactor>(u()), b.alphaBlendOp = static_cast<VkBlendOp>(u());
			b.colorWriteMask = u();
			blends.push_back(b);
		}
		else if (what == "logic")
			blend.logicOpEnable = u(), blend.logicOp = static_cast<VkLogicOp>(u());
		else if (what == "blendconstants")
			for (float& v : blend.blendConstants)
				v = f();
		else if (what == "depth")
			depth.depthTestEnable = u(), depth.depthWriteEnable = u(), depth.depthCompareOp = static_cast<VkCompareOp>(u()), depth.stencilTestEnable = u();
		else if (what == "stencil")
		{
			VkStencilOpState& s = word() == "front" ? depth.front : depth.back;
			s.failOp = static_cast<VkStencilOp>(u()), s.passOp = static_cast<VkStencilOp>(u()), s.depthFailOp = static_cast<VkStencilOp>(u());
			s.compareOp = static_cast<VkCompareOp>(u()), s.compareMask = u(), s.writeMask = u(), s.reference = u();
		}
		else if (what == "viewport")
			viewport.x = f(), viewport.y = f(), viewport.width = f(), viewport.height = f(), viewport.minDepth = f(), viewport.maxDepth = f();
		else if (what == "scissor")
			scissor.offset.x = static_cast<int32_t>(u()), scissor.offset.y = static_cast<int32_t>(u()), scissor.extent.width = u(), scissor.extent.height = u();
		else if (what == "uniform")
		{
			const uint32_t set = u(), binding = u();
			// the shader may declare more than the game gave: zeros after it
			uniforms.push_back({{set, binding}, Staging(File(word()), VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT, 0, 65536)});
		}
		else if (what == "image")
		{
			Image& i = images[static_cast<int>(u())];
			i.type = u(), i.format = u(), i.width = u(), i.height = u(), i.depth = u(), i.mips = u(), i.layers = u(), i.aspect = u();
		}
		else if (what == "part")
		{
			Image& i = images[static_cast<int>(u())];
			Part p{};
			p.mip = u(), p.slice = u(), p.y = u(), p.width = u(), p.height = u(), p.file = word();
			i.parts.push_back(p);
		}
		else if (what == "texture")
		{
			Texture t{};
			t.set = u(), t.binding = u(), t.image = static_cast<int>(u()), t.viewType = u(), t.format = u();
			for (uint32_t& v : t.swizzle)
				v = u();
			for (uint32_t& v : t.range)
				v = u();
			VkSamplerCreateInfo& s = t.sampler;
			s.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
			s.magFilter = static_cast<VkFilter>(u()), s.minFilter = static_cast<VkFilter>(u()), s.mipmapMode = static_cast<VkSamplerMipmapMode>(u());
			s.addressModeU = static_cast<VkSamplerAddressMode>(u()), s.addressModeV = static_cast<VkSamplerAddressMode>(u()), s.addressModeW = static_cast<VkSamplerAddressMode>(u());
			s.mipLodBias = f(), s.anisotropyEnable = u(), s.maxAnisotropy = f(), s.compareEnable = u(), s.compareOp = static_cast<VkCompareOp>(u());
			s.minLod = f(), s.maxLod = f(), s.borderColor = static_cast<VkBorderColor>(u());
			for (float& v : t.border)
				v = f();
			textures.push_back(t);
		}
		else if (!what.empty())
			Fail("draw.txt: not known: " + what);
	}
	if (!clip.depthClipEnable && !s_clip.depthClipEnable)
		clip.depthClipEnable = 1;
	if (s_clip.depthClipEnable)
		raster.pNext = &clip;

	// ------------------------------------------------ images and descriptors
	VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
	begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
	Check(vkBeginCommandBuffer(s_cmd, &begin), "vkBeginCommandBuffer");
	for (auto& [id, i] : images)
	{
		i.image = MakeImage(i, VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);
		const VkImageAspectFlags whole = i.format >= VK_FORMAT_D16_UNORM_S8_UINT && i.format <= VK_FORMAT_D32_SFLOAT_S8_UINT ? i.aspect | VK_IMAGE_ASPECT_STENCIL_BIT : i.aspect;
		Barrier(i.image, whole, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
		for (const Part& p : i.parts)
		{
			VkBufferImageCopy region{};
			region.imageSubresource = {i.aspect, p.mip, i.type == VK_IMAGE_TYPE_3D ? 0 : p.slice, 1};
			region.imageOffset = {0, static_cast<int32_t>(p.y), i.type == VK_IMAGE_TYPE_3D ? static_cast<int32_t>(p.slice) : 0};
			region.imageExtent = {p.width, p.height, 1};
			vkCmdCopyBufferToImage(s_cmd, Staging(File(p.file)).buffer, i.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
		}
		Barrier(i.image, whole, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
	}
	const VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 256}, {VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 256}};
	VkDescriptorPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
	poolInfo.maxSets = 3;
	poolInfo.poolSizeCount = 2;
	poolInfo.pPoolSizes = sizes;
	VkDescriptorPool pool;
	Check(vkCreateDescriptorPool(s_device, &poolInfo, nullptr, &pool), "vkCreateDescriptorPool");
	VkDescriptorSetLayout setLayouts[3];
	VkDescriptorSet sets[3];
	for (uint32_t s = 0; s < 3; ++s) // 0: vertex, 1: pixel, 2: geometry shader
	{
		std::vector<VkDescriptorSetLayoutBinding> list;
		for (const auto& [place, buffer] : uniforms)
			if (place.first == s)
				list.push_back({place.second, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_ALL_GRAPHICS, nullptr});
		for (const Texture& t : textures)
			if (t.set == s)
				list.push_back({t.binding, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_ALL_GRAPHICS, nullptr});
		VkDescriptorSetLayoutCreateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
		info.bindingCount = static_cast<uint32_t>(list.size());
		info.pBindings = list.data();
		Check(vkCreateDescriptorSetLayout(s_device, &info, nullptr, &setLayouts[s]), "vkCreateDescriptorSetLayout");
		const VkDescriptorSetAllocateInfo allocate{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO, nullptr, pool, 1, &setLayouts[s]};
		Check(vkAllocateDescriptorSets(s_device, &allocate, &sets[s]), "vkAllocateDescriptorSets");
	}
	for (const auto& [place, buffer] : uniforms)
	{
		const VkDescriptorBufferInfo info{buffer.buffer, 0, VK_WHOLE_SIZE};
		VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, sets[place.first], place.second, 0, 1, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER};
		write.pBufferInfo = &info;
		vkUpdateDescriptorSets(s_device, 1, &write, 0, nullptr);
	}
	for (Texture& t : textures)
	{
		const Image& i = images.at(t.image);
		VkSamplerCustomBorderColorCreateInfoEXT border{VK_STRUCTURE_TYPE_SAMPLER_CUSTOM_BORDER_COLOR_CREATE_INFO_EXT};
		if (t.sampler.borderColor == VK_BORDER_COLOR_FLOAT_CUSTOM_EXT)
		{
			std::copy(t.border, t.border + 4, border.customBorderColor.float32);
			if (s_border.customBorderColors)
				t.sampler.pNext = &border;
			else
				t.sampler.borderColor = VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK;
		}
		VkDescriptorImageInfo info{};
		Check(vkCreateSampler(s_device, &t.sampler, nullptr, &info.sampler), "vkCreateSampler");
		info.imageView = MakeView(i.image, t.viewType, t.format,
			{static_cast<VkComponentSwizzle>(t.swizzle[0]), static_cast<VkComponentSwizzle>(t.swizzle[1]), static_cast<VkComponentSwizzle>(t.swizzle[2]), static_cast<VkComponentSwizzle>(t.swizzle[3])},
			{i.aspect, t.range[0], t.range[1], t.range[2], t.range[3]});
		info.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
		VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET, nullptr, sets[t.set], t.binding, 0, 1, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, &info};
		vkUpdateDescriptorSets(s_device, 1, &write, 0, nullptr);
	}

	// ------------------------------------------------ targets
	std::map<int, VkImage> targetImage; // stencil shares depth's
	auto wholeAspect = [&](int slot, const Target& t) {
		VkImageAspectFlags aspect = t.aspect;
		if (slot >= 8 && targets.count(9))
			aspect = VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT;
		return aspect;
	};
	uint32_t colours = 0;
	for (const auto& [slot, t] : targets)
	{
		if (slot == 9 && targetImage.count(8))
			targetImage[9] = targetImage[8];
		else
		{
			Image i;
			i.format = t.format, i.width = t.width, i.height = t.height, i.aspect = t.aspect;
			targetImage[slot] = MakeImage(i, VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT |
				(slot < 8 ? VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT : VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT));
			const VkImageAspectFlags aspect = wholeAspect(slot, t);
			const VkImageSubresourceRange all{aspect, 0, 1, 0, 1};
			Barrier(targetImage[slot], aspect, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
			const VkClearColorValue black{};
			const VkClearDepthStencilValue zero{};
			if (slot < 8)
				vkCmdClearColorImage(s_cmd, targetImage[slot], VK_IMAGE_LAYOUT_GENERAL, &black, 1, &all);
			else
				vkCmdClearDepthStencilImage(s_cmd, targetImage[slot], VK_IMAGE_LAYOUT_GENERAL, &zero, 1, &all);
			Barrier(targetImage[slot], aspect, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);
		}
		if (slot < 8)
			colours = static_cast<uint32_t>(slot) + 1;
		VkBufferImageCopy regions[kPoints]{};
		for (int p = 0; p < kPoints; ++p)
		{
			regions[p].bufferOffset = p * 16;
			regions[p].imageSubresource = {t.aspect, 0, 0, 1};
			regions[p].imageOffset = {t.x[p], t.y[p], 0};
			regions[p].imageExtent = {1, 1, 1};
		}
		if (!t.before.empty())
			for (const VkBufferImageCopy& region : regions) // one by one: two points can be one texel of a small target
				vkCmdCopyBufferToImage(s_cmd, Staging(t.before).buffer, targetImage[slot], VK_IMAGE_LAYOUT_GENERAL, 1, &region);
		const VkImageAspectFlags aspect = wholeAspect(slot, t);
		Barrier(targetImage[slot], aspect, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);
	}

	// ------------------------------------------------ the pipeline
	VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
	layoutInfo.setLayoutCount = 3;
	layoutInfo.pSetLayouts = setLayouts;
	VkPipelineLayout layout;
	Check(vkCreatePipelineLayout(s_device, &layoutInfo, nullptr, &layout), "vkCreatePipelineLayout");
	std::vector<VkPipelineShaderStageCreateInfo> stages;
	for (const auto& [stage, file] : shaders)
	{
		const std::vector<uint8_t> code = File(file);
		VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
		info.codeSize = code.size();
		info.pCode = reinterpret_cast<const uint32_t*>(code.data());
		VkPipelineShaderStageCreateInfo s{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
		s.stage = stage == "vs" ? VK_SHADER_STAGE_VERTEX_BIT : stage == "ps" ? VK_SHADER_STAGE_FRAGMENT_BIT : VK_SHADER_STAGE_GEOMETRY_BIT;
		s.pName = "main";
		Check(vkCreateShaderModule(s_device, &info, nullptr, &s.module), "vkCreateShaderModule");
		stages.push_back(s);
	}
	VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
	vertexInput.vertexAttributeDescriptionCount = static_cast<uint32_t>(attributes.size());
	vertexInput.pVertexAttributeDescriptions = attributes.data();
	vertexInput.vertexBindingDescriptionCount = static_cast<uint32_t>(bindings.size());
	vertexInput.pVertexBindingDescriptions = bindings.data();
	VkPipelineVertexInputDivisorStateCreateInfoEXT divisorState{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_DIVISOR_STATE_CREATE_INFO_EXT};
	divisorState.vertexBindingDivisorCount = static_cast<uint32_t>(divisors.size());
	divisorState.pVertexBindingDivisors = divisors.data();
	if (!divisors.empty())
	{
		if (!s_divisor.vertexAttributeInstanceRateDivisor)
			Fail("the driver has no vertex attribute divisor");
		vertexInput.pNext = &divisorState;
	}
	VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
	assembly.topology = static_cast<VkPrimitiveTopology>(topology);
	assembly.primitiveRestartEnable = restart;
	VkPipelineViewportStateCreateInfo view{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
	view.viewportCount = view.scissorCount = 1;
	view.pViewports = &viewport;
	view.pScissors = &scissor;
	VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
	samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
	blends.resize(colours); // a target Cemu has no blend state for writes nothing
	blend.attachmentCount = colours;
	blend.pAttachments = blends.data();
	std::vector<VkFormat> formats(colours, VK_FORMAT_UNDEFINED);
	VkPipelineRenderingCreateInfo rendering{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO};
	std::vector<VkRenderingAttachmentInfo> attachments(colours, {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO});
	VkRenderingAttachmentInfo depthAttachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO}, stencilAttachment = depthAttachment;
	for (const auto& [slot, t] : targets)
	{
		const VkImageAspectFlags aspect = wholeAspect(slot, t);
		VkRenderingAttachmentInfo& a = slot < 8 ? attachments[slot] : slot == 8 ? depthAttachment : stencilAttachment;
		a.imageView = MakeView(targetImage[slot], VK_IMAGE_VIEW_TYPE_2D, slot < 8 ? t.viewFormat : t.format, {}, {aspect, 0, 1, 0, 1});
		a.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
		a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
		a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
		if (slot < 8)
			formats[slot] = static_cast<VkFormat>(t.viewFormat);
		else
			(slot == 8 ? rendering.depthAttachmentFormat : rendering.stencilAttachmentFormat) = static_cast<VkFormat>(t.format);
	}
	rendering.colorAttachmentCount = colours;
	rendering.pColorAttachmentFormats = formats.data();
	VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, &rendering};
	info.stageCount = static_cast<uint32_t>(stages.size());
	info.pStages = stages.data();
	info.pVertexInputState = &vertexInput;
	info.pInputAssemblyState = &assembly;
	info.pViewportState = &view;
	info.pRasterizationState = &raster;
	info.pMultisampleState = &samples;
	info.pDepthStencilState = &depth;
	info.pColorBlendState = &blend;
	info.layout = layout;
	VkPipeline pipeline;
	Check(vkCreateGraphicsPipelines(s_device, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline), "vkCreateGraphicsPipelines");

	// ------------------------------------------------ the draw
	VkQueryPoolCreateInfo queryInfo{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
	queryInfo.queryType = VK_QUERY_TYPE_OCCLUSION;
	queryInfo.queryCount = 1;
	VkQueryPool query;
	Check(vkCreateQueryPool(s_device, &queryInfo, nullptr, &query), "vkCreateQueryPool");
	vkCmdResetQueryPool(s_cmd, query, 0, 1);
	VkRenderingInfo pass{VK_STRUCTURE_TYPE_RENDERING_INFO};
	pass.renderArea = {{0, 0}, {extent[0], extent[1]}};
	pass.layerCount = 1;
	pass.colorAttachmentCount = colours;
	pass.pColorAttachments = attachments.data();
	pass.pDepthAttachment = depthAttachment.imageView ? &depthAttachment : nullptr;
	pass.pStencilAttachment = stencilAttachment.imageView ? &stencilAttachment : nullptr;
	vkCmdBeginRendering(s_cmd, &pass);
	vkCmdBindPipeline(s_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
	vkCmdBindDescriptorSets(s_cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, layout, 0, 3, sets, 0, nullptr);
	for (const VkVertexInputBindingDescription& b : bindings)
	{
		if (!vertexBuffers.count(b.binding))
			vertexBuffers[b.binding] = MakeBuffer(1 << 20, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT); // none was bound: zeros
		const VkDeviceSize zero = 0;
		vkCmdBindVertexBuffers(s_cmd, b.binding, 1, &vertexBuffers[b.binding].buffer, &zero);
	}
	vkCmdBeginQuery(s_cmd, query, 0, VK_QUERY_CONTROL_PRECISE_BIT);
	if (indexBytes)
	{
		vkCmdBindIndexBuffer(s_cmd, index.buffer, 0, indexBytes == 2 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
		vkCmdDrawIndexed(s_cmd, count, instances, 0, baseVertex, baseInstance);
	}
	else
		vkCmdDraw(s_cmd, count, instances, static_cast<uint32_t>(baseVertex), baseInstance);
	vkCmdEndQuery(s_cmd, query, 0);
	vkCmdEndRendering(s_cmd);

	std::map<int, Buffer> after;
	for (const auto& [slot, t] : targets)
	{
		const VkImageAspectFlags aspect = wholeAspect(slot, t);
		Barrier(targetImage[slot], aspect, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL);
		after[slot] = MakeBuffer(static_cast<uint64_t>(t.width) * t.height * t.bytes, VK_BUFFER_USAGE_TRANSFER_DST_BIT);
		VkBufferImageCopy region{};
		region.imageSubresource = {t.aspect, 0, 0, 1};
		region.imageExtent = {t.width, t.height, 1};
		vkCmdCopyImageToBuffer(s_cmd, targetImage[slot], VK_IMAGE_LAYOUT_GENERAL, after[slot].buffer, 1, &region);
	}
	VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER, nullptr, VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_HOST_READ_BIT};
	vkCmdPipelineBarrier(s_cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &host, 0, nullptr, 0, nullptr);
	Check(vkEndCommandBuffer(s_cmd), "vkEndCommandBuffer");
	VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
	submit.commandBufferCount = 1;
	submit.pCommandBuffers = &s_cmd;
	Check(vkQueueSubmit(s_queue, 1, &submit, VK_NULL_HANDLE), "vkQueueSubmit");
	Check(vkQueueWaitIdle(s_queue), "vkQueueWaitIdle");
	uint64_t passed = 0;
	vkGetQueryPoolResults(s_device, query, 0, 1, sizeof(passed), &passed, sizeof(passed), VK_QUERY_RESULT_64_BIT | VK_QUERY_RESULT_WAIT_BIT);
	std::printf("samples %llu\n", static_cast<unsigned long long>(passed));
	for (const auto& [slot, t] : targets)
	{
		std::printf("after %d", slot);
		for (int p = 0; p < kPoints; ++p)
		{
			std::printf(" ");
			const uint8_t* texel = after[slot].data + (static_cast<uint64_t>(t.y[p]) * t.width + t.x[p]) * t.bytes;
			for (uint32_t b = 0; b < t.bytes; ++b)
				std::printf("%02x", texel[b]);
		}
		std::printf("\n");
		if (slot >= 8)
			continue;
		const std::string name = "replay-color" + std::to_string(slot) + ".bin";
		std::ofstream(s_folder + "/" + name, std::ios::binary).write(reinterpret_cast<const char*>(after[slot].data), static_cast<std::streamsize>(static_cast<uint64_t>(t.width) * t.height * t.bytes));
		std::printf("picture %d %u %u %s\n", slot, t.width, t.height, name.c_str());
	}
	std::fflush(stdout);
	std::_Exit(0); // the process's end frees the rest
}
