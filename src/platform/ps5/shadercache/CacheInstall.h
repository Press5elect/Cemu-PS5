// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a downloaded shader and pipeline cache put into Cemu's shaderCache/transferable. The archive
// holds the two files Cemu itself writes for a title (shaderCache/transferable/<title id>_shaders.bin and
// <title id>_vkpipeline.bin). On a PC they are extracted over the player's own, which loses what that
// player's cache had and the download has not. Here the two are merged: every entry the player has stays,
// the entries only the download has are added.
//
// The files are Cemu's FileCache containers (src/Cemu/FileCache/FileCache.cpp). FileCache::AddFile would do
// for the merge, but writes the whole file table again for every 64 entries added; here each merged file is
// written once, in one pass, beside the old one and then renamed over it, so an interrupted or failed
// install leaves the cache that was there. A file whose version is not one Cemu accepts for the title is
// refused (Cemu would start an empty cache in its place). When the download has nothing new, nothing is
// written.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>

namespace ps5::shadercache
{
	// The files of a title in shaderCache/transferable.
	std::filesystem::path ShadersFile(const std::filesystem::path& transferable, uint64_t titleId);
	std::filesystem::path PipelinesFile(const std::filesystem::path& transferable, uint64_t titleId);

	// The versions Cemu puts into them (LatteShaderCache_getShaderCacheExtraVersion and
	// LatteShaderCache_getPipelineCacheExtraVersion).
	uint32_t ShadersVersion(uint64_t titleId);
	uint32_t PipelinesVersion(uint64_t titleId);
	// The shader cache's version in Cemu 1.25.0 to 1.25.1b, which Cemu still opens.
	constexpr uint32_t kLegacyShadersVersion = 2;

	struct Counts
	{
		size_t shaders = 0;
		size_t pipelines = 0;
	};
	// What a title has cached (0 for a file that is not there or that Cemu would not open). Reads only the
	// files' tables.
	Counts CountCaches(const std::filesystem::path& transferable, uint64_t titleId);

	struct InstallResult
	{
		bool ok = false;
		std::string error; // "cancelled" when it was
		Counts had;		   // before
		Counts added;	   // only the download had them
		Counts now;		   // after
		uint64_t bytesWritten = 0;
	};
	// `zip`: the archive in memory. `cancel` is looked at until the first file is put in place.
	InstallResult Install(const uint8_t* zip, size_t size, const std::filesystem::path& transferable, uint64_t titleId, std::atomic<float>* progress,
						  const std::atomic<bool>* cancel);
}
