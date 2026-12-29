// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the guest's memory in save states. See StateMemory.h.
#include "Cafe/SaveState/StateMemory.h"

#include "Cafe/HW/Espresso/Recompiler/PPCRecompiler.h"
#include "Cafe/HW/MMU/MMU.h"
#include "Common/FileStream.h"
#include "util/crypto/crc32.h"

#include <fcntl.h>
#include <openssl/evp.h>
#include <unistd.h>
#include <zstd.h>

namespace SaveState
{
	namespace
	{
		// The memory goes in pieces of 64 blocks of 64 KiB. A piece says which of its blocks are not empty, and has those.
		constexpr uint32 kBlock = 64 * 1024;
		constexpr uint32 kPiece = 64 * kBlock;
		// The parts: a cut where 14 bits of the last bytes' hash are zero.
		constexpr uint32 kSmallest = 4 * 1024;
		constexpr uint32 kLargest = 64 * 1024;
		constexpr uint64 kCut = 0x3FFFull << 50;
		constexpr uint32 kGroup = 4 * 1024 * 1024; // parts are compressed together in groups of this size
		constexpr int kLevel = 3;				   // higher ones take a few percent off for several times the time

		constexpr char kMagic[8] = {'C', 'P', 'S', '5', 'P', 'A', 'C', 'K'};
		constexpr uint32 kVersion = 1;

		using Hash = std::array<uint8, 16>;
		struct HashOfHash
		{
			size_t operator()(const Hash& hash) const
			{
				size_t value;
				memcpy(&value, hash.data(), sizeof(value));
				return value;
			}
		};

		// a pack: this header, its parts, its groups, and the groups' data
		struct PackHeader
		{
			char magic[8];
			uint32 version;
			uint32 parts;
			uint32 groups;
			uint32 crc; // of the two lists
			uint64 size; // the file's
		};
		struct PackPart
		{
			Hash hash;
			uint32 size;
			uint32 group;
			uint32 offset; // in the group
		};
		struct PackGroup
		{
			uint64 at; // in the file
			uint32 packed;
			uint32 full;
			uint32 crc; // of the packed data
			uint32 unused;
		};
		static_assert(sizeof(PackHeader) == 32 && sizeof(PackPart) == 28 && sizeof(PackGroup) == 24);

		struct Pack
		{
			PackName name;
			fs::path path;
			std::vector<PackPart> parts;
			std::vector<PackGroup> groups;
		};

		// what a state names
		struct Part
		{
			uint32 pack;
			uint32 part;
		};

		constexpr std::array<uint64, 256> kGear = [] {
			std::array<uint64, 256> table{};
			uint64 state = 0x43505335;
			for (uint64& value : table)
			{
				uint64 z = state += 0x9E3779B97F4A7C15ull;
				z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
				z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
				value = z ^ (z >> 31);
			}
			return table;
		}();

		uint32 PartSize(const uint8* data, uint32 size)
		{
			if (size <= kSmallest)
				return size;
			const uint32 most = std::min(size, kLargest);
			uint64 hash = 0;
			for (uint32 i = kSmallest; i < most; i++)
			{
				hash = (hash << 1) + kGear[data[i]];
				if (!(hash & kCut))
					return i + 1;
			}
			return most;
		}

		Hash HashOf(const uint8* data, uint32 size)
		{
			uint8 digest[EVP_MAX_MD_SIZE];
			unsigned int length = 0;
			cemu_assert(EVP_Digest(data, size, digest, &length, EVP_sha1(), nullptr) == 1 && length >= sizeof(Hash));
			Hash hash;
			memcpy(hash.data(), digest, sizeof(hash));
			return hash;
		}

		bool IsInState(const MMURange* range)
		{
			switch (range->areaId)
			{
			case MMU_MEM_AREA_ID::IOSU_PRIVATE: // the system services' own
			case MMU_MEM_AREA_ID::RPLLOADER:	// the loader's workspace
			case MMU_MEM_AREA_ID::SHAREDDATA:	// fonts, the same in every run
				return false;
			default:
				return range->isMapped();
			}
		}

		uint32 FullSize(uint32 bytes, uint64 blocks)
		{
			uint32 full = 0;
			for (uint32 offset = 0; offset < bytes; offset += kBlock)
				if (blocks >> (offset / kBlock) & 1)
					full += std::min(kBlock, bytes - offset);
			return full;
		}

		// where the bytes `from` to `from + size` of a piece's blocks are in the guest's memory: with(address, bytes), in order
		template<typename T>
		void ForEachSpan(uint32 address, uint32 bytes, uint64 blocks, uint32 from, uint32 size, const T& with)
		{
			uint32 at = 0; // of the block, in the piece's blocks
			for (uint32 offset = 0; offset < bytes && size != 0; offset += kBlock)
			{
				if (!(blocks >> (offset / kBlock) & 1))
					continue;
				const uint32 block = std::min(kBlock, bytes - offset);
				if (from < at + block)
				{
					const uint32 count = std::min(size, at + block - from);
					with(address + offset + (from - at), count);
					from += count;
					size -= count;
				}
				at += block;
			}
		}

		fs::path PathOf(const fs::path& folder, uint32 number)
		{
			return folder / fmt::format("shared{}.pack", number);
		}

		// the lists of a pack; false: it is not there, or not the one that is meant
		bool ReadLists(const fs::path& folder, const PackName& name, Pack& pack)
		{
			pack.name = name;
			pack.path = PathOf(folder, name.number);
			std::unique_ptr<FileStream> file(FileStream::openFile2(pack.path));
			PackHeader header;
			if (!file || file->readData(&header, sizeof(header)) != sizeof(header) || memcmp(header.magic, kMagic, sizeof(kMagic)) != 0 || header.version != kVersion ||
				header.crc != name.crc || header.size != file->GetSize() ||
				sizeof(header) + static_cast<uint64>(header.parts) * sizeof(PackPart) + static_cast<uint64>(header.groups) * sizeof(PackGroup) > header.size)
				return false;
			pack.parts.resize(header.parts);
			pack.groups.resize(header.groups);
			const uint32 partBytes = header.parts * sizeof(PackPart), groupBytes = header.groups * sizeof(PackGroup);
			if (file->readData(pack.parts.data(), partBytes) != partBytes || file->readData(pack.groups.data(), groupBytes) != groupBytes ||
				crc32_calc(crc32_calc(0, pack.parts.data(), partBytes), pack.groups.data(), groupBytes) != header.crc)
				return false;
			return std::ranges::all_of(pack.parts, [&](const PackPart& part) { return part.group < pack.groups.size() && static_cast<uint64>(part.offset) + part.size <= pack.groups[part.group].full; }) &&
				   std::ranges::all_of(pack.groups, [&](const PackGroup& group) { return group.full <= kGroup && group.at <= header.size && group.packed <= header.size - group.at; });
		}
	} // namespace

	bool WriteAll(const Storage& storage, const std::string& path, int file, uint64& offset, const void* data, uint64 size)
	{
		for (const uint8* bytes = static_cast<const uint8*>(data); size != 0;)
		{
			const size_t step = std::min<uint64>(size, 16 * 1024 * 1024);
			if (!(storage.write ? storage.write(path.c_str(), file, offset, bytes, step) : pwrite(file, bytes, step, static_cast<off_t>(offset)) == static_cast<ssize_t>(step)))
				return false;
			offset += step;
			bytes += step;
			size -= step;
		}
		return true;
	}

	bool PutInPlace(const Storage& storage, const fs::path& from, const fs::path& to)
	{
		if (storage.replace)
			return storage.replace(from, to);
		std::error_code ec;
		fs::rename(from, to, ec);
		return !ec;
	}

	std::vector<std::pair<uint32, uint32>> MemoryRanges()
	{
		std::vector<std::pair<uint32, uint32>> ranges;
		for (const MMURange* range : memory_getMMURanges())
			if (IsInState(range))
				ranges.emplace_back(range->getBase(), range->getSize());
		std::ranges::sort(ranges);
		return ranges;
	}

	// ---- saving ----

	struct MemorySaver::Data
	{
		struct NewPart
		{
			uint32 piece;
			uint32 from; // in the piece's blocks
			uint32 size;
		};
		fs::path folder;
		std::vector<Pack> packs; // those of the other states, then those of the state that is replaced
		size_t stay = 0;		 // how many the first are
		std::vector<uint32> used; // the packs the state names, in its order
		Pack made;
		std::vector<std::vector<uint8>> data; // of the new pack's groups
		uint64 newBytes = 0, sharedBytes = 0;
	};

	MemorySaver::MemorySaver(const fs::path& folder, const std::vector<PackName>& others, const std::vector<PackName>& own) : d(std::make_unique<Data>())
	{
		d->folder = folder;
		const auto add = [&](const std::vector<PackName>& names) {
			for (const PackName& name : names)
			{
				if (std::ranges::any_of(d->packs, [&](const Pack& pack) { return pack.name.number == name.number; }))
					continue;
				Pack pack;
				if (ReadLists(folder, name, pack))
					d->packs.push_back(std::move(pack));
			}
		};
		add(others);
		d->stay = d->packs.size();
		add(own);
	}

	MemorySaver::~MemorySaver() = default;
	uint64 MemorySaver::NewBytes() const { return d->newBytes; }
	uint64 MemorySaver::SharedBytes() const { return d->sharedBytes; }

	void MemorySaver::Collect(PS5StateStream& s)
	{
		struct Found
		{
			Hash hash;
			uint32 size;
		};
		struct Piece
		{
			uint32 address, bytes;
			uint64 blocks = 0;
			std::vector<Found> found;
		};
		std::vector<Piece> pieces;
		for (const auto& [address, size] : MemoryRanges())
			for (uint32 offset = 0; offset < size; offset += kPiece)
				pieces.push_back({address + offset, std::min(kPiece, size - offset)});
		PS5StateOnAllCores(pieces.size(), [&](size_t i) {
			Piece& piece = pieces[i];
			std::vector<uint8> full;
			full.reserve(piece.bytes);
			for (uint32 offset = 0; offset < piece.bytes; offset += kBlock)
			{
				const uint32 size = std::min(kBlock, piece.bytes - offset);
				const uint8* const block = memory_base + piece.address + offset;
				if (block[0] == 0 && memcmp(block, block + 1, size - 1) == 0)
					continue;
				piece.blocks |= 1ull << (offset / kBlock);
				full.insert(full.end(), block, block + size);
			}
			for (uint32 from = 0; from < full.size();)
			{
				const uint32 size = PartSize(full.data() + from, static_cast<uint32>(full.size()) - from);
				piece.found.push_back({HashOf(full.data() + from, size), size});
				from += size;
			}
		});
		std::erase_if(pieces, [](const Piece& piece) { return !piece.blocks; });

		// Where each part is. A pack that only the replaced state has is worth keeping while this one needs half of it.
		std::unordered_map<Hash, Part, HashOfHash> known;
		std::unordered_set<Hash, HashOfHash> wanted;
		for (const Piece& piece : pieces)
			for (const Found& found : piece.found)
				wanted.insert(found.hash);
		for (uint32 n = 0; n < d->packs.size(); n++)
		{
			const Pack& pack = d->packs[n];
			uint64 all = 0, needed = 0;
			for (const PackPart& part : pack.parts)
			{
				all += part.size;
				needed += wanted.contains(part.hash) && !known.contains(part.hash) ? part.size : 0;
			}
			if (n >= d->stay && needed * 2 < all)
				continue;
			for (uint32 i = 0; i < pack.parts.size(); i++)
				known.try_emplace(pack.parts[i].hash, Part{n, i});
		}

		const uint32 madeNumber = d->packs.size();
		std::vector<uint32> place(d->packs.size() + 1, UINT32_MAX); // of a pack in the state's list
		const auto placeOf = [&](uint32 pack) {
			if (place[pack] == UINT32_MAX)
			{
				place[pack] = d->used.size();
				d->used.push_back(pack);
			}
			return place[pack];
		};
		std::vector<Data::NewPart> newParts;
		uint32 count = pieces.size();
		s.Pod(count);
		for (uint32 n = 0; n < pieces.size(); n++)
		{
			Piece& piece = pieces[n];
			s.Pod(piece.address);
			s.Pod(piece.blocks);
			std::vector<Part> parts;
			parts.reserve(piece.found.size());
			uint32 from = 0;
			for (const Found& found : piece.found)
			{
				const auto [it, isNew] = known.try_emplace(found.hash, Part{madeNumber, static_cast<uint32>(d->made.parts.size())});
				if (isNew)
				{
					if (d->made.groups.empty() || d->made.groups.back().full + found.size > kGroup)
						d->made.groups.emplace_back();
					PackGroup& group = d->made.groups.back();
					d->made.parts.push_back({found.hash, found.size, static_cast<uint32>(d->made.groups.size() - 1), group.full});
					group.full += found.size;
					newParts.push_back({n, from, found.size});
				}
				else if (it->second.pack != madeNumber)
					d->sharedBytes += found.size;
				parts.push_back({placeOf(it->second.pack), it->second.part});
				from += found.size;
			}
			s.Vector(parts);
		}
		if (d->made.groups.empty())
			return;

		std::vector<size_t> firstOf(d->made.groups.size() + 1, newParts.size());
		for (size_t i = newParts.size(); i-- > 0;)
			firstOf[d->made.parts[i].group] = i;
		d->data.resize(d->made.groups.size());
		PS5StateOnAllCores(d->made.groups.size(), [&](size_t g) {
			PackGroup& group = d->made.groups[g];
			std::vector<uint8> full;
			full.reserve(group.full);
			for (size_t i = firstOf[g]; i < firstOf[g + 1]; i++)
			{
				const Data::NewPart& part = newParts[i];
				const Piece& piece = pieces[part.piece];
				ForEachSpan(piece.address, piece.bytes, piece.blocks, part.from, part.size, [&](uint32 address, uint32 size) { full.insert(full.end(), memory_base + address, memory_base + address + size); });
			}
			std::vector<uint8> packed(ZSTD_compressBound(full.size()));
			const size_t size = ZSTD_compress(packed.data(), packed.size(), full.data(), full.size(), kLevel);
			cemu_assert(!ZSTD_isError(size));
			d->data[g].assign(packed.begin(), packed.begin() + static_cast<ptrdiff_t>(size));
			group.packed = static_cast<uint32>(size);
			group.crc = crc32_calc(d->data[g].data(), size);
		});

		uint32 number = 1;
		std::error_code ec;
		for (const auto& entry : fs::directory_iterator(d->folder, ec))
			if (unsigned other = 0; std::sscanf(_pathToUtf8(entry.path().filename()).c_str(), "shared%u.pack", &other) == 1)
				number = std::max(number, other + 1);
		uint64 at = sizeof(PackHeader) + d->made.parts.size() * sizeof(PackPart) + d->made.groups.size() * sizeof(PackGroup);
		for (PackGroup& group : d->made.groups)
		{
			group.at = at;
			at += group.packed;
		}
		d->newBytes = at;
		d->made.path = PathOf(d->folder, number);
		d->made.name = {number, crc32_calc(crc32_calc(0, d->made.parts.data(), d->made.parts.size() * sizeof(PackPart)), d->made.groups.data(), d->made.groups.size() * sizeof(PackGroup))};
	}

	std::vector<PackName> MemorySaver::Packs() const
	{
		std::vector<PackName> names;
		for (const uint32 pack : d->used)
			names.push_back(pack < d->packs.size() ? d->packs[pack].name : d->made.name);
		return names;
	}

	bool MemorySaver::Write(const Storage& storage)
	{
		if (d->newBytes == 0)
			return true;
		fs::path temporary = d->made.path;
		temporary += ".new";
		const std::string path = _pathToUtf8(temporary);
		PackHeader header{};
		memcpy(header.magic, kMagic, sizeof(kMagic));
		header.version = kVersion;
		header.parts = d->made.parts.size();
		header.groups = d->made.groups.size();
		header.crc = d->made.name.crc;
		header.size = d->newBytes;
		uint64 offset = 0;
		bool written = false;
		if (const int file = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666); file >= 0)
		{
			// in large steps: each is a request of its own to the write helper
			std::vector<uint8> step;
			const auto add = [&](const void* data, size_t size) {
				const uint8* const bytes = static_cast<const uint8*>(data);
				step.insert(step.end(), bytes, bytes + size);
				if (step.size() < 8 * 1024 * 1024)
					return true;
				const bool right = WriteAll(storage, path, file, offset, step.data(), step.size());
				step.clear();
				return right;
			};
			written = add(&header, sizeof(header)) && add(d->made.parts.data(), d->made.parts.size() * sizeof(PackPart)) && add(d->made.groups.data(), d->made.groups.size() * sizeof(PackGroup));
			for (std::vector<uint8>& data : d->data)
			{
				written = written && add(data.data(), data.size());
				std::vector<uint8>().swap(data);
			}
			written = written && WriteAll(storage, path, file, offset, step.data(), step.size());
			written = (close(file) == 0) && written;
		}
		std::error_code ec;
		written = written && fs::file_size(temporary, ec) == d->newBytes && !ec && PutInPlace(storage, temporary, d->made.path);
		if (!written)
			fs::remove(temporary, ec);
		return written;
	}

	// ---- loading ----

	struct MemoryLoader::Data
	{
		struct Piece
		{
			uint32 bytes; // of guest memory
			uint64 blocks;
		};
		struct Use
		{
			uint32 offset, size; // in the group
			uint32 address;		 // the piece's
			uint32 from;		 // in the piece's blocks
		};
		struct Group
		{
			PackGroup info;
			std::vector<uint8> data;
			std::vector<Use> uses;
		};
		std::map<uint32, Piece> pieces; // those with something in them; `bytes` once Fits() has said yes
		std::vector<Group> groups;
	};

	MemoryLoader::MemoryLoader() : d(std::make_unique<Data>()) {}
	MemoryLoader::~MemoryLoader() = default;

	std::string MemoryLoader::Read(const fs::path& folder, const std::vector<PackName>& names, std::span<const uint8> data)
	{
		std::vector<Pack> packs(names.size());
		std::vector<std::vector<uint32>> groupOf(names.size()); // a pack's group: its place in d->groups
		for (size_t n = 0; n < names.size(); n++)
		{
			if (!ReadLists(folder, names[n], packs[n]))
				return fmt::format("the file shared{}.pack beside it is missing or damaged", names[n].number);
			groupOf[n].resize(packs[n].groups.size(), UINT32_MAX);
		}
		PS5StateStream s(data);
		uint32 count = 0;
		s.Pod(count);
		for (uint32 i = 0; i < count && s.Why().empty(); i++)
		{
			uint32 address = 0;
			uint64 blocks = 0;
			std::vector<Part> parts;
			s.Pod(address);
			s.Pod(blocks);
			s.Vector(parts);
			d->pieces[address] = {0, blocks};
			uint32 from = 0;
			for (const Part& named : parts)
			{
				if (named.pack >= packs.size() || named.part >= packs[named.pack].parts.size())
					return "the file is damaged";
				const PackPart& part = packs[named.pack].parts[named.part];
				uint32& group = groupOf[named.pack][part.group];
				if (group == UINT32_MAX)
				{
					group = d->groups.size();
					d->groups.push_back({packs[named.pack].groups[part.group], {}, {}});
				}
				d->groups[group].uses.push_back({part.offset, part.size, address, from});
				from += part.size;
			}
			if (from > FullSize(kPiece, blocks)) // (a range's last piece can be shorter: Fits)
				return "the file is damaged";
		}
		s.End();
		if (!s.Why().empty())
			return "the file is damaged";
		for (size_t n = 0; n < packs.size(); n++)
		{
			std::unique_ptr<FileStream> file(FileStream::openFile2(packs[n].path));
			for (size_t g = 0; g < groupOf[n].size(); g++)
				if (groupOf[n][g] != UINT32_MAX)
				{
					Data::Group& group = d->groups[groupOf[n][g]];
					group.data.resize(group.info.packed);
					if (!file)
						return "the file cannot be read";
					file->SetPosition(group.info.at);
					if (file->readData(group.data.data(), group.info.packed) != group.info.packed)
						return "the file cannot be read";
				}
		}
		std::atomic_bool right{true};
		PS5StateOnAllCores(d->groups.size(), [&](size_t i) {
			const Data::Group& group = d->groups[i];
			if (crc32_calc(group.data.data(), group.data.size()) != group.info.crc || ZSTD_getFrameContentSize(group.data.data(), group.data.size()) != group.info.full)
				right = false;
		});
		return right ? "" : "one of the files shared1.pack, shared2.pack and so on beside it is damaged";
	}

	bool MemoryLoader::Fits() const
	{
		std::map<uint32, uint32> sizes;
		for (const auto& [address, size] : MemoryRanges())
			for (uint32 offset = 0; offset < size; offset += kPiece)
				sizes[address + offset] = std::min(kPiece, size - offset);
		std::unordered_map<uint32, uint64> named;
		for (const Data::Group& group : d->groups)
			for (const Data::Use& use : group.uses)
				named[use.address] += use.size;
		for (auto& [address, piece] : d->pieces)
		{
			const auto it = sizes.find(address);
			if (it == sizes.end() || named[address] != FullSize(it->second, piece.blocks))
				return false;
			piece.bytes = it->second;
		}
		return true;
	}

	void MemoryLoader::Write()
	{
		std::mutex codeLock;
		std::set<uint32> changedCode;
		const auto changed = [&](uint32 address, uint32 size) {
			if (address >= MEMORY_CODEAREA_ADDR + MEMORY_CODEAREA_SIZE)
				return;
			std::lock_guard lock(codeLock);
			for (uint32 block = address & ~(kBlock - 1); block < address + size; block += kBlock)
				changedCode.insert(block);
		};
		std::vector<std::tuple<uint32, uint32, uint64>> pieces;
		for (const auto& [address, size] : MemoryRanges())
			for (uint32 offset = 0; offset < size; offset += kPiece)
			{
				const auto it = d->pieces.find(address + offset);
				pieces.emplace_back(address + offset, std::min(kPiece, size - offset), it == d->pieces.end() ? 0 : it->second.blocks);
			}
		PS5StateOnAllCores(pieces.size(), [&](size_t i) {
			const auto [address, bytes, blocks] = pieces[i];
			for (uint32 offset = 0; offset < bytes; offset += kBlock)
			{
				if (blocks >> (offset / kBlock) & 1)
					continue;
				const uint32 size = std::min(kBlock, bytes - offset);
				uint8* const block = memory_base + address + offset;
				if (block[0] == 0 && memcmp(block, block + 1, size - 1) == 0)
					continue;
				memset(block, 0, size);
				changed(address + offset, size);
			}
		});
		PS5StateOnAllCores(d->groups.size(), [&](size_t i) {
			Data::Group& group = d->groups[i];
			std::vector<uint8> full(group.info.full);
			cemu_assert(ZSTD_decompress(full.data(), full.size(), group.data.data(), group.data.size()) == full.size());
			std::vector<uint8>().swap(group.data);
			for (const Data::Use& use : group.uses)
			{
				const Data::Piece& piece = d->pieces.find(use.address)->second;
				const uint8* source = full.data() + use.offset;
				ForEachSpan(use.address, piece.bytes, piece.blocks, use.from, use.size, [&](uint32 address, uint32 size) {
					if (memcmp(memory_base + address, source, size) != 0)
					{
						memcpy(memory_base + address, source, size);
						changed(address, size);
					}
					source += size;
				});
			}
		});
		for (const uint32 address : changedCode)
			PPCRecompiler_invalidateRange(address, address + kBlock);
	}
} // namespace SaveState
