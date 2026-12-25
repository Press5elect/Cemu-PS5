// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the console's display. See Display.h.
//
// Only Vulkan is called here (VK_KHR_display, resolved through the instance: VulkanAPI.h). The
// driver's answers are PS5_Mesa's wsi_common_videoout.c.

#include "vulkan/Display.h"

#include "diag/bootlog.h"
#include "vulkan/Refresh.h"

#include <atomic>
#include <cstdio>
#include <stdexcept>
#include <vector>

namespace
{
	std::atomic<uint32_t> s_surfaces{0};

	const VkDisplayModePropertiesKHR* FindMode(const std::vector<VkDisplayModePropertiesKHR>& modes, int32_t width, int32_t height,
											   uint32_t millihertz)
	{
		for (const VkDisplayModePropertiesKHR& mode : modes)
		{
			const VkDisplayModeParametersKHR& p = mode.parameters;
			if (static_cast<int32_t>(p.visibleRegion.width) == width && static_cast<int32_t>(p.visibleRegion.height) == height &&
				p.refreshRate == millihertz)
				return &mode;
		}
		return nullptr;
	}

	VkPhysicalDevice FirstDevice(VkInstance instance)
	{
		uint32_t count = 0;
		if (vkEnumeratePhysicalDevices(instance, &count, nullptr) != VK_SUCCESS || count == 0)
			return VK_NULL_HANDLE;
		std::vector<VkPhysicalDevice> devices(count);
		vkEnumeratePhysicalDevices(instance, &count, devices.data());
		return devices[0];
	}

	bool FirstDisplay(VkPhysicalDevice device, VkDisplayKHR& display)
	{
		uint32_t count = 0;
		if (vkGetPhysicalDeviceDisplayPropertiesKHR(device, &count, nullptr) != VK_SUCCESS || count == 0)
			return false;
		std::vector<VkDisplayPropertiesKHR> displays(count);
		if (vkGetPhysicalDeviceDisplayPropertiesKHR(device, &count, displays.data()) != VK_SUCCESS || count == 0)
			return false;
		display = displays[0].display;
		return true;
	}

	bool Modes(VkPhysicalDevice device, VkDisplayKHR display, std::vector<VkDisplayModePropertiesKHR>& modes)
	{
		uint32_t count = 0;
		if (vkGetDisplayModePropertiesKHR(device, display, &count, nullptr) != VK_SUCCESS || count == 0)
			return false;
		modes.resize(count);
		if (vkGetDisplayModePropertiesKHR(device, display, &count, modes.data()) != VK_SUCCESS)
			return false;
		modes.resize(count);
		return count != 0;
	}
}

VkSurfaceKHR CemuPS5_CreateDisplaySurface(VkInstance instance, int32_t width, int32_t height)
{
	const VkPhysicalDevice device = FirstDevice(instance);
	VkDisplayKHR display = VK_NULL_HANDLE;
	std::vector<VkDisplayModePropertiesKHR> modes;
	// The driver opens VideoOut, and switches the TV to 120 Hz when asked, as it is first asked about the
	// display: about two seconds. A console went down there and its log had nothing of it, so the log is on
	// the disk before and after, not only every few seconds.
	const bool first = ps5::vulkan::SurfacesMade() == 0;
	const double from = ps5::bootlog::Uptime();
	if (first)
	{
		ps5::bootlog::Line("display: opening the TV's output%s", ps5::vulkan::Refresh().asked ? " and switching it to 120 Hz" : " at 60 Hz");
		(void)ps5::bootlog::Flush(1.0);
	}
	const bool found = device != VK_NULL_HANDLE && FirstDisplay(device, display) && Modes(device, display, modes);
	if (first)
	{
		ps5::bootlog::Line("display: the TV's output is open (%.0f ms)", (ps5::bootlog::Uptime() - from) * 1000.0);
		(void)ps5::bootlog::Flush(1.0);
	}
	if (!found)
	{
		ps5::bootlog::Line("display: the driver reports no display or no mode");
		throw std::runtime_error("PS5: no display mode");
	}
	// 119.88 Hz when 120 Hz was asked for (vulkan/Refresh.h) and the driver lists it: it lists it only
	// once it put the output in that mode. 59.94 Hz otherwise.
	bool offered120 = false;
	for (const VkDisplayModePropertiesKHR& mode : modes)
		offered120 |= mode.parameters.refreshRate == ps5::vulkan::kRefresh120Millihertz;
	const bool asked120 = ps5::vulkan::Refresh().asked;
	const VkDisplayModePropertiesKHR* chosen = nullptr;
	if (asked120)
	{
		chosen = FindMode(modes, width, height, ps5::vulkan::kRefresh120Millihertz);
		if (!chosen && ps5::vulkan::SurfacesMade() == 0)
			ps5::bootlog::Line("display: no %dx%d mode at 119.88 Hz (%s): 59.94 Hz", width, height,
							   offered120 ? "not listed at this size" : "the driver did not take the 120 Hz mode; its own lines say why");
	}
	if (!chosen)
		chosen = FindMode(modes, width, height, ps5::vulkan::kRefresh60Millihertz);
	if (!chosen)
	{
		ps5::bootlog::Line("display: no %dx%d mode at 59.94 Hz", width, height);
		throw std::runtime_error("PS5: no display mode of that size");
	}

	VkDisplaySurfaceCreateInfoKHR info{};
	info.sType = VK_STRUCTURE_TYPE_DISPLAY_SURFACE_CREATE_INFO_KHR;
	info.displayMode = chosen->displayMode;
	info.planeIndex = 0;
	info.planeStackIndex = 0;
	info.transform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
	info.globalAlpha = 1.0f;
	info.alphaMode = VK_DISPLAY_PLANE_ALPHA_OPAQUE_BIT_KHR;
	info.imageExtent = chosen->parameters.visibleRegion;
	VkSurfaceKHR surface = VK_NULL_HANDLE;
	const VkResult result = vkCreateDisplayPlaneSurfaceKHR(instance, &info, nullptr, &surface);
	if (result != VK_SUCCESS)
	{
		ps5::bootlog::Line("display: vkCreateDisplayPlaneSurfaceKHR(%dx%d) failed: %d", width, height, static_cast<int>(result));
		throw std::runtime_error("PS5: the display surface could not be made");
	}
	const uint32_t made = ++s_surfaces;
	ps5::vulkan::NoteSurfaceRate(offered120, chosen->parameters.refreshRate);
	ps5::bootlog::Line("display: surface %u: %ux%u at %u.%02u Hz, plane 0, opaque", made, chosen->parameters.visibleRegion.width,
					   chosen->parameters.visibleRegion.height, chosen->parameters.refreshRate / 1000,
					   (chosen->parameters.refreshRate % 1000) / 10);
	return surface;
}

namespace ps5::vulkan
{
	OutputSize OutputSizeFor(int choice)
	{
		switch (choice)
		{
		case 1: return {2560, 1440, "1440p"};
		case 2: return {1920, 1080, "1080p"};
		default: return {3840, 2160, "2160p"};
		}
	}

	bool DescribeModes(VkInstance instance, VkPhysicalDevice device, char* out, size_t size)
	{
		if (size == 0)
			return false;
		out[0] = '\0';
		VkDisplayKHR display = VK_NULL_HANDLE;
		std::vector<VkDisplayModePropertiesKHR> modes;
		if (device == VK_NULL_HANDLE)
			device = FirstDevice(instance);
		if (device == VK_NULL_HANDLE || !FirstDisplay(device, display) || !Modes(device, display, modes))
		{
			std::snprintf(out, size, "none reported");
			return false;
		}
		size_t at = 0;
		for (const VkDisplayModePropertiesKHR& mode : modes)
		{
			const VkDisplayModeParametersKHR& p = mode.parameters;
			const int k = std::snprintf(out + at, size - at, "%s%ux%u@%u.%02u", at ? " " : "", p.visibleRegion.width,
										p.visibleRegion.height, p.refreshRate / 1000, (p.refreshRate % 1000) / 10);
			if (k < 0 || static_cast<size_t>(k) >= size - at)
				break;
			at += static_cast<size_t>(k);
		}
		return true;
	}

	uint32_t SurfacesMade()
	{
		return s_surfaces.load();
	}
}
