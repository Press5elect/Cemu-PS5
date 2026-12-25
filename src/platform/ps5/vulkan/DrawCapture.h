// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Capture Frame (In-Game Menu, More): one frame of a game recorded draw by draw, to tell
// whether a wrong pixel comes from what a shader was given or from what the GPU made of it.
//
// Request() names a new folder, <user data>/dump/captures/<n>/, and sets two hooks of the renderer's. The
// capture starts when the game next ends a frame and stops when it ends the one after, so the frame is a
// whole one. While it runs, each draw goes through Cemu's own path, unchanged, with a copy of the probe
// points' texels from every render target before and after it, and a submit that is waited for:
//   probe points   nine: the screen's centre, and the thirds around it, each placed in a target by the
//                  target's own size
//   every draw     shaders, state, targets, textures, vertex buffers, and its uniform variables twice: as
//                  the CPU wrote them and as the GPU reads them from the uniform ring
//   a draw that changed a probe point (colour, or depth or stencil with a colour target bound)
//                  also the values before and after, the indices, the vertex and uniform buffers as the GPU
//                  has them (compared with the game's memory), and every texture it samples copied back
//                  from the GPU, once for each content
// index.jsonl has one JSON object a line, blobs.bin the bytes they point to; ps5/tools/read-capture.py reads them.
//
// A draw that leaves a probe point's bits as they were (black over the same black) is still seen when it
// does not blend and writes every channel (CemuPS5DrawCapture::FindMarkable), or when it changes the depth;
// a blended one is not. Ending the render pass at each draw is a stronger barrier
// than the game's frame has, so the picture of the captured frame is saved too: if the fault is not in it,
// the fault is one of synchronization.
//
// Limits (DrawCapture.cpp): 240 MiB written, 48 MiB for one texture, 120 s; what is left out is recorded as
// left out. Memory: one 16 MiB buffer, made for the capture and freed with it.
#pragma once

#include <string>

namespace ps5::vulkan::drawcapture
{
	// Any thread, while a title runs. The folder made ("" and why in error when it could not be, or a
	// capture is already asked for).
	std::string Request(std::string& error);
	// True once after a capture ended: a sentence for the player (and whether it is whole).
	bool TakeResult(std::string& message, bool& complete);
	// The title has ended (its GPU thread is gone): a request it never came to is forgotten.
	void Cancel();
}
