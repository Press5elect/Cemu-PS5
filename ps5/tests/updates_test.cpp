// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a title's package from Nintendo's servers (src/platform/ps5/updates) with one made here: its own
// certificates, a list of files, raw contents and contents in hashed blocks (one with more than 4096 of them,
// so two H3 hashes), files that share their bytes, empty ones and ones that belong to the game. It comes out
// whole through connections that break anywhere, and nothing that was changed gets through.
// With a folder as second argument the package and what it holds are left there (for Cemu's own reader).
#include "updates/Package.h"

#include <openssl/bn.h>
#include <openssl/evp.h>
#include <openssl/rsa.h>

#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <unistd.h>

namespace fs = std::filesystem;
using namespace ps5::updates;
using Bytes = std::vector<uint8_t>;

static int s_failed = 0, s_checks = 0;
static void Check(bool ok, const std::string& what)
{
	++s_checks;
	if (!ok)
		++s_failed;
	std::printf("updates: %s   %s\n", ok ? "ok" : "FAILED", what.c_str());
}

static void Put(Bytes& b, uint64_t v, int size)
{
	for (int i = size - 1; i >= 0; --i)
		b.push_back(static_cast<uint8_t>(v >> (i * 8)));
}
static void Name(Bytes& b, const std::string& s, size_t size)
{
	b.insert(b.end(), s.begin(), s.end());
	b.resize(b.size() + size - s.size());
}
static Bytes Digest(const EVP_MD* kind, const void* data, size_t size)
{
	Bytes out(static_cast<size_t>(EVP_MD_size(kind)));
	EVP_Digest(data, size, out.data(), nullptr, kind, nullptr);
	return out;
}

struct Key
{
	EVP_PKEY* key;
	Bytes modulus;
	explicit Key(unsigned bits) : key(EVP_RSA_gen(bits)), modulus(bits / 8)
	{
		BIGNUM* n = nullptr;
		EVP_PKEY_get_bn_param(key, "n", &n);
		BN_bn2binpad(n, modulus.data(), static_cast<int>(modulus.size()));
		BN_free(n);
	}
	~Key() { EVP_PKEY_free(key); }
	Bytes Sign(const uint8_t* data, size_t size) const
	{
		EVP_MD_CTX* c = EVP_MD_CTX_new();
		size_t n = 0;
		EVP_DigestSignInit(c, nullptr, EVP_sha256(), nullptr, key);
		EVP_DigestSign(c, nullptr, &n, data, size);
		Bytes out(n);
		EVP_DigestSign(c, out.data(), &n, data, size);
		EVP_MD_CTX_free(c);
		return out;
	}
	Bytes Certificate(const Key& by, const std::string& issuer, const std::string& name) const
	{
		Bytes body;
		Name(body, issuer, 64);
		Put(body, 1, 4); // RSA-2048
		Name(body, name, 64);
		Put(body, 0, 4);
		body.insert(body.end(), modulus.begin(), modulus.end());
		Put(body, 0x10001, 4);
		body.resize(body.size() + 52);
		Bytes out;
		Put(out, by.modulus.size() == 512 ? 0x10003 : 0x10004, 4);
		const Bytes signature = by.Sign(body.data(), body.size());
		out.insert(out.end(), signature.begin(), signature.end());
		out.resize(out.size() + 60);
		out.insert(out.end(), body.begin(), body.end());
		return out;
	}
	KeyHash Hash() const
	{
		Bytes b = modulus;
		Put(b, 0x10001, 4);
		KeyHash h;
		std::memcpy(h.data(), Digest(EVP_sha256(), b.data(), b.size()).data(), 32);
		return h;
	}
};

static const std::array<uint8_t, 16> kKey = {1, 2, 3, 5, 8, 13, 21, 34, 55, 89, 144, 233, 121, 98, 219, 61};
static void Encrypt(uint8_t* data, size_t size, const uint8_t* iv)
{
	EVP_CIPHER_CTX* c = EVP_CIPHER_CTX_new();
	int n = 0;
	EVP_EncryptInit_ex(c, EVP_aes_128_cbc(), nullptr, kKey.data(), iv);
	EVP_CIPHER_CTX_set_padding(c, 0);
	EVP_EncryptUpdate(c, data, &n, data, static_cast<int>(size));
	EVP_CIPHER_CTX_free(c);
}

using Server = std::map<std::string, Bytes>;
struct Made
{
	uint32_t id;
	uint16_t type;
	uint64_t size;
	Bytes hash;
};

static std::string FileName(uint32_t id, const char* extension = "")
{
	char text[24];
	std::snprintf(text, sizeof(text), "%08x%s", id, extension);
	return text;
}

static Made Raw(Server& server, uint32_t id, uint16_t index, Bytes plain, bool sha1 = true)
{
	Made m{id, static_cast<uint16_t>(sha1 ? 0x2001 : 0x0001), plain.size(), Digest(sha1 ? EVP_sha1() : EVP_sha256(), plain.data(), plain.size())};
	plain.resize((plain.size() + 15) & ~size_t{15});
	const uint8_t iv[16] = {static_cast<uint8_t>(index >> 8), static_cast<uint8_t>(index)};
	Encrypt(plain.data(), plain.size(), iv);
	server[FileName(id)] = std::move(plain);
	return m;
}

static Made Hashed(Server& server, uint32_t id, Bytes plain)
{
	constexpr size_t kData = 0xFC00;
	const size_t blocks = (plain.size() + kData - 1) / kData;
	plain.resize(blocks * kData);
	const auto level = [](const std::vector<Bytes>& below) {
		std::vector<Bytes> out;
		for (size_t i = 0; i < below.size(); i += 16)
		{
			Bytes table;
			for (size_t k = i; k < i + 16; ++k)
				if (k < below.size())
					table.insert(table.end(), below[k].begin(), below[k].end());
			table.resize(320);
			out.push_back(Digest(EVP_sha1(), table.data(), table.size()));
		}
		return out;
	};
	std::vector<Bytes> h0;
	for (size_t i = 0; i < blocks; ++i)
		h0.push_back(Digest(EVP_sha1(), &plain[i * kData], kData));
	const std::vector<Bytes> h1 = level(h0), h2 = level(h1), h3 = level(h2);
	Bytes stored(blocks * 0x10000);
	for (size_t i = 0; i < blocks; ++i)
	{
		uint8_t* const b = &stored[i * 0x10000];
		const auto table = [&](const std::vector<Bytes>& level, size_t first, size_t at) {
			for (size_t k = 0; k < 16 && first + k < level.size(); ++k)
				std::memcpy(b + at + k * 20, level[first + k].data(), 20);
		};
		table(h0, i / 16 * 16, 0);
		table(h1, i / 256 * 16, 320);
		table(h2, i / 4096 * 16, 640);
		std::memcpy(b + 0x400, &plain[i * kData], kData);
		Encrypt(b + 0x400, kData, h0[i].data());
		const uint8_t none[16] = {};
		Encrypt(b, 0x400, none);
	}
	Bytes top;
	for (const Bytes& h : h3)
		top.insert(top.end(), h.begin(), h.end());
	const Made m{id, 0x2003, stored.size(), Digest(EVP_sha1(), top.data(), top.size())};
	server[FileName(id, ".h3")] = top;
	server[FileName(id)] = std::move(stored);
	return m;
}

struct Node
{
	uint8_t type; // 1 folder, 0x80 the game's own
	std::string name;
	uint32_t a, b; // a file's offset (in units) and size; a folder's parent and end
	uint16_t content;
};

static Bytes Table(const std::vector<Node>& nodes, uint32_t contents)
{
	Bytes out, names;
	Put(out, 0x46535400, 4);
	Put(out, 32, 4);
	Put(out, contents, 4);
	out.resize(0x20);
	for (uint32_t i = 0; i < contents; ++i)
	{
		out.resize(out.size() + 0x14);
		out.push_back(i == 3 || i == 4 ? 2 : 0); // how it is hashed
		out.resize(out.size() + 0xB);
	}
	for (const Node& n : nodes)
	{
		Put(out, uint32_t(n.type) << 24 | uint32_t(names.size()), 4);
		names.insert(names.end(), n.name.begin(), n.name.end());
		names.push_back(0);
		Put(out, n.a, 4);
		Put(out, n.b, 4);
		Put(out, 0x400, 2);
		Put(out, n.content, 2);
	}
	out.insert(out.end(), names.begin(), names.end());
	return out;
}

static Bytes List(const std::vector<Made>& contents, const Key& signer, const Bytes& certificates, bool sealed = true)
{
	Bytes t;
	Put(t, 0x10004, 4);
	t.resize(0x140);
	Name(t, "Root-CA1-CP1", 64);
	t.resize(0x18C);
	Put(t, 0x0005000e10aabb00, 8);
	t.resize(0x1DC);
	Put(t, 208, 2);
	Put(t, contents.size(), 2);
	t.resize(0x204);
	Bytes entries;
	for (size_t i = 0; i < contents.size(); ++i)
	{
		Put(entries, contents[i].id, 4);
		Put(entries, i, 2);
		Put(entries, contents[i].type, 2);
		Put(entries, contents[i].size, 8);
		Bytes hash = contents[i].hash;
		hash.resize(32);
		entries.insert(entries.end(), hash.begin(), hash.end());
	}
	Put(t, 0, 2);
	Put(t, contents.size(), 2);
	const Bytes group = Digest(EVP_sha256(), entries.data(), entries.size());
	t.insert(t.end(), group.begin(), group.end());
	t.resize(0xB04);
	const Bytes groups = Digest(EVP_sha256(), &t[0x204], 0xB04 - 0x204);
	std::memcpy(&t[0x1E4], groups.data(), 32);
	const Bytes signature = signer.Sign(&t[0x140], 0x204 - 0x140);
	if (sealed)
		std::memcpy(&t[4], signature.data(), 256);
	t.insert(t.end(), entries.begin(), entries.end());
	t.insert(t.end(), certificates.begin(), certificates.end());
	return t;
}

static Bytes Pattern(size_t size, uint32_t seed)
{
	Bytes b(size);
	for (uint8_t& v : b)
	{
		seed = seed * 1664525 + 1013904223;
		v = static_cast<uint8_t>(seed >> 24);
	}
	return b;
}
static Bytes Get(const fs::path& path)
{
	std::ostringstream text;
	text << std::ifstream(path, std::ios::binary).rdbuf();
	const std::string s = text.str();
	return Bytes(s.begin(), s.end());
}
static Bytes Part(const Bytes& b, size_t at, size_t size) { return Bytes(b.begin() + long(at), b.begin() + long(at + size)); }

int main(int argc, char** argv)
{
	const fs::path work = fs::path(argc > 1 ? argv[1] : ".") / "updates";
	fs::remove_all(work);
	fs::create_directories(work);
	const Key root(4096), ca(2048), cp(2048), stranger(2048);
	Bytes certificates = cp.Certificate(ca, "Root-CA1", "CP1");
	const Bytes top = ca.Certificate(root, "Root", "CA1");
	certificates.insert(certificates.end(), top.begin(), top.end());

	Server server;
	const Bytes code = Pattern(100001, 1), meta = Pattern(5000, 2), blocks = Pattern(3000000, 3), large = Pattern(4100 * size_t{0xFC00}, 4);
	const std::vector<Node> nodes = {
		{1, "", 0, 15, 0},
		{1, "code", 0, 4, 0},
		{0, "app.xml", 0, 1000, 1},
		{0, "main.rpx", 32, 98977, 1}, // from byte 1024 to the end
		{1, "content", 0, 12, 0},
		{0, "a.bin", 0, 70000, 3},
		{0, "same.bin", 0, 70000, 3}, // the same bytes
		{0, "empty.bin", 3000, 0, 3},
		{1, "sub", 4, 11, 0},
		{0, "b.bin", 2200, 2929600, 3}, // over many blocks, to the end
		{0, "large.bin", 2, uint32_t(large.size() - 64), 4},
		{0x80, "of-the-game.bin", 0, 999999999, 5},
		{1, "meta", 0, 14, 0},
		{0, "meta.xml", 0, 5000, 2},
		{0, "outside.txt", 0, 10, 2}, // not in one of the three
	};
	std::vector<Made> contents;
	contents.push_back(Raw(server, 0x100, 0, Table(nodes, 6)));
	contents.push_back(Raw(server, 0x2F, 1, code));
	contents.push_back(Raw(server, 0x30, 2, meta, false));
	contents.push_back(Hashed(server, 0x31, blocks));
	contents.push_back(Hashed(server, 0x32, large));
	contents.push_back(Raw(server, 0x33, 5, Bytes(4096))); // only the game's file: not downloaded
	server["tmd"] = List(contents, cp, certificates);

	Package package;
	std::string error;
	Check(ReadPackage(server["tmd"], ca.Hash(), package, error) && package.titleId == 0x0005000e10aabb00 && package.version == 208 && package.contents.size() == 6, "a signed list is read " + error);
	const auto refused = [&](const Bytes& tmd, const char* what, const KeyHash& authority) {
		Package p;
		std::string why;
		Check(!ReadPackage(tmd, authority, p, why) && !why.empty(), std::string(what) + ": " + why);
	};
	refused(server["tmd"], "not Nintendo's certificate", kNintendoCa);
	refused(List(contents, stranger, certificates), "signed by another key", ca.Hash());
	refused(List(contents, cp, certificates, false), "not signed", ca.Hash());
	{
		Bytes chain = stranger.Certificate(stranger, "Root-CA1", "CP1");
		chain.insert(chain.end(), top.begin(), top.end());
		refused(List(contents, stranger, chain), "a certificate nobody signed", ca.Hash());
		Bytes t = server["tmd"];
		t[0x1DD] ^= 1;
		refused(t, "another version", ca.Hash());
		t = server["tmd"];
		t[0xB04 + 48 + 20] ^= 1;
		refused(t, "another content's hash", ca.Hash());
		size_t cuts = 0;
		for (size_t size = 0; size < server["tmd"].size(); size += size < 0xA00 ? 97 : 13)
		{
			Package p;
			std::string why;
			cuts += ReadPackage(Part(server["tmd"], 0, size), ca.Hash(), p, why);
		}
		Check(cuts == 0, "cut short anywhere");
	}

	std::map<std::string, unsigned> asked;
	size_t breakEvery = 0, chunk = 16000;
	bool full = false, dead = false;
	uint64_t space = ~0ull;
	Progress progress;
	uint64_t cancelAt = ~0ull;
	Io io;
	io.fetch = [&](const std::string& name, uint64_t from, const Sink& sink, std::string& why) {
		++asked[name];
		const auto it = server.find(name);
		if (it == server.end() || dead)
		{
			why = "no answer";
			return false;
		}
		size_t sent = 0;
		for (size_t at = from; at < it->second.size();)
		{
			size_t n = std::min(chunk, it->second.size() - at);
			const bool breaks = breakEvery && sent + n >= breakEvery;
			if (breaks)
				n = std::min(n, breakEvery - sent);
			if (!sink(&it->second[at], n))
				return false;
			at += n;
			sent += n;
			if (progress.done.load() >= cancelAt)
				progress.cancel.store(true);
			if (breaks && at < it->second.size())
			{
				why = "the connection broke";
				return false;
			}
		}
		return true;
	};
	io.write = [&](const char*, int fd, uint64_t offset, const void* data, size_t size) {
		return !full && pwrite(fd, data, size, off_t(offset)) == ssize_t(size);
	};
	io.free = [&](const std::string&, uint64_t& bytes) { bytes = space; return true; };
	io.wait = [] {};
	int run = 0;
	const auto extract = [&](fs::path* where = nullptr) {
		const fs::path folder = work / ("run" + std::to_string(++run));
		fs::create_directories(folder);
		progress.cancel.store(false);
		asked.clear();
		const Result r = Extract(package, kKey, folder.string(), io, progress);
		if (where)
			*where = folder;
		else
			fs::remove_all(folder);
		return r;
	};
	const auto right = [&](const fs::path& f) {
		size_t files = 0;
		for (const auto& e : fs::recursive_directory_iterator(f))
			files += e.is_regular_file();
		return files == 8 && Get(f / "code/app.xml") == Part(code, 0, 1000) && Get(f / "code/main.rpx") == Part(code, 1024, 98977) &&
			   Get(f / "content/a.bin") == Part(blocks, 0, 70000) && Get(f / "content/same.bin") == Part(blocks, 0, 70000) &&
			   fs::exists(f / "content/empty.bin") && fs::file_size(f / "content/empty.bin") == 0 &&
			   Get(f / "content/sub/b.bin") == Part(blocks, 70400, 2929600) && Get(f / "content/sub/large.bin") == Part(large, 64, large.size() - 64) &&
			   Get(f / "meta/meta.xml") == meta;
	};
	fs::path folder;
	Result r = extract(&folder);
	Check(r.ok && r.files == 8 && right(folder), "every file is right " + r.error);
	Check(!asked.contains("00000033") && progress.done.load() == progress.total.load(), "the game's own content is not downloaded, and the progress ends at its end");
	if (argc > 2)
	{
		const fs::path out = argv[2];
		fs::remove_all(out);
		fs::create_directories(out / "package");
		fs::rename(folder, out / "files");
		for (const auto& [name, data] : server)
		{
			const std::string file = name == "tmd" ? "title.tmd" : name.ends_with(".h3") ? name : name + ".app";
			std::ofstream(out / "package" / file, std::ios::binary).write(reinterpret_cast<const char*>(data.data()), long(data.size()));
		}
	}
	else
		fs::remove_all(folder);

	breakEvery = 1234567;
	chunk = 7919;
	r = extract(&folder);
	Check(r.ok && r.retries > 100 && right(folder), "the same through " + std::to_string(r.retries) + " broken connections " + r.error);
	fs::remove_all(folder);
	breakEvery = 0;
	chunk = 1 << 20;

	const auto fails = [&](const char* what) {
		const Result f = extract();
		Check(!f.ok && !f.error.empty(), std::string(what) + ": " + f.error);
	};
	const auto damaged = [&](const std::string& name, size_t at, const char* what) {
		server[name][at] ^= 0x40;
		fails(what);
		server[name][at] ^= 0x40;
	};
	damaged("00000100", 5, "the list of files damaged");
	damaged("0000002f", 50000, "a raw content damaged");
	damaged("00000031", 0x10000 + 0x500, "a block damaged");
	damaged("00000031", 2 * 0x10000 + 0x20, "a block's H0 damaged");
	damaged("00000031", 2 * 0x10000 + 0x150, "a block's H1 damaged");
	damaged("00000031", 2 * 0x10000 + 0x290, "a block's H2 damaged");
	damaged("00000031.h3", 3, "an H3 damaged");
	damaged("00000032", 4097 * size_t{0x10000} + 0x900, "a block after the 4096th damaged");
	{
		// another block with hashes of its own that fit: only the tables above tell
		Server other;
		Hashed(other, 1, Pattern(3000000, 77));
		const Bytes kept = server["00000031"];
		std::memcpy(server["00000031"].data(), other["00000001"].data(), 0x10000);
		fails("a block of another content");
		server["00000031"] = kept;
		server["00000031"].resize(kept.size() - 0x10000);
		fails("a content cut short");
		server["00000031"] = kept;
		server["00000031"].resize(kept.size() + 5);
		fails("a content too long");
		server["00000031"] = kept;
	}
	full = true;
	fails("nothing can be written");
	full = false;
	space = 100 << 20;
	fails("not enough space");
	space = ~0ull;
	dead = true;
	fails("no connection");
	dead = false;
	cancelAt = 5'000'000;
	r = extract();
	Check(!r.ok && r.error.empty() && progress.done.load() < 8'000'000, "cancelled");
	cancelAt = ~0ull;

	// lists of files that are signed and still wrong
	const auto listed = [&](std::vector<Node> wrong, const char* what) {
		std::vector<Made> changed = contents;
		const Bytes kept = server["00000100"];
		changed[0] = Raw(server, 0x100, 0, Table(wrong, 6));
		const Package before = package;
		std::string why;
		if (!ReadPackage(List(changed, cp, certificates), ca.Hash(), package, why))
			Check(false, why);
		fails(what);
		package = before;
		server["00000100"] = kept;
	};
	auto wrong = nodes;
	wrong[2].name = "../../x";
	listed(wrong, "a name with a path");
	wrong = nodes;
	wrong[8].name = "..";
	listed(wrong, "a folder called ..");
	wrong = nodes;
	wrong[4].b = 99;
	listed(wrong, "a folder past the end");
	wrong = nodes;
	wrong[2].content = 9;
	listed(wrong, "a content that is not there");
	wrong = nodes;
	wrong[3].b = 98978;
	listed(wrong, "a file longer than its content");
	{
		std::vector<Made> changed = contents;
		const Bytes kept = server["00000100"];
		Bytes table = Table(nodes, 6);
		size_t crashed = 0;
		for (size_t size = 0; size < table.size(); size += 11)
		{
			changed[0] = Raw(server, 0x100, 0, Part(table, 0, size));
			std::string why;
			const Package before = package;
			ReadPackage(List(changed, cp, certificates), ca.Hash(), package, why);
			dead = false;
			full = true; // only the list matters
			crashed += extract().ok;
			package = before;
		}
		full = false;
		Check(crashed == 0, "a list of files cut short anywhere");
		server["00000100"] = kept;
	}
	fs::remove_all(work);
	std::printf("updates: %d checks, %d failed\n", s_checks, s_failed);
	return s_failed ? 1 : 0;
}
