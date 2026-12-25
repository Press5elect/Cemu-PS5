// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the console's window system (WindowSystemPS5.cpp): the output's size, which Cemu's
// renderer reads as the window's (GetWindowPhysSize) and makes its display surface and swapchain for.
#pragma once

namespace ps5::frontend
{
	// The display mode's size (Graphics > Display Resolution); a change makes the renderer recreate
	// its swapchain, and its surface, at its next frame (VulkanRenderer::UpdateSwapchainProperties).
	void SetOutputSize(int width, int height);
}
