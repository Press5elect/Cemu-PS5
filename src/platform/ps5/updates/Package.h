// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a title as Nintendo's servers have it, put into a folder as code, content and meta: a game's
// update. Cemu's own Download Manager stores the encrypted files, reads them all to check them, and writes
// each file again; here each block is decrypted, checked and written to its file as it arrives, so an update
// takes its size once and is written once. A connection that breaks goes on where it was.
//
// The files come over plain HTTP, as they do for the console. What they are is signed: the list of contents
// (title.tmd) by a certificate which Nintendo's CA certificate signed, whose key is known here by its hash.
// The list has each content's hash, and a content in blocks has a table of hashes for them. Nothing that
// does not match is kept. The format is the one Cemu reads (Cafe/Filesystem/FST, Cemu/ncrypto).
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ps5::updates
{
	struct Content
	{
		uint32_t id = 0;
		uint16_t index = 0;
		uint16_t type = 0; // 0x0002: in blocks with hashes, 0x2000: SHA-1 (else SHA-256)
		uint64_t size = 0;
		std::array<uint8_t, 32> hash{};
	};

	struct Package
	{
		uint64_t titleId = 0;
		uint16_t version = 0;
		std::vector<Content> contents;
		uint64_t Bytes() const;
	};

	using KeyHash = std::array<uint8_t, 32>; // SHA-256 of an RSA key's modulus and exponent as a certificate has them
	extern const KeyHash kNintendoCa;

	// A title.tmd with the certificates behind it. False and `error` when it is not one, or not signed.
	bool ReadPackage(const std::vector<uint8_t>& tmd, const KeyHash& ca, Package& out, std::string& error);

	using Sink = std::function<bool(const uint8_t* data, size_t size)>;

	struct Io
	{
		// The package's file `name` from byte `from` on. False and `why` when it broke off (what came before counts).
		std::function<bool(const std::string& name, uint64_t from, const Sink& sink, std::string& why)> fetch;
		// `size` bytes at `offset` in `path`, which `fd` has open.
		std::function<bool(const char* path, int fd, uint64_t offset, const void* data, size_t size)> write;
		std::function<bool(const std::string& path, uint64_t& bytes)> free;
		std::function<void()> wait; // before a file is asked for again
	};

	struct Progress
	{
		std::atomic<uint64_t> done{0}, total{0}; // bytes downloaded
		std::atomic<bool> cancel{false};
	};

	struct Result
	{
		bool ok = false;
		std::string error; // "" with ok false: cancelled
		size_t files = 0;
		uint64_t written = 0;
		unsigned retries = 0;
	};

	// Everything into `folder`, which is new. What was written when it fails is the caller's to remove.
	Result Extract(const Package& package, const std::array<uint8_t, 16>& titleKey, const std::string& folder, const Io& io, Progress& progress);
}
