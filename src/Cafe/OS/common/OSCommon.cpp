#include "Cafe/HW/Espresso/PPCState.h"
#include "Cafe/OS/libs/proc_ui/proc_ui.h"
#include "Cafe/OS/libs/nsysnet/nsysnet.h"
#include "Cafe/OS/libs/nlibnss/nlibnss.h"
#include "Cafe/OS/libs/nlibcurl/nlibcurl.h"
#include "Cafe/OS/libs/nn_nfp/nn_nfp.h"
#include "Cafe/OS/libs/nn_act/nn_act.h"
#include "Cafe/OS/libs/nn_acp/nn_acp.h"
#include "Cafe/OS/libs/nn_ac/nn_ac.h"
#include "Cafe/OS/libs/nn_uds/nn_uds.h"
#include "Cafe/OS/libs/nn_nim/nn_nim.h"
#include "Cafe/OS/libs/nn_ndm/nn_ndm.h"
#include "Cafe/OS/libs/nn_spm/nn_spm.h"
#include "Cafe/OS/libs/nn_ec/nn_ec.h"
#include "Cafe/OS/libs/nn_boss/nn_boss.h"
#include "Cafe/OS/libs/nn_sl/nn_sl.h"
#include "Cafe/OS/libs/nn_fp/nn_fp.h"
#include "Cafe/OS/libs/nn_olv/nn_olv.h"
#include "Cafe/OS/libs/nn_idbe/nn_idbe.h"
#include "Cafe/OS/libs/nn_save/nn_save.h"
#include "Cafe/OS/libs/erreula/erreula.h"
#include "Cafe/OS/libs/sysapp/sysapp.h"
#include "Cafe/OS/libs/dmae/dmae.h"
#include "Cafe/OS/libs/snd_core/ax.h"
#include "Cafe/OS/libs/gx2/GX2.h"
#include "Cafe/OS/libs/vpad/vpad.h"
#include "Cafe/OS/libs/nsyskbd/nsyskbd.h"
#include "Cafe/OS/libs/nsyshid/nsyshid.h"
#include "Cafe/OS/libs/snd_user/snd_user.h"
#include "Cafe/OS/libs/zlib125/zlib125.h"
#include "Cafe/OS/libs/padscore/padscore.h"
#include "Cafe/OS/libs/camera/camera.h"
#include "../libs/swkbd/swkbd.h"
#include "util/crypto/crc32.h"

struct osFunctionEntry_t
{
	uint32 libHashA;
	uint32 libHashB;
	uint32 funcHashA;
	uint32 funcHashB;
	std::string name;
	HLEIDX hleFunc;

	osFunctionEntry_t(uint32 libHashA, uint32 libHashB, uint32 funcHashA, uint32 funcHashB, std::string_view name, HLEIDX hleFunc) :
		libHashA(libHashA), libHashB(libHashB), funcHashA(funcHashA), funcHashB(funcHashB), name(name), hleFunc(hleFunc) {};
};

typedef struct
{
	uint32 libHashA;
	uint32 libHashB;
	uint32 funcHashA;
	uint32 funcHashB;
	uint32 vPtr;
}osPointerEntry_t;

std::vector<osFunctionEntry_t>* s_osFunctionTable;
std::vector<osPointerEntry_t> osDataTable;

void osLib_generateHashFromName(const char* name, uint32* hashA, uint32* hashB)
{
	uint32 h1 = 0x688BA2BA;
	uint32 h2 = 0xF64A71D5;
	while( *name )
	{
		uint32 c = (uint32)*name;
		h1 += c;
		h1 = (h1<<3)|((h1>>29));
		h2 ^= c;
		h2 = (h2<<7)|((h2>>25));
		h1 += h2;
		h2 += c;
		h2 = (h2<<3)|((h2>>29));
		name++;
	}
	*hashA = h1;
	*hashB = h2;
}

void osLib_addFunctionInternal(const char* libraryName, const char* functionName, void(*osFunction)(PPCInterpreter_t* hCPU))
{
	if (!s_osFunctionTable)
		s_osFunctionTable = new std::vector<osFunctionEntry_t>(); // replace with static allocation + constinit once we have C++20 available
	// calculate hash
	uint32 libHashA, libHashB;
	uint32 funcHashA, funcHashB;
	osLib_generateHashFromName(libraryName, &libHashA, &libHashB);
	osLib_generateHashFromName(functionName, &funcHashA, &funcHashB);
	std::string hleName = fmt::format("{}.{}", libraryName, functionName);
	// if entry already exists, update it
	for (auto& it : *s_osFunctionTable)
	{
		if (it.libHashA == libHashA &&
			it.libHashB == libHashB &&
			it.funcHashA == funcHashA &&
			it.funcHashB == funcHashB)
		{
			it.hleFunc = PPCInterpreter_registerHLECall(osFunction, hleName);
			return;
		}
	}
	s_osFunctionTable->emplace_back(libHashA, libHashB, funcHashA, funcHashB, hleName, PPCInterpreter_registerHLECall(osFunction, hleName));
}

extern "C" DLLEXPORT void osLib_registerHLEFunction(const char* libraryName, const char* functionName, void(*osFunction)(PPCInterpreter_t * hCPU))
{
	osLib_addFunctionInternal(libraryName, functionName, osFunction);
}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: the library functions behind a number of the HLE table, for save states: "coreinit.OSLockMutex"
uint64 PPCInterpreter_ps5FunctionToOffset(HLECALL function);

std::string osLib_ps5FunctionName(HLEIDX hleFunc)
{
	for (const auto& it : *s_osFunctionTable)
		if (it.hleFunc == hleFunc)
			return it.name;
	return {};
}

// whether it is one of `names` ("OSWakeupThread|OSSignalCond")
bool osLib_ps5IsFunction(HLEIDX hleFunc, std::string_view names)
{
	for (const auto& it : *s_osFunctionTable)
	{
		const size_t dot = it.name.find('.');
		if (it.hleFunc != hleFunc || dot == std::string::npos)
			continue;
		const std::string_view name = std::string_view(it.name).substr(dot + 1);
		for (size_t begin = 0; begin <= names.size();)
		{
			const size_t end = std::min(names.find('|', begin), names.size());
			if (names.substr(begin, end - begin) == name)
				return true;
			begin = end + 1;
		}
	}
	return false;
}

// each library function (its name's checksum) and where it is in this build
std::vector<std::pair<uint32, uint64>> osLib_ps5FunctionLayout()
{
	std::map<uint32, uint64> layout;
	for (const auto& it : *s_osFunctionTable)
		layout[crc32_calc(it.name.data(), it.name.size())] = PPCInterpreter_ps5FunctionToOffset(PPCInterpreter_getHLECall(it.hleFunc));
	return {layout.begin(), layout.end()};
}

// after PPCInterpreter_ps5SetHleTable
void osLib_ps5RenumberFunctions(const std::vector<HLEIDX>& newNumbers)
{
	for (auto& it : *s_osFunctionTable)
		it.hleFunc = newNumbers.at(it.hleFunc);
}
#endif

sint32 osLib_getFunctionIndex(const char* libraryName, const char* functionName)
{
	uint32 libHashA, libHashB;
	uint32 funcHashA, funcHashB;
	osLib_generateHashFromName(libraryName, &libHashA, &libHashB);
	osLib_generateHashFromName(functionName, &funcHashA, &funcHashB);
	for (auto& it : *s_osFunctionTable)
	{
		if (it.libHashA == libHashA &&
			it.libHashB == libHashB &&
			it.funcHashA == funcHashA &&
			it.funcHashB == funcHashB)
		{
			return it.hleFunc;
		}
	}
	return -1;
}

void osLib_addVirtualPointer(const char* libraryName, const char* functionName, uint32 vPtr)
{
	// calculate hash
	uint32 libHashA, libHashB;
	uint32 funcHashA, funcHashB;
	osLib_generateHashFromName(libraryName, &libHashA, &libHashB);
	osLib_generateHashFromName(functionName, &funcHashA, &funcHashB);
	// if entry already exists, update it
	for (auto& it : osDataTable)
	{
		if (it.libHashA == libHashA &&
			it.libHashB == libHashB &&
			it.funcHashA == funcHashA &&
			it.funcHashB == funcHashB)
		{
			it.vPtr = vPtr;
			return;
		}
	}
	// add entry
	auto writeIndex = osDataTable.size();
	osDataTable.resize(osDataTable.size() + 1);
	osDataTable[writeIndex].libHashA = libHashA;
	osDataTable[writeIndex].libHashB = libHashB;
	osDataTable[writeIndex].funcHashA = funcHashA;
	osDataTable[writeIndex].funcHashB = funcHashB;
	osDataTable[writeIndex].vPtr = vPtr;
}

uint32 osLib_getPointer(const char* libraryName, const char* functionName)
{
	uint32 libHashA, libHashB;
	uint32 funcHashA, funcHashB;
	osLib_generateHashFromName(libraryName, &libHashA, &libHashB);
	osLib_generateHashFromName(functionName, &funcHashA, &funcHashB);
	for (auto& it : osDataTable)
	{
		if (it.libHashA == libHashA &&
			it.libHashB == libHashB &&
			it.funcHashA == funcHashA &&
			it.funcHashB == funcHashB)
		{
			return it.vPtr;
		}
	}
	return 0xFFFFFFFF;
}

void osLib_returnFromFunction(PPCInterpreter_t* hCPU, uint32 returnValue)
{
	hCPU->gpr[3] = returnValue;
	hCPU->instructionPointer = hCPU->spr.LR;
}

void osLib_returnFromFunction64(PPCInterpreter_t* hCPU, uint64 returnValue64)
{
	hCPU->gpr[3] = (returnValue64>>32)&0xFFFFFFFF;
	hCPU->gpr[4] = (returnValue64>>0)&0xFFFFFFFF;
	hCPU->instructionPointer = hCPU->spr.LR;
}
