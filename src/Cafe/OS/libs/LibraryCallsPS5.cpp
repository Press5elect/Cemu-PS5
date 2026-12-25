// Cemu-PS5: library functions that titles call and Cemu does not have. Own code, after the public interface headers of wut.
//
// A function that isn't registered costs a title more than it seems: each call makes a line of text and looks it up behind a lock
// (PPCInterpreter_handleUnsupportedHLECall), and gives 0 back, also where the title expects an object or a value.
#include "Cafe/OS/common/OSCommon.h"
#include "Cafe/HW/Latte/Core/Latte.h"
#include "Cafe/HW/Latte/Core/LatteBufferCache.h"
#include "Cafe/OS/libs/gx2/GX2_Shader.h"
#include "Cafe/OS/libs/nn_olv/nn_olv_PostTypes.h"

namespace ps5calls
{
	// Nothing to do in Cemu, and 0 is the right answer: caches and barriers, what the Wii U's GPU needs and a host's doesn't, the
	// TV's and the GamePad's own picture and sound processing, infrared and motion filters, idle dimming, profiling
	void export_Nothing(PPCInterpreter_t* hCPU)
	{
		osLib_returnFromFunction(hCPU, 0);
	}

	constexpr std::pair<const char*, const char*> s_nothing[] = {
		{"coreinit", "COSVerbose"},
		{"coreinit", "COSInfo"},
		{"coreinit", "FSSetCmdPriority"},
		{"coreinit", "FSSetStateChangeNotification"},
		{"coreinit", "IMDisableDim"},
		{"coreinit", "IM_Open"},
		{"coreinit", "IM_SetDeviceState"},
		{"coreinit", "OSBlockThreadsOnExit"},
		{"coreinit", "OSCoherencyBarrier"},
		{"coreinit", "OSEnableForegroundExit"},
		{"coreinit", "OSEnforceInorderIO"},
		{"coreinit", "OSGetSecurityLevel"},
		{"coreinit", "OSGetShutdownReason"},
		{"coreinit", "OSReportInfo"},
		{"coreinit", "OSSetExceptionCallback"},
		{"coreinit", "OSSetExceptionCallbackEx"},
		{"coreinit", "OSSetScreenCapturePermission"},
		{"coreinit", "UCClose"},
		{"coreinit", "UCOpen"},
		{"erreula", "ErrEulaDrawDRC__3RplFv"},
		{"erreula", "ErrEulaDrawTV__3RplFv"},
		{"erreula", "ErrEulaIsSelectCursorActive__3RplFv"},
		{"erreula", "ErrEulaPlayAppearSE__3RplFb"},
		{"erreula", "ErrEulaSetControllerRemo__3RplFQ3_2nn7erreula14ControllerType"},
		{"erreula", "ErrEulaSetVersion__3RplFi"},
		{"gx2", "GX2DebugTagUserString"},
		{"gx2", "GX2DebugTagUserStringVA"},
		{"gx2", "GX2ExpandDepthBuffer"},
		{"gx2", "GX2InitDepthBufferHiZEnable"},
		{"gx2", "GX2InitPerfMetric"},
		{"gx2", "GX2PerfInit"},
		{"gx2", "GX2PerfMetricEnable"},
		{"gx2", "GX2PerfMetricsClear"},
		{"gx2", "GX2PerfSetCollectionMethod"},
		{"gx2", "GX2PerfTagEnableAll"},
		{"gx2", "GX2SetDRCEnable"},
		{"gx2", "GX2SetGeometryShaderInputRingBuffer"},
		{"gx2", "GX2SetGeometryShaderOutputRingBuffer"},
		{"gx2", "GX2SetTVEnable"},
		{"gx2", "GX2SetTVScale"},
		{"gx2", "GX2SetVerifyLevel"},
		{"gx2", "_GX2ResetCounters"},
		{"gx2", "_GX2SampleCounters"},
		{"gx2", "_GX2SetCounterInfo"},
		{"gx2", "_GX2StartCounters"},
		{"gx2", "_GX2StopCounters"},
		{"nn_act", "Finalize__Q2_2nn3actFv"},
		{"nn_ac", "Close__Q2_2nn2acFv"},
		{"nn_ac", "Finalize__Q2_2nn2acFv"},
		{"nn_aoc", "AOC_DebugRealDeviceAccess"},
		{"nn_aoc", "AOC_Finalize"},
		{"nn_aoc", "AOC_Initialize"},
		{"nn_ec", "Initialize__Q2_2nn2ecFUi"},
		{"nn_ec", "SetAllocator__Q2_2nn2ecFPFUii_PvPFPv_v"},
		{"nn_ndm", "EnableHomeButtonMenuAndBgProcess__Q2_2nn3ndmFi"},
		{"nn_ndm", "EnableResumeDaemons__Q2_2nn3ndmFv"},
		{"nn_olv", "PreloadPostApp__Q2_2nn3olvFv"},
		{"nsysnet", "NSSLFinish"},
		{"nsysnet", "NSSLInit"},
		{"nsysnet", "set_resolver_allocator"},
		{"padscore", "KPADDisableDPD"},
		{"padscore", "KPADDisableMplsDirRevise"},
		{"padscore", "KPADEnableMplsDpdRevise"},
		{"padscore", "KPADEnableStickCrossClamp"},
		{"padscore", "KPADReset"},
		{"padscore", "KPADSetAccParam"},
		{"padscore", "KPADSetControlDpdCallback"},
		{"padscore", "KPADSetControlMplsCallback"},
		{"padscore", "KPADSetDistParam"},
		{"padscore", "KPADSetHoriParam"},
		{"padscore", "KPADSetMplsDirReviseBase"},
		{"padscore", "KPADSetMplsDirReviseParam"},
		{"padscore", "KPADSetMplsDirection"},
		{"padscore", "KPADSetMplsDpdReviseParam"},
		{"padscore", "KPADSetMplsWorkarea"},
		{"padscore", "KPADSetMplsZeroDriftMode"},
		{"padscore", "KPADSetPosParam"},
		{"padscore", "WPADDisconnect"},
		{"padscore", "WPADEnableURCC"},
		{"padscore", "WPADEnableWiiRemote"},
		{"padscore", "WPADGetSpeakerVolume"},
		{"padscore", "WPADRegisterAllocator"},
		{"padscore", "WPADResetAutoSleepTimeCount"},
		{"padscore", "WPADSetAutoSleepTime"},
		{"swkbd", "SwkbdDrawDRC__3RplFv"},
		{"swkbd", "SwkbdDrawTV__3RplFv"},
		{"swkbd", "SwkbdInactivateSelectCursor__3RplFv"},
		{"swkbd", "SwkbdIsCoveredWithSubWindow__3RplFv"},
		{"swkbd", "SwkbdIsDecideCancelButton__3RplFPb"}, // the on-screen keyboard has no Cancel
		{"swkbd", "SwkbdIsSelectCursorActive__3RplFv"},
		{"swkbd", "SwkbdMuteAllSound__3RplFb"},
		{"swkbd", "SwkbdSetControllerRemo__3RplFQ3_2nn5swkbd14ControllerType"},
		{"swkbd", "SwkbdSetEnableOkButton__3RplFb"},
		{"swkbd", "SwkbdSetVersion__3RplFi"},
		{"vpad", "VPADEnableGyroAccRevise"},
		{"vpad", "VPADEnableGyroZeroPlay"},
		{"vpad", "VPADInitGyroDirReviseParam"},
		{"vpad", "VPADInitGyroZeroDriftMode"},
		{"vpad", "VPADInitGyroZeroPlayParam"},
		{"vpad", "VPADSetGyroAccReviseParam"},
		{"vpad", "VPADSetGyroZeroPlayParam"},
		{"vpadbase", "VPADBASEGetHeadphoneStatus"},
	};

	// the same of the sound library, which has two names
	constexpr const char* s_nothingSound[] = {
		"AXGetDroppedVoiceCount",
		"AXGetSwapProfile",
		"AXInitProfile",
		"AXPrepareEfxData",
		"AXRegisterExceedCallback",
		"AXRmtGetSamplesLeft",
		"AXSetDeviceCompressor",
		"AXSetDeviceLinearUpsampler",
		"AXSetDRCVSDownmixBalance",
		"AXSetDRCVSLC",
		"AXSetDRCVSOutputGain",
		"AXSetDRCVSSpeakerPosition",
		"AXSetDRCVSSurroundDepth",
		"AXSetDRCVSSurroundLevelGain",
		"AXSetMaxDspVoices",
		"AXSetMaxVoices",
		"AXSetPpcLoadLimit",
		"AXSetVoiceMixerSelect",
		"AXSetVoicePriority",
		"AXSetVoiceRmtIIR",
		"AXSetVoiceRmtIIRCoefs",
		"AXSetVoiceRmtOn",
	};

	// A constructor gives its object back. Cemu has no data for these, so the object stays empty
	void export_Constructor(PPCInterpreter_t* hCPU)
	{
		osLib_returnFromFunction(hCPU, hCPU->gpr[3]);
	}

	constexpr std::pair<const char*, const char*> s_constructors[] = {
		{"nn_boss", "__ct__Q3_2nn4boss13AlmightyTitleFUiQ3_2nn4boss7TitleID"},
		{"nn_boss", "__ct__Q3_2nn4boss24PlayLogUploadTaskSettingFv"},
		{"nn_ec", "__ct__Q3_2nn2ec15ShoppingCatalogFv"},
		{"nn_ec", "__ct__Q3_2nn2ec5QueryFv"},
		{"nn_nim", "__ct__Q3_2nn3nim17UpdatePackageTaskFv"},
		{"nn_olv", "__ct__Q3_2nn3olv16UploadedPostDataFv"},
		{"nn_olv", "__ct__Q3_2nn3olv19StartPortalAppParamFv"},
		{"nn_olv", "__ct__Q3_2nn3olv28UploadPostDataByPostAppParamFv"},
	};

	// of these Cemu knows the size, and reads them later: they start with nothing in them
	template<typename T>
	T* Construct(T* object)
	{
		if (object)
			memset(object, 0, sizeof(T));
		return object;
	}

	nn::olv::hidden::DownloadedSystemTopicDataList* ConstructTopicList(nn::olv::hidden::DownloadedSystemTopicDataList* list)
	{
		if (!list)
			return list;
		list->topicDataNum = 0; // 772 KiB: the counts alone
		for (auto& topic : list->topicData)
			topic.postDataNum = 0;
		return list;
	}

	uint32 GetBlackList(uint32be* pids, uint32be* count, uint32 start, uint32 max)
	{
		if (count)
			*count = 0;
		return 0;
	}

	/* coreinit: the ranges of coreinit_MemoryMapping.cpp */

	void OSGetMapVirtAddrRange(uint32be* start, uint32be* size)
	{
		*start = 0xA0000000;
		*size = 0x40000000;
	}

	/* gx2 */

	void export_GX2GetTVGamma(PPCInterpreter_t* hCPU)
	{
		hCPU->fpr[1].fpr = 1.0f - LatteGPUState.tvGamma; // GX2SetTVGamma keeps it that way round
		osLib_returnFromFunction(hCPU, 0);
	}

	void export_GX2GetDRCGamma(PPCInterpreter_t* hCPU)
	{
		hCPU->fpr[1].fpr = 1.0f - LatteGPUState.drcGamma;
		osLib_returnFromFunction(hCPU, 0);
	}

	uint32 GX2GetGeometryShaderGPRs(GX2GeometryShader_t* shader)
	{
		return shader->reg.reg0 & 0xFF; // SQ_PGM_RESOURCES_GS: NUM_GPRS
	}

	uint32 GX2GetGeometryShaderStackEntries(GX2GeometryShader_t* shader)
	{
		return ((uint32)shader->reg.reg0 >> 8) & 0xFF; // STACK_SIZE
	}

	// State that Cemu does not draw with. The log says once a value when a title asks for more than the default, so that it shows
	// which title needs it
	std::atomic<uint32> s_lineWidthSeen{0}, s_alphaToMaskSeen{0}, s_tessellationSeen{0}, s_deviceVolumeSeen{0};

	void ResetSeen()
	{
		s_lineWidthSeen = 0;
		s_alphaToMaskSeen = 0;
		s_tessellationSeen = 0;
		s_deviceVolumeSeen = 0;
	}

	bool IsNew(std::atomic<uint32>& seen, uint32 value)
	{
		return seen.load(std::memory_order_relaxed) != value && seen.exchange(value) != value;
	}

	// as GX2RInvalidateBuffer, for memory of the title's own
	void GX2RInvalidateMemory(uint32 flags, MEMPTR<void> memory, uint32 size)
	{
		if (memory && size)
			LatteBufferCache_notifyDCFlush(memory.GetMPTR(), size);
	}

	void GX2SetLineWidth(float width)
	{
		if (width != 1.0f && width != 0.0f && IsNew(s_lineWidthSeen, std::bit_cast<uint32>(width)))
			cemuLog_log(LogType::Force, "GX2SetLineWidth({}): lines are drawn 1 pixel wide", width);
	}

	void NoteAlphaToMask(uint32 mode)
	{
		if (IsNew(s_alphaToMaskSeen, mode + 1))
			cemuLog_log(LogType::Force, "GX2SetAlphaToMask(on, {}): alpha to mask is not drawn", mode);
	}

	void GX2SetAlphaToMask(uint32 enable, uint32 mode)
	{
		if (enable)
			NoteAlphaToMask(mode);
	}

	// Cemu's own content of the register: the mode, and if it is on. Titles hand it back, none reads it
	void GX2InitAlphaToMaskReg(uint32be* reg, uint32 enable, uint32 mode)
	{
		*reg = (enable ? 1 : 0) | (mode << 8);
	}

	void GX2SetAlphaToMaskReg(uint32be* reg)
	{
		if (*reg & 1)
			NoteAlphaToMask((uint32)*reg >> 8);
	}

	void GX2SetTessellation(uint32 mode, uint32 primitive, uint32 indexType)
	{
		if (mode != 0 && IsNew(s_tessellationSeen, mode))
			cemuLog_log(LogType::Force, "GX2SetTessellation({}, 0x{:x}, {}): there is no tessellation", mode, primitive, indexType);
	}

	/* snd_core */

	std::atomic<uint32> s_drcVsMode{0};

	sint32 AXSetDRCVSMode(uint32 mode)
	{
		s_drcVsMode = mode;
		return 0;
	}

	sint32 AXGetDRCVSMode(uint32be* mode)
	{
		if (mode)
			*mode = s_drcVsMode.load();
		return 0;
	}

	sint32 AXSetDeviceVolume(uint32 device, uint32 index, uint16 volume)
	{
		if (IsNew(s_deviceVolumeSeen, (device << 24) | (index << 16) | volume | 0x80000000))
			cemuLog_log(LogType::Force, "AXSetDeviceVolume({}, {}, 0x{:04x}): not applied", device, index, volume);
		return 0;
	}

	/* drmapp: there is never anything to download or to buy, so each check is over at once (drmapp.cpp) and forbids no button */


	constexpr const char* s_drmYes[] = {
		"AocChkIsHomeButtonAllowed__3RplFv", "AocChkIsPowerButtonAllowed__3RplFv", "AppChkIsFinished__3RplFv", "AppChkIsHomeButtonAllowed__3RplFv",
		"AppChkIsPowerButtonAllowed__3RplFv", "InstallerIsFinished__3RplFv", "InstallerIsHomeButtonAllowed__3RplFv", "InstallerIsPowerButtonAllowed__3RplFv",
		"NupChkIsHomeButtonAllowed__3RplFv", "NupChkIsPowerButtonAllowed__3RplFv", "NupChkIsSyncButtonAllowed__3RplFv", "NupDlIsFinished__3RplFv",
		"NupDlIsHomeButtonAllowed__3RplFv", "NupDlIsPowerButtonAllowed__3RplFv", "PatchChkIsHomeButtonAllowed__3RplFv", "PatchChkIsPowerButtonAllowed__3RplFv",
		"TicketChkIsHomeButtonAllowed__3RplFv", "TicketChkIsPowerButtonAllowed__3RplFv"};

	template<bool SNDCORE2>
	void RegisterSound()
	{
#define SOUND_EXPORT(name) cafeExportRegisterFunc(name, SNDCORE2 ? "sndcore2" : "snd_core", #name, LogType::SoundAPI)
		SOUND_EXPORT(AXSetDRCVSMode);
		SOUND_EXPORT(AXGetDRCVSMode);
		SOUND_EXPORT(AXSetDeviceVolume);
#undef SOUND_EXPORT
		for (const char* name : s_nothingSound)
			osLib_addFunction(SNDCORE2 ? "sndcore2" : "snd_core", name, export_Nothing);
	}
} // namespace ps5calls

// Before each title's modules are linked. Cemu's own functions of the same name, should upstream add one, are registered later and win
void PS5LibraryCalls_Register()
{
	using namespace ps5calls;
	ResetSeen();
	s_drcVsMode = 0;
	for (const auto& [library, name] : s_nothing)
		osLib_addFunction(library, name, export_Nothing);
	for (const auto& [library, name] : s_constructors)
		osLib_addFunction(library, name, export_Constructor);

	cafeExportRegisterFunc(Construct<nn::olv::DownloadedPostData>, "nn_olv", "__ct__Q3_2nn3olv18DownloadedPostDataFv", LogType::NN_OLV);
	cafeExportRegisterFunc(Construct<nn::olv::DownloadedTopicData>, "nn_olv", "__ct__Q3_2nn3olv19DownloadedTopicDataFv", LogType::NN_OLV);
	cafeExportRegisterFunc(Construct<nn::olv::hidden::DownloadedSystemPostData>, "nn_olv", "__ct__Q4_2nn3olv6hidden24DownloadedSystemPostDataFv", LogType::NN_OLV);
	cafeExportRegisterFunc(ConstructTopicList, "nn_olv", "__ct__Q4_2nn3olv6hidden29DownloadedSystemTopicDataListFv", LogType::NN_OLV);
	cafeExportRegisterFunc(GetBlackList, "nn_fp", "GetBlackList__Q2_2nn2fpFPUiT1UiT3", LogType::NN_FP);

	cafeExportRegister("coreinit", OSGetMapVirtAddrRange, LogType::CoreinitMemoryMapping);

	osLib_addFunction("gx2", "GX2GetTVGamma", export_GX2GetTVGamma);
	osLib_addFunction("gx2", "GX2GetDRCGamma", export_GX2GetDRCGamma);
	cafeExportRegister("gx2", GX2GetGeometryShaderGPRs, LogType::GX2);
	cafeExportRegister("gx2", GX2GetGeometryShaderStackEntries, LogType::GX2);
	cafeExportRegister("gx2", GX2RInvalidateMemory, LogType::GX2);
	cafeExportRegister("gx2", GX2SetLineWidth, LogType::GX2);
	cafeExportRegister("gx2", GX2SetAlphaToMask, LogType::GX2);
	cafeExportRegister("gx2", GX2InitAlphaToMaskReg, LogType::GX2);
	cafeExportRegister("gx2", GX2SetAlphaToMaskReg, LogType::GX2);
	cafeExportRegister("gx2", GX2SetTessellation, LogType::GX2);
	osLib_addFunction("gx2", "GX2SetMinTessellationLevel", export_Nothing);
	osLib_addFunction("gx2", "GX2SetMaxTessellationLevel", export_Nothing);

	for (const char* name : s_drmYes)
		osLib_addFunction("drmapp", name, [](PPCInterpreter_t* hCPU) { osLib_returnFromFunction(hCPU, 1); });

	RegisterSound<false>();
	RegisterSound<true>();
}
