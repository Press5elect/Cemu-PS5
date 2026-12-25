// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - shadercache/CacheInstall on the PC: a downloaded cache merged into the player's (nothing of
// theirs lost, only what is new added), and every refused, broken or cancelled download leaving the files
// that were there byte for byte. The containers are made here as Cemu's FileCache lays them out.
//
//   shader_cache_test WORK_FOLDER [--install ZIP TRANSFERABLE_FOLDER TITLE_ID]
// --install merges an archive given by hand (a real one) and prints what it did.
#include "shadercache/CacheInstall.h"

#include <zlib.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace ps5::shadercache;

namespace
{
	int g_failed = 0;
	void Check(bool ok, const char* what)
	{
		std::printf("shadercache: %s: %s\n", what, ok ? "ok" : "FAILED");
		if (!ok)
			g_failed = 1;
	}

	using Bytes = std::string;
	void Put(Bytes& v, uint64_t x, int bytes)
	{
		for (int i = 0; i < bytes; ++i)
			v.push_back(static_cast<char>(x >> (8 * i)));
	}
	uint64_t Get(const Bytes& v, size_t at, int bytes)
	{
		uint64_t x = 0;
		for (int i = 0; i < bytes; ++i)
			x |= static_cast<uint64_t>(static_cast<uint8_t>(v.at(at + static_cast<size_t>(i)))) << (8 * i);
		return x;
	}

	struct Item
	{
		std::string data;
		int flags = 0;
	};
	using Items = std::map<std::pair<uint64_t, uint64_t>, Item>;

	// As Cemu leaves a file that has grown: the data first, the table (with free entries) after it.
	Bytes Container(uint32_t version, const Items& items)
	{
		Bytes data, table;
		const uint32_t tableSize = static_cast<uint32_t>((items.size() + 3) * 32);
		for (const auto& [name, item] : items)
		{
			Put(table, name.first, 8); Put(table, name.second, 8); Put(table, data.size(), 8);
			Put(table, item.data.size(), 4); Put(table, static_cast<uint64_t>(item.flags), 4);
			data += item.data;
		}
		table.append(64, '\0'); // two free ones
		Put(table, 0xEFEFEFEFEFEFEFEFull, 8); Put(table, 0xFEFEFEFEFEFEFEFEull, 8); Put(table, data.size(), 8); Put(table, tableSize, 4); Put(table, 0, 4);
		Bytes out;
		Put(out, 0x8371b696, 4); Put(out, version, 4); Put(out, 128, 8); Put(out, data.size(), 8); Put(out, tableSize, 4);
		out.resize(128, '\0');
		return out + data + table;
	}

	// Read back by the layout alone. The entries must not overlap each other or the table.
	bool Parse(const Bytes& file, uint32_t version, Items& items)
	{
		if (Get(file, 0, 4) != 0x8371b696 || Get(file, 4, 4) != version)
			return false;
		const uint64_t base = Get(file, 8, 8), at = base + Get(file, 16, 8), size = Get(file, 24, 4);
		std::map<uint64_t, uint64_t> ranges;
		bool table = false;
		for (uint64_t e = at; e < at + size; e += 32)
		{
			const uint64_t n1 = Get(file, e, 8), n2 = Get(file, e + 8, 8), offset = Get(file, e + 16, 8), bytes = Get(file, e + 24, 4);
			if (!n1 && !n2)
				continue;
			ranges[offset] = offset + bytes;
			if (n1 == 0xEFEFEFEFEFEFEFEFull)
				table = e == at && base + offset == at && bytes == size; // Cemu wants it as the first entry
			else
				items[{n1, n2}] = {file.substr(base + offset, bytes), static_cast<int>(Get(file, e + 28, 1))};
		}
		uint64_t end = 0;
		for (const auto& [from, to] : ranges)
		{
			if (from < end)
				return false;
			end = to;
		}
		return table && base + end == file.size();
	}

	Bytes Zip(const std::vector<std::pair<std::string, Bytes>>& files, bool badCrc = false)
	{
		Bytes out, dir;
		for (const auto& [name, data] : files)
		{
			const uint32_t crc = static_cast<uint32_t>(crc32(0, reinterpret_cast<const Bytef*>(data.data()), static_cast<uInt>(data.size()))) ^ (badCrc ? 1u : 0u);
			const size_t offset = out.size();
			Put(out, 0x04034b50, 4); Put(out, 20, 2); Put(out, 0, 8); Put(out, crc, 4); Put(out, data.size(), 4); Put(out, data.size(), 4);
			Put(out, name.size(), 2); Put(out, 0, 2);
			out += name + data;
			Put(dir, 0x02014b50, 4); Put(dir, 20, 2); Put(dir, 20, 2); Put(dir, 0, 8); Put(dir, crc, 4); Put(dir, data.size(), 4); Put(dir, data.size(), 4);
			Put(dir, name.size(), 2); Put(dir, 0, 8); Put(dir, 0, 4); Put(dir, offset, 4);
			dir += name;
		}
		const size_t at = out.size();
		out += dir;
		Put(out, 0x06054b50, 4); Put(out, 0, 4); Put(out, files.size(), 2); Put(out, files.size(), 2); Put(out, dir.size(), 4); Put(out, at, 4); Put(out, 0, 2);
		return out;
	}

	Bytes ReadAll(const fs::path& p)
	{
		std::ifstream f(p, std::ios::binary);
		return Bytes(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
	}
	void WriteAll(const fs::path& p, const Bytes& b) { std::ofstream(p, std::ios::binary).write(b.data(), static_cast<std::streamsize>(b.size())); }

	InstallResult Run(const Bytes& zip, const fs::path& folder, uint64_t title, const std::atomic<bool>* cancel = nullptr)
	{
		return Install(reinterpret_cast<const uint8_t*>(zip.data()), zip.size(), folder, title, nullptr, cancel);
	}
}

int main(int argc, char** argv)
{
	if (argc < 2)
		return 2;
	if (argc == 6 && std::strcmp(argv[2], "--install") == 0)
	{
		const InstallResult r = Run(ReadAll(argv[3]), argv[4], std::strtoull(argv[5], nullptr, 16));
		std::printf("%s %s had %zu/%zu added %zu/%zu now %zu/%zu, %llu bytes written\n", r.ok ? "ok" : "failed", r.error.c_str(), r.had.shaders, r.had.pipelines,
					r.added.shaders, r.added.pipelines, r.now.shaders, r.now.pipelines, static_cast<unsigned long long>(r.bytesWritten));
		return r.ok ? 0 : 1;
	}
	const fs::path work = fs::path(argv[1]) / "shadercache", folder = work / "transferable";
	std::error_code ec;
	fs::remove_all(work, ec);
	fs::create_directories(work);
	const uint64_t title = 0x00050000AABBCCDDull; // made up
	const fs::path shaders = ShadersFile(folder, title), pipelines = PipelinesFile(folder, title);
	Check(shaders.filename() == "00050000aabbccdd_shaders.bin" && pipelines.filename() == "00050000aabbccdd_vkpipeline.bin", "Cemu's file names");
	Check(PipelinesVersion(title) == 0x00050000u + 0xAABBCCDDu * 3u + 1u && ShadersVersion(title) == PipelinesVersion(title) + 0xe97af1adu, "Cemu's versions");

	const std::string in = "shaderCache/transferable/";
	const std::string sName = in + "00050000AABBCCDD_shaders.bin", pName = in + "00050000aabbccdd_vkpipeline.bin";
	const Items down{{{1, 1}, {"shader one", 0}}, {{2, 1}, {"shader two, packed", 1}}, {{3, 9}, {std::string(3000000, 'x'), 0}}};
	const Items downPipes{{{7, 7}, {"pipe seven", 0}}, {{8, 8}, {"pipe eight", 0}}};
	const Bytes zip = Zip({{sName, Container(ShadersVersion(title), down)}, {pName, Container(PipelinesVersion(title), downPipes)}, {"../evil.txt", "no"}});
	{
		const InstallResult r = Run(zip, folder, title);
		Items s, p;
		Check(r.ok && r.added.shaders == 3 && r.added.pipelines == 2 && r.had.shaders == 0, "installed where nothing was cached");
		Check(Parse(ReadAll(shaders), ShadersVersion(title), s) && Parse(ReadAll(pipelines), PipelinesVersion(title), p), "both files are whole containers");
		Check(s.size() == 3 && s.at({2, 1}).flags == 1 && s.at({3, 9}).data == down.at({3, 9}).data && p.at({8, 8}).data == "pipe eight", "every entry with its data and its packing");
		const Counts c = CountCaches(folder, title);
		Check(c.shaders == 3 && c.pipelines == 2, "and is counted");
		Check(!fs::exists(work / "evil.txt") && std::distance(fs::directory_iterator(folder), {}) == 2, "nothing else of the archive is written");
	}
	{
		const Bytes before = ReadAll(shaders);
		const InstallResult r = Run(zip, folder, title);
		Check(r.ok && r.added.shaders == 0 && r.added.pipelines == 0 && r.bytesWritten == 0 && ReadAll(shaders) == before, "the same again writes nothing");
	}
	{
		// the player's own: one of the same name (theirs stays), one the download lacks; the old version
		WriteAll(shaders, Container(kLegacyShadersVersion, {{{1, 1}, {"MY shader one", 0}}, {{5, 5}, {"mine alone", 0}}}));
		const InstallResult r = Run(zip, folder, title);
		Items s;
		Check(r.ok && r.had.shaders == 2 && r.added.shaders == 2 && r.now.shaders == 4 && r.added.pipelines == 0, "merged into the player's");
		Check(Parse(ReadAll(shaders), ShadersVersion(title), s) && s.at({1, 1}).data == "MY shader one" && s.at({5, 5}).data == "mine alone" && s.count({3, 9}), "nothing of the player's is lost");
	}
	{
		const Bytes mine = Container(ShadersVersion(title), {{{5, 5}, {"mine alone", 0}}}), pipes = ReadAll(pipelines);
		WriteAll(shaders, mine);
		const auto refused = [&](const Bytes& archive, const char* what, const std::atomic<bool>* cancel = nullptr) {
			const InstallResult r = Run(archive, folder, title, cancel);
			Check(!r.ok && !r.error.empty() && ReadAll(shaders) == mine && ReadAll(pipelines) == pipes && std::distance(fs::directory_iterator(folder), {}) == 2, what);
		};
		const Bytes good = Container(ShadersVersion(title), down), goodPipes = Container(PipelinesVersion(title), downPipes);
		refused(Zip({{sName, Container(ShadersVersion(title + 1), down)}, {pName, goodPipes}}), "another title's shaders are refused");
		refused(Zip({{sName, good}, {pName, Container(PipelinesVersion(title) + 1, downPipes)}}), "another title's pipelines are refused");
		refused(Zip({{in + "00050000aabbccde_shaders.bin", good}, {pName, goodPipes}}), "an archive without the title's shaders");
		refused(Zip({{sName, good}}), "an archive without its pipelines");
		refused(Zip({{sName, good.substr(0, 3000)}, {pName, goodPipes}}), "a cut container");
		Bytes outside = good;
		outside.at(128 + Get(good, 16, 8) + 24 + 3) = 0x7F; // the first entry's size
		refused(Zip({{sName, outside}, {pName, goodPipes}}), "an entry outside the file");
		refused(Zip({{sName, good}, {pName, goodPipes}}, true), "a wrong checksum");
		refused(zip.substr(0, zip.size() / 2), "half an archive");
		refused("<!DOCTYPE html><html></html>", "a web page");
		const std::atomic<bool> cancel{true};
		refused(zip, "a cancelled install", &cancel);
	}
	{
		// one Cemu would not open: it starts an empty one in its place, so the download takes it
		WriteAll(shaders, "broken");
		Check(CountCaches(folder, title).shaders == 0, "a broken file counts as nothing");
		const InstallResult r = Run(zip, folder, title);
		Check(r.ok && r.had.shaders == 0 && r.now.shaders == 3, "and is replaced");
	}
	std::printf("shadercache: %s\n", g_failed ? "FAILED" : "all passed");
	return g_failed;
}
