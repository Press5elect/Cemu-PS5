#include "Cafe/HW/Latte/ISA/RegDefines.h"
#include "Cafe/OS/libs/gx2/GX2.h" // todo - remove dependency
#include "Cafe/HW/Latte/Core/Latte.h"
#include "Cafe/HW/Latte/Core/LatteDraw.h"
#include "Cafe/HW/Latte/Core/LatteShader.h"
#include "Cafe/HW/Latte/Core/LatteAsyncCommands.h"
#include "Cafe/GameProfile/GameProfile.h"
#include "Cafe/GraphicPack/GraphicPack2.h"
#include "WindowSystem.h"

#include "Cafe/HW/Latte/Core/LatteBufferCache.h"

#include "Cafe/HW/Latte/Renderer/Renderer.h"
#include "Cafe/HW/Latte/Core/LatteTexture.h"
#include "util/helpers/helpers.h"

#include <imgui.h>
#include "config/ActiveSettings.h"

#include "Cafe/CafeSystem.h"

LatteGPUState_t LatteGPUState = {};

std::atomic_bool sLatteThreadRunning = false;
std::atomic_bool sLatteThreadFinishedInit = false;

void LatteThread_Exit();

void Latte_LoadInitialRegisters()
{
	LatteGPUState.contextNew.CB_TARGET_MASK.set_MASK(0xFFFFFFFF);
	LatteGPUState.contextNew.VGT_MULTI_PRIM_IB_RESET_INDX.set_RESTART_INDEX(0xFFFFFFFF);
	LatteGPUState.contextNew.VGT_DMA_NUM_INSTANCES.set_NUM_INSTANCES(1);
	LatteGPUState.contextRegister[Latte::REGADDR::PA_CL_CLIP_CNTL] = 0;
	*(float*)&LatteGPUState.contextRegister[mmDB_DEPTH_CLEAR] = 1.0f;
}

extern bool gx2WriteGatherInited;

LatteTextureView* osScreenTVTex[2] = { nullptr };
LatteTextureView* osScreenDRCTex[2] = { nullptr };

LatteTextureView* LatteHandleOSScreen_getOrCreateScreenTex(MPTR physAddress, uint32 width, uint32 height, uint32 pitch)
{
	LatteTextureView* texView = LatteTextureViewLookupCache::lookup(physAddress, width, height, 1, pitch, 0, 1, 0, 1, Latte::E_GX2SURFFMT::R8_G8_B8_A8_UNORM, Latte::E_DIM::DIM_2D);
	if (texView)
		return texView;
	return LatteTexture_CreateTexture(Latte::E_DIM::DIM_2D, physAddress, 0, Latte::E_GX2SURFFMT::R8_G8_B8_A8_UNORM, width, height, 1, pitch, 1, 0, Latte::E_HWTILEMODE::TM_LINEAR_ALIGNED, false);
}

void LatteHandleOSScreen_prepareTextures()
{
	osScreenTVTex[0] = LatteHandleOSScreen_getOrCreateScreenTex(LatteGPUState.osScreen.screen[0].physPtr, 1280, 720, 1280);
	osScreenTVTex[1] = LatteHandleOSScreen_getOrCreateScreenTex(LatteGPUState.osScreen.screen[0].physPtr + 1280 * 720 * 4, 1280, 720, 1280);
	osScreenDRCTex[0] = LatteHandleOSScreen_getOrCreateScreenTex(LatteGPUState.osScreen.screen[1].physPtr, 854, 480, 0x380);
	osScreenDRCTex[1] = LatteHandleOSScreen_getOrCreateScreenTex(LatteGPUState.osScreen.screen[1].physPtr + 896 * 480 * 4, 854, 480, 0x380);
}

void LatteRenderTarget_copyToBackbuffer(LatteTextureView* textureView, bool isPadView);

bool LatteHandleOSScreen_TV()
{
	if (!LatteGPUState.osScreen.screen[0].isEnabled)
		return false;
	if (LatteGPUState.osScreen.screen[0].flipExecuteCount == LatteGPUState.osScreen.screen[0].flipRequestCount)
		return false;
	LatteHandleOSScreen_prepareTextures();

	sint32 bufferDisplayTV = (LatteGPUState.osScreen.screen[0].flipRequestCount & 1) ^ 1;
	sint32 bufferDisplayDRC = (LatteGPUState.osScreen.screen[1].flipRequestCount & 1) ^ 1;

	const uint32 bufferIndexTV = (bufferDisplayTV);
	const uint32 bufferIndexDRC = bufferDisplayDRC;

	LatteTexture_ReloadData(osScreenTVTex[bufferIndexTV]->baseTexture);

	// TV screen
	LatteRenderTarget_copyToBackbuffer(osScreenTVTex[bufferIndexTV]->baseTexture->baseView, false);
	
	if (LatteGPUState.osScreen.screen[0].flipExecuteCount != LatteGPUState.osScreen.screen[0].flipRequestCount)
		LatteGPUState.osScreen.screen[0].flipExecuteCount.store(LatteGPUState.osScreen.screen[0].flipRequestCount);
	return true;
}

bool LatteHandleOSScreen_DRC()
{
	if (!LatteGPUState.osScreen.screen[1].isEnabled)
		return false;
	if (LatteGPUState.osScreen.screen[1].flipExecuteCount == LatteGPUState.osScreen.screen[1].flipRequestCount)
		return false;
	LatteHandleOSScreen_prepareTextures();

	sint32 bufferDisplayDRC = (LatteGPUState.osScreen.screen[1].flipRequestCount & 1) ^ 1;

	const uint32 bufferIndexDRC = bufferDisplayDRC;

	LatteTexture_ReloadData(osScreenDRCTex[bufferIndexDRC]->baseTexture);

	// GamePad screen
	LatteRenderTarget_copyToBackbuffer(osScreenDRCTex[bufferIndexDRC]->baseTexture->baseView, true);

	if (LatteGPUState.osScreen.screen[1].flipExecuteCount != LatteGPUState.osScreen.screen[1].flipRequestCount)
		LatteGPUState.osScreen.screen[1].flipExecuteCount.store(LatteGPUState.osScreen.screen[1].flipRequestCount);
	return true;
}

void LatteThread_HandleOSScreen()
{
	bool swapTV = LatteHandleOSScreen_TV();
	bool swapDRC = LatteHandleOSScreen_DRC();
	if(swapTV || swapDRC)
		g_renderer->SwapBuffers(swapTV, swapDRC);
}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
namespace TCL
{
	bool PS5RingIsEmpty();
}

// PS5: save states (ps5/docs/research/08-save-states.md): work for this thread from another one. It is done where the
// ring of commands is empty, that is, between two commands with everything the game has given to the GPU done.
static std::mutex s_ps5WorkMutex;
static std::condition_variable s_ps5WorkCv;
static const std::function<void()>* s_ps5Work = nullptr;
enum class PS5WorkState { None, Waits, WaitsWithVsync, Runs, Done, Failed };
static std::atomic<PS5WorkState> s_ps5WorkState{PS5WorkState::None};

// The vsync goes on then although the title is paused: the GPU may be at a wait for a flip. (One value says both: the
// vsync takes the scheduler's lock, which the caller of work without it holds.)
bool LatteThread_ps5WorkNeedsVsync()
{
	return s_ps5WorkState.load(std::memory_order_relaxed) == PS5WorkState::WaitsWithVsync;
}

void LatteThread_ps5DoWork()
{
	const auto waits = [] {
		const PS5WorkState state = s_ps5WorkState.load(std::memory_order_acquire);
		return state == PS5WorkState::Waits || state == PS5WorkState::WaitsWithVsync;
	};
	if (!waits() || !TCL::PS5RingIsEmpty())
		return; // (looked at in this order: the game does not run while work waits, and what it gave the GPU just before is done first)
	{
		std::lock_guard lock(s_ps5WorkMutex);
		if (!waits())
			return; // given up
		s_ps5WorkState = PS5WorkState::Runs;
	}
	struct Finish // also when the renderer throws, and at the thread's end
	{
		PS5WorkState state = PS5WorkState::Failed;
		~Finish()
		{
			{
				std::lock_guard lock(s_ps5WorkMutex);
				s_ps5WorkState = state;
			}
			s_ps5WorkCv.notify_all();
		}
	} finish;
	(*s_ps5Work)();
	finish.state = PS5WorkState::Done;
}

// One caller at a time. False: the GPU did not come to the end of its commands until then, or it stopped with an error
bool LatteThread_ps5Run(const std::function<void()>& work, std::chrono::steady_clock::duration patience, bool vsync)
{
	const auto end = std::chrono::steady_clock::now() + patience;
	std::unique_lock lock(s_ps5WorkMutex);
	s_ps5Work = &work;
	s_ps5WorkState = vsync ? PS5WorkState::WaitsWithVsync : PS5WorkState::Waits;
	s_ps5WorkCv.wait_until(lock, end, [] { return s_ps5WorkState > PS5WorkState::Runs; });
	if (s_ps5WorkState == PS5WorkState::Runs)
		s_ps5WorkCv.wait(lock, [] { return s_ps5WorkState > PS5WorkState::Runs; });
	const bool done = s_ps5WorkState == PS5WorkState::Done;
	s_ps5WorkState = PS5WorkState::None;
	s_ps5Work = nullptr;
	return done;
}

// PS5: how far this GPU thread's start got: LatteThread_Exit undoes only what was set up, when an
// error stops the thread part way (the renderer's Initialize or Cemu's caches not reached).
enum class PS5LatteStage
{
	None,			// the renderer's Initialize did not finish
	Renderer,		// the renderer initialized; RendererOutputShader's statics not made
	OutputShaders,	// the output shaders made; the caches not set up
	Caches,			// texture, buffer and shader caches set up (and so on: the whole start)
};
#if defined(__PROSPERO__)
void CemuPS5_BeginThreadLayout(); // platform/ps5/cpu/ThreadLayout.cpp
#endif
static std::atomic<PS5LatteStage> s_ps5LatteStage{PS5LatteStage::None};

// PS5: the GPU thread's body; Latte_ThreadEntry below runs it and catches what it throws.
static int Latte_ThreadEntryBody()
#else
int Latte_ThreadEntry()
#endif
{
	SetThreadName("LatteThread");
	sint32 w,h;
	WindowSystem::GetWindowPhysSize(w,h);

	// renderer
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	s_ps5LatteStage = PS5LatteStage::None;
	g_renderer->Initialize();
	s_ps5LatteStage = PS5LatteStage::Renderer;
	RendererOutputShader::InitializeStatic();
	s_ps5LatteStage = PS5LatteStage::OutputShaders;
#else
	g_renderer->Initialize();
	RendererOutputShader::InitializeStatic();
#endif

	LatteTiming_Init();
	LatteTexture_init();
	LatteTC_Init();
	LatteBufferCache_init(164 * 1024 * 1024);
	LatteQuery_Init();
	LatteSHRC_Init();
	LatteStreamout_InitCache();
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	s_ps5LatteStage = PS5LatteStage::Caches;
#endif

	g_renderer->renderTarget_setViewport(0, 0, w, h, 0.0f, 1.0f);
	
	// enable GLSL gl_PointSize support
	// glEnable(GL_PROGRAM_POINT_SIZE); // breaks shader caching on AMD (as of 2018)
	
	LatteGPUState.glVendor = GLVENDOR_UNKNOWN;
	switch(g_renderer->GetVendor())
	{
	case GfxVendor::AMD: 
		LatteGPUState.glVendor = GLVENDOR_AMD;
		break;
	case GfxVendor::Intel:
		LatteGPUState.glVendor = GLVENDOR_INTEL; 
		break;
	case GfxVendor::Nvidia: 
		LatteGPUState.glVendor = GLVENDOR_NVIDIA; 
		break;
	case GfxVendor::Apple:
		LatteGPUState.glVendor = GLVENDOR_APPLE;
	default:
		break;
	}

	sLatteThreadFinishedInit = true;

	// register debug handler
	if (cemuLog_isLoggingEnabled(LogType::OpenGLLogging))
		g_renderer->EnableDebugMode();

	// wait till a game is started
	while( true )
	{
		if( CafeSystem::IsTitleRunning() )
			break;

		g_renderer->DrawEmptyFrame(true);
		g_renderer->DrawEmptyFrame(false);
		g_renderer->CancelScreenshotRequest(); // keep the screenshot request queue empty
		std::this_thread::sleep_for(std::chrono::milliseconds(1000/60));
	}

	g_renderer->DrawEmptyFrame(true);

	// before doing anything with game specific shaders, we need to wait for graphic packs to finish loading
	GraphicPack2::WaitUntilReady();
	// if legacy packs are enabled we cannot use the colorbuffer resolution optimization
	LatteGPUState.allowFramebufferSizeOptimization = true;
	for(auto& pack : GraphicPack2::GetActiveGraphicPacks())
	{
		if(pack->AllowRendertargetSizeOptimization())
			continue;
		for(auto& rule : pack->GetTextureRules())
		{
			if(rule.filter_settings.width >= 0 || rule.filter_settings.height >= 0 || rule.filter_settings.depth >= 0 ||
				rule.overwrite_settings.width >= 0 || rule.overwrite_settings.height >= 0 || rule.overwrite_settings.depth >= 0)
			{
				LatteGPUState.allowFramebufferSizeOptimization = false;
				cemuLog_log(LogType::Force, "Graphic pack \"{}\" prevents rendertarget size optimization. This warning can be ignored and is intended for graphic pack developers", pack->GetName());
				break;
			}
		}
	}
	// load disk shader cache
    LatteShaderCache_Load();
	// init registers
	Latte_LoadInitialRegisters();
#if defined(__PROSPERO__)
	CemuPS5_BeginThreadLayout(); // PS5: a core of its own for this thread, before the game's cores start
#endif
	// let CPU thread know the GPU is done initializing
	g_isGPUInitFinished = true;
	// wait until CPU has called GX2Init()
	while (LatteGPUState.gx2InitCalled == 0)
	{
		std::this_thread::yield();
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
		LatteThread_HandleOSScreen();
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		LatteThread_ps5DoWork(); // PS5: save states
#endif
		if (Latte_GetStopSignal())
			LatteThread_Exit();
	}
	LatteCP_ProcessRingbuffer();
	cemu_assert_debug(false); // should never reach
	return 0;
}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: an error the renderer throws on the GPU thread (VulkanRenderer::UnrecoverableError, a failed
// present or acquire, a lost device) ends Cemu on the PC; on the console the game stops and the
// frontend takes the player back to the library. The renderer is told first (it stops submitting and
// waiting: CemuPS5_RendererFaulted), the frontend's hook is called with the error, and the thread
// waits for the title's shutdown (Latte_Stop), then shuts down as usual. While it waits, the commands
// queued for it (LatteAsyncCommands: a guest core waits for its surface copy) are dropped, never run, so
// no core is left waiting for them and the title's shutdown (which stops the cores first) goes through.
// Only std::exception is caught: the forced unwind of pthread_exit (LatteThread_Exit) must pass through.
void (*g_ps5GpuStopHook)(const char* what) = nullptr;
void CemuPS5_RendererFaulted(); // VulkanRenderer.cpp
size_t LatteAsyncCommands_ps5DropAll(); // LatteAsyncCommands.cpp
size_t LatteQuery_ps5DropAll(); // LatteQuery.cpp
size_t LatteTextureReadback_ps5DropAll(); // LatteTextureReadback.cpp

int Latte_ThreadEntry()
{
	std::string what;
	try
	{
		return Latte_ThreadEntryBody();
	}
	catch (const std::exception& ex)
	{
		what = ex.what();
	}
	CemuPS5_RendererFaulted();
	cemuLog_log(LogType::Force, "GPU thread: stopped by an error: {}", what);
	sLatteThreadFinishedInit = true; // Latte_Start waits for it
	if (g_ps5GpuStopHook)
		g_ps5GpuStopHook(what.c_str());
	size_t dropped = 0;
	while (!Latte_GetStopSignal())
	{
		dropped += LatteAsyncCommands_ps5DropAll();
		std::this_thread::sleep_for(std::chrono::milliseconds(10));
	}
	dropped += LatteAsyncCommands_ps5DropAll();
	if (dropped)
		cemuLog_log(LogType::Force, "GPU thread: {} queued command(s) dropped after the error", dropped);
	LatteThread_Exit();
	return 0;
}
#endif

std::thread sLatteThread;
std::mutex sLatteThreadStateMutex;

// initializes GPU thread which in turn also activates graphic packs
// does not return until the thread finished initialization
void Latte_Start()
{
	std::unique_lock _lock(sLatteThreadStateMutex);
	cemu_assert_debug(!sLatteThreadRunning);
	sLatteThreadRunning = true;
	sLatteThreadFinishedInit = false;
	sLatteThread = std::thread(Latte_ThreadEntry);
	// wait until initialized
	while (!sLatteThreadFinishedInit)
	{
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	}
}

void Latte_Stop()
{
	std::unique_lock _lock(sLatteThreadStateMutex);
	if (!sLatteThreadRunning)
		return;
	sLatteThreadRunning = false;
	_lock.unlock();
	sLatteThread.join();
}

bool Latte_GetStopSignal()
{
	return !sLatteThreadRunning;
}

void LatteThread_Exit()
{
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	// PS5: each step's time in the log: an exit that hangs shows where
	auto stepStart = std::chrono::steady_clock::now();
	const auto stepDone = [&stepStart](const char* step) {
		const auto now = std::chrono::steady_clock::now();
		cemuLog_log(LogType::Force, "GPU thread: exit: {} ({} ms)", step, std::chrono::duration_cast<std::chrono::milliseconds>(now - stepStart).count());
		stepStart = now;
	};
#endif
	if (g_renderer)
		g_renderer->Shutdown();
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	stepDone("the renderer's threads stopped");
	// PS5: only what this thread's start set up (an error can stop it part way: Latte_ThreadEntry)
	const PS5LatteStage stage = s_ps5LatteStage.exchange(PS5LatteStage::None);
	if (stage >= PS5LatteStage::Caches)
	{
		// PS5: what the game left unfinished, before its textures and renderer go; the next game starts clean
		const size_t queries = LatteQuery_ps5DropAll();
		const size_t readbacks = LatteTextureReadback_ps5DropAll();
		const size_t commands = LatteAsyncCommands_ps5DropAll();
		if (queries || readbacks || commands)
			cemuLog_log(LogType::Force, "GPU thread: exit: left unfinished by the game and dropped: {} occlusion queries, {} texture readbacks, {} queued commands", queries, readbacks, commands);
		LatteBufferCache_UnloadAll();
		LatteTC_UnloadAllTextures();
		LatteSHRC_UnloadAll();
		stepDone("textures, buffers and shaders freed");
		LatteShaderCache_Close();
		stepDone("the shader caches closed");
	}
	if (stage >= PS5LatteStage::OutputShaders)
	{
		GraphicPack2::ps5ReleaseOutputShaders(); // made on this renderer, which is about to go
		RendererOutputShader::ShutdownStatic();
	}
#else
    // clean up vertex/uniform cache
    LatteBufferCache_UnloadAll();
	// clean up texture cache
	LatteTC_UnloadAllTextures();
	// clean up runtime shader cache
    LatteSHRC_UnloadAll();
    // close disk cache
    LatteShaderCache_Close();
	RendererOutputShader::ShutdownStatic();
#endif
    // destroy renderer but make sure that g_renderer remains valid until the destructor has finished
	if (g_renderer)
	{
		Renderer* renderer = g_renderer.get();
		delete renderer;
		g_renderer.release();
	}
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	stepDone("the renderer deleted, the driver's shader cache closed");
#endif
	// reset GPU7 state
	std::memset(&LatteGPUState, 0, sizeof(LatteGPUState));
	#if BOOST_OS_WINDOWS
	ExitThread(0);
	#else
	pthread_exit(nullptr);
	#endif
	cemu_assert_unimplemented();
}
