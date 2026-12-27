// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a title from Nintendo's servers. See Package.h.
#include "updates/Package.h"

#include <openssl/bn.h>
#include <openssl/evp.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <map>
#include <memory>
#include <sys/stat.h>
#include <unistd.h>

namespace ps5::updates
{
	// "CA00000003", the certificate the console's own titles are signed under.
	const KeyHash kNintendoCa = {0xbe, 0xf8, 0x34, 0x18, 0xac, 0xc2, 0x89, 0x4a, 0xbc, 0x02, 0x8f, 0xfa, 0x40, 0x98, 0x8d, 0x05, 0x5c, 0xc0, 0x3a, 0x55, 0xe8, 0xfd, 0x14, 0x81, 0xa8, 0x76, 0xfd, 0x50, 0x51, 0x9d, 0x98, 0xc4};

	namespace
	{
		constexpr size_t kBlock = 0x10000, kBlockHashes = 0x400, kBlockData = kBlock - kBlockHashes;
		constexpr size_t kFlush = 1 << 20;
		constexpr uint16_t kHashed = 0x0002, kSha1 = 0x2000;
		constexpr size_t kTmdHeader = 0x204, kInfos = 64, kInfoSize = 36, kTmdContents = kTmdHeader + kInfos * kInfoSize, kTmdContent = 0x30;
		constexpr int kTries = 6; // in a row without a byte

		uint16_t U16(const uint8_t* p) { return static_cast<uint16_t>(p[0] << 8 | p[1]); }
		uint32_t U32(const uint8_t* p) { return static_cast<uint32_t>(U16(p)) << 16 | U16(p + 2); }
		uint64_t U64(const uint8_t* p) { return static_cast<uint64_t>(U32(p)) << 32 | U32(p + 4); }

		struct FreeDigest { void operator()(EVP_MD_CTX* c) const { EVP_MD_CTX_free(c); } };
		struct FreeCipher { void operator()(EVP_CIPHER_CTX* c) const { EVP_CIPHER_CTX_free(c); } };

		std::array<uint8_t, 32> Hash(const EVP_MD* kind, const void* data, size_t size)
		{
			std::array<uint8_t, 32> out{}; // a SHA-1 is followed by zeroes, as in the list
			EVP_Digest(data, size, out.data(), nullptr, kind, nullptr);
			return out;
		}
		std::array<uint8_t, 32> Sha256(const void* data, size_t size) { return Hash(EVP_sha256(), data, size); }
		bool Sha1Is(const void* data, size_t size, const uint8_t* expected) { return std::memcmp(Hash(EVP_sha1(), data, size).data(), expected, 20) == 0; }

		struct Certificate
		{
			std::vector<uint8_t> signature, body, modulus, exponent;
			std::string issuer, name;
		};

		std::string Text(const uint8_t* p, size_t size)
		{
			return std::string(reinterpret_cast<const char*>(p), strnlen(reinterpret_cast<const char*>(p), size));
		}

		// A certificate at `at`, which moves past it. Only RSA ones are in a title's chain.
		bool ReadCertificate(const std::vector<uint8_t>& data, size_t& at, Certificate& out)
		{
			if (data.size() - at < 4)
				return false;
			const uint32_t kind = U32(&data[at]);
			const size_t signature = kind == 0x10003 ? 512 : kind == 0x10004 ? 256 : 0;
			const size_t body = 4 + signature + 60;
			if (!signature || data.size() - at < body + 136)
				return false;
			const uint8_t* const b = &data[at + body];
			const uint32_t key = U32(b + 64);
			const size_t modulus = key == 0 ? 512 : key == 1 ? 256 : 0;
			const size_t size = 136 + modulus + 4 + 52;
			if (!modulus || data.size() - at < body + size)
				return false;
			out.signature.assign(&data[at + 4], &data[at + 4] + signature);
			out.body.assign(b, b + size);
			out.issuer = Text(b, 64);
			out.name = Text(b + 68, 64);
			out.modulus.assign(b + 136, b + 136 + modulus);
			out.exponent.assign(b + 136 + modulus, b + 136 + modulus + 4);
			at += body + size;
			return true;
		}

		// RSASSA-PKCS1-v1_5 with SHA-256; the whole padding is compared.
		bool SignedBy(const Certificate& by, const std::vector<uint8_t>& signature, const uint8_t* body, size_t size)
		{
			static constexpr uint8_t kInfo[] = {0x30, 0x31, 0x30, 0x0d, 0x06, 0x09, 0x60, 0x86, 0x48, 0x01, 0x65, 0x03, 0x04, 0x02, 0x01, 0x05, 0x00, 0x04, 0x20};
			const size_t length = by.modulus.size();
			if (signature.size() != length)
				return false;
			std::vector<uint8_t> expected(length, 0xFF), found(length);
			const auto hash = Sha256(body, size);
			expected[0] = 0;
			expected[1] = 1;
			expected[length - 32 - sizeof(kInfo) - 1] = 0;
			std::memcpy(&expected[length - 32 - sizeof(kInfo)], kInfo, sizeof(kInfo));
			std::memcpy(&expected[length - 32], hash.data(), 32);
			BN_CTX* const context = BN_CTX_new();
			BIGNUM* const n = BN_bin2bn(by.modulus.data(), static_cast<int>(length), nullptr);
			BIGNUM* const e = BN_bin2bn(by.exponent.data(), static_cast<int>(by.exponent.size()), nullptr);
			BIGNUM* const s = BN_bin2bn(signature.data(), static_cast<int>(length), nullptr);
			BIGNUM* const m = BN_new();
			const bool ok = context && n && e && s && m && BN_cmp(s, n) < 0 && BN_mod_exp(m, s, e, n, context) == 1 &&
							BN_bn2binpad(m, found.data(), static_cast<int>(length)) == static_cast<int>(length) && found == expected;
			BN_free(m);
			BN_free(s);
			BN_free(e);
			BN_free(n);
			BN_CTX_free(context);
			return ok;
		}

		// AES-128-CBC going on from call to call; the console's processor has instructions for it, which OpenSSL uses.
		class Decrypt
		{
		public:
			explicit Decrypt(const std::array<uint8_t, 16>& key) : m_key(key), m_context(EVP_CIPHER_CTX_new()) {}
			void Start(const uint8_t* iv)
			{
				EVP_DecryptInit_ex(m_context.get(), EVP_aes_128_cbc(), nullptr, m_key.data(), iv);
				EVP_CIPHER_CTX_set_padding(m_context.get(), 0);
			}
			void Run(uint8_t* data, size_t size)
			{
				int n = 0;
				EVP_DecryptUpdate(m_context.get(), data, &n, data, static_cast<int>(size));
			}

		private:
			std::array<uint8_t, 16> m_key;
			std::unique_ptr<EVP_CIPHER_CTX, FreeCipher> m_context;
		};

		// A content's bytes as they arrive, decrypted and checked, given on in order.
		class Decoder
		{
		public:
			Decoder(const Content& content, const std::array<uint8_t, 16>& key, std::vector<uint8_t> h3, Sink out)
				: m_content(content), m_h3(std::move(h3)), m_out(std::move(out)), m_cipher(key), m_digest(EVP_MD_CTX_new())
			{
				if (!Hashed())
				{
					const uint8_t iv[16] = {static_cast<uint8_t>(content.index >> 8), static_cast<uint8_t>(content.index)};
					m_cipher.Start(iv);
					EVP_DigestInit_ex(m_digest.get(), content.type & kSha1 ? EVP_sha1() : EVP_sha256(), nullptr);
				}
				m_plain.reserve(kFlush + kBlock);
			}
			bool Hashed() const { return m_content.type & kHashed; }
			// What is downloaded of it.
			static uint64_t Stored(const Content& c) { return (c.size + 15) & ~uint64_t{15}; }

			bool Add(const uint8_t* data, size_t size)
			{
				if (size > Stored(m_content) - m_received)
					return Fail("a file is longer than it should be");
				m_received += size;
				while (size)
				{
					const size_t n = std::min(size, kBlock - m_filled);
					std::memcpy(m_block + m_filled, data, n);
					m_filled += n;
					data += n;
					size -= n;
					if (m_filled == kBlock && !Block())
						return false;
				}
				return true;
			}
			bool End()
			{
				if (m_received != Stored(m_content))
					return Fail("a file is shorter than it should be");
				if (m_filled && !Block())
					return false;
				if (!Hashed())
				{
					std::array<uint8_t, 32> hash{};
					EVP_DigestFinal_ex(m_digest.get(), hash.data(), nullptr);
					if (hash != m_content.hash)
						return Fail("a file arrived damaged");
				}
				return Flush();
			}
			uint64_t Received() const { return m_received; }
			const std::string& Error() const { return m_error; }

		private:
			bool Fail(const char* why)
			{
				if (m_error.empty())
					m_error = why;
				return false;
			}
			bool Block()
			{
				const size_t size = m_filled;
				m_filled = 0;
				if (!Hashed())
				{
					m_cipher.Run(m_block, size);
					const size_t n = static_cast<size_t>(std::min<uint64_t>(size, m_content.size - m_given));
					EVP_DigestUpdate(m_digest.get(), m_block, n);
					return Give(m_block, n);
				}
				if (size != kBlock)
					return Fail("a file ends within a block");
				// H0: each of 16 blocks; H1: 16 tables of those; H2: 16 of those; H3, the .h3 file: all of those
				const uint8_t none[16] = {};
				m_cipher.Start(none);
				m_cipher.Run(m_block, kBlockHashes);
				const uint8_t *h0 = m_block, *h1 = h0 + 320, *h2 = h1 + 320;
				m_cipher.Start(h0 + m_index % 16 * 20);
				m_cipher.Run(m_block + kBlockHashes, kBlockData);
				if (!Sha1Is(m_block + kBlockHashes, kBlockData, h0 + m_index % 16 * 20) || !Sha1Is(h0, 320, h1 + m_index / 16 % 16 * 20) ||
					!Sha1Is(h1, 320, h2 + m_index / 256 % 16 * 20) || (m_index / 4096 + 1) * 20 > m_h3.size() || !Sha1Is(h2, 320, &m_h3[m_index / 4096 * 20]))
					return Fail("a file arrived damaged");
				++m_index;
				return Give(m_block + kBlockHashes, kBlockData);
			}
			bool Give(const uint8_t* data, size_t size)
			{
				m_given += size;
				m_plain.insert(m_plain.end(), data, data + size);
				return m_plain.size() < kFlush || Flush();
			}
			bool Flush()
			{
				const bool ok = m_plain.empty() || m_out(m_plain.data(), m_plain.size());
				m_plain.clear();
				return ok || Fail("it could not be written");
			}

			const Content m_content;
			const std::vector<uint8_t> m_h3;
			const Sink m_out;
			Decrypt m_cipher;
			std::unique_ptr<EVP_MD_CTX, FreeDigest> m_digest;
			uint8_t m_block[kBlock];
			size_t m_filled = 0, m_index = 0;
			uint64_t m_received = 0, m_given = 0;
			std::vector<uint8_t> m_plain;
			std::string m_error;
		};

		struct Target
		{
			std::string path;
			uint64_t offset = 0, size = 0; // in its content
		};
		struct Layout
		{
			std::vector<std::string> folders;
			std::map<uint16_t, std::vector<Target>> files; // by the content's index
			uint64_t bytes = 0;
			size_t count = 0;
		};

		// The first content: the folders and files, and where each file is.
		bool ReadLayout(const std::vector<uint8_t>& fst, Layout& out)
		{
			if (fst.size() < 0x20 || U32(&fst[0]) != 0x46535400)
				return false;
			const uint64_t unit = U32(&fst[4]), clusters = U32(&fst[8]), table = 0x20 + clusters * 0x20;
			if (clusters > 0x1000 || !unit || unit > 0x10000 || table + 16 > fst.size())
				return false;
			const auto entry = [&](uint64_t i) { return &fst[table + i * 16]; };
			const uint64_t count = U32(entry(0) + 8), names = table + count * 16;
			if (!(entry(0)[0] & 1) || !count || count > 0x100000 || names >= fst.size())
				return false;
			struct Open
			{
				uint64_t end;
				std::string path;
				bool wanted;
			};
			std::vector<Open> open{{count, "", true}};
			for (uint64_t i = 1; i < count; ++i)
			{
				while (i >= open.back().end)
					open.pop_back();
				const uint8_t* const e = entry(i);
				const uint64_t at = names + (U32(e) & 0xFFFFFF);
				if (at >= fst.size())
					return false;
				const std::string name = Text(&fst[at], fst.size() - at);
				if (at + name.size() >= fst.size() || name.empty() || name == "." || name == ".." || name.find_first_of("/\\") != std::string::npos)
					return false;
				const std::string path = open.back().path.empty() ? name : open.back().path + "/" + name;
				// 0x80: not in this package (an update's list has the game's files too)
				bool wanted = open.back().wanted && !(e[0] & 0x80);
				if (e[0] & 1)
				{
					const uint64_t end = U32(e + 8);
					if (end <= i || end > open.back().end)
						return false;
					if (open.back().path.empty() && name != "code" && name != "content" && name != "meta")
						wanted = false;
					if (wanted)
						out.folders.push_back(path);
					open.push_back({end, path, wanted});
				}
				else if (wanted && open.size() > 1)
				{
					const uint16_t cluster = U16(e + 14);
					if (cluster >= clusters)
						return false;
					out.files[cluster].push_back({path, U32(e + 4) * unit, U32(e + 8)});
					out.bytes += U32(e + 8);
					++out.count;
				}
			}
			for (auto& [cluster, files] : out.files)
				std::stable_sort(files.begin(), files.end(), [](const Target& a, const Target& b) { return a.offset < b.offset; });
			return true;
		}

		std::string Name(uint32_t id, const char* extension = "")
		{
			char text[24];
			std::snprintf(text, sizeof(text), "%08x%s", id, extension);
			return text;
		}

		// A content's files, filled in order from its bytes. Two files can share the same ones.
		class Files
		{
		public:
			Files(const std::string& folder, const std::vector<Target>& targets, const Io& io) : m_folder(folder), m_targets(targets), m_io(io), m_open(targets.size(), -1) {}
			~Files()
			{
				for (const int fd : m_open)
					if (fd >= 0)
						::close(fd);
			}
			bool Add(const uint8_t* data, size_t size)
			{
				const uint64_t end = m_at + size;
				for (size_t i = m_first; i < m_targets.size() && m_targets[i].offset < end; ++i)
				{
					const Target& t = m_targets[i];
					const uint64_t from = std::max(m_at, t.offset), to = std::min(end, t.offset + t.size);
					if (from < to && !(Open(i) && m_io.write(Path(i).c_str(), m_open[i], from - t.offset, data + (from - m_at), to - from)))
						return false;
					if (from < to && to == t.offset + t.size && !Close(i))
						return false;
				}
				while (m_first < m_targets.size() && m_targets[m_first].offset + m_targets[m_first].size <= end)
					++m_first;
				m_at = end;
				return true;
			}
			// The empty ones; false when one was not filled.
			bool End()
			{
				for (size_t i = 0; i < m_targets.size(); ++i)
				{
					if (m_targets[i].size == 0 && !(Open(i) && Close(i)))
						return false;
					if (m_targets[i].offset + m_targets[i].size > m_at && m_targets[i].size)
						return false;
				}
				return true;
			}

		private:
			std::string Path(size_t i) const { return m_folder + "/" + m_targets[i].path; }
			bool Open(size_t i)
			{
				if (m_open[i] < 0)
					m_open[i] = ::open(Path(i).c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0777);
				return m_open[i] >= 0;
			}
			bool Close(size_t i)
			{
				const int fd = m_open[i];
				m_open[i] = -1;
				return ::close(fd) == 0;
			}
			const std::string& m_folder;
			const std::vector<Target>& m_targets;
			const Io& m_io;
			std::vector<int> m_open;
			size_t m_first = 0;
			uint64_t m_at = 0;
		};
	}

	uint64_t Package::Bytes() const
	{
		uint64_t bytes = 0;
		for (const Content& c : contents)
			bytes += Decoder::Stored(c);
		return bytes;
	}

	bool ReadPackage(const std::vector<uint8_t>& tmd, const KeyHash& ca, Package& out, std::string& error)
	{
		const auto fail = [&error](const char* why) {
			error = why;
			return false;
		};
		if (tmd.size() < kTmdContents || U32(&tmd[0]) != 0x10004)
			return fail("the server's answer is not a title's");
		const size_t count = U16(&tmd[0x1DE]);
		size_t at = kTmdContents + count * kTmdContent;
		if (at > tmd.size())
			return fail("the server's answer is cut short");
		// who signed it
		Certificate authority, signer;
		while (at < tmd.size())
		{
			Certificate c;
			if (!ReadCertificate(tmd, at, c))
				return fail("its certificates can't be read");
			std::vector<uint8_t> key = c.modulus;
			key.insert(key.end(), c.exponent.begin(), c.exponent.end());
			if (Sha256(key.data(), key.size()) == ca)
				authority = std::move(c);
			else if (c.name.starts_with("CP"))
				signer = std::move(c);
		}
		const std::vector<uint8_t> signature(&tmd[4], &tmd[4 + 256]);
		if (authority.modulus.empty() || signer.modulus.empty() || !SignedBy(authority, signer.signature, signer.body.data(), signer.body.size()) ||
			!SignedBy(signer, signature, &tmd[0x140], kTmdHeader - 0x140))
			return fail("it is not signed by Nintendo");
		// the signed part has the hash of 64 groups, a group the hash of its contents
		if (std::memcmp(Sha256(&tmd[kTmdHeader], kInfos * kInfoSize).data(), &tmd[0x1E4], 32) != 0)
			return fail("its list of contents was changed");
		std::vector<bool> covered(count, false);
		for (size_t i = 0; i < kInfos; ++i)
		{
			const uint8_t* const info = &tmd[kTmdHeader + i * kInfoSize];
			const size_t first = U16(info), number = U16(info + 2);
			if (!number)
				continue;
			if (first + number > count || std::memcmp(Sha256(&tmd[kTmdContents + first * kTmdContent], number * kTmdContent).data(), info + 4, 32) != 0)
				return fail("its list of contents was changed");
			std::fill_n(covered.begin() + static_cast<std::ptrdiff_t>(first), number, true);
		}
		if (!count || std::find(covered.begin(), covered.end(), false) != covered.end())
			return fail("its list of contents was changed");
		out = {};
		out.titleId = U64(&tmd[0x18C]);
		out.version = U16(&tmd[0x1DC]);
		for (size_t i = 0; i < count; ++i)
		{
			const uint8_t* const e = &tmd[kTmdContents + i * kTmdContent];
			Content c;
			c.id = U32(e);
			c.index = U16(e + 4);
			c.type = U16(e + 6);
			c.size = U64(e + 8);
			std::memcpy(c.hash.data(), e + 16, 32);
			if (c.size > (uint64_t{1} << 40))
				return fail("its list of contents can't be read");
			out.contents.push_back(c);
		}
		return true;
	}

	Result Extract(const Package& package, const std::array<uint8_t, 16>& titleKey, const std::string& folder, const Io& io, Progress& progress)
	{
		Result result;
		const auto fail = [&](const std::string& why) {
			if (!progress.cancel.load())
				result.error = why;
			return result;
		};
		// A whole file, however often the connection breaks.
		const auto fetch = [&](const std::string& name, const Sink& sink, std::string& why) {
			uint64_t received = 0;
			for (int tries = 0;;)
			{
				bool refused = false;
				const uint64_t before = received;
				const bool ok = io.fetch(name, received, [&](const uint8_t* data, size_t size) {
					if (progress.cancel.load() || !sink(data, size))
					{
						refused = true;
						return false;
					}
					received += size;
					return true;
				}, why);
				if (ok || refused || progress.cancel.load())
					return ok && !refused;
				tries = received > before ? 1 : tries + 1;
				if (tries >= kTries)
					return false;
				++result.retries;
				io.wait();
			}
		};
		// A content into `out`: "" when it is all there and right.
		const auto content = [&](const Content& c, const Sink& out) -> std::string {
			std::vector<uint8_t> h3;
			std::string why;
			if (c.type & kHashed)
			{
				const uint64_t size = (c.size / kBlock + 4095) / 4096 * 20;
				if (!(c.type & kSha1) || !c.size || c.size % kBlock)
					return "it has a content of an unknown kind";
				if (!fetch(Name(c.id, ".h3"), [&](const uint8_t* data, size_t n) {
						h3.insert(h3.end(), data, data + n);
						return h3.size() <= size;
					}, why))
					return h3.size() > size ? "a file arrived damaged" : why;
				if (h3.size() != size || !Sha1Is(h3.data(), h3.size(), c.hash.data()))
					return "a file arrived damaged";
			}
			const auto decoder = std::make_unique<Decoder>(c, titleKey, std::move(h3), out);
			if (!fetch(Name(c.id), [&](const uint8_t* data, size_t n) {
					if (!decoder->Add(data, n))
						return false;
					progress.done.fetch_add(n);
					return true;
				}, why))
				return decoder->Error().empty() ? why : decoder->Error();
			return decoder->End() ? "" : decoder->Error();
		};

		std::map<uint16_t, const Content*> byIndex;
		for (const Content& c : package.contents)
			byIndex[c.index] = &c;
		if (!byIndex.contains(0) || byIndex[0]->size > (64u << 20))
			return fail("it has no list of files");
		progress.done.store(0);
		progress.total.store(package.Bytes());
		std::vector<uint8_t> fst;
		if (const std::string why = content(*byIndex[0], [&fst](const uint8_t* data, size_t n) {
				fst.insert(fst.end(), data, data + n);
				return true;
			}); !why.empty())
			return fail(why);
		Layout layout;
		if (!ReadLayout(fst, layout))
			return fail("its list of files can't be read");
		uint64_t total = progress.done.load();
		for (const auto& [index, files] : layout.files)
		{
			if (!byIndex.contains(index) || index == 0)
				return fail("its list of files names a content it does not have");
			total += Decoder::Stored(*byIndex[index]);
		}
		progress.total.store(total);
		uint64_t space = 0;
		if (io.free(folder, space) && space < layout.bytes + (64ull << 20))
		{
			char text[128];
			std::snprintf(text, sizeof(text), "there is not enough space: it needs %.1f GB, and %.1f GB are free", double(layout.bytes) / 1e9, double(space) / 1e9);
			return fail(text);
		}
		for (const std::string& path : layout.folders)
			if (::mkdir((folder + "/" + path).c_str(), 0777) != 0 && errno != EEXIST)
				return fail("it could not be written");
		for (const auto& [index, targets] : layout.files)
		{
			Files files(folder, targets, io);
			if (const std::string why = content(*byIndex[index], [&files](const uint8_t* data, size_t n) { return files.Add(data, n); }); !why.empty())
				return fail(why);
			if (!files.End())
				return fail("a file in it is not whole");
		}
		if (progress.cancel.load())
			return result;
		result.ok = true;
		result.files = layout.count;
		result.written = layout.bytes;
		return result;
	}
}
