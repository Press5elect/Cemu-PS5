// SPDX-License-Identifier: MPL-2.0
// From CemuExtend (https://github.com/CemuExtend/CemuExtend, commit 4792e9f), Copyright (C) its contributors. Changed for Cemu-PS5: taken out of rpl.cpp and fitted to its module list; the lock is not held while guest code runs.

#include <zlib.h>

#include "Cafe/OS/common/OSCommon.h"
#include "Cafe/OS/RPL/rpl.h"
#include "Cafe/OS/RPL/rpl_structs.h"
#include "Cafe/OS/RPL/rplExternal.h"
#include "Cafe/OS/RPL/RPLExternalModulePolicy.h"
#include "Cafe/HW/Espresso/PPCCallback.h"
#include "Cafe/HW/Espresso/Debugger/Debugger.h"

constexpr uint32 kSymbolEntrySize = 0x10; // RPLFileSymtabEntry

// rpl.cpp
extern std::vector<RPLModule*> s_rplModuleList;
extern bool rplLoader_applicationHasMemoryControl;
std::string _RPLLoader_ExtractModuleNameFromPath(std::string_view input);
RPLModule* RPLLoader_LoadFromMemoryInternal(uint8* rplData, sint32 size, std::string_view name, const RPLLoadOptions* externalOptions);
void RPLLoader_LinkSingleModule(RPLModule* rplLoaderContext, bool resolveOnlyExports);
void RPLLoader_LoadDebugSymbols(RPLModule* rplLoaderContext);
void RPLLoader_FreeModule(RPLModule* rpl, bool freeData);

// Guards the module list where it changes, and what is read of it here. Never held while guest code runs: the fiber
// of a guest thread can go on in another host thread, which could not unlock it.
std::recursive_mutex g_rplLoaderMutex;
std::atomic_uint64_t g_rplModuleLifetimeCounter{1};
std::mutex g_rplModuleEventMutex;
std::map<uint64, RPLModuleEventCallback> g_rplModuleEventObservers;
uint64 g_rplModuleEventObserverCounter = 1;

RPLModule* RPLLoader_FindLiveModule(const RPLModule* identity, uint64 lifetimeId)
{
	if (!identity || lifetimeId == 0)
		return nullptr;
	for (size_t index = 0; index < s_rplModuleList.size(); ++index)
	{
		RPLModule* registered = s_rplModuleList[index];
		if (registered == identity && registered->externalLifetimeId == lifetimeId)
			return registered;
	}
	return nullptr;
}

uint64 RPLLoader_AllocateLifetimeId()
{
	uint64 candidate = g_rplModuleLifetimeCounter.load(std::memory_order_relaxed);
	while (candidate != std::numeric_limits<uint64>::max())
		if (g_rplModuleLifetimeCounter.compare_exchange_weak(candidate, candidate + 1,
															 std::memory_order_relaxed))
			return candidate;
	return 0;
}

struct RPLModuleLease::Impl
{
	explicit Impl(RPLModule* module_) : module(module_)
	{
		++module->externalAccessCount;
	}

	~Impl()
	{
		std::lock_guard lock(g_rplLoaderMutex);
		cemu_assert_debug(module->externalAccessCount != 0);
		if (module->externalAccessCount != 0)
			--module->externalAccessCount;
	}

	RPLModule* module;
};

RPLModuleLease::RPLModuleLease() = default;
RPLModuleLease::~RPLModuleLease() = default;
RPLModuleLease::RPLModuleLease(RPLModuleLease&&) noexcept = default;
RPLModuleLease& RPLModuleLease::operator=(RPLModuleLease&&) noexcept = default;

RPLModuleLease::operator bool() const
{
	return m_impl != nullptr;
}

class RPLExternalEventGuard
{
  public:
	explicit RPLExternalEventGuard(RPLModule* module_) : module(module_ && module_->externalModule ? module_ : nullptr),
														 previous(module ? module->externalEventInFlight : false)
	{
		if (module)
			module->externalEventInFlight = true;
	}

	~RPLExternalEventGuard()
	{
		if (module)
			module->externalEventInFlight = previous;
	}

  private:
	RPLModule* module;
	bool previous;
};

void RPLLoader_EmitModuleEvent(RPLModuleEventType type, RPLModule* module)
{
	std::lock_guard loaderLock(g_rplLoaderMutex);
	RPLModuleEvent event{
		type,
		type == RPLModuleEventType::Unloaded ? nullptr : module,
		module ? module->moduleName : std::string{},
		module ? module->externalLifetimeId : 0,
		module ? module->externalOwner : 0,
		module ? module->externalGeneration : 0,
		module && module->externalModule,
	};
	std::vector<RPLModuleEventCallback> callbacks;
	{
		std::lock_guard lock(g_rplModuleEventMutex);
		callbacks.reserve(g_rplModuleEventObservers.size());
		for (const auto& [id, callback] : g_rplModuleEventObservers)
			callbacks.push_back(callback);
	}
	RPLExternalEventGuard eventGuard(module);
	for (const auto& callback : callbacks)
	{
		try
		{
			callback(event);
		} catch (const std::exception& exception)
		{
			cemuLog_log(LogType::Force,
						"RPLLoader: module event observer threw an exception: {}", exception.what());
		} catch (...)
		{
			cemuLog_log(LogType::Force,
						"RPLLoader: module event observer threw a non-standard exception");
		}
	}
}

bool RPLLoader_ValidateExternalImage(std::span<const uint8> image,
									 const RPLLoadOptions& options, RPLExternalMarker& marker, std::string& error)
{
	constexpr uint64 kMaximumExpandedImageSize = 64ULL * 1024ULL * 1024ULL;
	auto u16 = [&image](size_t offset) {
		return (uint16(image[offset]) << 8) | uint16(image[offset + 1]);
	};
	auto u32 = [&image](size_t offset) {
		return (uint32(image[offset]) << 24) | (uint32(image[offset + 1]) << 16) |
			   (uint32(image[offset + 2]) << 8) | uint32(image[offset + 3]);
	};
	auto range = [&image](uint64 offset, uint64 size) {
		return offset <= image.size() && size <= image.size() - offset;
	};
	if (image.size() < sizeof(RPLFileHeader) ||
		image.size() > static_cast<size_t>(std::numeric_limits<sint32>::max()) ||
		u32(0) != 0x7f454c46 || image[4] != 1 || image[5] != 2 || image[6] != 1 ||
		image[7] != 0xca || image[8] != 0xfe || u16(16) != 0xfe01 ||
		u16(18) != 20 || u32(20) != 1 || u16(40) != sizeof(RPLFileHeader))
	{
		error = "external module is not a Wii U PPC32 big-endian RPL";
		return false;
	}
	marker = RPLExternalMarker::None;
	if (image[9] == 'P' && image[10] == 'L')
		marker = RPLExternalMarker::Wups;
	else if (image[9] == 0xaf && image[10] == 0xfe)
		marker = RPLExternalMarker::Wums;
	if ((marker == RPLExternalMarker::Wups && !options.allowWupsMarker) ||
		(marker == RPLExternalMarker::Wums && !options.allowWumsMarker))
	{
		error = marker == RPLExternalMarker::Wups ? "external module has a WUPS marker but allowWupsMarker is false" : "external module has a WUMS marker but allowWumsMarker is false";
		return false;
	}
	const uint32 sectionOffset = u32(32);
	const uint16 sectionSize = u16(46);
	const uint16 sectionCount = u16(48);
	const uint16 nameSection = u16(50);
	if (u32(28) != 0 || u16(44) != 0 || sectionSize != sizeof(RPLFileSectionEntry) ||
		sectionCount < 2 || sectionCount > 512 || nameSection >= sectionCount ||
		!range(sectionOffset, uint64(sectionSize) * sectionCount))
	{
		error = "external RPL section table is invalid";
		return false;
	}
	auto sectionField = [&](uint32 index, size_t fieldOffset) {
		return u32(sectionOffset + size_t(index) * sectionSize + fieldOffset);
	};
	std::vector<uint32> expandedSectionSizes(sectionCount);
	std::vector<RPLLoaderInternal::ExternalSectionMapping> sectionMappings(sectionCount);
	uint64 totalExpandedSize = 0;
	bool entrypointMapped = false;
	for (uint32 index = 0; index < sectionCount; ++index)
	{
		const size_t offset = sectionOffset + size_t(index) * sectionSize;
		const uint32 type = u32(offset + 4);
		const uint32 flags = u32(offset + 8);
		const uint32 virtualAddress = u32(offset + 12);
		const uint32 fileOffset = u32(offset + 16);
		const uint32 storedSize = u32(offset + 20);
		const uint32 alignment = u32(offset + 32);
		if (alignment && ((alignment & (alignment - 1)) != 0 || alignment > 0x10000))
		{
			error = fmt::format("external RPL section {} has invalid alignment", index);
			return false;
		}
		if (storedSize && type != SHT_NOBITS && !range(fileOffset, storedSize))
		{
			error = fmt::format("external RPL section {} exceeds the image", index);
			return false;
		}
		uint32 expandedSize = storedSize;
		if ((flags & SHF_RPL_COMPRESSED) != 0)
		{
			if (type == SHT_NOBITS || storedSize < sizeof(uint32) ||
				!range(fileOffset, sizeof(uint32)))
			{
				error = fmt::format(
					"external RPL section {} has an invalid compressed payload", index);
				return false;
			}
			expandedSize = u32(fileOffset);
		}
		if (expandedSize > kMaximumExpandedImageSize ||
			totalExpandedSize > kMaximumExpandedImageSize - expandedSize)
		{
			error = "external RPL expanded sections exceed the 64 MiB limit";
			return false;
		}
		totalExpandedSize += expandedSize;
		expandedSectionSizes[index] = expandedSize;
		sectionMappings[index] = {type, flags, virtualAddress, expandedSize};
		if (expandedSize && virtualAddress >
								std::numeric_limits<uint32>::max() - expandedSize)
		{
			error = fmt::format("external RPL section {} address wraps", index);
			return false;
		}
		if (alignment && virtualAddress && (virtualAddress & (alignment - 1)) != 0)
		{
			error = fmt::format("external RPL section {} is misaligned", index);
			return false;
		}
		const uint32 entrypoint = u32(24);
		if ((flags & (2U | SHF_EXECUTE)) == (2U | SHF_EXECUTE) &&
			entrypoint >= virtualAddress && entrypoint - virtualAddress < expandedSize)
			entrypointMapped = true;
	}
	const size_t crcHeader = sectionOffset + size_t(sectionCount - 2) * sectionSize;
	const size_t fileInfoHeader = sectionOffset + size_t(sectionCount - 1) * sectionSize;
	if (u32(crcHeader + 4) != SHT_RPL_CRCS ||
		u32(fileInfoHeader + 4) != SHT_RPL_FILEINFO ||
		u32(crcHeader + 20) != uint32(sectionCount) * sizeof(uint32) ||
		u32(fileInfoHeader + 20) < sizeof(RPLFileInfoData) ||
		(u32(crcHeader + 8) & SHF_RPL_COMPRESSED) != 0 ||
		(u32(fileInfoHeader + 8) & SHF_RPL_COMPRESSED) != 0)
	{
		error = "external RPL must end with exact uncompressed CRC and FILEINFO sections";
		return false;
	}
	const uint32 fileInfoOffset = u32(fileInfoHeader + 16);
	if (u32(fileInfoOffset) != 0xcafe0402)
	{
		error = "external RPL FILEINFO magic is invalid";
		return false;
	}
	const uint32 textRegionSize = u32(fileInfoOffset + 4);
	const uint32 dataRegionSize = u32(fileInfoOffset + 12);
	const uint32 dataAlignment = u32(fileInfoOffset + 16);
	const uint32 loaderRegionSize = u32(fileInfoOffset + 20);
	const uint32 trampolineAdjustment = u32(fileInfoOffset + 32);
	const uint32 loaderAdjustment = u32(fileInfoOffset + 76);
	if (textRegionSize > kMaximumExpandedImageSize ||
		dataRegionSize > kMaximumExpandedImageSize ||
		loaderRegionSize > kMaximumExpandedImageSize ||
		trampolineAdjustment > textRegionSize ||
		loaderAdjustment > loaderRegionSize ||
		(dataAlignment && ((dataAlignment & (dataAlignment - 1)) != 0 ||
						   dataAlignment > 0x10000)))
	{
		error = "external RPL FILEINFO describes invalid mapping regions";
		return false;
	}
	const RPLLoaderInternal::ExternalFileInfoMapping fileInfoMapping{
		textRegionSize,
		dataRegionSize,
		loaderRegionSize,
		trampolineAdjustment,
		loaderAdjustment,
	};
	if (const auto violation = RPLLoaderInternal::FindExternalMappingViolation(
			sectionMappings, fileInfoMapping))
	{
		const char* regionName = "unknown";
		switch (violation->region)
		{
		case RPLLoaderInternal::ExternalMappingRegion::Text:
			regionName = "text";
			break;
		case RPLLoaderInternal::ExternalMappingRegion::Data:
			regionName = "data";
			break;
		case RPLLoaderInternal::ExternalMappingRegion::Loader:
			regionName = "loader";
			break;
		case RPLLoaderInternal::ExternalMappingRegion::None:
			break;
		}
		if (violation->reason ==
			RPLLoaderInternal::ExternalMappingViolation::Reason::RegionAddressOverflow)
			error = fmt::format(
				"external RPL FILEINFO {} mapping region for section {} overflows "
				"the 32-bit guest address space: [0x{:08x}, 0x{:x})",
				regionName, violation->sectionIndex, violation->regionBegin,
				violation->regionEnd);
		else
			error = fmt::format(
				"external RPL section {} expanded range [0x{:08x}, 0x{:08x}) "
				"exceeds its FILEINFO {} mapping region [0x{:08x}, 0x{:08x})",
				violation->sectionIndex, violation->sectionBegin, violation->sectionEnd,
				regionName, violation->regionBegin, violation->regionEnd);
		return false;
	}
	if (!entrypointMapped)
	{
		error = "external RPL entrypoint is outside executable module memory";
		return false;
	}

	auto readSection = [&](uint32 index, std::vector<uint8>& output) {
		const uint32 type = sectionField(index, 4);
		const uint32 flags = sectionField(index, 8);
		const uint32 fileOffset = sectionField(index, 16);
		const uint32 storedSize = sectionField(index, 20);
		const uint32 expandedSize = expandedSectionSizes[index];
		output.clear();
		if (type == SHT_NOBITS)
		{
			output.resize(expandedSize);
			return true;
		}
		if ((flags & SHF_RPL_COMPRESSED) == 0)
		{
			output.assign(image.begin() + fileOffset,
						  image.begin() + fileOffset + storedSize);
			return true;
		}
		output.resize(expandedSize);
		uLongf outputSize = expandedSize;
		const int status = uncompress(output.data(), &outputSize,
									  image.data() + fileOffset + sizeof(uint32),
									  storedSize - sizeof(uint32));
		return status == Z_OK && outputSize == expandedSize;
	};
	auto nulTerminatedAt = [](std::span<const uint8> data, uint32 offset) {
		return offset < data.size() &&
			   std::find(data.begin() + offset, data.end(), uint8{0}) != data.end();
	};
	std::vector<uint8> sectionData;
	std::vector<uint8> linkedData;
	for (uint32 index = 0; index < sectionCount; ++index)
		if ((sectionField(index, 8) & SHF_RPL_COMPRESSED) != 0 &&
			!readSection(index, sectionData))
		{
			error = fmt::format("external RPL section {} cannot be decompressed", index);
			return false;
		}
	for (uint32 index = 0; index < sectionCount; ++index)
	{
		const uint32 type = sectionField(index, 4);
		if (type != SHT_RPL_IMPORTS && type != SHT_RPL_EXPORTS &&
			type != SHT_SYMTAB && type != SHT_RELA)
			continue;
		if (!readSection(index, sectionData))
		{
			error = fmt::format("external RPL section {} cannot be decompressed", index);
			return false;
		}
		if (type == SHT_RPL_IMPORTS)
		{
			if (sectionData.size() < 9 ||
				!nulTerminatedAt(sectionData, 8))
			{
				error = fmt::format(
					"external RPL import section {} has no terminated module name", index);
				return false;
			}
			continue;
		}
		if (type == SHT_RPL_EXPORTS)
		{
			if (sectionData.size() < 8)
			{
				error = fmt::format("external RPL export section {} is truncated", index);
				return false;
			}
			const auto be32 = [&sectionData](size_t offset) {
				return (uint32(sectionData[offset]) << 24) |
					   (uint32(sectionData[offset + 1]) << 16) |
					   (uint32(sectionData[offset + 2]) << 8) |
					   uint32(sectionData[offset + 3]);
			};
			const uint32 count = be32(0);
			if (count > (sectionData.size() - 8) / sizeof(RPLFileExportTableEntry))
			{
				error = fmt::format(
					"external RPL export section {} has an invalid descriptor count", index);
				return false;
			}
			for (uint32 exportIndex = 0; exportIndex < count; ++exportIndex)
			{
				const uint32 nameOffset = be32(8 + exportIndex * 8 + 4);
				if (!nulTerminatedAt(sectionData, nameOffset))
				{
					error = fmt::format(
						"external RPL export section {} has an invalid symbol name", index);
					return false;
				}
			}
			continue;
		}
		if (type == SHT_SYMTAB)
		{
			const uint32 entrySize = sectionField(index, 36) == 0 ? kSymbolEntrySize : sectionField(index, 36);
			const uint32 stringSection = sectionField(index, 24);
			if (entrySize != kSymbolEntrySize ||
				sectionData.size() % entrySize != 0 ||
				stringSection >= sectionCount ||
				sectionField(stringSection, 4) != SHT_STRTAB ||
				!readSection(stringSection, linkedData))
			{
				error = fmt::format("external RPL symbol table {} is invalid", index);
				return false;
			}
			for (size_t symbolOffset = 0; symbolOffset < sectionData.size();
				 symbolOffset += entrySize)
			{
				const uint32 nameOffset =
					(uint32(sectionData[symbolOffset]) << 24) |
					(uint32(sectionData[symbolOffset + 1]) << 16) |
					(uint32(sectionData[symbolOffset + 2]) << 8) |
					uint32(sectionData[symbolOffset + 3]);
				if (!nulTerminatedAt(linkedData, nameOffset))
				{
					error = fmt::format(
						"external RPL symbol table {} has an invalid name", index);
					return false;
				}
			}
			continue;
		}
		const uint32 symbolSection = sectionField(index, 24);
		const uint32 targetSection = sectionField(index, 28);
		if (sectionData.size() % sizeof(RPLFileRelocEntry) != 0 ||
			symbolSection >= sectionCount || targetSection >= sectionCount ||
			sectionField(symbolSection, 4) != SHT_SYMTAB ||
			expandedSectionSizes[symbolSection] < 2 * kSymbolEntrySize ||
			expandedSectionSizes[symbolSection] % kSymbolEntrySize != 0)
		{
			error = fmt::format("external RPL relocation section {} is invalid", index);
			return false;
		}
		const uint32 symbolCount =
			expandedSectionSizes[symbolSection] / kSymbolEntrySize;
		const uint32 targetAddress = sectionField(targetSection, 12);
		const uint32 targetSize = expandedSectionSizes[targetSection];
		const auto relocBe32 = [&sectionData](size_t offset) {
			return (uint32(sectionData[offset]) << 24) |
				   (uint32(sectionData[offset + 1]) << 16) |
				   (uint32(sectionData[offset + 2]) << 8) |
				   uint32(sectionData[offset + 3]);
		};
		for (size_t relocOffset = 0; relocOffset < sectionData.size();
			 relocOffset += sizeof(RPLFileRelocEntry))
		{
			const uint32 destination = relocBe32(relocOffset);
			const uint32 symbolAndType = relocBe32(relocOffset + 4);
			const uint32 relocationType = symbolAndType & 0xff;
			const uint32 symbolIndex = symbolAndType >> 8;
			if (relocationType == 0)
				continue;
			const bool supported =
				relocationType == RPL_RELOC_ADDR32 ||
				relocationType == RPL_RELOC_LO16 ||
				relocationType == RPL_RELOC_HI16 ||
				relocationType == RPL_RELOC_HA16 ||
				relocationType == RPL_RELOC_REL24 ||
				relocationType == RPL_RELOC_REL14 ||
				relocationType == R_PPC_DTPMOD32 ||
				relocationType == R_PPC_DTPREL32 ||
				relocationType == R_PPC_REL16_HA ||
				relocationType == R_PPC_REL16_HI ||
				relocationType == R_PPC_REL16_LO ||
				relocationType == 0x6d;
			if (!supported || symbolIndex >= symbolCount ||
				destination < targetAddress ||
				destination - targetAddress > targetSize ||
				sizeof(uint32) > targetSize - (destination - targetAddress))
			{
				error = fmt::format(
					"external RPL relocation section {} contains an invalid entry",
					index);
				return false;
			}
		}
	}
	return true;
}

RPLModule* RPLLoader_LoadExternalModuleFromMemory(std::span<const uint8> image,
												  std::string_view name, const RPLLoadOptions& options, uint64& lifetimeId,
												  std::string& error)
{
	error.clear();
	lifetimeId = 0;
	if (name.empty() || name.size() >= RPL_MODULE_PATH_LENGTH)
	{
		error = "external RPL name is empty or too long";
		return nullptr;
	}
	const size_t leaf = name.find_last_of('/') == std::string_view::npos ? 0 : name.find_last_of('/') + 1;
	if (leaf >= name.size() || name[leaf] == '.')
	{
		error = "external RPL name has no module basename";
		return nullptr;
	}
	RPLExternalMarker marker{};
	if (!RPLLoader_ValidateExternalImage(image, options, marker, error))
		return nullptr;
	if (!rplLoader_applicationHasMemoryControl)
	{
		error =
			"external RPL application allocation is unavailable before application memory control";
		return nullptr;
	}
	if (!PPCInterpreter_getCurrentInstance())
	{
		error = "external RPL application allocation requires an emulated CPU thread";
		return nullptr;
	}
	const auto moduleName = _RPLLoader_ExtractModuleNameFromPath(name);
	if (RPLLoader_FindModuleByName(moduleName))
	{
		error = fmt::format("RPL module name '{}' is already loaded", moduleName);
		return nullptr;
	}
	std::vector<uint8> ownedImage(image.begin(), image.end());
	RPLModule* module = RPLLoader_LoadFromMemoryInternal(ownedImage.data(),
														 static_cast<sint32>(ownedImage.size()), name, &options);
	if (!module)
	{
		error = fmt::format("failed to map external {} module '{}'",
							marker == RPLExternalMarker::Wups ? "WUPS" : marker == RPLExternalMarker::Wums ? "WUMS"
																										   : "RPL",
							name);
		return nullptr;
	}
	module->ownedRPLRawData = std::move(ownedImage);
	module->RPLRawData = module->ownedRPLRawData;
	lifetimeId = module->externalLifetimeId;
	return module;
}

bool RPLLoader_LinkExternalModule(RPLModule* module, uint64 lifetimeId, std::string& error)
{
	error.clear();
	RPLModuleLease operationLease;
	if (!RPLLoader_AcquireExternalModuleLease(module, lifetimeId, operationLease, error))
	{
		error = "external RPL link rejected a stale or unloading module lifetime";
		return false;
	}
	if (module->isLinked)
		return true;
	module->externalLinkError.clear();
	RPLLoader_LinkSingleModule(module, false);
	if (module->externalLinkError.empty())
		RPLLoader_LinkSingleModule(module, true);
	if (!module->externalLinkError.empty() || module->hasError)
	{
		error = module->externalLinkError.empty() ? "external RPL relocation failed" : module->externalLinkError;
		return false;
	}
	RPLLoader_LoadDebugSymbols(module);
	module->isLinked = true;
	g_debuggerDispatcher.NotifyModuleLoaded(module);
	RPLLoader_EmitModuleEvent(RPLModuleEventType::Linked, module);
	return true;
}

bool RPLLoader_IsModuleAlive(const RPLModule* module, uint64 lifetimeId)
{
	std::lock_guard lock(g_rplLoaderMutex);
	return RPLLoader_FindLiveModule(module, lifetimeId) != nullptr;
}

bool RPLLoader_AcquireExternalModuleLease(RPLModule* module, uint64 lifetimeId,
										  RPLModuleLease& lease, std::string& error)
{
	error.clear();
	lease.m_impl.reset();
	std::lock_guard lock(g_rplLoaderMutex);
	module = RPLLoader_FindLiveModule(module, lifetimeId);
	if (!module || !module->externalModule || module->externalUnloading)
	{
		error = "external RPL access rejected a stale or unloading module lifetime";
		return false;
	}
	lease.m_impl = std::make_unique<RPLModuleLease::Impl>(module);
	return true;
}

bool RPLLoader_ResolveModuleAddress(const RPLModuleLease& lease, uint32 virtualAddress,
									uint32 size, RPLModuleAddressKind kind, MPTR& mappedAddress)
{
	mappedAddress = MPTR_NULL;
	if (!lease.m_impl || size == 0)
		return false;
	const RPLModule* module = lease.m_impl->module;
	for (uint32 index = 0; index < (uint32)module->rplHeader.sectionTableEntryCount; ++index)
	{
		const auto& section = module->sectionTable[index];
		const uint32 flags = section.flags;
		if ((flags & 2) == 0 || !module->sectionAddressTable[index].ptr)
			continue;
		if (kind == RPLModuleAddressKind::Writable && (flags & 1) == 0)
			continue;
		if (kind == RPLModuleAddressKind::Executable && (flags & 4) == 0)
			continue;
		const uint32 sectionAddress = section.virtualAddress;
		const uint32 sectionSize = section.sectionSize;
		if (virtualAddress < sectionAddress)
			continue;
		const uint32 offset = virtualAddress - sectionAddress;
		if (offset > sectionSize || size > sectionSize - offset)
			continue;
		const MPTR result = memory_getVirtualOffsetFromPointer(
								module->sectionAddressTable[index].ptr) +
							offset;
		if (!memory_isAddressRangeAccessible(result, size))
			return false;
		mappedAddress = result;
		return true;
	}
	return false;
}

bool RPLLoader_QueryMappedLayout(const RPLModuleLease& lease,
								 RPLMappedLayoutSnapshot& layout)
{
	layout = {};
	if (!lease.m_impl)
		return false;
	const auto* module = lease.m_impl->module;
	if (!module)
		return false;
	layout.textBase = module->regionMappingBase_text.GetMPTR();
	layout.dataBase = module->regionMappingBase_data;
	const uint32 sectionCount = module->rplHeader.sectionTableEntryCount;
	const uint32 namesIndex = module->rplHeader.nameSectionIndex;
	const char* names{};
	uint32 namesSize{};
	if (namesIndex < sectionCount &&
		module->sectionAddressTable[namesIndex].ptr)
	{
		names = static_cast<const char*>(
			module->sectionAddressTable[namesIndex].ptr);
		namesSize = module->sectionTable[namesIndex].sectionSize;
	}
	for (uint32 index = 0; index < sectionCount; ++index)
	{
		const auto& section = module->sectionTable[index];
		const uint32 flags = section.flags;
		const uint32 size = section.sectionSize;
		auto* pointer = module->sectionAddressTable[index].ptr;
		if ((flags & 2U) == 0 || size == 0 || !pointer)
			continue;
		std::string name;
		const uint32 nameOffset = section.nameOffset;
		if (names && nameOffset < namesSize)
		{
			const auto maximum = namesSize - nameOffset;
			const auto length = strnlen(names + nameOffset, maximum);
			if (length < maximum)
				name.assign(names + nameOffset, length);
		}
		layout.sections.push_back({std::move(name),
								   memory_getVirtualOffsetFromPointer(pointer), size, flags});
	}
	return true;
}

bool RPLLoader_QueryMappedAddress(uint32 address, uint32 size,
								  RPLMappedAddressInfo& info)
{
	std::lock_guard lock(g_rplLoaderMutex);
	info = {};
	if (size == 0 || address > std::numeric_limits<uint32>::max() - size)
		return false;
	for (size_t moduleIndex = 0; moduleIndex < s_rplModuleList.size(); ++moduleIndex)
	{
		const auto* module = s_rplModuleList[moduleIndex];
		for (uint32 sectionIndex = 0;
			 sectionIndex < static_cast<uint32>(
								module->rplHeader.sectionTableEntryCount);
			 ++sectionIndex)
		{
			const auto& section = module->sectionTable[sectionIndex];
			const uint32 flags = section.flags;
			const uint32 sectionSize = section.sectionSize;
			auto* sectionPointer = module->sectionAddressTable[sectionIndex].ptr;
			if ((flags & 2U) == 0 || sectionSize == 0 || !sectionPointer)
				continue;
			const MPTR mapped = memory_getVirtualOffsetFromPointer(sectionPointer);
			if (address < mapped || address - mapped > sectionSize ||
				size > sectionSize - (address - mapped))
				continue;
			info = {
				module->moduleName,
				module->externalLifetimeId,
				module->externalOwner,
				module->externalGeneration,
				flags,
				module->externalModule,
			};
			return true;
		}
	}
	return false;
}

bool RPLLoader_FindLoadedExport(std::string_view moduleName,
								std::string_view symbolName, bool isData, RPLResolvedExport& result)
{
	std::lock_guard lock(g_rplLoaderMutex);
	result = {};
	if (moduleName.empty() || symbolName.empty() ||
		moduleName.size() >= RPL_MODULE_PATH_LENGTH || symbolName.size() > 1024)
		return false;
	const auto slash = moduleName.find_last_of('/');
	const auto basenameStart = slash == std::string_view::npos ? 0 : slash + 1;
	const auto basenameEnd = moduleName.find('.', basenameStart);
	if (basenameStart == moduleName.size() || basenameEnd == basenameStart)
		return false;
	const auto canonicalName = _RPLLoader_ExtractModuleNameFromPath(moduleName);
	for (size_t moduleIndex = 0; moduleIndex < s_rplModuleList.size(); ++moduleIndex)
	{
		auto* module = s_rplModuleList[moduleIndex];
		// External WUPS/WUMS providers are resolved through the generation-
		// pinned ModuleExportRegistry and must not shadow Cafe RPL exports.
		if (module->externalModule || module->moduleName != canonicalName)
			continue;
		const std::string symbol(symbolName);
		const auto address =
			RPLLoader_FindRPLExport(module, symbol.c_str(), isData);
		if (address == MPTR_NULL)
			return false;
		result = {
			address, module->moduleName,
			module->externalLifetimeId, false};
		return true;
	}
	if (isData)
	{
		const auto address = osLib_getPointer(
			canonicalName.c_str(), std::string(symbolName).c_str());
		if (address == 0xFFFFFFFF || address == MPTR_NULL)
			return false;
		result = {address, canonicalName, 0, true};
		return true;
	}
	const std::string symbol(symbolName);
	const auto address = rpl_mapHLEImport(
		nullptr, canonicalName.c_str(), symbol.c_str(), false);
	if (address == MPTR_NULL)
		return false;
	result = {address, canonicalName, 0, true};
	return true;
}

uint32 RPLLoader_GetModuleSDA1Base(const RPLModuleLease& lease)
{
	return lease.m_impl ? lease.m_impl->module->mappedSda1Base : MPTR_NULL;
}

uint32 RPLLoader_GetModuleSDA2Base(const RPLModuleLease& lease)
{
	return lease.m_impl ? lease.m_impl->module->mappedSda2Base : MPTR_NULL;
}

uint64 RPLLoader_AddModuleEventObserver(RPLModuleEventCallback callback)
{
	if (!callback)
		return 0;
	std::lock_guard lock(g_rplModuleEventMutex);
	const uint64 id = g_rplModuleEventObserverCounter++;
	g_rplModuleEventObservers.emplace(id, std::move(callback));
	return id;
}

bool RPLLoader_RemoveModuleEventObserver(uint64 observerId)
{
	std::lock_guard lock(g_rplModuleEventMutex);
	return g_rplModuleEventObservers.erase(observerId) != 0;
}

bool RPLLoader_UnloadExternalModule(RPLModule* module, uint64 lifetimeId, std::string& error)
{
	error.clear();
	{
		std::lock_guard lock(g_rplLoaderMutex);
		module = RPLLoader_FindLiveModule(module, lifetimeId);
		if (!module || !module->externalModule || module->externalUnloading)
			error = "external RPL unload rejected a stale or unloading module lifetime";
		else if (module->externalEventInFlight)
			error = "external RPL unload is not allowed from a module event callback";
		else if (module->externalAccessCount != 0)
			error = "external RPL unload is not allowed while module access is leased";
		else if (module->funcFree && !PPCInterpreter_getCurrentInstance())
			error = "external RPL unload requires an emulated CPU thread";
		if (!error.empty())
			return false;
		module->externalUnloading = true;
	}
	RPLLoader_FreeModule(module, true);
	return true;
}

// The isolated heap of a plugin stands in for the title's default heap, whose pointers are data exports of coreinit:
// these the resolver is asked for before Cemu's own exports, everything else only after them.
MPTR RPLLoader_ResolveExternalImport(RPLModule* rpl, const char* libname, const char* symbolName, bool isData)
{
	const bool heapPointer = isData && strcmp(libname, "coreinit") == 0 &&
		(strcmp(symbolName, "MEMAllocFromDefaultHeap") == 0 || strcmp(symbolName, "MEMAllocFromDefaultHeapEx") == 0 ||
			strcmp(symbolName, "MEMFreeToDefaultHeap") == 0);
	std::string resolverError;
	auto resolve = [&]() -> MPTR {
		if (!rpl->externalImportResolver)
			return MPTR_NULL;
		const auto resolved = rpl->externalImportResolver(libname, symbolName, isData, resolverError);
		return resolved.value_or(MPTR_NULL);
	};
	if (heapPointer)
		if (const MPTR address = resolve(); address != MPTR_NULL)
			return address;
	if (isData)
	{
		const MPTR address = osLib_getPointer(libname, symbolName);
		if (address != 0xFFFFFFFF)
			return address;
	}
	else if (const MPTR address = rpl_mapHLEImport(rpl, libname, symbolName, false); address != MPTR_NULL)
		return address;
	if (!heapPointer)
		if (const MPTR address = resolve(); address != MPTR_NULL)
			return address;
	if (rpl->externalLinkError.empty())
		rpl->externalLinkError = !resolverError.empty() ? resolverError :
			fmt::format("unresolved mandatory {} import {}.{}", isData ? "data" : "function", libname, symbolName);
	return MPTR_NULL;
}
