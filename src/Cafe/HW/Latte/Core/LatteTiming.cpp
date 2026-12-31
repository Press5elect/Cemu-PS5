#include "Cafe/HW/Latte/Core/Latte.h"
#include "Cafe/OS/libs/gx2/GX2_Event.h"
#ifdef ENABLE_VULKAN
#include "Cafe/HW/Latte/Renderer/Vulkan/VsyncDriver.h"
#endif
#include "util/highresolutiontimer/HighResolutionTimer.h"
#include "config/CemuConfig.h"
#include "Cafe/CafeSystem.h"
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
#include "platform/ps5/diag/PerfStats.h" // PS5: the boot log's "perf:" lines
#endif

sint32 s_customVsyncFrequency = -1;

void LatteTiming_NotifyHostVSync();

// calculate time between vsync events in timer units
// standard rate on Wii U is 59.94, however to prevent tearing and microstutter on ~60Hz displays it is better if we slightly overshoot 60 Hz
// can be modified by graphic packs
HRTick LatteTime_CalculateTimeBetweenVSync()
{
	// 59.94 -> 60 * 0.999

	HRTick tick = HighResolutionTimer::getFrequency();
	if (s_customVsyncFrequency > 0)
	{
		tick /= (uint64)s_customVsyncFrequency;
	}
	else
	{
		tick *= 1000ull;
		tick /= 1002ull;
		tick /= 60ull;
	}
	return tick;
}

void LatteTiming_setCustomVsyncFrequency(sint32 frequency)
{
	s_customVsyncFrequency = frequency;
}

void LatteTiming_disableCustomVsyncFrequency()
{
	s_customVsyncFrequency = -1;
}

bool LatteTiming_getCustomVsyncFrequency(sint32& customFrequency)
{
	sint32 t = s_customVsyncFrequency;
	if (t <= 0)
		return false;
	customFrequency = t;
	return true;
}

bool s_usingHostDrivenVSync = false;

void LatteTiming_EnableHostDrivenVSync()
{
	if (s_usingHostDrivenVSync)
		return;
	#ifdef ENABLE_VULKAN
	VsyncDriver_startThread(LatteTiming_NotifyHostVSync);
	s_usingHostDrivenVSync = true;
	#endif
}

bool LatteTiming_IsUsingHostDrivenVSync()
{
	return s_usingHostDrivenVSync;
}

void LatteTiming_Init()
{
	LatteGPUState.timer_frequency = HighResolutionTimer::getFrequency();
	LatteGPUState.timer_bootUp = HighResolutionTimer::now().getTick();
	LatteGPUState.timer_nextVSync = LatteGPUState.timer_bootUp + LatteTime_CalculateTimeBetweenVSync();
}

void LatteTiming_signalVsync()
{
	static uint32 s_vsyncIntervalCounter = 0;

	if (!LatteGPUState.gx2InitCalled)
		return;
	s_vsyncIntervalCounter++;
	uint32 swapInterval = 1;
	if (LatteGPUState.sharedArea)
		swapInterval = LatteGPUState.sharedArea->swapInterval;

	// flip
	if (s_vsyncIntervalCounter >= swapInterval)
	{
		if (LatteGPUState.sharedArea)
		{
			// hack/workaround - only execute flip if GX2SwapScanBuffers() isn't lagging behind
			uint64 currentTitleId = CafeSystem::GetForegroundTitleId();
			if (currentTitleId == 0x00050000101c9500 || currentTitleId == 0x00050000101c9400 || currentTitleId == 0x0005000e101c9300)
			{
				uint32 currentFlipRequestCount = _swapEndianU32(LatteGPUState.sharedArea->flipRequestCountBE);
				uint32 currentFlipExecuteCount = _swapEndianU32(LatteGPUState.sharedArea->flipExecuteCountBE);

				if ((currentFlipRequestCount >= currentFlipExecuteCount) || (currentFlipExecuteCount - currentFlipRequestCount < 4))
				{
					LatteGPUState.sharedArea->flipExecuteCountBE = _swapEndianU32(_swapEndianU32(LatteGPUState.sharedArea->flipExecuteCountBE) + 1);
				}

				LatteGPUState.flipCounter++;

			}
			else
			{
				// old code for all other games
				if (LatteGPUState.flipRequestCount > 0)
				{
					LatteGPUState.flipRequestCount.fetch_sub(1);
					LatteGPUState.sharedArea->flipExecuteCountBE = _swapEndianU32(_swapEndianU32(LatteGPUState.sharedArea->flipExecuteCountBE) + 1);
				}

			}
		}
		GX2::__GX2NotifyEvent(GX2::GX2CallbackEventType::FLIP);
		s_vsyncIntervalCounter = 0;
	}
	// vsync
	GX2::__GX2NotifyEvent(GX2::GX2CallbackEventType::VSYNC);
}

HRTick s_lastHostVsync = 0;

// notify when host vsync event is triggered (on renderer canvas)
void LatteTiming_NotifyHostVSync()
{
	if (!LatteTiming_IsUsingHostDrivenVSync())
		return;
	auto nowTimePoint = HighResolutionTimer::now().getTick();
	auto dif = nowTimePoint - s_lastHostVsync;
	auto vsyncPeriod = LatteTime_CalculateTimeBetweenVSync();


	if (dif < vsyncPeriod)
	{
		// skip
		return;
	}
	uint64 elapsedPeriods = dif / vsyncPeriod;
	if (elapsedPeriods >= 10)
	{
		s_lastHostVsync = nowTimePoint;
	}
	else
		s_lastHostVsync += vsyncPeriod;

	LatteTiming_signalVsync();
}

// handle timed vsync event
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: true while the title is paused (CafeSystem::PauseTitle); set by the frontend's game session
bool (*g_ps5GpuPausedHook)() = nullptr;
void LatteRenderTarget_ps5RedrawPaused();
bool LatteThread_ps5WorkNeedsVsync();

static void ps5NoteVsync(uint64 now)
{
	ps5::perf::VsyncCame(static_cast<uint64>(static_cast<double>(now - LatteGPUState.timer_nextVSync) * 1e9 / static_cast<double>(HighResolutionTimer::getFrequency())));
}

// PS5: the GPU thread waits for the display for most of a picture's time. The game's vsync does not wait for that: a game
// that moves things by the time it measures (from one wait for a flip to the next) had uneven steps in even pictures.
static bool s_ps5OwesFinished = false; // what else a vsync does waits until the thread is out of the renderer

void LatteTiming_ps5VsyncWhileWaiting()
{
	if (LatteTiming_IsUsingHostDrivenVSync() || (g_ps5GpuPausedHook && g_ps5GpuPausedHook()))
		return;
	const uint64 now = HighResolutionTimer::now().getTick();
	if (now < LatteGPUState.timer_nextVSync)
		return;
	const uint64 period = LatteTime_CalculateTimeBetweenVSync();
	ps5NoteVsync(now);
	LatteTiming_signalVsync();
	const uint64 missed = (now - LatteGPUState.timer_nextVSync) / period;
	LatteGPUState.timer_nextVSync += missed >= 2 ? period * (missed + 1) : period;
	s_ps5OwesFinished = true;
}
#endif

void LatteTiming_HandleTimedVsync()
{
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	// PS5: every GPU wait loop comes here. While the title is paused there is no guest vsync; the last
	// picture is shown again with the quick menu about 60 times a second, and the vsync timer starts
	// again from the moment of the resume.
	if (g_ps5GpuPausedHook && g_ps5GpuPausedHook() && !LatteThread_ps5WorkNeedsVsync())
	{
		static uint64 s_ps5NextRedraw = 0;
		const uint64 now = HighResolutionTimer::now().getTick();
		if (now >= s_ps5NextRedraw)
		{
			LatteRenderTarget_ps5RedrawPaused();
			s_ps5NextRedraw = now + HighResolutionTimer::getFrequency() / 60;
		}
		LatteGPUState.timer_nextVSync = now + LatteTime_CalculateTimeBetweenVSync();
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
		return;
	}
	LatteQuery_ps5Poll();
	if (s_ps5OwesFinished)
	{
		s_ps5OwesFinished = false;
		LatteQuery_UpdateFinishedQueries();
		LatteTextureReadback_UpdateFinishedTransfers(false);
	}
#endif
	// simulate VSync
	uint64 currentTimer = HighResolutionTimer::now().getTick();
	if( currentTimer >= LatteGPUState.timer_nextVSync )
	{
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		ps5NoteVsync(currentTimer);
#endif
		if(!LatteTiming_IsUsingHostDrivenVSync())
			LatteTiming_signalVsync();
		// even if vsync is delegated to the host device, we still use this virtual vsync timer to check finished states
		LatteQuery_UpdateFinishedQueries();
		LatteTextureReadback_UpdateFinishedTransfers(false);
		// update vsync timer
		uint64 vsyncTime = LatteTime_CalculateTimeBetweenVSync();
		uint64 missedVsyncCount = (currentTimer - LatteGPUState.timer_nextVSync) / vsyncTime;
		if (missedVsyncCount >= 2)
		{
			LatteGPUState.timer_nextVSync += vsyncTime*(missedVsyncCount+1ULL);
		}
		else	
			LatteGPUState.timer_nextVSync += vsyncTime;
	}
}