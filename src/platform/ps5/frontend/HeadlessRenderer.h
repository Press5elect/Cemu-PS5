// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a renderer that draws nothing, for guest code run without a picture.
//
// CafeSystem starts the GPU thread (Latte_Start) for every title, and that thread starts by using
// g_renderer. A guest program that never touches the GPU (the CPU test of ps5/tests/guest) needs
// none, so the headless run (frontend/GuestRun) installs this one: every call does nothing, nothing
// is drawn, no ImGui context is made. Its type is none of Cemu's (RendererAPI::MAX), so the GPU
// thread loads no renderer-specific cache. Used on the console (Debug's guest test) and by the PC's
// headless driver (ps5/tests/guest/host), so both run the same path.
// A guest that submits GPU work to it gets no result and its waits may never end: this is not a
// renderer for games (they get Cemu's VulkanRenderer from the launcher's Play, ARCHITECTURE 4.6).
#pragma once

class Renderer;

namespace ps5::frontend
{
	// A new headless renderer (g_renderer takes it; the GPU thread deletes it at its exit).
	Renderer* NewHeadlessRenderer();
}
