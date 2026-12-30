// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - draws with a geometry shader that runs as compute, recorded and submitted to a GPU that does
// nothing (Mesa's drm shim). check-index-wait.py reads the command stream the driver prints (RADV_DEBUG=dumpibs):
//   index_wait_test direct|list|restart|indirect VERT.spv GEOM.spv FRAG.spv [store|stored]
// store: only makes the pipeline, for the driver's shader cache; stored: the pipeline must come from there.
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vulkan/vulkan.h>

#define VK(call) do { VkResult r_ = (call); if (r_ != VK_SUCCESS) { fprintf(stderr, "%s: %d\n", #call, r_); return 1; } } while (0)

static VkDevice dev;
static VkPhysicalDevice phys;

static VkShaderModule load(const char* path)
{
	FILE* f = fopen(path, "rb");
	if (!f)
		exit(1);
	static uint32_t words[65536];
	const size_t size = fread(words, 1, sizeof(words), f);
	fclose(f);
	const VkShaderModuleCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO, .codeSize = size, .pCode = words};
	VkShaderModule m = VK_NULL_HANDLE;
	if (vkCreateShaderModule(dev, &ci, NULL, &m) != VK_SUCCESS)
		exit(1);
	return m;
}

static VkDeviceMemory memory(VkMemoryRequirements need)
{
	const VkMemoryAllocateInfo ai = {.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, .allocationSize = need.size,
									 .memoryTypeIndex = (uint32_t)__builtin_ctz(need.memoryTypeBits)};
	VkDeviceMemory m = VK_NULL_HANDLE;
	if (vkAllocateMemory(dev, &ai, NULL, &m) != VK_SUCCESS)
		exit(1);
	return m;
}

int main(int argc, char** argv)
{
	if (argc != 5 && argc != 6)
		return 2;
	const int store = argc == 6 && !strcmp(argv[5], "store"), stored = argc == 6 && !strcmp(argv[5], "stored");
	const char* kind = argv[1];
	const int restart = !strcmp(kind, "restart"), indirect = !strcmp(kind, "indirect"), list = !strcmp(kind, "list");

	const VkApplicationInfo app = {.sType = VK_STRUCTURE_TYPE_APPLICATION_INFO, .apiVersion = VK_API_VERSION_1_3};
	const VkInstanceCreateInfo ici = {.sType = VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, .pApplicationInfo = &app};
	VkInstance inst;
	VK(vkCreateInstance(&ici, NULL, &inst));
	uint32_t count = 1;
	vkEnumeratePhysicalDevices(inst, &count, &phys);
	if (!count)
		return 1;
	const float prio = 1.f;
	const VkDeviceQueueCreateInfo qci = {.sType = VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, .queueCount = 1, .pQueuePriorities = &prio};
	const VkPhysicalDeviceVulkan13Features f13 = {.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_3_FEATURES, .dynamicRendering = VK_TRUE,
												  .pipelineCreationCacheControl = VK_TRUE};
	const VkDeviceCreateInfo dci = {.sType = VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, .pNext = &f13, .queueCreateInfoCount = 1,
									.pQueueCreateInfos = &qci, .pEnabledFeatures = &(VkPhysicalDeviceFeatures){.geometryShader = VK_TRUE}};
	VK(vkCreateDevice(phys, &dci, NULL, &dev));
	VkQueue queue;
	vkGetDeviceQueue(dev, 0, 0, &queue);

	const VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
	VkImage image[2];
	VkImageView view[2];
	for (int i = 0; i < 2; ++i)
	{
		const VkImageCreateInfo ci = {.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, .imageType = VK_IMAGE_TYPE_2D, .format = format,
									  .extent = {64, 64, 1}, .mipLevels = 1, .arrayLayers = 1, .samples = VK_SAMPLE_COUNT_1_BIT,
									  .usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT};
		VK(vkCreateImage(dev, &ci, NULL, &image[i]));
		VkMemoryRequirements need;
		vkGetImageMemoryRequirements(dev, image[i], &need);
		VK(vkBindImageMemory(dev, image[i], memory(need), 0));
		const VkImageViewCreateInfo vi = {.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, .image = image[i], .viewType = VK_IMAGE_VIEW_TYPE_2D,
										  .format = format, .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
		VK(vkCreateImageView(dev, &vi, NULL, &view[i]));
	}
	VkBuffer buffer;
	const VkBufferCreateInfo bi = {.sType = VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, .size = 65536,
								   .usage = VK_BUFFER_USAGE_INDEX_BUFFER_BIT | VK_BUFFER_USAGE_INDIRECT_BUFFER_BIT};
	VK(vkCreateBuffer(dev, &bi, NULL, &buffer));
	VkMemoryRequirements need;
	vkGetBufferMemoryRequirements(dev, buffer, &need);
	VK(vkBindBufferMemory(dev, buffer, memory(need), 0));

	VkPipelineLayout layout;
	VK(vkCreatePipelineLayout(dev, &(VkPipelineLayoutCreateInfo){.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO}, NULL, &layout));
	VkPipelineShaderStageCreateInfo stages[3];
	const VkShaderStageFlagBits bits[3] = {VK_SHADER_STAGE_VERTEX_BIT, VK_SHADER_STAGE_GEOMETRY_BIT, VK_SHADER_STAGE_FRAGMENT_BIT};
	for (int i = 0; i < 3; ++i)
		stages[i] = (VkPipelineShaderStageCreateInfo){.sType = VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, .stage = bits[i], .module = load(argv[2 + i]), .pName = "main"};
	const VkPipelineVertexInputStateCreateInfo vertex = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
	const VkPipelineInputAssemblyStateCreateInfo assembly = {.sType = VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO,
															 .topology = restart ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST,
															 .primitiveRestartEnable = restart};
	const VkViewport viewport = {0, 0, 64, 64, 0, 1};
	const VkRect2D area = {{0, 0}, {64, 64}};
	const VkPipelineViewportStateCreateInfo viewports = {.sType = VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO, .viewportCount = 1, .pViewports = &viewport, .scissorCount = 1, .pScissors = &area};
	const VkPipelineRasterizationStateCreateInfo raster = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO, .lineWidth = 1.f};
	const VkPipelineMultisampleStateCreateInfo samples = {.sType = VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO, .rasterizationSamples = VK_SAMPLE_COUNT_1_BIT};
	const VkPipelineColorBlendAttachmentState blendAll = {.colorWriteMask = 0xf};
	const VkPipelineColorBlendStateCreateInfo blend = {.sType = VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO, .attachmentCount = 1, .pAttachments = &blendAll};
	const VkPipelineRenderingCreateInfo rendering = {.sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO, .colorAttachmentCount = 1, .pColorAttachmentFormats = &format};
	const VkGraphicsPipelineCreateInfo gi = {.sType = VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO, .pNext = &rendering,
											 .flags = stored ? VK_PIPELINE_CREATE_FAIL_ON_PIPELINE_COMPILE_REQUIRED_BIT : 0, .stageCount = 3, .pStages = stages,
											 .pVertexInputState = &vertex, .pInputAssemblyState = &assembly, .pViewportState = &viewports, .pRasterizationState = &raster,
											 .pMultisampleState = &samples, .pColorBlendState = &blend, .layout = layout};
	VkPipeline pipeline;
	VK(vkCreateGraphicsPipelines(dev, VK_NULL_HANDLE, 1, &gi, NULL, &pipeline));
	if (store)
	{
		vkDestroyPipeline(dev, pipeline, NULL);
		vkDestroyDevice(dev, NULL); // the cache's file is complete after that
		vkDestroyInstance(inst, NULL);
		return 0;
	}

	VkCommandPool pool;
	VK(vkCreateCommandPool(dev, &(VkCommandPoolCreateInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO}, NULL, &pool));
	VkCommandBuffer cmd;
	VK(vkAllocateCommandBuffers(dev, &(VkCommandBufferAllocateInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, .commandPool = pool, .commandBufferCount = 1}, &cmd));
	VK(vkBeginCommandBuffer(cmd, &(VkCommandBufferBeginInfo){.sType = VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO}));
	vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
	vkCmdBindIndexBuffer(cmd, buffer, 0, VK_INDEX_TYPE_UINT32);
	// the second pass begins after a barrier for the first one's colors, as a game's next target does
	for (int pass = 0; pass < 2; ++pass)
	{
		const VkImageMemoryBarrier barrier = {.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, .srcAccessMask = pass ? VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT : 0,
											  .dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, .oldLayout = VK_IMAGE_LAYOUT_UNDEFINED,
											  .newLayout = VK_IMAGE_LAYOUT_GENERAL, .image = image[pass], .subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
		vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, NULL, 0, NULL, 1, &barrier);
		const VkRenderingAttachmentInfo color = {.sType = VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO, .imageView = view[pass], .imageLayout = VK_IMAGE_LAYOUT_GENERAL,
												 .loadOp = VK_ATTACHMENT_LOAD_OP_LOAD, .storeOp = VK_ATTACHMENT_STORE_OP_STORE};
		vkCmdBeginRendering(cmd, &(VkRenderingInfo){.sType = VK_STRUCTURE_TYPE_RENDERING_INFO, .renderArea = area, .layerCount = 1, .colorAttachmentCount = 1, .pColorAttachments = &color});
		for (int draw = 0; draw < 3; ++draw)
		{
			if (indirect)
				vkCmdDrawIndirect(cmd, buffer, 4096, 1, 16);
			else if (restart)
				vkCmdDrawIndexed(cmd, 12, 1, 0, 0, 0);
			else if (list)
				vkCmdDrawIndexed(cmd, 3, 1, 0, 0, 0);
			else
				vkCmdDraw(cmd, 3, 1, 0, 0);
		}
		vkCmdEndRendering(cmd);
	}
	VK(vkEndCommandBuffer(cmd));
	VK(vkQueueSubmit(queue, 1, &(VkSubmitInfo){.sType = VK_STRUCTURE_TYPE_SUBMIT_INFO, .commandBufferCount = 1, .pCommandBuffers = &cmd}, VK_NULL_HANDLE));
	fflush(NULL);
	_Exit(0); // the shim's fences never signal: nothing is waited for or destroyed
}
