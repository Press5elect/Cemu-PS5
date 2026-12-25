#include "Cafe/OS/common/OSCommon.h"
#include "drmapp.h"

namespace drmapp
{
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	uint32 IsFinished(); // KeyboardsPS5.cpp: the state the checks share
#else
	static uint32 IsFinished()
	{
		return 1;
	}
#endif

	uint32 NupChkIsFinished(uint32 ukn)
	{
		cemuLog_logDebug(LogType::Force, "drmapp.NupChkIsFinished() - placeholder");
		return IsFinished();
	}

	uint32 PatchChkIsFinished()
	{
		cemuLog_logDebug(LogType::Force, "drmapp.PatchChkIsFinished() - placeholder");
		return IsFinished();
	}

	uint32 AocChkIsFinished()
	{
		cemuLog_logDebug(LogType::Force, "drmapp.AocChkIsFinished() - placeholder");
		return IsFinished();
	}

	uint32 TicketChkIsFinished()
	{
		cemuLog_logDebug(LogType::Force, "drmapp.TicketChkIsFinished__3RplFv() - placeholder");
		return IsFinished();
	}

	class : public COSModule
	{
		public:
		std::string_view GetName() override
		{
			return "drmapp";
		}

		void RPLMapped() override
		{
			cafeExportRegisterFunc(NupChkIsFinished, "drmapp", "NupChkIsFinished__3RplFv", LogType::Placeholder);
			cafeExportRegisterFunc(PatchChkIsFinished, "drmapp", "PatchChkIsFinished__3RplFv", LogType::Placeholder);
			cafeExportRegisterFunc(AocChkIsFinished, "drmapp", "AocChkIsFinished__3RplFv", LogType::Placeholder);
			cafeExportRegisterFunc(TicketChkIsFinished, "drmapp", "TicketChkIsFinished__3RplFv", LogType::Placeholder);
		}
	}s_COSdrmappModule;

	COSModule* GetModule()
	{
		return &s_COSdrmappModule;
	}

} // namespace drmapp
