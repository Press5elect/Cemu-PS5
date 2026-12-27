// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the games' covers kept in a folder. See CoverCache.h.
#include "frontend/CoverCache.h"

#include <cstdio>
#include <memory>
#include <string>
#include <string_view>

#include <sys/stat.h>

namespace ps5::frontend
{
	namespace fs = std::filesystem;

	namespace
	{
		constexpr size_t kLargest = 1024 * 1024;

		struct Closer
		{
			void operator()(std::FILE* file) const { std::fclose(file); }
		};
		using OpenFile = std::unique_ptr<std::FILE, Closer>;

		std::string TitlePart(uint64_t titleId)
		{
			char text[24];
			std::snprintf(text, sizeof(text), "%016llx-", static_cast<unsigned long long>(titleId));
			return text;
		}
	}

	uint64_t CoverCache::Of(const fs::path& game, uint32_t version, bool local)
	{
		uint64_t hash = 0xcbf29ce484222325ull; // FNV-1a
		const auto add = [&](const void* data, size_t size) {
			for (size_t i = 0; i < size; ++i)
				hash = (hash ^ static_cast<const uint8_t*>(data)[i]) * 0x100000001b3ull;
		};
		const std::string path = game.string();
		add(path.data(), path.size());
		add(&version, sizeof(version));
		struct stat st{};
		// a game in a folder: its picture's own date (a homebrew one being worked on)
		if (local && (stat((path + "/meta/iconTex.tga").c_str(), &st) == 0 || stat(path.c_str(), &st) == 0))
		{
			const int64_t facts[2] = {static_cast<int64_t>(st.st_size), static_cast<int64_t>(st.st_mtime)};
			add(facts, sizeof(facts));
		}
		return hash;
	}

	fs::path CoverCache::File(uint64_t titleId, uint64_t of) const
	{
		char name[32];
		std::snprintf(name, sizeof(name), "%016llx.tga", static_cast<unsigned long long>(of));
		return m_folder / (TitlePart(titleId) + name);
	}

	bool CoverCache::Load(uint64_t titleId, uint64_t of, std::vector<uint8_t>& tga) const
	{
		const OpenFile file(std::fopen(File(titleId, of).c_str(), "rb"));
		if (!file || std::fseek(file.get(), 0, SEEK_END) != 0)
			return false;
		const long size = std::ftell(file.get());
		if (size <= 18 || static_cast<size_t>(size) > kLargest)
			return false;
		std::rewind(file.get());
		tga.resize(static_cast<size_t>(size));
		return std::fread(tga.data(), 1, tga.size(), file.get()) == tga.size();
	}

	bool CoverCache::Keep(uint64_t titleId, uint64_t of, const std::vector<uint8_t>& tga) const
	{
		if (tga.size() <= 18 || tga.size() > kLargest)
			return false;
		std::error_code ec;
		fs::create_directories(m_folder, ec);
		const fs::path to = File(titleId, of), making = to.string() + ".new";
		OpenFile file(std::fopen(making.c_str(), "wb"));
		if (!file)
			return false;
		const bool written = std::fwrite(tga.data(), 1, tga.size(), file.get()) == tga.size();
		if (std::fclose(file.release()) != 0 || !written)
		{
			fs::remove(making, ec);
			return false;
		}
		fs::rename(making, to, ec);
		if (ec)
		{
			fs::remove(making, ec);
			return false;
		}
		const std::string title = TitlePart(titleId);
		std::vector<fs::path> before;
		for (fs::directory_iterator it(m_folder, ec), end; !ec && it != end; it.increment(ec))
			if (it->path().filename().string().starts_with(title) && it->path() != to)
				before.push_back(it->path());
		for (const fs::path& path : before)
			fs::remove(path, ec);
		return true;
	}
}
