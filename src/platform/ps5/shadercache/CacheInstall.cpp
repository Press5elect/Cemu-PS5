// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#include "shadercache/CacheInstall.h"

#include "gfxpack/MiniZip.h"

#include <cstdio>
#include <cstring>
#include <set>
#include <span>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace ps5::shadercache
{
	namespace
	{
		// FileCache.cpp's container, little endian: the header, then (from dataOffset) the file table and the
		// entries' data; the table's first entry is the table itself.
		constexpr uint32_t kMagicV2 = 0x8371b695, kMagicV3 = 0x8371b696;
		constexpr uint64_t kHeaderReserved = 128;
		constexpr uint64_t kTableName1 = 0xEFEFEFEFEFEFEFEFull, kTableName2 = 0xFEFEFEFEFEFEFEFEull;
		constexpr uint64_t kMaxFileSize = 1024ull * 1024 * 1024;
		// Free entries left in a merged file's table: Cemu writes the whole table again when it is full.
		constexpr size_t kSpareEntries = 1024;

		struct TableEntry
		{
			uint64_t name1, name2;
			uint64_t offset; // from dataOffset
			uint32_t size;
			uint8_t flags; // 1: zlib
			uint8_t reserved[3];
		};
		static_assert(sizeof(TableEntry) == 0x20);

		struct Header
		{
			uint32_t magic, version;
			uint64_t dataOffset, tableOffset;
			uint32_t tableSize, pad;
		};
		static_assert(sizeof(Header) == 32);
		constexpr size_t kHeaderBytes = 28; // without `pad`

		using Bytes = std::vector<uint8_t>;
		using Name = std::pair<uint64_t, uint64_t>;

		bool IsData(const TableEntry& e)
		{
			return !(e.name1 == 0 && e.name2 == 0) && !(e.name1 == kTableName1 && e.name2 == kTableName2);
		}

		// The table's place, checked against the file's size. False: not a file Cemu would open.
		bool CheckHeader(const Header& h, uint64_t fileSize)
		{
			if ((h.magic != kMagicV2 && h.magic != kMagicV3) || h.tableSize % sizeof(TableEntry) != 0)
				return false;
			return h.dataOffset <= fileSize && h.tableOffset <= fileSize - h.dataOffset && h.tableSize <= fileSize - h.dataOffset - h.tableOffset;
		}

		// A container in memory: the entries whose data is whole.
		bool ReadContainer(std::span<const uint8_t> file, uint32_t& version, std::vector<TableEntry>& entries, uint64_t& dataOffset, size_t& broken)
		{
			Header h{};
			if (file.size() < kHeaderReserved)
				return false;
			std::memcpy(&h, file.data(), kHeaderBytes);
			if (!CheckHeader(h, file.size()))
				return false;
			version = h.version;
			dataOffset = h.dataOffset;
			entries.clear();
			broken = 0;
			const uint64_t room = file.size() - h.dataOffset;
			for (size_t i = 0; i < h.tableSize / sizeof(TableEntry); ++i)
			{
				TableEntry e;
				std::memcpy(&e, file.data() + h.dataOffset + h.tableOffset + i * sizeof(TableEntry), sizeof(e));
				if (!IsData(e))
					continue;
				if (h.magic == kMagicV2) // V2 left these undefined
				{
					e.flags = 0;
					std::memset(e.reserved, 0, sizeof(e.reserved));
				}
				if (e.offset > room || e.size > room - e.offset)
				{
					++broken;
					continue;
				}
				entries.push_back(e);
			}
			return true;
		}

		bool ReadFile(const fs::path& path, Bytes& out)
		{
			out.clear();
			std::error_code ec;
			const uint64_t size = fs::file_size(path, ec);
			if (ec || size > kMaxFileSize)
				return false;
			FILE* f = std::fopen(path.string().c_str(), "rb");
			if (!f)
				return false;
			out.resize(size);
			const bool ok = std::fread(out.data(), 1, size, f) == size;
			std::fclose(f);
			return ok;
		}

		size_t CountFile(const fs::path& path, uint32_t version, uint32_t legacy)
		{
			FILE* f = std::fopen(path.string().c_str(), "rb");
			if (!f)
				return 0;
			size_t count = 0;
			std::error_code ec;
			const uint64_t size = fs::file_size(path, ec);
			Header h{};
			if (!ec && std::fread(&h, 1, kHeaderBytes, f) == kHeaderBytes && CheckHeader(h, size) && (h.version == version || h.version == legacy))
			{
				std::vector<TableEntry> table(h.tableSize / sizeof(TableEntry));
				if (std::fseek(f, static_cast<long>(h.dataOffset + h.tableOffset), SEEK_SET) == 0 &&
					std::fread(table.data(), sizeof(TableEntry), table.size(), f) == table.size())
					for (const TableEntry& e : table)
						count += IsData(e) ? 1 : 0;
			}
			std::fclose(f);
			return count;
		}

		struct Source
		{
			std::span<const uint8_t> data; // from its dataOffset
			TableEntry entry;
		};

		struct Merge
		{
			std::vector<Source> entries;
			size_t had = 0, added = 0;
		};

		// The player's entries first, then those only the download has.
		bool MakeMerge(const Bytes& own, const Bytes& download, uint32_t version, uint32_t legacy, Merge& merge, std::string& error)
		{
			std::set<Name> names;
			const auto take = [&](const Bytes& file, size_t& count, bool mustBeWhole) {
				uint32_t fileVersion = 0;
				uint64_t dataOffset = 0;
				size_t broken = 0;
				std::vector<TableEntry> entries;
				if (!ReadContainer(file, fileVersion, entries, dataOffset, broken) || (fileVersion != version && fileVersion != legacy))
					return false;
				if (mustBeWhole && broken)
					return false;
				const std::span<const uint8_t> data = std::span<const uint8_t>(file).subspan(dataOffset);
				for (const TableEntry& e : entries)
					if (names.emplace(e.name1, e.name2).second)
					{
						merge.entries.push_back({data.subspan(e.offset, e.size), e});
						++count;
					}
				return true;
			};
			// a cache Cemu would not open holds nothing for it: Cemu starts a new one in its place
			take(own, merge.had, false);
			if (!take(download, merge.added, true))
			{
				error = "the download is not a cache Cemu can use for this game";
				return false;
			}
			return true;
		}

		bool WriteContainer(const fs::path& path, uint32_t version, const Merge& merge, uint64_t& written)
		{
			std::vector<TableEntry> table(1 + merge.entries.size() + kSpareEntries);
			const uint64_t tableSize = table.size() * sizeof(TableEntry);
			table[0] = {kTableName1, kTableName2, 0, static_cast<uint32_t>(tableSize), 0, {}};
			uint64_t offset = tableSize;
			for (size_t i = 0; i < merge.entries.size(); ++i)
			{
				table[i + 1] = merge.entries[i].entry;
				table[i + 1].offset = offset;
				offset += merge.entries[i].data.size();
			}
			uint8_t head[kHeaderReserved] = {};
			const Header h{kMagicV3, version, kHeaderReserved, 0, static_cast<uint32_t>(tableSize), 0};
			std::memcpy(head, &h, kHeaderBytes);
			FILE* f = std::fopen(path.string().c_str(), "wb");
			if (!f)
				return false;
			bool ok = std::fwrite(head, 1, sizeof(head), f) == sizeof(head) && std::fwrite(table.data(), sizeof(TableEntry), table.size(), f) == table.size();
			// the entries gathered into large writes
			Bytes block;
			constexpr size_t kBlock = 1024 * 1024;
			block.reserve(kBlock);
			for (size_t i = 0; ok && i < merge.entries.size(); ++i)
			{
				const std::span<const uint8_t> data = merge.entries[i].data;
				if (block.size() + data.size() > kBlock)
				{
					ok = std::fwrite(block.data(), 1, block.size(), f) == block.size();
					block.clear();
				}
				block.insert(block.end(), data.begin(), data.end());
			}
			ok = ok && std::fwrite(block.data(), 1, block.size(), f) == block.size();
			if (std::fclose(f) != 0)
				ok = false;
			written += ok ? kHeaderReserved + offset : 0;
			return ok;
		}

		std::string Hex(uint64_t titleId)
		{
			char text[20];
			std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(titleId));
			return text;
		}

		bool SameName(const std::string& a, const std::string& b)
		{
			if (a.size() != b.size())
				return false;
			for (size_t i = 0; i < a.size(); ++i)
			{
				const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c == '\\' ? '/' : c; };
				if (lower(a[i]) != lower(b[i]))
					return false;
			}
			return true;
		}
	}

	fs::path ShadersFile(const fs::path& transferable, uint64_t titleId) { return transferable / (Hex(titleId) + "_shaders.bin"); }
	fs::path PipelinesFile(const fs::path& transferable, uint64_t titleId) { return transferable / (Hex(titleId) + "_vkpipeline.bin"); }

	uint32_t PipelinesVersion(uint64_t titleId) { return static_cast<uint32_t>(titleId >> 32) + static_cast<uint32_t>(titleId) * 3 + 1; }
	uint32_t ShadersVersion(uint64_t titleId) { return PipelinesVersion(titleId) + 0xe97af1ad; }

	Counts CountCaches(const fs::path& transferable, uint64_t titleId)
	{
		Counts counts;
		counts.shaders = CountFile(ShadersFile(transferable, titleId), ShadersVersion(titleId), kLegacyShadersVersion);
		counts.pipelines = CountFile(PipelinesFile(transferable, titleId), PipelinesVersion(titleId), PipelinesVersion(titleId));
		return counts;
	}

	InstallResult Install(const uint8_t* zip, size_t size, const fs::path& transferable, uint64_t titleId, std::atomic<float>* progress,
						  const std::atomic<bool>* cancel)
	{
		InstallResult result;
		const auto cancelled = [&] {
			if (!cancel || !cancel->load())
				return false;
			result.error = "cancelled";
			return true;
		};
		const auto step = [&](float at) {
			if (progress)
				progress->store(at);
		};
		gfxpack::ZipReader reader;
		if (!reader.Open(zip, size, result.error))
			return result;
		struct Part
		{
			fs::path path, fresh;
			uint32_t version, legacy;
			Bytes download, own;
			Merge merge;
		} parts[2];
		parts[0].path = ShadersFile(transferable, titleId);
		parts[0].version = ShadersVersion(titleId);
		parts[0].legacy = kLegacyShadersVersion;
		parts[1].path = PipelinesFile(transferable, titleId);
		parts[1].version = parts[1].legacy = PipelinesVersion(titleId);

		std::error_code ec;
		const auto dropFresh = [&] {
			for (const Part& part : parts)
				if (!part.fresh.empty())
					fs::remove(part.fresh, ec);
		};
		for (int i = 0; i < 2; ++i)
		{
			Part& part = parts[i];
			if (cancelled())
				return result;
			// only the title's own two files are taken, whatever else an archive holds
			const std::string name = "shaderCache/transferable/" + part.path.filename().string();
			for (const gfxpack::ZipEntry& entry : reader.Entries())
				if (SameName(entry.name, name))
				{
					if (entry.size > gfxpack::kMaxEntrySize)
					{
						result.error = "the download is larger than any cache";
						return result;
					}
					if (!reader.Read(entry, part.download, result.error))
						return result;
				}
			if (part.download.empty())
			{
				result.error = i == 0 ? "the download holds no shader cache for this game" : "the download holds no pipeline cache for this game";
				return result;
			}
			step(0.15f + 0.15f * static_cast<float>(i));
			// a cache that is there but cannot be read is not replaced
			if (fs::exists(part.path, ec) && !ReadFile(part.path, part.own))
			{
				result.error = "the game's cache could not be read";
				return result;
			}
			if (!MakeMerge(part.own, part.download, part.version, part.legacy, part.merge, result.error))
				return result;
		}
		result.had = {parts[0].merge.had, parts[1].merge.had};
		result.added = {parts[0].merge.added, parts[1].merge.added};
		result.now = {parts[0].merge.entries.size(), parts[1].merge.entries.size()};

		fs::create_directories(transferable, ec);
		for (int i = 0; i < 2; ++i)
		{
			Part& part = parts[i];
			if (cancelled())
			{
				dropFresh();
				return result;
			}
			if (part.merge.added == 0)
				continue; // nothing new: the player's file stays as it is
			part.fresh = part.path;
			part.fresh += ".new";
			if (!WriteContainer(part.fresh, part.version, part.merge, result.bytesWritten))
			{
				dropFresh();
				result.error = "the cache could not be written (is there space left?)";
				return result;
			}
			step(0.3f + 0.35f * static_cast<float>(i + 1));
		}
		if (cancelled())
		{
			dropFresh();
			return result;
		}
		// the shaders first: pipelines without their shaders would be skipped, shaders alone are of use
		for (Part& part : parts)
		{
			if (part.fresh.empty())
				continue;
			fs::rename(part.fresh, part.path, ec);
			if (ec)
			{
				dropFresh();
				result.error = "the cache could not be put in place";
				return result;
			}
			part.fresh.clear();
		}
		step(1.f);
		result.ok = true;
		return result;
	}
}
