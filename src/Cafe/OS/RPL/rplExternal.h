// SPDX-License-Identifier: MPL-2.0
// From CemuExtend (https://github.com/CemuExtend/CemuExtend, commit 4792e9f), Copyright (C) its contributors. Changed for Cemu-PS5: taken out of rpl.h, an external module is always the caller's: no entry point call, no place in the dependency list, memory from the title's allocator.

#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

struct RPLModule;

enum class RPLExternalMarker : uint8
{
	None,
	Wups,
	Wums,
};

enum class RPLModuleEventType : uint8
{
	Mapped,
	Linked,
	Unloading,
	Unloaded,
};

enum class RPLModuleAddressKind : uint8
{
	Readable,
	Writable,
	Executable,
};

struct RPLModuleEvent
{
	RPLModuleEventType type{};
	RPLModule* module{};
	std::string moduleName;
	uint64 lifetimeId{};
	uint64 owner{};
	uint32 generation{};
	bool external{};
};

struct RPLMappedAddressInfo
{
	std::string moduleName;
	uint64 lifetimeId{};
	uint64 owner{};
	uint32 generation{};
	uint32 sectionFlags{};
	bool external{};
};

struct RPLResolvedExport
{
	MPTR address{};
	std::string moduleName;
	uint64 lifetimeId{};
	bool hle{};
};

struct RPLMappedSectionSnapshot
{
	std::string name;
	uint32 address{};
	uint32 size{};
	uint32 flags{};
};

struct RPLMappedLayoutSnapshot
{
	std::vector<RPLMappedSectionSnapshot> sections;
	uint32 textBase{};
	uint32 dataBase{};
};

using RPLExternalImportResolver = std::function<std::optional<MPTR>(
	std::string_view moduleName, std::string_view symbolName, bool isData, std::string& error)>;
using RPLModuleEventCallback = std::function<void(const RPLModuleEvent&)>;

struct RPLLoadOptions
{
	bool allowWupsMarker{};
	bool allowWumsMarker{};
	uint64 owner{};
	uint32 generation{};
	RPLExternalImportResolver resolveImport;
};

// A lease pins one external module lifetime against unload. The RPLModule*
// supplied to acquisition is only an identity token and is never dereferenced
// until the loader has matched both it and lifetimeId under its registry lock.
class RPLModuleLease
{
  public:
	RPLModuleLease();
	~RPLModuleLease();
	RPLModuleLease(RPLModuleLease&&) noexcept;
	RPLModuleLease& operator=(RPLModuleLease&&) noexcept;
	RPLModuleLease(const RPLModuleLease&) = delete;
	RPLModuleLease& operator=(const RPLModuleLease&) = delete;

	[[nodiscard]] explicit operator bool() const;

  private:
	struct Impl;
	std::unique_ptr<Impl> m_impl;

	friend bool RPLLoader_AcquireExternalModuleLease(RPLModule*, uint64,
													 RPLModuleLease&, std::string&);
	friend bool RPLLoader_ResolveModuleAddress(const RPLModuleLease&, uint32,
											   uint32, RPLModuleAddressKind, MPTR&);
	friend uint32 RPLLoader_GetModuleSDA1Base(const RPLModuleLease&);
	friend uint32 RPLLoader_GetModuleSDA2Base(const RPLModuleLease&);
	friend bool RPLLoader_QueryMappedLayout(const RPLModuleLease&,
											RPLMappedLayoutSnapshot&);
};

RPLModule* RPLLoader_LoadExternalModuleFromMemory(std::span<const uint8> image,
												  std::string_view name, const RPLLoadOptions& options, uint64& lifetimeId,
												  std::string& error);
bool RPLLoader_LinkExternalModule(RPLModule* module, uint64 lifetimeId,
								  std::string& error);
bool RPLLoader_UnloadExternalModule(RPLModule* module, uint64 lifetimeId,
									std::string& error);
bool RPLLoader_AcquireExternalModuleLease(RPLModule* module, uint64 lifetimeId,
										  RPLModuleLease& lease, std::string& error);
bool RPLLoader_ResolveModuleAddress(const RPLModuleLease& lease, uint32 virtualAddress,
									uint32 size, RPLModuleAddressKind kind, MPTR& mappedAddress);
bool RPLLoader_QueryMappedLayout(const RPLModuleLease& lease,
								 RPLMappedLayoutSnapshot& layout);
bool RPLLoader_QueryMappedAddress(uint32 address, uint32 size,
								  RPLMappedAddressInfo& info);
bool RPLLoader_FindLoadedExport(std::string_view moduleName,
								std::string_view symbolName, bool isData, RPLResolvedExport& result);
bool RPLLoader_IsModuleAlive(const RPLModule* module, uint64 lifetimeId);
uint32 RPLLoader_GetModuleSDA1Base(const RPLModuleLease& lease);
uint32 RPLLoader_GetModuleSDA2Base(const RPLModuleLease& lease);
uint64 RPLLoader_AddModuleEventObserver(RPLModuleEventCallback callback);
bool RPLLoader_RemoveModuleEventObserver(uint64 observerId);

// what rpl.cpp calls
uint64 RPLLoader_AllocateLifetimeId();
void RPLLoader_EmitModuleEvent(RPLModuleEventType type, RPLModule* module);
MPTR RPLLoader_ResolveExternalImport(RPLModule* rpl, const char* libname, const char* symbolName, bool isData);
