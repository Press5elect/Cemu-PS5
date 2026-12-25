// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the graphic packs' download readers on the PC: gfxpack/MiniJson (GitHub's answer about the
// latest release, read as Cemu's DownloadGraphicPacksWindow reads it) and gfxpack/MiniZip (the release's
// ZIP file: stored and deflated entries, each CRC-32 checked; Cemu's rules for names and sizes) and
// gfxpack/PackInstall (the release put in place whole, or the packs that were there kept).
//
//   gfxpack_test WORK_FOLDER [ZIP]
// A ZIP named on the command line (the community release, downloaded by hand) is extracted too and its
// rules.txt files counted.
#include "gfxpack/MiniJson.h"
#include "gfxpack/MiniZip.h"
#include "gfxpack/PackInstall.h"

#include <zlib.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace
{
	int g_failed = 0;
	void Check(bool ok, const char* what)
	{
		std::printf("gfxpack: %s: %s\n", what, ok ? "ok" : "FAILED");
		if (!ok)
			g_failed = 1;
	}

	void Put16(std::vector<uint8_t>& v, uint16_t x) { v.push_back(x & 0xFF); v.push_back(x >> 8); }
	void Put32(std::vector<uint8_t>& v, uint32_t x) { for (int i = 0; i < 4; ++i) v.push_back((x >> (8 * i)) & 0xFF); }

	struct Item
	{
		std::string name;
		std::string data;
		bool deflate = false;
		bool badCrc = false;
	};

	// A ZIP file made here (APPNOTE.TXT's layout), so the test needs no archive tool.
	std::vector<uint8_t> MakeZip(const std::vector<Item>& items)
	{
		std::vector<uint8_t> out, dir;
		for (const Item& it : items)
		{
			std::vector<uint8_t> body(it.data.begin(), it.data.end());
			uint16_t method = 0;
			if (it.deflate)
			{
				z_stream z{};
				deflateInit2(&z, 9, Z_DEFLATED, -MAX_WBITS, 8, Z_DEFAULT_STRATEGY);
				std::vector<uint8_t> packed(deflateBound(&z, static_cast<uLong>(body.size())) + 16);
				z.next_in = body.data();
				z.avail_in = static_cast<uInt>(body.size());
				z.next_out = packed.data();
				z.avail_out = static_cast<uInt>(packed.size());
				deflate(&z, Z_FINISH);
				packed.resize(z.total_out);
				deflateEnd(&z);
				body = packed;
				method = 8;
			}
			uint32_t crc = static_cast<uint32_t>(crc32(crc32(0, Z_NULL, 0), reinterpret_cast<const Bytef*>(it.data.data()), static_cast<uInt>(it.data.size())));
			if (it.badCrc)
				crc ^= 1;
			const uint32_t offset = static_cast<uint32_t>(out.size());
			Put32(out, 0x04034b50); Put16(out, 20); Put16(out, 0); Put16(out, method); Put16(out, 0); Put16(out, 0);
			Put32(out, crc); Put32(out, static_cast<uint32_t>(body.size())); Put32(out, static_cast<uint32_t>(it.data.size()));
			Put16(out, static_cast<uint16_t>(it.name.size())); Put16(out, 0);
			out.insert(out.end(), it.name.begin(), it.name.end());
			out.insert(out.end(), body.begin(), body.end());
			Put32(dir, 0x02014b50); Put16(dir, 20); Put16(dir, 20); Put16(dir, 0); Put16(dir, method); Put16(dir, 0); Put16(dir, 0);
			Put32(dir, crc); Put32(dir, static_cast<uint32_t>(body.size())); Put32(dir, static_cast<uint32_t>(it.data.size()));
			Put16(dir, static_cast<uint16_t>(it.name.size())); Put16(dir, 0); Put16(dir, 0); Put16(dir, 0); Put16(dir, 0); Put32(dir, 0);
			Put32(dir, offset);
			dir.insert(dir.end(), it.name.begin(), it.name.end());
		}
		const uint32_t dirOffset = static_cast<uint32_t>(out.size());
		out.insert(out.end(), dir.begin(), dir.end());
		Put32(out, 0x06054b50); Put16(out, 0); Put16(out, 0); Put16(out, static_cast<uint16_t>(items.size()));
		Put16(out, static_cast<uint16_t>(items.size())); Put32(out, static_cast<uint32_t>(dir.size())); Put32(out, dirOffset);
		Put16(out, 0);
		return out;
	}

	std::string ReadAll(const std::filesystem::path& p)
	{
		std::ifstream f(p, std::ios::binary);
		return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
	}
}

int main(int argc, char** argv)
{
	if (argc < 2)
	{
		std::fprintf(stderr, "usage: gfxpack_test WORK_FOLDER [ZIP]\n");
		return 2;
	}
	namespace fs = std::filesystem;
	using namespace ps5::gfxpack;
	const fs::path work = fs::path(argv[1]) / "gfxpack";
	std::error_code ec;
	fs::remove_all(work, ec);
	fs::create_directories(work);

	// ---- JSON: the shape of GitHub's answer, read as Cemu reads it
	{
		const char* answer = R"({"url":"x","name":"Github991","draft":false,"prerelease":false,"id":12345,"size":3.0e6,)"
							 R"("assets":[{"name":"graphicPacks991.zip","browser_download_url":"https://example.invalid/a\/b.zip","size":3017030}],)"
							 R"("body":"line\none \"quoted\" \u00e9 \ud83d\ude00","null":null})";
		JsonValue v;
		std::string error;
		const bool ok = ParseJson(answer, v, error);
		Check(ok, "a release answer is read");
		const JsonValue* name = v.Member("name");
		Check(name && name->String() && *name->String() == "Github991", "its name");
		const JsonValue* asset = v.Member("assets") ? v.Member("assets")->At(0) : nullptr;
		const JsonValue* url = asset ? asset->Member("browser_download_url") : nullptr;
		Check(url && url->String() && *url->String() == "https://example.invalid/a/b.zip", "assets[0].browser_download_url, with an escaped slash");
		const JsonValue* body = v.Member("body");
		Check(body && body->String() && *body->String() == "line\none \"quoted\" \xC3\xA9 \xF0\x9F\x98\x80", "escapes, \\u and a surrogate pair to UTF-8");
		Check(v.Member("size") && v.Member("size")->number == 3.0e6 && v.Member("null") && v.Member("null")->kind == JsonValue::Kind::Null,
			  "numbers and null");
		Check(v.Member("assets")->At(1) == nullptr && v.Member("nothing") == nullptr, "a missing member or element is nullptr");
		const char* bad[] = {"", "{", "{\"a\":}", "[1,]", "{\"a\" 1}", "\"\\ud800\"", "\"abc", "tru", "{} x", "[01x]", "\"\x01\""};
		bool allRefused = true;
		for (const char* text : bad)
		{
			JsonValue w;
			std::string why;
			if (ParseJson(text, w, why))
			{
				std::printf("gfxpack: JSON %s taken\n", text);
				allRefused = false;
			}
		}
		Check(allRefused, "broken JSON refused, with its place");
		std::string deep(100, '[');
		deep += std::string(100, ']');
		JsonValue w;
		Check(!ParseJson(deep, w, error), "nesting deeper than 64 refused");
	}

	// ---- ZIP: stored and deflated entries, a folder, Cemu's skipped names and empty files
	{
		std::string big(200000, 'x');
		for (size_t i = 0; i < big.size(); ++i)
			big[i] = static_cast<char>('a' + (i * 7 + i / 13) % 26);
		const std::vector<Item> items = {
			{"Pack A/", "", false},
			{"Pack A/rules.txt", "[Definition]\ntitleIds = 0005000010000000\nname = A\nversion = 7\n", false},
			{"Pack A/patch_fps.asm", big, true},
			{"Pack B/rules.txt", "[Definition]\nversion = 7\n", true},
			{"Pack B/empty.txt", "", false},
			{"../escape.txt", "no", false},
			{"Pack C/../../escape2.txt", "no", true},
			{"/absolute.txt", "no", false},
			{"C:evil.txt", "no", false},
		};
		const std::vector<uint8_t> zip = MakeZip(items);
		ZipReader reader;
		std::string error;
		Check(reader.Open(zip.data(), zip.size(), error) && reader.Entries().size() == items.size(), "the central directory is read");
		std::vector<uint8_t> data;
		Check(reader.Read(reader.Entries()[2], data, error) && std::string(data.begin(), data.end()) == big, "a deflated entry inflates to its contents");
		Check(reader.Read(reader.Entries()[1], data, error) && std::string(data.begin(), data.end()) == items[1].data, "a stored entry");
		std::atomic<float> progress{0.f};
		const ExtractResult r = ExtractZip(zip.data(), zip.size(), work / "out", &progress, nullptr);
		Check(r.ok && r.files == 3 && r.skipped == 5, "extracted: three files, the empty one and four bad names skipped");
		Check(ReadAll(work / "out/Pack A/patch_fps.asm") == big && ReadAll(work / "out/Pack B/rules.txt") == items[3].data, "the files' contents");
		Check(!fs::exists(work / "escape.txt") && !fs::exists(work / "escape2.txt") && !fs::exists(work / "out/Pack B/empty.txt"),
			  "nothing written outside the folder, no empty file");
		Check(progress.load() == 1.f, "progress reaches 1");

		std::vector<uint8_t> damaged = MakeZip({{"x/rules.txt", "hello hello hello", true, true}});
		const ExtractResult d = ExtractZip(damaged.data(), damaged.size(), work / "damaged", nullptr, nullptr);
		Check(!d.ok && d.error.find("CRC") != std::string::npos, "a CRC-32 mismatch ends the extraction");
		std::vector<uint8_t> cut(zip.begin(), zip.begin() + zip.size() / 2);
		Check(!reader.Open(cut.data(), cut.size(), error), "a cut-off file is refused");
		std::atomic<bool> cancel{true};
		const ExtractResult c = ExtractZip(zip.data(), zip.size(), work / "cancelled", nullptr, &cancel);
		Check(!c.ok && c.error == "cancelled", "a cancel stops it");
	}

	// ---- the release put in place: whole, or not at all
	{
		const fs::path packs = work / "graphicPacks";
		const std::vector<uint8_t> first = MakeZip({{"Old Pack/rules.txt", "[Definition]\nversion = 7\n", true}});
		InstallResult r = InstallRelease(first.data(), first.size(), packs, "Release1", nullptr, nullptr);
		Check(r.ok && fs::exists(packs / "downloadedGraphicPacks/Old Pack/rules.txt") && DownloadedRelease(packs) == "Release1",
			  "a first release installed, version.txt written");
		const std::vector<uint8_t> second = MakeZip({{"New Pack/rules.txt", "[Definition]\nversion = 7\n", true}});
		r = InstallRelease(second.data(), second.size(), packs, "Release2", nullptr, nullptr);
		Check(r.ok && fs::exists(packs / "downloadedGraphicPacks/New Pack/rules.txt") && !fs::exists(packs / "downloadedGraphicPacks/Old Pack") &&
				  DownloadedRelease(packs) == "Release2",
			  "the next replaces it whole");
		Check(!fs::exists(packs / ".downloadedGraphicPacks.new") && !fs::exists(packs / ".downloadedGraphicPacks.old"), "nothing left aside");
		std::vector<uint8_t> broken = MakeZip({{"Broken Pack/rules.txt", "data data data", true, true}});
		r = InstallRelease(broken.data(), broken.size(), packs, "Release3", nullptr, nullptr);
		Check(!r.ok && fs::exists(packs / "downloadedGraphicPacks/New Pack/rules.txt") && DownloadedRelease(packs) == "Release2" &&
				  !fs::exists(packs / ".downloadedGraphicPacks.new"),
			  "a damaged release leaves the packs that were there");
		std::atomic<bool> cancel{true};
		r = InstallRelease(second.data(), second.size(), packs, "Release4", nullptr, &cancel);
		Check(!r.ok && DownloadedRelease(packs) == "Release2", "a cancelled one too");
	}

	// ---- the community release, when given
	if (argc >= 3)
	{
		std::ifstream f(argv[2], std::ios::binary);
		std::vector<uint8_t> zip((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
		const ExtractResult r = ExtractZip(zip.data(), zip.size(), work / "release", nullptr, nullptr);
		size_t rules = 0;
		for (auto it = fs::recursive_directory_iterator(work / "release", ec); it != fs::recursive_directory_iterator(); it.increment(ec))
			if (it->path().filename() == "rules.txt")
				++rules;
		std::printf("gfxpack: %s: %zu files (%llu bytes) written, %zu skipped, %zu rules.txt%s%s\n", argv[2], r.files,
					static_cast<unsigned long long>(r.bytes), r.skipped, rules, r.ok ? "" : "; FAILED: ", r.error.c_str());
		Check(r.ok && rules > 0, "the release extracts");
	}
	std::printf("gfxpack: %s\n", g_failed ? "FAILED" : "all passed");
	return g_failed;
}
