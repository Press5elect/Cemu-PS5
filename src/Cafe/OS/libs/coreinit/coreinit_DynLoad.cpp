#include "Cafe/OS/common/OSCommon.h"
#include "Cafe/HW/Espresso/PPCCallback.h"
#include "Cafe/OS/RPL/rpl.h"
#include "Cafe/OS/RPL/rpl_structs.h"
#include "Cafe/OS/libs/coreinit/coreinit_DynLoad.h"
#include "Cafe/OS/libs/coreinit/coreinit_MEM.h"
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
#include "Cafe/OS/libs/coreinit/coreinit.h"
#include "Cafe/OS/libs/coreinit/coreinit_Thread.h"
#include "Cafe/OS/libs/coreinit/coreinit_WaitRecord.h"
#include "Cafe/SaveState/StateStream.h" // PS5: save states
#endif
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
#include "Cafe/OS/libs/cemuextend/CemodActive.h" // PS5: .cemod mods
#include "Cafe/HW/Espresso/WupsDynLoadInterception.h"
#endif

namespace coreinit
{
	MPTR _osDynLoadFuncAlloc = MPTR_NULL;
	MPTR _osDynLoadFuncFree = MPTR_NULL;
	MPTR _osDynLoadTLSFuncAlloc = MPTR_NULL;
	MPTR _osDynLoadTLSFuncFree = MPTR_NULL;

	static std::vector<NotifyCallbackEntry> notifyCallbacks;

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	// PS5: the loader's lists are for one thread at a time, as the console's own lock has it. Threads on different cores
	// that loaded libraries or looked functions up at once had two functions at one address, or a list that was gone. The
	// lock is the guest's, for a module's own code runs under it.
	static CafeStaticVar<OSMutex> s_ps5DynLoadMutex{coreinit::g_coreinitStaticData};

	class PS5DynLoadLock
	{
	  public:
		PS5DynLoadLock()
		{
			PS5_WAIT(.kind = PS5WaitRecord::Kind::Again, .functions = "OSDynLoad_Acquire|OSDynLoad_Release|OSDynLoad_IsModuleLoaded|OSDynLoad_FindExport|OSDynLoad_GetModuleName|OSDynLoad_GetNumberOfRPLs|OSDynLoad_GetRPLInfo|OSDynLoad_AddNotifyCallback|OSDynLoad_DelNotifyCallback");
			OSLockMutex(s_ps5DynLoadMutex.GetPtr());
		}
		~PS5DynLoadLock() { OSUnlockMutex(s_ps5DynLoadMutex.GetPtr()); }
		PS5DynLoadLock(const PS5DynLoadLock&) = delete;
		PS5DynLoadLock& operator=(const PS5DynLoadLock&) = delete;
	};
	#define PS5_DYNLOAD_LOCK() const PS5DynLoadLock ps5DynLoadLock
#else
	#define PS5_DYNLOAD_LOCK()
#endif

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	void OSPS5DynLoadState(PS5StateStream& s) // PS5: save states
	{
		s.Pod(_osDynLoadFuncAlloc);
		s.Pod(_osDynLoadFuncFree);
		s.Pod(_osDynLoadTLSFuncAlloc);
		s.Pod(_osDynLoadTLSFuncFree);
		uint32 count = (uint32)notifyCallbacks.size();
		s.Pod(count);
		if (s.Loading())
			notifyCallbacks.clear();
		for (uint32 i = 0; i < count && s.Why().empty(); i++)
		{
			if (s.Loading())
				notifyCallbacks.emplace_back(nullptr, nullptr);
			s.Pod(notifyCallbacks[i].callback);
			s.Pod(notifyCallbacks[i].userContext);
		}
	}
#endif

	uint32 OSDynLoad_SetAllocator(MPTR allocFunc, MPTR freeFunc)
	{
		_osDynLoadFuncAlloc = allocFunc;
		_osDynLoadFuncFree = freeFunc;
		return 0;
	}

	void OSDynLoad_SetTLSAllocator(MPTR allocFunc, MPTR freeFunc)
	{
		_osDynLoadTLSFuncAlloc = allocFunc;
		_osDynLoadTLSFuncFree = freeFunc;
	}

	uint32 OSDynLoad_GetAllocator(betype<MPTR>* funcAlloc, betype<MPTR>* funcFree)
	{
		*funcAlloc = _osDynLoadFuncAlloc;
		*funcFree = _osDynLoadFuncFree;
		return 0;
	}

	void OSDynLoad_GetTLSAllocator(betype<MPTR>* funcAlloc, betype<MPTR>* funcFree)
	{
		*funcAlloc = _osDynLoadTLSFuncAlloc;
		*funcFree = _osDynLoadTLSFuncFree;
	}

	void* OSDynLoad_AllocatorAlloc(sint32 size, sint32 alignment)
	{
		if (_osDynLoadFuncAlloc == MPTR_NULL)
			return MPTR_NULL;
		StackAllocator<MEMPTR<void>> _ptrStorage;
		int r = PPCCoreCallback(_osDynLoadFuncAlloc, size, alignment, _ptrStorage.GetMPTR());
		if (r != 0)
		{
			cemu_assert_debug(false);
			return MPTR_NULL;
		}
		return _ptrStorage->GetPtr();
	}

	void OSDynLoad_AllocatorFree(void* mem)
	{
		if (_osDynLoadFuncFree == MPTR_NULL)
			return;
		MEMPTR<void> _mem = mem;
		PPCCoreCallback(_osDynLoadFuncFree, _mem);
	}

	uint32 OSDynLoad_AcquireInternal(const char* libName, uint32be* moduleHandleOut, bool checkOnly)
	{
		PS5_DYNLOAD_LOCK();
		// truncate path
		sint32 fileNameStartIndex = 0;
		sint32 tempLen = (sint32)strlen(libName);
		for (sint32 i = tempLen - 1; i >= 0; i--)
		{
			if (libName[i] == '/')
			{
				fileNameStartIndex = i + 1;
				break;
			}
		}
		// truncate file extension
		char tempLibName[512];
		strncpy(tempLibName, libName + fileNameStartIndex, sizeof(tempLibName) - 1);
		tempLibName[sizeof(tempLibName) - 1] = '\0';
		tempLen = (sint32)strlen(tempLibName);
		for (sint32 i = tempLen - 1; i >= 0; i--)
		{
			if (tempLibName[i] == '.')
			{
				tempLibName[i] = '\0';
				break;
			}
		}
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		if (std::uint32_t virtualHandle{}; g_cemodActive && cafe::wups::TryAcquireHomebrewModule(libName, virtualHandle))
		{
			*moduleHandleOut = virtualHandle; // PS5: a .cemod plugin's homebrew_* module is no RPL
			return 0;
		}
#endif
		// search for loaded modules with matching name
		uint32 rplHandle = RPLLoader_GetHandleByModuleName(libName);
		if (rplHandle == RPL_INVALID_HANDLE && !RPLLoader_HasDependency(libName))
		{
			if (checkOnly)
			{
				*moduleHandleOut = 0;
				return 0;
			}
			RPLLoader_AddDependency(libName);
			RPLLoader_UpdateDependencies();
			RPLLoader_Link();
			RPLLoader_CallEntrypoints();
			rplHandle = RPLLoader_GetHandleByModuleName(libName);
		}
		if (rplHandle == RPL_INVALID_HANDLE)
			*moduleHandleOut = 0;
		else
			*moduleHandleOut = rplHandle;
		if (rplHandle == RPL_INVALID_HANDLE)
		{
			cemuLog_logDebug(LogType::Force, "OSDynLoad_Acquire() failed to load module '{}'", libName);
			return 0xFFFCFFE9; // module not found
		}

		for (const auto& cb : notifyCallbacks) 
		{
			MEMPTR<OSDynLoad_NotifyData> notifyData;
			notifyData = (OSDynLoad_NotifyData*)OSDynLoad_AllocatorAlloc(sizeof(OSDynLoad_NotifyData), 4);
			RPLModule* module = RPLLoader_GetModuleByName(tempLibName);

			if (!module) 
				break;

			notifyData->name = module->ppcName.GetMPTR();

			notifyData->textAddr = module->regionMappingBase_text.GetBEValue();
			notifyData->textOffset = module->regionMappingBase_text.GetMPTR() - module->regionOrigAddr_text;
			notifyData->textSize = module->regionSize_text;

			notifyData->dataAddr = module->regionMappingBase_data;
			notifyData->dataOffset = module->regionMappingBase_data - module->regionOrigAddr_data;
			notifyData->dataSize = module->regionSize_data;

			notifyData->readAddr = module->regionMappingBase_data;
			notifyData->readOffset = module->regionMappingBase_data - module->regionOrigAddr_data;
			notifyData->readSize = module->regionSize_data;

			PPCCoreCallback(cb.callback, moduleHandleOut, cb.userContext.GetMPTR(), 1, notifyData.GetMPTR());
			OSDynLoad_AllocatorFree(notifyData);

		}
		return 0;
	}

	uint32 OSDynLoad_Acquire(const char* libName, uint32be* moduleHandleOut)
	{
		return OSDynLoad_AcquireInternal(libName, moduleHandleOut, false);
	}

	void OSDynLoad_Release(uint32 moduleHandle)
	{
		if (moduleHandle == RPL_INVALID_HANDLE)
			return;
		PS5_DYNLOAD_LOCK();
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		if (g_cemodActive && cafe::wups::IsHomebrewModuleHandle(moduleHandle))
		{
			cafe::wups::ReleaseHomebrewModule(moduleHandle);
			return;
		}
#endif

		for (const auto& cb : notifyCallbacks) 
		{
			MEMPTR<OSDynLoad_NotifyData> notifyData;
			notifyData = (OSDynLoad_NotifyData*)OSDynLoad_AllocatorAlloc(sizeof(OSDynLoad_NotifyData), 4);
			RPLModule* module = RPLLoader_GetModuleByName(RPLLoader_GetModuleNameByHandle(moduleHandle));

			if (!module) 
				break;

			notifyData->name = module->ppcName.GetMPTR();

			notifyData->textAddr = module->regionMappingBase_text.GetBEValue();
			notifyData->textOffset = module->regionMappingBase_text.GetMPTR() - module->regionOrigAddr_text;
			notifyData->textSize = module->regionSize_text;

			notifyData->dataAddr = module->regionMappingBase_data;
			notifyData->dataOffset = module->regionMappingBase_data - module->regionOrigAddr_data;
			notifyData->dataSize = module->regionSize_data;

			notifyData->readAddr = module->regionMappingBase_data;
			notifyData->readOffset = module->regionMappingBase_data - module->regionOrigAddr_data;
			notifyData->readSize = module->regionSize_data;

			PPCCoreCallback(cb.callback, moduleHandle, cb.userContext.GetMPTR(), 2, notifyData.GetMPTR());
			OSDynLoad_AllocatorFree(notifyData);

		}

		RPLLoader_RemoveDependency(moduleHandle);
		RPLLoader_UpdateDependencies();
	}

	uint32 OSDynLoad_IsModuleLoaded(const char* libName, uint32be* moduleHandleOut)
	{
		return OSDynLoad_AcquireInternal(libName, moduleHandleOut, true);
	}

	uint32 OSDynLoad_FindExport(uint32 moduleHandle, uint32 isData, const char* exportName, betype<MPTR>* addrOut)
	{
		PS5_DYNLOAD_LOCK();
		if (moduleHandle == 0xFFFFFFFF)
		{
			// main module
			// Assassins Creed 4 has this handle hardcoded
			moduleHandle = RPLLoader_GetMainModuleHandle();
		}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		if (g_cemodActive && cafe::wups::IsHomebrewModuleHandle(moduleHandle))
		{
			std::uint32_t address{};
			const bool found = cafe::wups::TryFindHomebrewExport(moduleHandle, isData != 0, exportName, address);
			*addrOut = found ? address : MPTR_NULL;
			return found ? 0 : 0xFFFFFFFF;
		}
#endif
		MPTR exportResult = RPLLoader_FindModuleOrHLEExport(moduleHandle, isData, exportName);
		*addrOut = exportResult;

		if (exportResult == MPTR_NULL)
			return 0xFFFFFFFF;
		return 0;
	}

	uint32 OSDynLoad_GetModuleName(uint32 moduleHandle, char* nameBuf, sint32be* nameBufSize) 
	{
		PS5_DYNLOAD_LOCK();
		if (moduleHandle == 0xFFFFFFFF)
		{
			// main module
			// Assassins Creed 4 has this handle hardcoded
			moduleHandle = RPLLoader_GetMainModuleHandle();
		}

		const std::string moduleName = RPLLoader_GetModuleNameByHandle(moduleHandle);
		std::strncpy(nameBuf, moduleName.c_str(), *nameBufSize);

		return 0;

	}

	sint32 OSDynLoad_GetNumberOfRPLs()
	{
		PS5_DYNLOAD_LOCK();
		return (sint32)RPLLoader_GetModuleList().size();
	}

	uint32 OSDynLoad_GetRPLInfo(uint32 first, uint32 count, OSDynLoad_NotifyData* outInfos) 
	{
		if (count == 0)
			return 1;
		PS5_DYNLOAD_LOCK();
		auto modules = RPLLoader_GetModuleList();
		for (uint32 i = first; i < first + count; i++)
		{
			auto& outEntry = outInfos[i - first];
			if (i >= modules.size())
			{
				memset(&outEntry, 0, sizeof(OSDynLoad_NotifyData));
				continue;
			}
			outEntry.name = modules[i]->ppcName.GetMPTR();

			outEntry.textAddr = modules[i]->regionMappingBase_text.GetBEValue();
			outEntry.textOffset = modules[i]->regionMappingBase_text.GetMPTR() - modules[i]->regionOrigAddr_text;
			outEntry.textSize = modules[i]->regionSize_text;

			outEntry.dataAddr = modules[i]->regionMappingBase_data;
			outEntry.dataOffset = modules[i]->regionMappingBase_data - modules[i]->regionOrigAddr_data;
			outEntry.dataSize = modules[i]->regionSize_data;

			outEntry.readAddr = modules[i]->regionMappingBase_data;
			outEntry.readOffset = modules[i]->regionMappingBase_data - modules[i]->regionOrigAddr_data;
			outEntry.readSize = modules[i]->regionSize_data;
		}

		return 1;
	}

	uint32 OSDynLoad_AddNotifyCallback(MEMPTR<OSDynLoadNotifyFunc> notifyFn, MEMPTR<void> userContext)
	{
		if (!notifyFn)
			return 0xBAD1000E; // notify function pointer is null

		PS5_DYNLOAD_LOCK();
		notifyCallbacks.emplace_back(notifyFn, userContext);
		return 0;
	}

	uint32 OSDynLoad_DelNotifyCallback(MEMPTR<OSDynLoadNotifyFunc> notifyFn, MEMPTR<void> userContext) 
	{
		PS5_DYNLOAD_LOCK();
		std::erase_if(notifyCallbacks, [&](const NotifyCallbackEntry& entry) 
		{
			return entry.callback.GetMPTR() == notifyFn.GetMPTR() && entry.userContext == userContext;
		});

		return 0;
	}

	void InitializeDynLoad()
	{
		notifyCallbacks.clear();
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		OSInitMutex(s_ps5DynLoadMutex.GetPtr());
#endif

		cafeExportRegister("coreinit", OSDynLoad_SetAllocator, LogType::Placeholder);
		cafeExportRegister("coreinit", OSDynLoad_SetTLSAllocator, LogType::Placeholder);
		cafeExportRegister("coreinit", OSDynLoad_GetAllocator, LogType::Placeholder);
		cafeExportRegister("coreinit", OSDynLoad_GetTLSAllocator, LogType::Placeholder);

		cafeExportRegister("coreinit", OSDynLoad_Acquire, LogType::Placeholder);
		cafeExportRegister("coreinit", OSDynLoad_Release, LogType::Placeholder);
		cafeExportRegister("coreinit", OSDynLoad_IsModuleLoaded, LogType::Placeholder);
		cafeExportRegister("coreinit", OSDynLoad_FindExport, LogType::Placeholder);
		cafeExportRegister("coreinit", OSDynLoad_GetModuleName, LogType::Placeholder);
		cafeExportRegister("coreinit", OSDynLoad_GetNumberOfRPLs, LogType::Placeholder);
		cafeExportRegister("coreinit", OSDynLoad_GetRPLInfo, LogType::Placeholder);

		cafeExportRegister("coreinit", OSDynLoad_AddNotifyCallback, LogType::Placeholder);
		cafeExportRegister("coreinit", OSDynLoad_DelNotifyCallback, LogType::Placeholder);
	}
}
