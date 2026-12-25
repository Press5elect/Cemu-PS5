#pragma once
#include "Cafe/OS/RPL/rpl.h"
#include "Cafe/TitleList/TitleId.h"

enum class CosCapabilityBits : uint64;
enum class CosCapabilityGroup : uint32;
enum class CafeConsoleRegion;

namespace CafeSystem
{
	class SystemImplementation
	{
	public:
		virtual void CafeRecreateCanvas() = 0;
		virtual void CafePPCProcessExit() = 0; // emulated process exited
		virtual void CafeUSBInputChanged() = 0; // title started or stopped using the USB mouse or keyboard
	};

	enum class TitleCompatibility
	{
		Default,
		TekkenTagTournament2,
		ArtAcademyHomeStudio,
		NewSuperMarioBrosU,
		NewSuperMarioBrosUAndNewSuperLuigiU,
		NewSuperLuigiU,
		FatalFrameMaidenOfBlackWater,
		PacManAndTheGhostlyAdventures,
		PacManAndTheGhostlyAdventures2,
		AdventureTimeExploreTheDungeon,
		DuckTalesRemastered,
	};

	enum class PREPARE_STATUS_CODE
	{
		SUCCESS,
		INVALID_RPX,
		UNABLE_TO_MOUNT, // failed to mount through TitleInfo (most likely caused by an invalid or outdated path)
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		PS5_NO_MEMORY, // PS5: the title's memory space could not be mapped (MMURange::mapMem)
#endif
	};

	void Initialize();
	void SetImplementation(SystemImplementation* impl);
    void Shutdown();

	PREPARE_STATUS_CODE PrepareForegroundTitle(TitleId titleId);
	PREPARE_STATUS_CODE PrepareForegroundTitleFromStandaloneRPX(const fs::path& path);
	void LaunchForegroundTitle();
	bool IsTitleRunning();

	bool GetOverrideArgStr(std::vector<std::string>& args);
	void SetOverrideArgs(std::span<std::string> args);
	void UnsetOverrideArgs();

	TitleId GetForegroundTitleId();
	TitleCompatibility GetForegroundTitleCompatibility();
	uint16 GetForegroundTitleVersion();
	uint32 GetForegroundTitleSDKVersion();
	CafeConsoleRegion GetForegroundTitleRegion();
	CafeConsoleRegion GetPlatformRegion();
	std::string GetForegroundTitleName();
	std::string GetForegroundTitleArgStr();
	uint32 GetForegroundTitleOlvAccesskey();
	CosCapabilityBits GetForegroundTitleCosCapabilities(CosCapabilityGroup group);
	std::optional<sint32> GetForegroundTitleReturnStatus(); // valid once the foreground title exited gracefully via coreinit exit

	void ShutdownTitle();
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	// PS5: the quick menu's pause (the names of SSimco's Cemu fork, which suspends the guest's threads;
	// here the emulated cores stop between two time slices instead, coreinit::OSPS5SetCoresPaused).
	// The guest's clock stands still and the audio plays silence; the GPU thread shows the last picture
	// with the frontend's overlay. ShutdownTitle ends a pause. False when nothing changed.
	bool PauseTitle();
	bool ResumeTitle();
	bool IsTitlePaused();
#endif

	std::string GetMlcStoragePath(TitleId titleId);
	void MlcStorageMountAllTitles();

	std::string GetInternalVirtualCodeFolder();

	uint32 GetRPXHashBase();
	uint32 GetRPXHashUpdated();
	void RequestRecreateCanvas();
	void NotifyPPCProcessExit(sint32 status);

	// game window input
	enum class MouseButton : uint8
	{
		Left,
		Right,
		Middle,
		Back,
		Forward,
	};
	void NotifyMouseMove(bool padWindow, sint32 x, sint32 y); // physical pixels
	void NotifyMouseButton(bool padWindow, MouseButton button, bool pressed, sint32 x, sint32 y);
	void NotifyMouseWheel(sint32 rotation); // 120 per notch
	void NotifyMouseMotion(sint32 deltaX, sint32 deltaY); // captured mouse only
	bool IsUSBMouseInUse();
	void SetUSBMouseEnabled(bool enabled);

	void NotifyKeyEvent(uint8 hidUsage, bool pressed, uint32 unicode = 0);
	void NotifyTextInput(uint32 codepoint);
	bool IsTextInputActive();
	bool IsUSBKeyboardInUse();
	void SetUSBKeyboardEnabled(bool enabled);

	void NotifyUSBInputChanged();
	void ReleaseInput();

	void DumpCurrentRPX();
};

extern RPLModule* applicationRPX;

extern std::atomic_bool g_isGPUInitFinished;
