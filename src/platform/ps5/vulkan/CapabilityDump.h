// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Debug > Capability Dump: what the graphics driver offers Cemu, written to
// <title folder>/capabilities.txt (ps5/docs/FEASIBILITY.md 3.1, retired by this file on the console).
//
// Every item of FEASIBILITY 3.1: the instance and device extensions (all of them, then the ones Cemu
// needs or uses, each present or missing), the core features Cemu forces on the device and the ones it
// takes when offered, each with Cemu's decision, the BC1-5 and depth-stencil formats, the memory heaps
// and types, the limits Cemu reads, the display's modes and the surface's present modes, formats and
// image counts, Cemu's own decisions (FeatureControl) and the compile threads. The text holds no time:
// the same driver gives the same file, and the file is written only when its content changed (the
// console's NVMe: ARCHITECTURE 4.11). The boot log names the file and says whether it was written.
#pragma once

class VulkanRenderer;

namespace ps5::vulkan
{
	// Returns true when the dump is in the file (written now or already the same).
	bool WriteCapabilityDump(VulkanRenderer& renderer, const char* titleFolder);
}
