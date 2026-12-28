// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a function of a system module, found while the title runs. See SystemModules.h.
//
// Crux2's PS5SystemModules (ps5/frontend/ps5_keyboard.cpp, Press5elect, GPL-3.0-or-later), as OGBox
// carries it (ps5/src/platform/ps5_modules.cpp): unchanged in what it asks of the console and in its
// order; written to this port's names and boot log.

#include "sys/SystemModules.h"

#include "diag/bootlog.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <dlfcn.h>
#include <mutex>
#include <string>
#include <vector>

extern "C"
{
	// No SDK header declares these; the signatures are Crux2's and OGBox's.
	int sceKernelDlsym(int32_t handle, const char* symbol, void** address);
	int sceKernelGetModuleList(int32_t* handles, size_t capacity, size_t* count);
	int sceKernelGetModuleInfo(int32_t handle, void* info);
}

namespace
{
	// The module list's entry: the size of the structure first, the module's name at 8.
	constexpr size_t kModuleInfoSize = 0x160;
	constexpr size_t kModuleNameOffset = 8;
	constexpr size_t kModuleNameMax = 256;
	constexpr size_t kModuleSegmentOffset = kModuleNameOffset + kModuleNameMax; // the first segment's address

	bool NameMatches(const char* name, const char* wanted)
	{
		const size_t n = std::strlen(wanted);
		if (std::strncmp(name, wanted, n) != 0)
			return false;
		return name[n] == '\0' || name[n] == '.';
	}

	// The process's modules (handles), as the console lists them.
	std::vector<int32_t> ModuleList()
	{
		std::array<int32_t, 256> handles{};
		size_t count = 0;
		if (sceKernelGetModuleList(handles.data(), handles.size(), &count) != 0)
			return {};
		return std::vector<int32_t>(handles.begin(), handles.begin() + static_cast<std::ptrdiff_t>(std::min(count, handles.size())));
	}

	// A module's name ("libkernel.sprx"), or empty.
	std::string ModuleName(int32_t handle)
	{
		alignas(8) uint8_t info[kModuleInfoSize] = {};
		const uint64_t size = sizeof(info);
		std::memcpy(info, &size, sizeof(size));
		if (sceKernelGetModuleInfo(handle, info) != 0)
			return {};
		char name[kModuleNameMax + 1] = {};
		std::memcpy(name, info + kModuleNameOffset, kModuleNameMax);
		return name;
	}

	// The names a module goes by: the kernel's library is libkernel in one process, libkernel_sys or
	// libkernel_web in another.
	std::vector<const char*> NamesOf(const char* moduleName)
	{
		if (std::strcmp(moduleName, "libkernel") == 0)
			return {"libkernel", "libkernel_sys", "libkernel_web"};
		return {moduleName};
	}

	int32_t FindModule(const char* moduleName)
	{
		const std::vector<int32_t> modules = ModuleList();
		for (const char* wanted : NamesOf(moduleName))
		{
			for (const int32_t handle : modules)
			{
				if (NameMatches(ModuleName(handle).c_str(), wanted))
					return handle;
			}
		}
		return -1;
	}

	void* FindIn(int32_t module, const char* function, const char* nid)
	{
		if (module < 0)
			return nullptr;
		void* address = nullptr;
		if (sceKernelDlsym(module, function, &address) == 0 && address)
			return address;
		address = nullptr;
		if (nid && sceKernelDlsym(module, nid, &address) == 0 && address)
			return address;
		return dlsym(reinterpret_cast<void*>(static_cast<intptr_t>(module)), function);
	}

	std::mutex s_saidMutex;
	bool s_saidModules = false;
}

namespace ps5::sys
{
	unsigned long long ModuleAddress(const char* moduleName)
	{
		alignas(8) uint8_t info[kModuleInfoSize] = {};
		const uint64_t size = sizeof(info);
		std::memcpy(info, &size, sizeof(size));
		const int32_t module = FindModule(moduleName);
		if (module < 0 || sceKernelGetModuleInfo(module, info) != 0)
			return 0;
		uint64_t address = 0;
		std::memcpy(&address, info + kModuleSegmentOffset, sizeof(address));
		return address;
	}

	void* FindFunction(const char* moduleName, const char* function, const char* nid)
	{
		// The module by its name(s) first; then every module of the process, since a function can be
		// given by another module than the one its documentation names.
		const int32_t named = FindModule(moduleName);
		if (void* address = FindIn(named, function, nid))
			return address;
		// The kernel's library is not in the list a title sees: its fixed handles.
		if (std::strcmp(moduleName, "libkernel") == 0)
		{
			for (const int32_t handle : {int32_t{1}, int32_t{0x2001}})
			{
				if (void* address = FindIn(handle, function, nid))
					return address;
			}
		}
		const std::vector<int32_t> modules = ModuleList();
		for (const int32_t handle : modules)
		{
			if (handle == named)
				continue;
			if (void* address = FindIn(handle, function, nid))
			{
				ps5::bootlog::Line("system modules: %s found in %s (handle %d), not in %s", function, ModuleName(handle).c_str(), handle,
								   moduleName);
				return address;
			}
		}
		// The system's modules are not in the list a title sees, but they have handles: the small numbers
		// the loader gives in load order, and the 0x2000 range. Each is asked in turn (an unused handle
		// answers at once).
		for (int32_t handle = 0; handle < 0x2040; handle = (handle == 511) ? 0x2000 : handle + 1)
		{
			if (handle == named || handle == 1 || handle == 0x2001 || std::find(modules.begin(), modules.end(), handle) != modules.end())
				continue;
			if (void* address = FindIn(handle, function, nid))
			{
				ps5::bootlog::Line("system modules: %s found in the module of handle %#x", function, static_cast<unsigned>(handle));
				return address;
			}
		}
		// Not found anywhere: once, what the process has, so the boot log says where to look.
		const std::lock_guard<std::mutex> lock(s_saidMutex);
		if (!s_saidModules)
		{
			s_saidModules = true;
			std::string names;
			for (const int32_t handle : modules)
			{
				names += names.empty() ? "" : ", ";
				names += ModuleName(handle);
			}
			ps5::bootlog::Line("system modules: %s not found (%s was %s); the process has %zu module(s): %s", function, moduleName,
							   named >= 0 ? "found" : "not found", modules.size(), names.c_str());
		}
		else
			ps5::bootlog::Line("system modules: %s not found", function);
		return nullptr;
	}
}
