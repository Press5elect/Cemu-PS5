// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher on the display. See LauncherDisplay.h.
//
// Console functions used, and where each is declared:
//   ps5_memory_query                 ps5platform/memory.h
//   ps5_heap_mapped                  ps5platform/heap.h
//   wsi_videoout_take_wait_stats     PS5_Mesa src/vulkan/wsi/wsi_common_videoout.c (PUBLIC, in the RADV
//                                    archive linked into the title; weak here, as Crux2 declares it)

#include "frontend/RemotePads.h"
#include "frontend/LauncherDisplay.h"

#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanRenderer.h"
#include "WindowSystem.h"

#include "diag/bootlog.h"
#include "frontend/FolderServices.h"
#include "frontend/GraphicPackServices.h"
#include "frontend/PhoneServices.h"
#include "phone/PhoneGamePad.h"
#include "frontend/ShaderCacheServices.h"
#include "frontend/GameSettingsServices.h"
#include "frontend/InputSetup.h"
#include "frontend/RealRemotes.h"
#include "frontend/RendererLifetime.h"
#include "frontend/LauncherConfig.h"
#include "frontend/ModServices.h"
#include "frontend/SaveServices.h"
#include "frontend/StateSlots.h"
#include "frontend/TitleUpdateServices.h"
#include "frontend/UpdateServices.h"
#include "frontend/WindowSystemPS5.h"
#include "imgui/imgui_impl_vulkan.h"
#include "storage/WritePolicy.h"
#include "ui/Icons.h"
#include "ui/Launcher.h"
#include "ui/PadHubPS5.h"
#include "vulkan/CapabilityDump.h"
#include "vulkan/Display.h"
#include "vulkan/RadvEnv.h"
#include "vulkan/Refresh.h"
#include "vulkan/RendererAccess.h"

#include "imgui.h"

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

#include <ps5platform/heap.h>
#include <ps5platform/memory.h>

extern "C" int wsi_videoout_take_wait_stats(uint64_t* values, int count) __attribute__((weak));
uint8* extractCafeDefaultFont(sint32* size); // src/resource/CafeDefaultFont.cpp (Lato, the fallback)

namespace
{
	using Clock = std::chrono::steady_clock;
	// One refresh of the display, in ms: 1000 / 59.94 until the surface says otherwise (119.88 Hz).
	double s_frameMs = 1000.0 / 59.94;

	bool FallbackFont(std::vector<uint8_t>& out)
	{
		sint32 size = 0;
		uint8* data = extractCafeDefaultFont(&size);
		if (!data || size <= 0)
			return false;
		out.assign(data, data + size);
		std::free(data);
		return true;
	}

	struct Memory
	{
		bool known = false;
		uint64_t directFree = 0, directTotal = 0, largest = 0, flexibleFree = 0, heapMapped = 0, heapPeak = 0;
	};

	Memory ReadMemory()
	{
		Memory m;
		struct ps5_memory_stats memory{};
		if (ps5_memory_query(&memory))
		{
			m.known = true;
			m.directFree = memory.free_bytes;
			m.directTotal = memory.total_bytes;
			m.largest = memory.largest_bytes;
			m.flexibleFree = memory.flexible_bytes;
		}
		size_t peak = 0;
		m.heapMapped = ps5_heap_mapped(&peak);
		m.heapPeak = peak;
		return m;
	}

	void LogMemory(const char* when, const Memory& now, const Memory* since)
	{
		auto mib = [](uint64_t b) { return static_cast<unsigned long long>(b >> 20); };
		auto delta = [](uint64_t a, uint64_t b) { return (static_cast<long long>(a) - static_cast<long long>(b)) / (1024 * 1024); };
		if (!now.known)
		{
			ps5::bootlog::Line("display: memory %s: direct memory not read; heap %llu MiB mapped (peak %llu MiB)", when, mib(now.heapMapped),
							   mib(now.heapPeak));
			return;
		}
		char change[96] = "";
		if (since && since->known)
			std::snprintf(change, sizeof(change), "; since the renderer was made: direct free %+lld MiB, heap %+lld MiB",
						  delta(now.directFree, since->directFree), delta(now.heapMapped, since->heapMapped));
		ps5::bootlog::Line("display: memory %s: direct %llu MiB free of %llu (largest %llu MiB), flexible free %llu MiB; heap %llu MiB mapped "
						   "(peak %llu MiB)%s",
						   when, mib(now.directFree), mib(now.directTotal), mib(now.largest), mib(now.flexibleFree), mib(now.heapMapped),
						   mib(now.heapPeak), change);
	}

	// The intervals between frames (each frame starts when the driver gives an image: FIFO paces it).
	class Pacing
	{
	public:
		static constexpr int kWindow = 600;
		void Add(double ms)
		{
			if (m_count < kWindow) // Full() is read after each shown frame; nothing is written past the window
				m_ms[m_count++] = ms;
		}
		bool Full() const { return m_count == kWindow; }
		int Count() const { return m_count; }
		struct Spread
		{
			double min, median, p99, max, fps;
			int late; // later than one and a half frames
		};
		Spread Take()
		{
			Spread s{};
			if (m_count == 0)
				return s;
			double sum = 0;
			for (int i = 0; i < m_count; ++i)
			{
				sum += m_ms[i];
				s.late += m_ms[i] > s_frameMs * 1.5 ? 1 : 0;
			}
			std::sort(m_ms, m_ms + m_count);
			s.min = m_ms[0];
			s.median = m_ms[m_count / 2];
			s.p99 = m_ms[std::min(m_count - 1, (m_count * 99) / 100)];
			s.max = m_ms[m_count - 1];
			s.fps = sum > 0 ? 1000.0 * m_count / sum : 0;
			m_count = 0;
			return s;
		}

	private:
		double m_ms[kWindow];
		int m_count = 0;
	};

	void LogPacing(const char* what, Pacing::Spread s, int frames)
	{
		char waits[200] = "";
		if (wsi_videoout_take_wait_stats)
		{
			uint64_t w[10] = {};
			if (wsi_videoout_take_wait_stats(w, 10) == 10)
				std::snprintf(waits, sizeof(waits),
							  "; acquires %llu, %llu waited: vblank %llu (%.0f ms), GPU frame %llu (%.0f ms), queue %llu (%.0f ms), held %llu (%.0f ms)",
							  static_cast<unsigned long long>(w[0]), static_cast<unsigned long long>(w[1]), static_cast<unsigned long long>(w[2]),
							  w[3] / 1e6, static_cast<unsigned long long>(w[4]), w[5] / 1e6, static_cast<unsigned long long>(w[6]), w[7] / 1e6,
							  static_cast<unsigned long long>(w[8]), w[9] / 1e6);
		}
		ps5::bootlog::Line("display: %s %d frames at %.2f Hz (%.2f ms a refresh): interval min %.2f, median %.2f, p99 %.2f, max %.2f ms; %d "
						   "late (> %.1f ms); %.2f fps%s",
						   what, frames, 1000.0 / s_frameMs, s_frameMs, s.min, s.median, s.p99, s.max, s.late, s_frameMs * 1.5, s.fps, waits);
	}

	struct Checks
	{
		unsigned count = 0, failed = 0;
		void Check(bool ok, const char* format, ...) __attribute__((format(printf, 3, 4)))
		{
			char text[400];
			va_list args;
			va_start(args, format);
			std::vsnprintf(text, sizeof(text), format, args);
			va_end(args);
			++count;
			failed += ok ? 0 : 1;
			ps5::bootlog::Line("selftest: display: %s: %s", ok ? "ok" : "FAILED", text);
		}
	};

	// Frames with nothing on them but the clear (the self-test's change of mode).
	int EmptyFrames(VulkanRenderer& renderer, int frames)
	{
		int shown = 0;
		for (int i = 0; i < frames; ++i)
		{
			if (!CemuPS5RendererAccess::BeginFrame(renderer))
				continue;
			renderer.SwapBuffers(true, false);
			++shown;
		}
		return shown;
	}

	// L1 and R1 held while the title starts (Crux2's safety net). The pad hub is read until a controller
	// answers, for half a second at most: the first reads after scePadOpen can come before the pad's first
	// sample. Then once more, 30 ms later, so the state is a held one.
	bool SafetyHeld(ps5::ui::PadHubPS5& hub, int& waitedMs, bool& answered)
	{
		const auto t0 = Clock::now();
		ps5::ui::PadState pad;
		answered = false;
		for (;;)
		{
			hub.Poll(pad);
			waitedMs = static_cast<int>(std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
			if (pad.connected > 0)
				break;
			if (waitedMs >= 500)
				return false;
			std::this_thread::sleep_for(std::chrono::milliseconds(10));
		}
		answered = true;
		std::this_thread::sleep_for(std::chrono::milliseconds(30));
		hub.Poll(pad);
		waitedMs = static_cast<int>(std::chrono::duration<double, std::milli>(Clock::now() - t0).count());
		constexpr uint32_t both = ps5::ui::kL1 | ps5::ui::kR1;
		return pad.connected > 0 && (pad.buttons & both) == both;
	}

	std::atomic<bool> s_quit{false};
	int s_width = 3840, s_height = 2160; // the output size PrepareDisplay set

	// Play: the title asked for. The launcher's loop ends once the "Starting" screen has gone out
	// (Launcher::Left), and App.cpp runs the game.
	class GameLaunch final : public ps5::ui::ILaunchRequest
	{
	public:
		bool Available(char*, size_t) const override { return true; }
		bool Request(uint64_t titleId, int state, char*, size_t) override
		{
			m_title = titleId;
			m_state = state;
			return true;
		}
		uint64_t Pending() const { return m_title; }
		int State() const { return m_state; }

	private:
		uint64_t m_title = 0;
		int m_state = -1;
	};
}

namespace ps5::frontend
{
	StartPads ReadStartPads(ps5::ui::PadHubPS5& hub)
	{
		StartPads start;
		start.open = hub.Init();
		SetInputHub(&hub); // the controllers' side (InputSetup.h)
		start.held = start.open && SafetyHeld(hub, start.waitedMs, start.answered);
		ps5::bootlog::Line("display: controllers at start: %s after %d ms%s", start.answered ? "a controller answered" : "none answered",
						   start.waitedMs, start.held ? "; L1 and R1 are held" : "");
		return start;
	}

	bool PrepareDisplay(const StartPads& start, DisplayOptions& options)
	{
		// Before the renderer: L1 and R1 held at start (read by ReadStartPads), then the rate the driver is
		// asked for. VideoOut opens with the renderer's first surface and keeps its rate for the life of the title.
		LauncherConfigStore store;
		bool refresh120 = options.refresh120;
		const char* refreshWhy = options.refreshWhy;
		options.startNotice = "";
		{
			if (start.held)
			{
				ps5::ui::UiSettings saved;
				store.Load(saved);
				const bool was120 = saved.refreshRate != ps5::ui::RefreshRate::Hz60;
				bool stored = true;
				if (was120)
				{
					saved.refreshRate = ps5::ui::RefreshRate::Hz60;
					stored = store.Save(saved);
				}
				ps5::bootlog::Line("display: L1 and R1 were held at start: 60 Hz for this start%s", !was120 ? " (Graphics > Refresh Rate is already 60 Hz)"
																				 : stored ? " and the following ones (Graphics > Refresh Rate set to 60 Hz, saved)"
																						  : "; Graphics > Refresh Rate could NOT be saved");
				if (refresh120 || was120)
					options.startNotice = DUALSENSE_L1 " and " DUALSENSE_R1 " were held at startup, so the refresh rate is set to 60 Hz.";
				refresh120 = false;
				refreshWhy = "L1 and R1 held at start";
			}
		}
		ps5::vulkan::AskRefreshRate(options.titleFolder, refresh120, options.vrr, refreshWhy);

		const ps5::vulkan::OutputSize size = ps5::vulkan::OutputSizeFor(options.resolution);
		s_width = size.width;
		s_height = size.height;
		SetOutputSize(size.width, size.height);
		WindowSystem::Create();
		ps5::bootlog::Line("display: output %dx%d (%s)", size.width, size.height, size.name);
		if (!g_vulkan_available)
		{
			ps5::bootlog::Line("display: Vulkan did not start (InitializeGlobalVulkan); nothing is shown");
			return false;
		}
		return true;
	}

	void OutputSize(int& width, int& height)
	{
		width = s_width;
		height = s_height;
	}

	DisplayResult RunLauncherOnDisplay(ps5::ui::ILibrary& library, ps5::ui::PadHubPS5& hub, const StartPads& start, const DisplayOptions& options)
	{
		DisplayResult result;
		const bool padsOpen = start.open;
		LauncherConfigStore store;
		const ps5::vulkan::OutputSize size = ps5::vulkan::OutputSizeFor(options.resolution);
		if (!g_vulkan_available)
			return result;
		ps5::bootlog::Line("display: the launcher is %s", options.firstShow ? "shown" : "shown again after the game");

		// The renderer: made here, on the main thread, and the only one (ARCHITECTURE 4.6).
		const auto t0 = Clock::now();
		try
		{
			g_renderer = std::make_unique<VulkanRenderer>();
			VulkanRenderer::GetInstance()->InitializeSurface({size.width, size.height}, true);
			g_renderer->Initialize();
		}
		catch (const std::exception& ex)
		{
			ps5::bootlog::Line("display: the renderer could not be made: %s", ex.what());
			ps5::frontend::DeleteRenderer();
			return result;
		}
		VulkanRenderer& vk = *VulkanRenderer::GetInstance();
		ps5::phone::FrontendShown(true); // on a real GamePad too
		const VkExtent2D extent = CemuPS5RendererAccess::Extent(vk);
		char modes[160];
		ps5::vulkan::DescribeModes(vk.GetVkInstance(), vk.GetPhysicalDevice(), modes, sizeof(modes));
		ps5::bootlog::Line("display: renderer made in %.0f ms on %s; swapchain %ux%u, %u images, format %d, FIFO; modes %s",
						   std::chrono::duration<double, std::milli>(Clock::now() - t0).count(), vk.GetDeviceName().c_str(), extent.width,
						   extent.height, CemuPS5RendererAccess::SwapchainImages(vk), static_cast<int>(CemuPS5RendererAccess::SwapchainFormat(vk)),
						   modes);
		s_frameMs = 1000.0 / ps5::vulkan::DisplayHz();
		ps5::vulkan::LogRefresh("display");
		// The launcher runs at the display's rate (a new frame at each refresh, also at 119.88 Hz); a game's
		// 59.94 Hz pictures are held for two refreshes there (frontend/GameSession.cpp, SetGuestPacing).
		ps5::vulkan::LogCompileThreads();
		const Memory afterRenderer = ReadMemory();
		LogMemory("after the renderer was made", afterRenderer, nullptr);

		if (options.capabilityDump && options.firstShow)
			ps5::vulkan::WriteCapabilityDump(vk, options.titleFolder);

		ps5::bootlog::Line("display: controllers: %s%s", hub.Describe(), padsOpen ? "" : " (the pad library did not start)");

		// The launcher draws with the renderer's TV context and atlas: its fonts go in before the font
		// texture is made (at the first frame).
		ImGui::SetCurrentContext(CemuPS5RendererAccess::TVContext(vk));
		ImGuiIO& io = ImGui::GetIO();
		io.IniFilename = nullptr;
		io.LogFilename = nullptr;
		io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset; // imgui_impl_vulkan honours VtxOffset
		io.DisplaySize = ImVec2(static_cast<float>(extent.width), static_cast<float>(extent.height));

		ps5::vulkan::LauncherTextures textures(vk);
		GameLaunch launch;
		ps5::frontend::FolderServices folders;
		ps5::ui::LauncherEnv env;
		env.library = &library;
		env.textures = &textures;
		env.launch = &launch;
		env.settings = &store;
		env.folders = &folders;
		env.graphicPacks = &ps5::frontend::GraphicPacks();
		env.mods = &ps5::frontend::Mods();
		env.saves = &ps5::frontend::Saves();
		env.states = &ps5::frontend::States();
		env.homeOrder = &ps5::frontend::HomeOrderStore();
		env.updates = &ps5::frontend::GameUpdates();
		StartTitleUpdates(options.titleFolder, options.version);
		env.systemUpdates = &TitleUpdates();
		env.shaderCaches = &ps5::frontend::ShaderCaches();
		env.phonePad = &ps5::frontend::PhonePad();
		ps5::frontend::StartPhonePad();
		// Settings > Controls > Input settings: Cemu's controllers, a default for each player that has none
		EnsureDefaultControllers("in use");
		StartRealRemotes();
		ControllerSettings controllers;
		env.controllers = &controllers;
		GameSettingsServices gameSettings;
		env.gameSettings = &gameSettings;
		env.resourceFolder = std::string(options.titleFolder) + "/resources";
		env.fallbackFont = FallbackFont;
		env.version = options.version;
		env.buildIdentity = options.buildIdentity;
		env.titleId = options.titleId;
		env.platformNote = options.platformNote;
		env.startNotice = options.firstShow ? options.startNotice : "";
		env.skipSplash = !options.firstShow;
		env.atStart = options.seconds == 0; // not a run the test harness asked for
		env.startTab = options.startTab;
		env.focusTitleId = options.focusTitle;
		env.messageTitle = options.messageTitle.c_str();
		env.message = options.message.c_str();
		env.requestQuit = [](void*) { s_quit.store(true); };
		s_quit.store(false);

		ps5::ui::Launcher launcher;
		if (!launcher.Init(env, io.Fonts, io.DisplaySize.x, io.DisplaySize.y))
		{
			ps5::bootlog::Line("display: the launcher could not be set up");
		}
		else
		{
			ps5::bootlog::Line("display: launcher: fonts %s; logo %s", launcher.FontNote(), launcher.LogoNote());

			Checks checks;
			const Memory beforeTest = ReadMemory();
			Pacing pacing;
			ps5::ui::NavInput nav;
			ps5::ui::PadState pad;
			// The pad hub keeps a press until it is read, and nothing read it while a game shut down: the
			// Cross that chose Return to Library would press Play on the game's card. The first read
			// empties it; what the second still finds is held, and waits to be let go.
			hub.Poll(pad);
			hub.Poll(pad);
			AddRemotes(pad, 0.f);
			nav.Begin(pad);
			uint64_t frames = 0, failedAcquires = 0, fontFrame = 0;
			bool fontUploadFreed = false;
			const auto start = Clock::now();
			// last: the previous pass of the loop (the input's time step); lastShown: the previous frame
			// shown (the pacing's intervals, so a stall of failed acquires counts in the next one).
			auto last = start, lastShown = start, lastMemory = start;
			// The self-test's rate check: from the kRateSkip-th frame shown (the start-up's first frames
			// and their uploads are not the launcher's pace).
			constexpr uint64_t kRateSkip = 60;
			auto rateFrom = start;
			const double limit = options.seconds > 0 && options.firstShow ? static_cast<double>(options.seconds) : 0.0;
			bool selfTestPending = options.selfTest && options.firstShow;
			const bool screenshot = options.screenshot && options.firstShow;
			bool captured = false;
			for (;;)
			{
				const auto now = Clock::now();
				const double seconds = std::chrono::duration<double>(now - start).count();
				const bool ending = s_quit.load() || (limit > 0 && seconds >= limit) || (launch.Pending() && launcher.Left());
				const double ms = std::chrono::duration<double, std::milli>(now - last).count();
				last = now;
				const float dt = static_cast<float>(std::clamp(ms / 1000.0, 0.0, 0.1));
				const double shownMs = std::chrono::duration<double, std::milli>(now - lastShown).count();

				hub.Poll(pad);
				RemotesTick(); // real Wii Remotes that came or went
				AddRemotes(pad, dt);
				const ps5::ui::NavFrame input = nav.Update(pad, dt);
				if (!CemuPS5RendererAccess::BeginFrame(vk))
				{
					++failedAcquires;
					if (ending)
						break;
					continue;
				}
				// An interval is from the previous frame shown to this one, which got an image (a run of
				// failed acquires in between is in it; the pacing buffer gets one entry a frame).
				if (frames > 0)
					pacing.Add(shownMs);
				lastShown = now;
				textures.Collect();
				ImGui::SetCurrentContext(CemuPS5RendererAccess::TVContext(vk));
				if (CemuPS5RendererAccess::FontTexture(vk))
				{
					// Made now: at the first frame, and again after a new swapchain (ImGui_ImplVulkan_Shutdown)
					// with a new upload buffer, freed once this command buffer has run.
					fontFrame = vk.GetCurrentCommandBufferId();
					fontUploadFreed = false;
				}
				else if (!fontUploadFreed && vk.HasCommandBufferFinished(fontFrame))
				{
					ImGui_ImplVulkan_DestroyFontUploadObjects(); // the atlas' copy has run
					fontUploadFreed = true;
				}
				const VkExtent2D e = CemuPS5RendererAccess::Extent(vk);
				io.DisplaySize = ImVec2(static_cast<float>(e.width), static_cast<float>(e.height));
				io.DeltaTime = dt > 0.f ? dt : 1.f / 60.f;
				static_cast<Renderer&>(vk).ImguiUpdateFontAtlas(); // the shared atlas (Dear ImGui 1.92+), after its texture
				ImGui::NewFrame();
				launcher.Frame(input, dt, ImGui::GetBackgroundDrawList());
				if (launcher.PointerTick())
					RemoteTick();
				CemuPS5RendererAccess::BeginImguiPass(vk);
				static_cast<Renderer&>(vk).ImguiEnd();
				if (ending && screenshot)
					captured = CemuPS5RendererAccess::CaptureFrame(vk);
				vk.SwapBuffers(true, false);
				++frames;
				if (frames == kRateSkip)
					rateFrom = now;

				if (pacing.Full())
					LogPacing(frames <= Pacing::kWindow + 1 ? "first" : "next", pacing.Take(), Pacing::kWindow);
				if (std::chrono::duration<double>(now - lastMemory).count() >= 60.0)
				{
					lastMemory = now;
					LogMemory("every 60 s", ReadMemory(), &afterRenderer);
				}

				// The self-test's display checks, once the first 600 intervals are in (logged above).
				if (selfTestPending && frames == Pacing::kWindow + 1)
				{
					selfTestPending = false;
					checks.Check(e.width == static_cast<uint32_t>(size.width) && e.height == static_cast<uint32_t>(size.height),
								 "the swapchain is the mode's size: %ux%u for %dx%d", e.width, e.height, size.width, size.height);
					checks.Check(failedAcquires == 0, "every acquire gave an image (%llu did not)", static_cast<unsigned long long>(failedAcquires));
					// The rate: the surface at the one asked for and granted, and the launcher at it (within 5%
					// below, 2% above: 57-61 fps at 59.94 Hz, 114-122 at 119.88 Hz).
					const ps5::vulkan::RefreshReport& rate = ps5::vulkan::Refresh();
					ps5::vulkan::LogRefresh("selftest: display");
					const uint32_t wantMhz = rate.asked && rate.offered ? ps5::vulkan::kRefresh120Millihertz : ps5::vulkan::kRefresh60Millihertz;
					checks.Check(rate.surfaceMillihertz == wantMhz, "the surface's rate is %u.%02u Hz: 120 Hz %s, %s", rate.surfaceMillihertz / 1000,
								 (rate.surfaceMillihertz % 1000) / 10, rate.asked ? "asked for" : "not asked for",
								 rate.asked ? (rate.offered ? "granted" : "not granted (59.94 Hz)") : "59.94 Hz");
					const double hz = ps5::vulkan::DisplayHz();
					const double rateSeconds = std::chrono::duration<double>(now - rateFrom).count();
					const double runFps = (frames - kRateSkip) / std::max(rateSeconds, 1e-3);
					checks.Check(runFps > hz * 0.95 && runFps < hz * 1.02,
								 "the launcher holds the display's rate: %.2f fps over %.1f s (frames %llu to %llu) at %.2f Hz", runFps, rateSeconds,
								 static_cast<unsigned long long>(kRateSkip), static_cast<unsigned long long>(frames), hz);
					// A change of mode and back (RISKS R05): the surface and the swapchain are made again.
					const ps5::vulkan::OutputSize other = ps5::vulkan::OutputSizeFor(options.resolution == 2 ? 0 : 2);
					const uint32_t surfacesBefore = ps5::vulkan::SurfacesMade();
					const auto c0 = Clock::now();
					SetOutputSize(other.width, other.height);
					const int shownOther = EmptyFrames(vk, 60);
					const VkExtent2D eo = CemuPS5RendererAccess::Extent(vk);
					SetOutputSize(size.width, size.height);
					const int shownBack = EmptyFrames(vk, 60);
					const VkExtent2D eb = CemuPS5RendererAccess::Extent(vk);
					const double cycleMs = std::chrono::duration<double, std::milli>(Clock::now() - c0).count();
					checks.Check(eo.width == static_cast<uint32_t>(other.width) && eo.height == static_cast<uint32_t>(other.height) && shownOther > 50,
								 "to %s: swapchain %ux%u, %d of 60 frames shown", other.name, eo.width, eo.height, shownOther);
					checks.Check(eb.width == static_cast<uint32_t>(size.width) && eb.height == static_cast<uint32_t>(size.height) && shownBack > 50,
								 "back to %s: swapchain %ux%u, %d of 60 frames shown", size.name, eb.width, eb.height, shownBack);
					checks.Check(ps5::vulkan::SurfacesMade() == surfacesBefore + 2, "a surface made for each change: %u (want 2); %.0f ms for both",
								 ps5::vulkan::SurfacesMade() - surfacesBefore, cycleMs);
					const Memory afterTest = ReadMemory();
					if (beforeTest.known && afterTest.known)
					{
						const long long change = (static_cast<long long>(afterTest.directFree) - static_cast<long long>(beforeTest.directFree)) >> 20;
						// The driver keeps the other size's buffers registered (5 at most: 40 MiB at 1080p, 160 MiB at 2160p).
						checks.Check(change > -200, "direct memory free before %llu MiB, after %llu MiB (%+lld MiB; the other mode's buffers stay registered)",
									 static_cast<unsigned long long>(beforeTest.directFree >> 20), static_cast<unsigned long long>(afterTest.directFree >> 20),
									 change);
					}
					else
						checks.Check(false, "direct memory could not be read");
					ps5::bootlog::Line("selftest: display end (%u checks, %u failed)", checks.count, checks.failed);
					pacing.Take(); // the change of mode is not the launcher's pacing
					last = lastShown = Clock::now();
				}
				if (ending)
					break;
			}
			const double seconds = std::chrono::duration<double>(Clock::now() - start).count();
			if (pacing.Count() > 10)
			{
				const int count = pacing.Count(); // before Take, which empties it
				LogPacing("last", pacing.Take(), count);
			}
			ps5::bootlog::Line("display: %llu frames in %.1f s (%.2f fps), %llu acquires without an image; ended by %s",
							   static_cast<unsigned long long>(frames), seconds, frames / std::max(seconds, 1e-3),
							   static_cast<unsigned long long>(failedAcquires),
							   launch.Pending() ? "Play" : s_quit.load() ? "Quit" : "the test's time");
			result.playTitle = launch.Pending();
			result.playState = launch.State();
			result.playTab = launcher.StartedFromTab();
			if (options.selfTest && selfTestPending)
			{
				checks.Check(false, "the run ended before the display checks (%llu frames)", static_cast<unsigned long long>(frames));
				ps5::bootlog::Line("selftest: display end (%u checks, %u failed)", checks.count, checks.failed);
			}
			result.shown = frames > 0;
			result.selfTestChecks = checks.count;
			result.selfTestFailed = checks.failed;

			if (screenshot)
			{
				ps5::ui::Image shot;
				char path[224];
				std::snprintf(path, sizeof(path), "%s/cemu-screenshot.png", options.titleFolder);
				const bool written = captured && CemuPS5RendererAccess::ReadCapture(vk, shot) && ps5::ui::WritePngFile(path, shot);
				ps5::bootlog::Line("display: screenshot %s: %s (%dx%d)", path, written ? "written" : "NOT written", shot.width, shot.height);
				CemuPS5RendererAccess::ReleaseCapture(vk);
			}
			launcher.ReleaseTextures();
			launcher.Shutdown();
		}
		textures.ReleaseAll();
		ps5::bootlog::Line("display: launcher textures: %u made, %u released", textures.Created(), textures.Destroyed());
		LogMemory("at the end", ReadMemory(), &afterRenderer);

		// The renderer goes before the core is shut down (one renderer at a time).
		ImGui::SetCurrentContext(CemuPS5RendererAccess::TVContext(vk));
		g_renderer->Shutdown();
		ps5::phone::FrontendShown(false);
		ps5::frontend::DeleteRenderer();
		ps5::bootlog::Line("display: the renderer was shut down");
		return result;
	}
}
