// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the community graphic packs' release put in place. Cemu (DownloadGraphicPacksWindow.cpp)
// deletes graphicPacks/downloadedGraphicPacks' contents, extracts the release into it and writes
// version.txt (the release's name) last; a failure halfway leaves half a set. Here the release is
// extracted into graphicPacks/.downloadedGraphicPacks.new with its version.txt, and only once that is
// whole does it replace downloadedGraphicPacks (the old folder moved aside to .downloadedGraphicPacks.old,
// then removed): a failed or cancelled download leaves the packs that were there. The two folders start
// with a dot, which the console's pack walk skips (GraphicPack2.cpp's PS5 hunk), so a leftover from a
// power cut is never loaded; the next download removes it. The archive comes from memory; the only writes
// are the release's own files, once.
#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>

namespace ps5::gfxpack
{
	struct InstallResult
	{
		bool ok = false;
		std::string error;
		size_t files = 0;
		uint64_t bytes = 0;
	};

	// `graphicPacks`: Cemu's graphicPacks folder. `release`: GitHub's name of the release (version.txt).
	InstallResult InstallRelease(const uint8_t* zip, size_t size, const std::filesystem::path& graphicPacks, const std::string& release,
								 std::atomic<float>* progress, const std::atomic<bool>* cancel);

	// version.txt's first line in downloadedGraphicPacks ("" when there is none), as Cemu reads it.
	std::string DownloadedRelease(const std::filesystem::path& graphicPacks);
}
