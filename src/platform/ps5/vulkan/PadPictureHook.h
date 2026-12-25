// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Phone GamePad: what Cemu's renderer calls (vulkan/PadCapture.cpp is behind it). Null unless a
// game runs with the frontend; every call is on the GPU thread.
#pragma once

#include <atomic>

class LatteTextureView;

class PS5PadPictureHook
{
public:
	// A picture would be taken now; `again`: the last one, which the game does not send this time.
	virtual bool Wanted(bool again) = 0;
	virtual void Picture(LatteTextureView* view) = 0;
	virtual void Finished() = 0;	 // command buffers have finished
	virtual void RendererGoes() = 0; // the device is idle and goes away

protected:
	~PS5PadPictureHook() = default;
};

extern std::atomic<PS5PadPictureHook*> g_ps5PadPictureHook; // VulkanRenderer.cpp
