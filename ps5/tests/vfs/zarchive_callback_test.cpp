// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - ps5/patches/ZArchive's OpenFromCallback (a .wua on a network share): an archive opened
// through a callback reads the same bytes as the same archive opened from the file. The archive is
// made with the ZArchive writer. Run by ps5/tests/run-host-tests.sh (needs the patched ZArchive).
#include <zarchive/zarchivereader.h>
#include <zarchive/zarchivewriter.h>

#include "../host_check.h"

#include <cstdio>
#include <cstring>
#include <fstream>
#include <random>
#include <string>
#include <vector>

static void NewFileCb(const int32_t, void*) {}
static void WriteCb(const void* data, size_t length, void* ctx)
{
	auto* v = static_cast<std::vector<uint8_t>*>(ctx);
	v->insert(v->end(), static_cast<const uint8_t*>(data), static_cast<const uint8_t*>(data) + length);
}

int main(int argc, char** argv)
{
	const std::string dir = argc > 1 ? argv[1] : "/tmp";
	const std::string path = dir + "/cemu-ps5-cb-test.wua";

	// build an archive with a few files of varied sizes (crossing ZArchive's compressed blocks)
	std::vector<uint8_t> buffer;
	ZArchiveWriter writer(NewFileCb, WriteCb, &buffer);
	std::mt19937 rng(1234);
	struct F { std::string name; std::vector<uint8_t> data; };
	std::vector<F> files = {
		{"meta/meta.xml", {}},
		{"content/small.bin", {}},
		{"content/big.bin", {}},
	};
	files[0].data.assign((const uint8_t*)"<title/>", (const uint8_t*)"<title/>" + 8);
	files[1].data.resize(1000);
	files[2].data.resize(300 * 1024);
	for (auto& f : {std::ref(files[1]), std::ref(files[2])})
		for (auto& b : f.get().data)
			b = static_cast<uint8_t>(rng());
	for (auto& f : files)
	{
		writer.MakeDir(f.name.substr(0, f.name.find('/')).c_str(), true);
		writer.StartNewFile(f.name.c_str());
		writer.AppendData(f.data.data(), f.data.size());
	}
	writer.Finalize();
	{
		std::ofstream out(path, std::ios::binary);
		out.write((const char*)buffer.data(), buffer.size());
	}

	ZArchiveReader* fromFile = ZArchiveReader::OpenFromFile(path);
	CHECK(fromFile != nullptr, "OpenFromFile opens the archive");

	// OpenFromCallback reading the same bytes off disk
	auto fp = std::make_shared<std::ifstream>(path, std::ios::binary);
	ZArchiveReader* fromCb = ZArchiveReader::OpenFromCallback((uint64_t)buffer.size(),
		[fp](uint64_t offset, void* out, uint32_t size) {
			fp->clear();
			fp->seekg((std::streamoff)offset);
			fp->read((char*)out, size);
			return (uint64_t)fp->gcount() == size;
		});
	CHECK(fromCb != nullptr, "OpenFromCallback opens the archive");

	if (fromFile && fromCb)
	{
		for (auto& f : files)
		{
			ZArchiveNodeHandle a = fromFile->LookUp(f.name, true, false);
			ZArchiveNodeHandle b = fromCb->LookUp(f.name, true, false);
			CHECK(a != ZARCHIVE_INVALID_NODE && b != ZARCHIVE_INVALID_NODE, "%s is found both ways", f.name.c_str());
			if (a == ZARCHIVE_INVALID_NODE || b == ZARCHIVE_INVALID_NODE)
				continue;
			CHECK(fromFile->GetFileSize(a) == f.data.size() && fromCb->GetFileSize(b) == f.data.size(),
				"%s has the right size both ways", f.name.c_str());
			std::vector<uint8_t> ba(f.data.size()), bb(f.data.size());
			fromFile->ReadFromFile(a, 0, ba.size(), ba.data());
			fromCb->ReadFromFile(b, 0, bb.size(), bb.data());
			CHECK(ba == f.data && bb == f.data, "%s reads back the written bytes both ways", f.name.c_str());
		}
	}
	delete fromFile;
	delete fromCb;
	std::remove(path.c_str());

	std::printf("zarchive callback: %u checks, %u failed\n", g_checks, g_failed);
	return g_failed ? 1 : 0;
}
