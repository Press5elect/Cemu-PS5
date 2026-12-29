#include "Cafe/OS/common/OSCommon.h"
#include "Cafe/OS/common/OSCommon.h"
#include "coreinit_OverlayArena.h"
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
#include "Cafe/SaveState/StateStream.h"
#endif

namespace coreinit
{
	struct
	{
		bool isEnabled;
	}g_coreinitOverlayArena = { 0 };

	uint32 OSIsEnabledOverlayArena()
	{
		return g_coreinitOverlayArena.isEnabled ? 1 : 0;
	}

	void OSEnableOverlayArena(uint32 uknParam, uint32be* areaOffset, uint32be* areaSize)
	{
		if (g_coreinitOverlayArena.isEnabled == false)
		{
			memory_enableOverlayArena();
			g_coreinitOverlayArena.isEnabled = true;
		}
		*areaOffset = MEMORY_OVERLAY_AREA_OFFSET;
		*areaSize = MEMORY_OVERLAY_AREA_SIZE;
	}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	void OSPS5OverlayArenaState(PS5StateStream& s) // PS5: save states; the memory itself is SaveState.cpp's
	{
		s.Pod(g_coreinitOverlayArena.isEnabled);
	}
#endif

	void InitializeOverlayArena()
	{
		cafeExportRegister("coreinit", OSIsEnabledOverlayArena, LogType::Placeholder);
		cafeExportRegister("coreinit", OSEnableOverlayArena, LogType::Placeholder);
		g_coreinitOverlayArena.isEnabled = false;
	}
}