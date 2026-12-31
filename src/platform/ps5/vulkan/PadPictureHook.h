// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Phone GamePad: what Cemu's renderer calls (vulkan/PadCapture.cpp is behind it). Null unless a
// game runs with the frontend; every call is on the GPU thread.
#pragma once

#include <atomic>
#include <cstdint>

class LatteTextureView;
class VulkanRenderer;

// Who gets the pictures that are read back: the phone's server, the real GamePad (frontend/RealGamePad.cpp).
class PS5PadPictureSink
{
public:
	virtual bool WantPicture() const = 0;
	virtual bool NeedsPicture() const = 0; // the last one again: it waits for its first
	virtual void PictureSeen() = 0;		   // the game draws on the GamePad
	// RGBA, which stays as it is until `inUse` is false again (the sink sets it)
	virtual void Give(const uint8_t* rgba, int width, int height, std::atomic<bool>* inUse) = 0;
	virtual void Withdraw() = 0; // none is read any more when this returns

protected:
	~PS5PadPictureSink() = default;
};

class PS5PadPictureHook
{
public:
	// A picture would be taken now; `again`: the last one, which the game does not send this time.
	virtual bool Wanted(bool again) = 0;
	virtual void Picture(LatteTextureView* view) = 0;
	// The TV's swapchain image is drawn and goes to the display next, in the layout for it.
	virtual void Screen(VulkanRenderer& renderer) = 0;
	// The title's boot picture, RGB with the last line first: what a real GamePad shows while the title loads.
	virtual void Background(const uint8_t* rgb, int width, int height) = 0;
	virtual void Finished() = 0;	 // command buffers have finished
	virtual void RendererGoes() = 0; // the device is idle and goes away

protected:
	~PS5PadPictureHook() = default;
};

extern std::atomic<PS5PadPictureHook*> g_ps5PadPictureHook; // VulkanRenderer.cpp
