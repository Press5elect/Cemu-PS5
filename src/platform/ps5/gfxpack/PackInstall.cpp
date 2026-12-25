// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the community graphic packs' release put in place. See PackInstall.h.
#include "gfxpack/PackInstall.h"

#include "gfxpack/MiniZip.h"

#include <cstdio>

namespace ps5::gfxpack
{
	namespace fs = std::filesystem;

	std::string DownloadedRelease(const fs::path& graphicPacks)
	{
		std::string line;
		if (FILE* f = std::fopen((graphicPacks / "downloadedGraphicPacks" / "version.txt").string().c_str(), "rb"))
		{
			char buffer[256];
			const size_t n = std::fread(buffer, 1, sizeof(buffer) - 1, f);
			std::fclose(f);
			line.assign(buffer, n);
			const size_t end = line.find_first_of("\r\n");
			if (end != std::string::npos)
				line.resize(end);
		}
		return line;
	}

	InstallResult InstallRelease(const uint8_t* zip, size_t size, const fs::path& graphicPacks, const std::string& release,
								 std::atomic<float>* progress, const std::atomic<bool>* cancel)
	{
		InstallResult result;
		const fs::path target = graphicPacks / "downloadedGraphicPacks";
		const fs::path fresh = graphicPacks / ".downloadedGraphicPacks.new";
		const fs::path old = graphicPacks / ".downloadedGraphicPacks.old";
		std::error_code ec;
		fs::remove_all(fresh, ec);
		fs::remove_all(old, ec);
		const ExtractResult extracted = ExtractZip(zip, size, fresh, progress, cancel);
		if (!extracted.ok)
		{
			fs::remove_all(fresh, ec);
			result.error = extracted.error;
			return result;
		}
		FILE* f = std::fopen((fresh / "version.txt").string().c_str(), "wb");
		const bool versionWritten = f && std::fwrite(release.data(), 1, release.size(), f) == release.size();
		if (f && std::fclose(f) != 0)
			f = nullptr;
		if (!f || !versionWritten)
		{
			fs::remove_all(fresh, ec);
			result.error = "version.txt could not be written";
			return result;
		}
		const bool hadOld = fs::exists(target, ec);
		if (hadOld)
		{
			fs::rename(target, old, ec);
			if (ec)
			{
				fs::remove_all(fresh, ec);
				result.error = "the downloaded graphic packs could not be replaced";
				return result;
			}
		}
		fs::rename(fresh, target, ec);
		if (ec)
		{
			if (hadOld)
				fs::rename(old, target, ec); // the packs that were there, back
			fs::remove_all(fresh, ec);
			result.error = "the new graphic packs could not be put in place";
			return result;
		}
		fs::remove_all(old, ec);
		result.ok = true;
		result.files = extracted.files;
		result.bytes = extracted.bytes;
		return result;
	}
}
