// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a game on the display. See GameSession.h.
//
// Console functions used, and where each is declared:
//   ps5_memory_query                 ps5platform/memory.h
//   ps5_heap_mapped, ps5_heap_stats, ps5_heap_trim   ps5platform/heap.h
//   sceSystemServiceGetStatus        declared here as Crux2's ps5/frontend/ps5_platform.cpp declares it
//                                    (its fifth byte: the console's menu is over the title)

#include "frontend/RemotePads.h"
#include "frontend/GameSession.h"

#include "diag/bootlog.h"
#include "frontend/GraphicPackServices.h"
#include "frontend/ModServices.h"
#include "frontend/ShaderCacheServices.h"
#include "frontend/UpdateServices.h"
#include "frontend/GuestRun.h"
#include "frontend/InGameServices.h"
#include "frontend/GameSettingsServices.h"
#include "frontend/InputSetup.h"
#include "input/PadMath.h"
#include "frontend/LauncherConfig.h"
#include "frontend/LoadingScreen.h"
#include "frontend/RendererLifetime.h"
#include "phone/PhoneGamePad.h"
#include "frontend/RealGamePad.h"
#include "saves/SaveWatch.h"
#include "ui/ControllerArt.h"
#include "ui/Fonts.h"
#include "ui/Icons.h"
#include "ui/Image.h"
#include "ui/InGameMenu.h"
#include "ui/OnScreenKeyboard.h"
#include "ui/PadHubPS5.h"
#include "ui/Pointer.h"
#include "ui/Theme.h"
#include "ui/TouchCursor.h"
#include "ui/WiiUInGame.h"
#include "vulkan/DrawCapture.h"
#include "vulkan/Refresh.h"
#include "vulkan/RendererAccess.h"
#include "vulkan/ScreenLayout.h"
#include "diag/GuestCrash.h"
#include "diag/PerfStats.h"
#include "diag/Profiler.h"
#include "diag/StuckCore.h"
#include "cpu/ThreadLayout.h"

#include "Cafe/OS/libs/gx2/GX2_Command.h"
#include "input/api/Wiimote/NativeWiimoteController.h"
#include "Cafe/Account/Account.h"
#include "Cafe/CafeSystem.h"
#include "Cafe/TitleList/TitleList.h"
#include "Cafe/HW/Latte/Core/LatteOverlay.h"
#include "Cafe/HW/Latte/Core/Latte.h"
#include "Cafe/HW/Latte/Core/LatteTexture.h"
#include "Cafe/HW/Latte/Core/LatteTiming.h"
#include "Cafe/HW/Latte/Renderer/Vulkan/VulkanRenderer.h"
#include "config/ActiveSettings.h"
#include "config/CemuConfig.h"
#include "imgui/imgui_extension.h"
#include "input/InputManager.h"
#include "input/emulated/WiimoteController.h"
#include "util/helpers/helpers.h" // _pathToUtf8

#include "imgui.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <memory>
#include <mutex>
#include <thread>

#include <sys/stat.h>

#include <ps5platform/heap.h>
#include <ps5platform/memory.h>

// The PS5 hooks in Cemu's code (src/Cafe/HW/Latte/...): each TV and GamePad picture as it goes to the
// screen, the frontend's overlay in that picture's ImGui frame (and on the shader-loading screen), the GPU
// thread stopped by an error, a command buffer the GPU has run for 10 s (and its end after all), and a
// moment the boot log should be on the disk (a descriptor pool made mid-game).
extern void (*g_ps5BackbufferHook)(LatteTextureView* textureView, bool isPadView);
extern void (*g_ps5OverlayHook)(bool isPadView);
extern void (*g_ps5BeforeOverlayHook)(); // before that frame: textures can be made
extern void (*g_ps5GpuStopHook)(const char* what);
extern void (*g_ps5GpuStallHook)(unsigned seconds);
extern void (*g_ps5WriteOutHook)(const char* why);
// whether the title has a socket, or a session with the friends server (their own files)
namespace nsysnet
{
	bool PS5InUse();
}
namespace iosu::fpd
{
	bool PS5IsOnline();
}
// true while the title is paused: the GPU thread shows the last picture with the menu (LatteTiming.cpp)
extern bool (*g_ps5GpuPausedHook)();
extern void (*g_ps5VpadReadHook)(sint32 channel, bool controller, uint32 hold);
// padscore.cpp's PS5 hook: each KPADRead (a Wii controller: Pro Controller, Classic Controller, Wiimote)
extern void (*g_ps5KpadReadHook)(uint32 channel, bool controller, uint32 hold);
// The scan-out copies (LatteRenderTarget.cpp): the pictures the game sent to the TV and to the GamePad,
// the frames the screen shown kept its last picture for (the game sent it none), and the size of the
// GamePad's last picture (width << 16 | height)
extern std::atomic<uint64> g_ps5ScanPictures[2];
extern std::atomic<uint64> g_ps5HeldPictures;
extern std::atomic<uint32> g_ps5PadPictureSize;
extern std::atomic<uint32> g_ps5ScreenLayout;
extern std::atomic<uint64> g_ps5PadPictureRect;

extern "C" int sceSystemServiceGetStatus(void* status);
extern "C" int sceSystemServiceLoadExec(const char* path, const char* const* argv);

extern bool g_ps5UseTitleUpdate; // src/Cafe/CafeSystem.cpp
void PPCInterpreter_ps5ForgetUnsupportedCalls(); // src/Cafe/HW/Espresso/Interpreter/PPCInterpreterHLE.cpp

// The Wii U software keyboard (src/Cafe/OS/libs/swkbd/swkbd.cpp's PS5 hooks): drawn and typed here
extern bool g_ps5SwkbdOwnKeyboard;
bool swkbd_ps5State(char* text, size_t size, sint32& maxLength);
void swkbd_keyInput(uint32 keyCode);

// Cemu's renderer (VulkanRendererCore.cpp): the session's count of draws skipped while their pipeline
// compiled, logged and reset.
void PS5_SkippedDrawsSummary(const char* when);
// the new shaders and pipelines since the last call and where they came from ("[cache]" lines)
void PS5_ShaderCacheSummary(const char* what);

namespace ps5::frontend
{
	namespace
	{
		// The title's end never comes: a core stays in a library function, or a part of it takes too long (diag/StuckCore.h). The app closes through the
		// shell, as at its own exit; the library and a new start of the app work again after that.
		void CloseApp()
		{
			ps5::bootlog::Line("game: the title cannot be ended; asking the shell to close the app");
			ps5::bootlog::WriteOut("the title cannot be ended");
			(void)ps5::bootlog::Flush(3.0);
			(void)sceSystemServiceLoadExec("exit", nullptr);
			for (;;)
				std::this_thread::sleep_for(std::chrono::seconds(1));
		}

		using Clock = std::chrono::steady_clock;

		// A run's picture to save (the graphics test): its own, so a screenshot thread still writing the last
		// run's picture never reads or sets the next run's.
		struct Capture
		{
			unsigned picture = 0;
			std::string file;
			std::atomic<bool> done{false};
			std::atomic<bool> ok{false};
		};

		// The TV's picture for a save state's slot: asked for by the thread that makes the state (StateSlots.h).
		struct StatePicture
		{
			std::mutex mutex;
			std::condition_variable there;
			bool done = false;
			ps5::ui::Image image;
		};

		// What the GPU thread and the main thread share while a game runs.
		struct Shared
		{
			std::atomic<uint64_t> pictures{0};
			std::atomic<uint64_t> overlays{0}; // frames the in-game menu could be drawn in (a picture or the loading screen)
			std::atomic<bool> stopped{false}; // the GPU thread stopped on an error
			std::atomic<bool> stallStreamed{false}; // a GPU stall turned the boot log's streaming on
			std::mutex mutex;
			std::string stopWhat;
			ps5::ui::InGameMenu::View view; // the menu as the main thread last left it
			ps5::ui::GameKeyboardView keyboard; // the Wii U software keyboard, the same way
			bool drawMenu = false;
			std::string miiName; // who plays, for the first seconds (Interface > Notifications > Controller profiles); "" for no message
			std::string notice; // a sentence over the game (a captured frame's folder), until noticeUntil
			Clock::time_point noticeUntil{};
			std::shared_ptr<Capture> capture; // under mutex
			std::shared_ptr<StatePicture> statePicture; // under mutex: a save state wants the TV's picture
			Clock::time_point firstPictureAt{}, lastPictureAt{};
			// the TV picture's size as the game made it, and as it is rendered (a graphic pack's resolution):
			// width << 16 | height
			std::atomic<uint32_t> nativeSize{0}, renderSize{0};
		};
		Shared s_game;

		uint32_t PackSize(sint32 width, sint32 height)
		{
			return static_cast<uint32_t>(width & 0xFFFF) << 16 | static_cast<uint32_t>(height & 0xFFFF);
		}

		bool BothScreens()
		{
			return ps5::screens::Settings::Unpack(g_ps5ScreenLayout.load(std::memory_order_relaxed)).layout != ps5::screens::Layout::OneScreen;
		}

		// Before the overlay's frame, on the GPU thread. The paused game's picture is shown over and over: the next time is the screenshot's.
		void BeforeOverlay()
		{
			bool shown = false;
			std::shared_ptr<StatePicture> wanted;
			{
				std::lock_guard lock(s_game.mutex);
				shown = s_game.view.open && s_game.view.page == ps5::ui::MenuPage::SaveStates;
				wanted = std::exchange(s_game.statePicture, nullptr);
			}
			PrepareStatePictures(shown);
			if (wanted)
				g_renderer->RequestScreenshot([wanted](const std::vector<uint8>& rgb, int width, int height, bool) -> std::optional<std::string> {
					ps5::ui::Image small = SmallPicture(rgb, width, height);
					std::lock_guard lock(wanted->mutex);
					wanted->image = std::move(small);
					wanted->done = true;
					wanted->there.notify_all();
					return std::nullopt;
				});
		}

		ps5::ui::Image TakeStatePicture()
		{
			const auto picture = std::make_shared<StatePicture>();
			{
				std::lock_guard lock(s_game.mutex);
				s_game.statePicture = picture;
			}
			std::unique_lock lock(picture->mutex);
			if (!picture->there.wait_for(lock, std::chrono::seconds(2), [&] { return picture->done; }))
				ps5::bootlog::Line("states: no picture of the game came; the state is made without one");
			return picture->image;
		}

		void OnBackbuffer(LatteTextureView* textureView, bool isPadView)
		{
			if (isPadView)
				return;
			if (textureView && textureView->baseTexture)
			{
				sint32 width = 0, height = 0;
				textureView->baseTexture->GetEffectiveSize(width, height, 0);
				s_game.nativeSize.store(PackSize(textureView->baseTexture->width, textureView->baseTexture->height), std::memory_order_relaxed);
				s_game.renderSize.store(PackSize(width, height), std::memory_order_relaxed);
			}
			const uint64_t n = s_game.pictures.fetch_add(1) + 1;
			std::shared_ptr<Capture> capture;
			{
				std::lock_guard lock(s_game.mutex);
				s_game.lastPictureAt = Clock::now();
				if (n == 1)
					s_game.firstPictureAt = s_game.lastPictureAt;
				capture = s_game.capture;
			}
			if (!capture || n != capture->picture)
				return;
			// Cemu's screenshot of this picture (RGB, at the game's own size), written on its own thread.
			g_renderer->RequestScreenshot([capture](const std::vector<uint8>& rgb, int width, int height, bool) -> std::optional<std::string> {
				ps5::ui::Image image;
				image.width = width;
				image.height = height;
				image.rgba.resize(static_cast<size_t>(width) * height * 4);
				for (size_t i = 0, n = static_cast<size_t>(width) * height; i < n && i * 3 + 2 < rgb.size(); ++i)
				{
					image.rgba[i * 4 + 0] = rgb[i * 3 + 0];
					image.rgba[i * 4 + 1] = rgb[i * 3 + 1];
					image.rgba[i * 4 + 2] = rgb[i * 3 + 2];
					image.rgba[i * 4 + 3] = 255;
				}
				const bool ok = ps5::ui::WritePngFile(capture->file, image);
				ps5::bootlog::Line("game: TV picture %u (%dx%d) %s %s", capture->picture, width, height, ok ? "written to" : "could NOT be written to",
								   capture->file.c_str());
				capture->ok.store(ok);
				capture->done.store(true);
				return std::nullopt;
			});
		}

		// Who plays and with what, once the loading screen has made room for the game's first pictures. Called in OnOverlay.
		constexpr float kStartAfter = 1.2f;
		std::atomic<bool> s_reducedMotion{false};
		ps5::ui::HeldArt HeldBy(const EmulatedControllerPtr& emulated)
		{
			using ps5::ui::HeldArt;
			switch (emulated->type())
			{
			case EmulatedController::VPAD: return HeldArt::GamePad;
			case EmulatedController::Classic: return HeldArt::Classic;
			case EmulatedController::Wiimote:
			{
				const auto wiimote = std::static_pointer_cast<WiimoteController>(emulated);
				const WPADDeviceType device = wiimote->get_device_type();
				if (device == kWAPDevFreestyle || device == kWAPDevMPLSFreeStyle)
					return HeldArt::WiiRemoteNunchuck;
				return wiimote->ps5_sideways() ? HeldArt::WiiRemoteSideways : HeldArt::WiiRemote;
			}
			default: return HeldArt::Pro;
			}
		}

		void DrawStart(ImDrawList* dl, ImFont* font, ImVec2 size, const std::string& name, float seconds)
		{
			const auto& config = GetConfig();
			const ScreenPosition at = config.notification.position;
			ps5::ui::GameStartView view;
			view.name = name.c_str();
			view.reducedMotion = s_reducedMotion.load(std::memory_order_relaxed);
			view.atCentre = at == ScreenPosition::kTopCenter || at == ScreenPosition::kBottomCenter;
			view.atRight = at == ScreenPosition::kTopRight || at == ScreenPosition::kBottomRight;
			view.atBottom = at == ScreenPosition::kBottomLeft || at == ScreenPosition::kBottomCenter || at == ScreenPosition::kBottomRight;
			if (config.overlay.position == at)
			{
				const int lines = config.overlay.fps + config.overlay.drawcalls + config.overlay.cpu_usage + config.overlay.ram_usage +
								  config.overlay.vram_usage + (config.overlay.cpu_per_core_usage ? 8 : 0) + (config.overlay.debug ? 6 : 0);
				view.below = lines ? 10.f + static_cast<float>(lines) * 0.3f * static_cast<float>(config.overlay.text_scale) : 0.f;
			}
			std::string controller[ps5::ui::GameStartView::kPlayers], profile[ps5::ui::GameStartView::kPlayers]; // the view points at them
			for (size_t i = 0; i < InputManager::kMaxController && view.players < ps5::ui::GameStartView::kPlayers; ++i)
			{
				const auto emulated = InputManager::instance().get_controller(i);
				if (!emulated)
					continue;
				const int n = view.players++;
				controller[n] = emulated->type_string();
				if (emulated->has_profile_name())
					profile[n] = emulated->get_profile_name();
				view.player[n] = {static_cast<int>(i) + 1, HeldBy(emulated), controller[n].c_str(), profile[n].c_str()};
			}
			ps5::ui::DrawGameStart(dl, font, size.x, size.y, view, seconds);
		}

		// On the GPU thread, in the TV picture's ImGui frame (the renderer's TV context), over Cemu's overlay.
		void OnOverlay(bool isPadView)
		{
			if (isPadView)
				return;
			s_game.overlays.fetch_add(1);
			ps5::ui::InGameMenu::View view;
			ps5::ui::GameKeyboardView keyboard;
			std::string notice;
			float noticeLeft = 0.f;
			std::string starts; // the message as the game starts
			float startSeconds = 0.f;
			{
				std::lock_guard lock(s_game.mutex);
				if (!s_game.drawMenu)
					return;
				view = s_game.view;
				keyboard = s_game.keyboard;
				if (!s_game.miiName.empty() && s_game.firstPictureAt != Clock::time_point{})
				{
					startSeconds = std::chrono::duration<float>(Clock::now() - s_game.firstPictureAt).count() - kStartAfter;
					if (startSeconds >= ps5::ui::kGameStartSeconds)
						s_game.miiName.clear();
					else if (startSeconds >= 0.f)
						starts = s_game.miiName;
				}
				if (!s_game.notice.empty())
				{
					noticeLeft = std::chrono::duration<float>(s_game.noticeUntil - Clock::now()).count();
					if (noticeLeft > 0.f)
						notice = s_game.notice;
					else
						s_game.notice.clear();
				}
			}
			// The touch cursor: where a finger on the touch pad is on the GamePad's screen, when the TV shows it
			if (const uint64 rect = g_ps5PadPictureRect.load(std::memory_order_relaxed); rect && !view.open && !keyboard.open)
				if (const auto gamePad = InputManager::instance().get_vpad_controller(0); gamePad && gamePad->has_position())
				{
					const auto at = gamePad->get_position();
					ps5::ui::DrawTouchCursor(ImGui::GetForegroundDrawList(), rect, at.x, at.y, ImGui::GetIO().DisplaySize.y);
				}
			if (!view.open && view.hold <= 0.f && !keyboard.open && notice.empty() && starts.empty())
				return;
			// the launcher's letters, at the picture's own size (made at the next frame when new)
			const ImVec2 size = ImGui::GetIO().DisplaySize;
			ImFont* font = ImGui_GetInterfaceFont(std::round(ps5::ui::kGameTextFont * size.y / 1080.f));
			ImFont* large = ImGui_GetInterfaceFont(std::round(ps5::ui::kGameLargeFont * size.y / 1080.f));
			if (!font || !large)
				return;
			if (!starts.empty() && !view.open && !keyboard.open)
				DrawStart(ImGui::GetForegroundDrawList(), font, size, starts, startSeconds);
			ps5::ui::DrawGameKeyboard(ImGui::GetForegroundDrawList(), font, size.x, size.y, keyboard, large);
			UseStatePictures(view);
			ps5::ui::DrawInGameMenu(ImGui::GetForegroundDrawList(), font, size.x, size.y, view, large);
			if (!notice.empty() && !view.open)
				ps5::ui::DrawInGameMessage(ImGui::GetForegroundDrawList(), font, size.x, size.y, notice.c_str(), noticeLeft);
		}

		void OnGpuStop(const char* what)
		{
			{
				std::lock_guard lock(s_game.mutex);
				s_game.stopWhat = what ? what : "";
			}
			s_game.stopped.store(true);
			ps5::bootlog::Line("game: the GPU thread stopped on an error: %s", what ? what : "");
			// On the disk now: the title's shutdown, which comes next, is where a GPU in a bad state can hang
			ps5::bootlog::WriteOut("an error stopped the game's GPU thread");
		}

		void OnGpuStall(unsigned seconds)
		{
			if (seconds == 0)
			{
				// the command buffer finished after all: the log goes back to memory (if the stall started the streaming)
				if (s_game.stallStreamed.exchange(false))
					ps5::bootlog::StopStreaming("the GPU finished the command buffer");
				return;
			}
			ps5::bootlog::Line("game: the GPU has not finished a command buffer in %u s; the boot log is written out now, and every line after it", seconds);
			// A GPU that never finishes can take the console down (RISKS R08): each later line is on the disk too
			const bool was = ps5::bootlog::Streaming();
			if (ps5::bootlog::Stream("the GPU did not finish a command buffer in 10 s") && !was)
				s_game.stallStreamed.store(true);
		}

		void OnWriteOut(const char* why)
		{
			ps5::bootlog::WriteOut(why);
		}

		bool GpuPaused()
		{
			return CafeSystem::IsTitlePaused();
		}

		// What the game reads of the GamePad (vpad.cpp's PS5 hook, on a guest core): once that it reads it,
		// once if no player has a GamePad, and once the first press it gets, so a boot log tells whether the
		// pad reached the game. Nothing per frame.
		std::atomic<bool> s_vpadReadSeen{false}, s_vpadMissingSeen{false}, s_vpadPressSeen{false};

		void OnVpadRead(sint32 channel, bool controller, uint32 hold)
		{
			if (!controller)
			{
				if (!s_vpadMissingSeen.exchange(true))
					ps5::bootlog::Line("input: the game reads GamePad %d, and no player is a Wii U GamePad (Input settings)", channel);
				return;
			}
			if (!s_vpadReadSeen.exchange(true))
				ps5::bootlog::Line("input: the game reads GamePad %d from Cemu's controller", channel);
			if (hold != 0 && !s_vpadPressSeen.exchange(true))
				ps5::bootlog::Line("input: the game got its first GamePad press (buttons %#x)", hold);
		}

		// The same for the Wii controllers (padscore.cpp's KPADRead hook), once a channel: a bit per channel
		std::atomic<uint32_t> s_kpadReadSeen{0}, s_kpadMissingSeen{0}, s_kpadPressSeen{0};

		void OnKpadRead(uint32 channel, bool controller, uint32 hold)
		{
			const uint32_t bit = 1u << (channel & 31);
			if (!controller)
			{
				if (!(s_kpadMissingSeen.fetch_or(bit) & bit))
					ps5::bootlog::Line("input: the game reads Wii controller %u (KPAD), and no player is a Wii controller there", channel);
				return;
			}
			if (!(s_kpadReadSeen.fetch_or(bit) & bit))
			{
				const auto wpad = InputManager::instance().get_wpad_controller(channel);
				ps5::bootlog::Line("input: the game reads Wii controller %u (KPAD) from player %zu's %s", channel, wpad ? wpad->player_index() + 1 : 0,
								   wpad ? std::string(wpad->type_string()).c_str() : "controller");
			}
			if (hold != 0 && !(s_kpadPressSeen.fetch_or(bit) & bit))
				ps5::bootlog::Line("input: the game got its first press of Wii controller %u (buttons %#x)", channel, hold);
		}

		// The console's menu (the PS button) over the title: 1, not: 0, not known: -1 (Crux2's SystemMenuOver).
		int SystemMenuOver()
		{
			alignas(8) unsigned char status[512] = {};
			const int result = sceSystemServiceGetStatus(status);
			static bool told = false;
			if (!told)
			{
				told = true;
				ps5::bootlog::Line("game: the console's status answers %d (menu over the title: %d)", result, status[4]);
			}
			if (result != 0)
				return -1;
			return status[4] != 0 ? 1 : 0;
		}

		void LogMemory(const char* when)
		{
			struct ps5_memory_stats memory{};
			size_t peak = 0;
			const size_t mapped = ps5_heap_mapped(&peak);
			if (ps5_memory_query(&memory))
				ps5::bootlog::Line("game: memory %s: direct %llu MiB free of %llu (largest %llu MiB), flexible free %llu MiB; heap %llu MiB mapped (peak %llu MiB)",
								   when, static_cast<unsigned long long>(memory.free_bytes >> 20), static_cast<unsigned long long>(memory.total_bytes >> 20),
								   static_cast<unsigned long long>(memory.largest_bytes >> 20), static_cast<unsigned long long>(memory.flexible_bytes >> 20),
								   static_cast<unsigned long long>(mapped >> 20), static_cast<unsigned long long>(peak >> 20));
			else
				ps5::bootlog::Line("game: memory %s: direct memory not read; heap %llu MiB mapped (peak %llu MiB)", when,
								   static_cast<unsigned long long>(mapped >> 20), static_cast<unsigned long long>(peak >> 20));
		}

		// Between two games only: the count takes the heap's locks for long
		void GiveHeapBack()
		{
			ps5_heap_trim();
			struct ps5_heap_stats heap{};
			ps5_heap_stats(&heap);
			ps5::bootlog::Line("game: the heap after the game: %llu MiB mapped in %u segments, %llu MiB of it in use", static_cast<unsigned long long>(heap.mapped_bytes >> 20),
							   heap.segments, static_cast<unsigned long long>(heap.in_use_bytes >> 20));
		}

		// The title's folder or file is on a network share (/smb/<name>/...)
		bool OnNetworkShare(uint64 titleId)
		{
			TitleInfo title;
			return titleId && CafeTitleList::GetFirstByTitleId(titleId, title) && _pathToUtf8(title.GetPath()).rfind("/smb/", 0) == 0;
		}

		const char* PrepareFailure(int status, uint64 titleId = 0)
		{
			switch (static_cast<CafeSystem::PREPARE_STATUS_CODE>(status))
			{
			case CafeSystem::PREPARE_STATUS_CODE::INVALID_RPX: return "Its executable could not be loaded.";
			case CafeSystem::PREPARE_STATUS_CODE::UNABLE_TO_MOUNT:
				if (OnNetworkShare(titleId))
					return "Its files could not be read from the network share. Check that the computer or NAS is on, and the share in Settings > Folders > Network Shares.";
				return "Its files could not be mounted. Check that the game's folder or file is still there, and that keys.txt has its key.";
			case CafeSystem::PREPARE_STATUS_CODE::PS5_NO_MEMORY: return "There was not enough memory to set up the Wii U's memory for it.";
			default: return "It could not be prepared.";
			}
		}
	}

	GameResult RunGame(const GameRequest& request, ps5::ui::PadHubPS5& hub, int width, int height)
	{
		GameResult result;
		StopGraphicPackDownload(false); // the packs do not change once a game loads them
		StopShaderCacheDownload(false);
		StopModWork();
		StopGameUpdate(false);
		if (request.titleId)
			ps5::bootlog::Line("game: Play: title %016llx (%s)", static_cast<unsigned long long>(request.titleId), request.name.c_str());
		else
			ps5::bootlog::Line("game: the program %s (%s)", request.program.c_str(), request.arguments.c_str());
		struct InGame
		{
			InGame() { ps5::bootlog::GameRuns(true); }
			~InGame() { ps5::bootlog::GameRuns(false); }
		} inGame; // klog gets none of its lines: 43 microseconds a character

		StateStart fromState;
		if (request.titleId && request.state >= 0)
			if (const std::string why = fromState.Begin(request.titleId, request.state); !why.empty())
			{
				ps5::bootlog::Line("states: slot %d cannot be started from: %s", request.state + 1, why.c_str());
				result.messageTitle = "The save state could not be loaded";
				result.message = "Slot " + std::to_string(request.state + 1) + ": " + why + ".";
				return result;
			}

		// Cemu's settings for this run; a test program compiles each shader before its draw, so its pictures
		// never miss one (Cemu's async_compile, restored after).
		auto& config = GetConfig();
		// The game's own settings over those of Settings, for this run (GameSettingsServices.h).
		ps5::ui::UiSettings values = LauncherSettings();
		bool ownControllers = false;
		g_ps5UseTitleUpdate = true;
		PPCInterpreter_ps5ForgetUnsupportedCalls();
		if (request.titleId)
		{
			GameSettingsServices own;
			own.Open(request.titleId);
			values = own.Own().Over(values);
			ownControllers = own.Own().ownControllers;
			g_ps5UseTitleUpdate = ps5::ui::UsesUpdate(own.Own(), request.titleId);
			const std::string what = own.Describe();
			ps5::bootlog::Line("game settings: %s", what.empty() ? "nothing of the game's own: Settings and Cemu's profile" : what.c_str());
		}
		if (request.testProgram)
			values.asyncShaderCompile = false;
		BeginGameValues(values);
		ps5::bootlog::Line("game: Cemu's settings: CPU %s; asynchronous shader compile %s%s; VSync %d; shader compile notification %s", CpuModeName(),
						   config.async_compile ? "on" : "off", request.testProgram ? " (off for the test program)" : "", config.vsync.GetValue(),
						   config.notification.shader_compiling ? "on" : "off");

		s_game.pictures.store(0);
		s_game.overlays.store(0);
		s_game.nativeSize.store(0);
		s_game.renderSize.store(0);
		s_game.stopped.store(false);
		s_game.stallStreamed.store(false);
		std::shared_ptr<Capture> capture;
		if (request.capturePicture)
		{
			capture = std::make_shared<Capture>();
			capture->picture = request.capturePicture;
			capture->file = request.captureFile;
		}
		{
			std::lock_guard lock(s_game.mutex);
			s_game.stopWhat.clear();
			s_game.view = {};
			s_game.notice.clear();
			s_game.miiName.clear();
			if (GetConfig().notification.controller_profiles && GetConfig().notification.position != ScreenPosition::kDisabled)
				s_game.miiName = boost::nowide::narrow(std::wstring(Account::GetAccount(ActiveSettings::GetPersistentId()).GetMiiName()));
			s_game.keyboard = {};
			s_game.drawMenu = request.menu;
			s_game.capture = capture;
			s_game.statePicture.reset();
			s_game.firstPictureAt = s_game.lastPictureAt = {};
		}
		{
			// The In-Game Menu's letters are the launcher's; without the file, Cemu's own
			std::vector<uint8_t> letters;
			const fs::path file = ActiveSettings::GetDataPath("resources/fonts/MPLUS1-Medium.ttf");
			if (!ps5::ui::LoadFile(_pathToUtf8(file), letters))
				ps5::bootlog::Line("game: %s: not found; the menu uses Cemu's font", _pathToUtf8(file).c_str());
			ps5::ui::Characters characters = ps5::ui::CharactersFor({request.name});
			std::vector<uint8_t> names; // the characters of the game's name the letters do not have (a Japanese one)
			if (characters.namesOnly.size() > 1)
				ps5::ui::LoadFile(_pathToUtf8(ActiveSettings::GetDataPath("resources/sharedFonts/CafeStd.ttf")), names);
			std::array<std::vector<uint8_t>, 2> buttons;
			ps5::ui::LoadFile(_pathToUtf8(ActiveSettings::GetDataPath("resources/fonts/PS5Buttons.ttf")), buttons[0]);
			ps5::ui::LoadFile(_pathToUtf8(ActiveSettings::GetDataPath("resources/fonts/WiiUButtons.ttf")), buttons[1]);
			ImGui_SetInterfaceFont(std::move(letters), std::move(characters.ranges), std::move(names), std::move(characters.namesOnly), std::move(buttons),
								   ps5::ui::kGlyphInText, ps5::ui::kGlyphDrop);
		}
		g_ps5BackbufferHook = OnBackbuffer;
		g_ps5OverlayHook = OnOverlay;
		g_ps5BeforeOverlayHook = BeforeOverlay;
		if (!request.testProgram)
			UseLoadingScreen(request.name, values.motion == ps5::ui::Motion::Reduced);
		s_reducedMotion.store(values.motion == ps5::ui::Motion::Reduced);
		const ps5::ui::Palette& colours = ps5::ui::ActivePalette();
		g_ps5NotificationColours = {true, colours.panel, colours.glassRim, colours.text};
		g_ps5GpuStopHook = OnGpuStop;
		g_ps5GpuStallHook = OnGpuStall;
		g_ps5WriteOutHook = OnWriteOut;
		g_ps5GpuPausedHook = GpuPaused;
		s_vpadReadSeen = s_vpadMissingSeen = s_vpadPressSeen = false;
		g_ps5VpadReadHook = OnVpadRead;
		s_kpadReadSeen = s_kpadMissingSeen = s_kpadPressSeen = 0;
		g_ps5KpadReadHook = OnKpadRead;
		ps5::phone::GameStarts();
		RealGamePadGame(true);
		g_ps5SwkbdOwnKeyboard = request.menu; // the keyboard on the pad (a test program has no player)

		// The controllers: a default for each player that has none (InputSetup.h), the light bars in the
		// players' colours, and the game's input open
		if (ownControllers)
			UseGameControllers(request.titleId, "the game starts, its own");
		else
			EnsureDefaultControllers("the game starts");
		hub.SetGameInputBlocked(false);
		NativeWiimoteController::ps5_game(true, false);
		hub.SetPlayerLights(true);

		ps5::ui::InGameMenu menu;
		menu.Configure(LauncherSettings().menuButton);
		InGameServices services(request.titleId, TakeStatePicture);
		menu.SetServices(&services);
		// the frame rate the NOW panel shows: TV pictures a second over the last 2 s the game ran
		double frameRate = 0.0;
		uint64_t picturesAtRate = 0;
		auto rateFrom = Clock::now();
		ps5::ui::NavInput nav;
		ps5::ui::PadState pad;
		std::string rendererError;
		std::string title = request.name;
		const auto t0 = Clock::now();
		auto launchedAt = t0, last = t0, lastReport = t0;
		uint64_t picturesAtReport = 0;
		bool firstPicture = false;
		// screen: what the TV shows, and what the game has sent to each screen (the last 60 s report's counts)
		uint64_t scanAtReport[2] = {g_ps5ScanPictures[0].load(), g_ps5ScanPictures[1].load()};
		uint64_t heldAtReport = g_ps5HeldPictures.load();
		const uint64_t padAtStart = g_ps5ScanPictures[1].load();
		bool padPictureSeen = false;
		bool drcShown = LatteGPUState.isDRCPrimary;
		// gfxpack: the TV picture's sizes last logged, and the guest pacing a pack's vsyncFrequency asks for
		uint32_t loggedNative = 0, loggedRender = 0;
		double pacing = 59.94;
		auto packPacing = [&]() -> double {
			sint32 frequency = 0;
			// a 60 FPS pack's vsyncFrequency (Cemu's LatteTiming): 90 Hz or more is paced at each refresh of 119.88 Hz
			if (LatteTiming_getCustomVsyncFrequency(frequency) && frequency >= 90)
				return 119.88;
			return 59.94;
		};
		auto padPictures = [&]() { return g_ps5ScanPictures[1].load() - padAtStart; };
		bool menuOver = false;		  // the console's menu was over the title at the last look
		float statusWait = 0.f;		  // seconds to the next look at the console's status
		auto pausedAt = t0;
		bool paused = false;
		bool keyboardUp = false;
		bool menuMirrored = false; // a real GamePad shows the menu too
		bool captureWhole = false;
		ps5::ui::KeyboardCursor keyCursor;
		// perf: how fast the game runs and what it waits for (diag/PerfStats.h)
		ps5::perf::Reporter perf([](const std::string& line) { ps5::bootlog::Line("%s", line.c_str()); });
		ps5::perf::IdleWatch idleWatch;
		ps5::perf::PictureWatch pictureWatch;
		ps5::stuck::Watch stuckWatch;
		// The game is neither paused nor ended while it saves (saves/SaveWatch.h)
		ps5::savewatch::Gate saveGate(_pathToUtf8(ActiveSettings::GetMlcPath()), request.titleId, [](const std::string& line) { ps5::bootlog::Line("%s", line.c_str()); });
		ps5::ui::InGameChoice leaving = ps5::ui::InGameChoice::None; // Return to Library or Restart Game, waiting for the save
		bool pauseWaits = false;									   // the menu is open, and the game not paused yet
		// The game is connected to the network and only the menu itself is open: it goes on behind it, or the others would lose it.
		// What is opened from the menu needs the game paused.
		bool onlineMenu = false, goesOn = false;
		// The menu is open: the title pauses (no core runs, the clock and the sound stop) and the game
		// sees no input; closed: it goes on, and each pad is the game's again once every button on it has
		// been let go (the press that closed the menu never reaches the game).
		auto setPaused = [&](bool on, const char* why) {
			if (on && paused && (saveGate.Saving() || goesOn))
			{
				// a save that began as the title was being paused: on again until it is complete
				CafeSystem::ResumeTitle();
				paused = false;
			}
			if (on == paused && !pauseWaits)
				return;
			if (on)
			{
				hub.SetMenuOpen(true);
				NativeWiimoteController::ps5_game(true, true);
				ps5::phone::BlockTouch(true);
				BlockRealGamePad(true);
				if (saveGate.Saving() || goesOn)
				{
					if (!pauseWaits)
						ps5::bootlog::Line(goesOn ? "game: it is online and goes on (%s)" : "game: it is saving; it is paused when the save is complete (%s)", why);
					pauseWaits = true;
					return;
				}
				pauseWaits = false;
				const bool stopped = CafeSystem::PauseTitle();
				pausedAt = Clock::now();
				perf.Report(); // the time in the menu is not the game's
				ps5::bootlog::Line("game: paused (%s)%s", why, stopped ? "" : "; the title was not running, nothing to pause");
				paused = true;
				return;
			}
			if (pauseWaits) // the menu closed before the save was complete: the game never stopped
			{
				pauseWaits = false;
				pausedAt = Clock::now();
			}
			else
				CafeSystem::ResumeTitle();
			ps5::phone::BlockTouch(keyboardUp);
			BlockRealGamePad(keyboardUp, keyboardUp);
			NativeWiimoteController::ps5_game(true, keyboardUp);
			hub.SetMenuOpen(false); // each pad is the game's again once every button on it is let go
			ps5::bootlog::Line("game: resumed after %.1f s (%s)", std::chrono::duration<double>(Clock::now() - pausedAt).count(), why);
			paused = false;
			perf.Restart();
			idleWatch.Restart();
			pictureWatch.Restart();
			stuckWatch.Restart();
		};

		GuestRunOptions run;
		run.titleId = request.titleId;
		run.program = request.program;
		run.arguments = request.arguments;
		run.timeoutSeconds = request.timeoutSeconds;
		run.testProgram = request.testProgram;
		run.headlessIfNone = false;
		// Prepared: the renderer, made here on the main thread (the GPU thread initializes it).
		run.afterPrepare = [&]() -> bool {
			result.prepared = true;
			const std::string name = CafeSystem::GetForegroundTitleName();
			if (!name.empty())
				title = name;
			menu.SetTitle(title.c_str());
			ps5::bootlog::Line("game: prepared: %s (%s); the renderer is made", title.c_str(), CafeSystem::GetForegroundTitleArgStr().c_str());
			const auto r0 = Clock::now();
			try
			{
				g_renderer = std::make_unique<VulkanRenderer>();
				VulkanRenderer::GetInstance()->InitializeSurface({width, height}, true);
			}
			catch (const std::exception& ex)
			{
				rendererError = ex.what();
				ps5::bootlog::Line("game: the renderer could not be made: %s", ex.what());
				ps5::frontend::DeleteRenderer();
				return false;
			}
			VulkanRenderer& vk = *VulkanRenderer::GetInstance();
			const VkExtent2D extent = CemuPS5RendererAccess::Extent(vk);
			ps5::bootlog::Line("game: renderer made in %.0f ms; swapchain %ux%u; the title starts",
							   std::chrono::duration<double, std::milli>(Clock::now() - r0).count(), extent.width, extent.height);
			LogMemory("at the start");
			if (request.titleId)
				LogGraphicPacksAtStart(request.titleId);
			drcShown = LatteGPUState.isDRCPrimary;
			ps5::bootlog::Line("screen: the TV shows the %s screen at the start%s", drcShown ? "GamePad's" : "TV's",
							   drcShown ? " (the game profile's Launch with gamepad view)" : "");
			launchedAt = lastReport = Clock::now();
			return true;
		};
		// Every 16 ms on this thread while it runs: the pads and the menu, the first picture, the GPU thread.
		bool stateLooked = false;
		bool stateBusy = false; // a save state is being made, loaded or deleted
		auto showNotice = [](const std::string& text) {
			std::lock_guard lock(s_game.mutex);
			s_game.notice = text;
			s_game.noticeUntil = Clock::now() + std::chrono::seconds(10);
		};
		run.poll = [&]() -> bool {
			const auto now = Clock::now();
			const float dt = std::chrono::duration<float>(now - last).count();
			last = now;
			const uint64_t pictures = s_game.pictures.load();
			if (!firstPicture && pictures > 0)
			{
				firstPicture = true;
				ps5::bootlog::Line("game: first picture %.1f s after the start", std::chrono::duration<double>(now - launchedAt).count());
				pacing = packPacing();
				// the Wii U's TV rate: two refreshes a picture at 119.88 Hz; a 60 FPS graphic pack's 120 Hz: one
				ps5::vulkan::SetGuestPacing(pacing);
				perf.Restart(); // from the first picture on: loading the shader caches is not the game's speed
				sint32 frequency = 0;
				if (LatteTiming_getCustomVsyncFrequency(frequency))
					ps5::bootlog::Line("gfxpack: a graphic pack sets the vsync to %d Hz; the game is paced at %.2f pictures a second", frequency, pacing);
			}
			if (firstPicture)
			{
				// a graphic pack's preset changed while the game runs: its vsyncFrequency, and the render size
				const double wanted = packPacing();
				if (wanted != pacing)
				{
					pacing = wanted;
					ps5::vulkan::SetGuestPacing(pacing);
					ps5::bootlog::Line("gfxpack: the vsync a graphic pack sets changed; the game is paced at %.2f pictures a second", pacing);
				}
				const uint32_t native = s_game.nativeSize.load(std::memory_order_relaxed), render = s_game.renderSize.load(std::memory_order_relaxed);
				if (native != 0 && (native != loggedNative || render != loggedRender))
				{
					loggedNative = native;
					loggedRender = render;
					ps5::bootlog::Line("gfxpack: the TV picture is %ux%u, rendered at %ux%u%s", native >> 16, native & 0xFFFF, render >> 16, render & 0xFFFF,
									   native == render ? "" : " (a graphic pack's resolution)");
				}
			}
			if (!padPictureSeen && padPictures() > 0)
			{
				padPictureSeen = true;
				const uint32_t size = g_ps5PadPictureSize.load(std::memory_order_relaxed);
				ps5::bootlog::Line("screen: the game sent its first GamePad picture (%ux%u) %.1f s after the start", size >> 16, size & 0xFFFF,
								   std::chrono::duration<double>(now - launchedAt).count());
			}
			if (firstPicture && !paused)
				perf.Look(pacing, LatteGPUState.sharedArea ? static_cast<uint32_t>(LatteGPUState.sharedArea->swapInterval) : 1);
			if (!paused && stuckWatch.Look())
				ps5::bootlog::WriteOut("an emulated core is stuck"); // on the disk now: the console may have to be switched off
			if (!paused && !request.testProgram)
				if (const ps5::perf::Snapshot look = ps5::perf::Take(); pictureWatch.Look(look))
				{
					ps5::bootlog::Line("game: no new picture for %.0f s (%llu in all): %s; GX2 commands sent up to %llu, done up to %llu", pictureWatch.Seconds(),
									   static_cast<unsigned long long>(pictures), ps5::perf::Breakdown(pictureWatch.From(), look).c_str(),
									   static_cast<unsigned long long>(GX2::GX2GetLastSubmittedTimeStamp()), static_cast<unsigned long long>(GX2::GX2GetRetiredTimeStamp()));
					ps5::crash::ReportWaiting([](const char* text, size_t length) { ps5::bootlog::Line("%.*s", static_cast<int>(length ? length - 1 : 0), text); });
					// on the disk now: the console may have to be switched off
					ps5::bootlog::WriteOut("the game sends no picture");
				}
			if (firstPicture && !paused && !request.testProgram && idleWatch.Look(ps5::perf::Take()))
			{
				ps5::bootlog::Line("game: its cores do next to nothing: a light scene, or it waits. Its threads:");
				ps5::crash::ReportWaiting([](const char* text, size_t length) { ps5::bootlog::Line("%.*s", static_cast<int>(length ? length - 1 : 0), text); });
			}
			if (std::chrono::duration<double>(now - lastReport).count() >= 60.0)
			{
				if (!paused)
					perf.Report();
				ps5::phone::Report();
				ReportRealGamePad();
				const double seconds = std::chrono::duration<double>(now - lastReport).count();
				ps5::bootlog::Line("game: %llu pictures in the last %.0f s (%.2f a second), %llu in all", static_cast<unsigned long long>(pictures - picturesAtReport),
								   seconds, (pictures - picturesAtReport) / seconds, static_cast<unsigned long long>(pictures));
				PS5_ShaderCacheSummary("new in the last 60 s");
				const uint64_t scan[2] = {g_ps5ScanPictures[0].load(), g_ps5ScanPictures[1].load()};
				const uint64_t held = g_ps5HeldPictures.load();
				ps5::bootlog::Line("screen: the TV shows %s; in the last %.0f s the game sent %llu TV and %llu GamePad pictures; the last picture was kept for %llu frames",
								   BothScreens() && padPictures() > 0 ? "both screens" : LatteGPUState.isDRCPrimary ? "the GamePad's screen" : "the TV's screen", seconds, static_cast<unsigned long long>(scan[0] - scanAtReport[0]),
								   static_cast<unsigned long long>(scan[1] - scanAtReport[1]), static_cast<unsigned long long>(held - heldAtReport));
				scanAtReport[0] = scan[0];
				scanAtReport[1] = scan[1];
				heldAtReport = held;
				LogMemory("every 60 s");
				lastReport = now;
				picturesAtReport = pictures;
			}
			saveGate.Look(dt, !paused);
			if (s_game.stopped.load())
			{
				result.faulted = true;
				services.WaitForState();
				fromState.Join();
				return !saveGate.Saving(); // the game's own threads may still be saving
			}
			RemotesTick(); // real Wii Remotes that came or went
			if (fromState.Waits())
				return false; // no menu yet: closing it would let the title go on
			if (!std::exchange(stateLooked, true) && !fromState.Why().empty())
				showNotice("The save state was not loaded: " + fromState.Why() + ".");
			if (!request.menu)
				return false;
			hub.Poll(pad);
			const bool overGame = menu.Open() || keyboardUp;
			AddRemotes(pad, std::clamp(dt, 0.f, 0.1f), overGame);
			ps5::ui::NavFrame in = nav.Update(pad, std::clamp(dt, 0.f, 0.1f));
			if (overGame)
			{
				in = ps5::ui::GamePointer().Apply(in, [&](const ps5::ui::Pointer::Target& target) {
					if (target.kind != ps5::ui::kTargetKey)
						menu.Aim(target.kind, target.value);
					else if (!menu.Open())
					{
						keyCursor.row = target.value / 100;
						keyCursor.col = target.value % 100;
					}
				});
				ps5::ui::SlideToButtons(in);
				if (ps5::ui::GamePointer().TakeTick())
					RemoteTick();
			}
			else
				ps5::ui::GamePointer().ForgetTouch(in.touch.down);
			// The menu takes the pads only once it can be seen (a picture of the game, or Cemu's shader-loading
			// screen, has had the overlay): it is never chosen blind
			if (s_game.overlays.load() == 0)
				return false;
			// The PS button: the console's menu over the game opens the in-game menu, so the game waits
			// (looked at every 250 ms)
			statusWait -= dt;
			if (statusWait <= 0.f)
			{
				statusWait = 0.25f;
				const bool over = SystemMenuOver() == 1;
				if (over && !menuOver && !menu.Open())
				{
					menu.OpenNow();
					ps5::bootlog::Line("game: the console's menu is over the game; the in-game menu is open");
				}
				menuOver = over;
			}
			const bool wasOpen = menu.Open();
			menu.SetGamePadScreen(LatteGPUState.isDRCPrimary);
			if (!paused && std::chrono::duration<double>(now - rateFrom).count() >= 2.0)
			{
				frameRate = (pictures - picturesAtRate) / std::chrono::duration<double>(now - rateFrom).count();
				picturesAtRate = pictures;
				rateFrom = now;
			}
			{
				InGameFacts facts;
				facts.playedSeconds = std::chrono::duration<double>((paused ? pausedAt : now) - launchedAt).count();
				facts.frameRate = frameRate;
				facts.nativeSize = s_game.nativeSize.load(std::memory_order_relaxed);
				facts.renderSize = s_game.renderSize.load(std::memory_order_relaxed);
				facts.gamepadScreen = LatteGPUState.isDRCPrimary;
				facts.bothScreens = BothScreens() && padPictures() > 0;
				facts.pacing = pacing;
				services.SetFacts(facts);
			}
			menu.SetSaving(saveGate.Saving(), leaving != ps5::ui::InGameChoice::None);
			onlineMenu = menu.Open() && (onlineMenu || nsysnet::PS5InUse() || iosu::fpd::PS5IsOnline()); // once per opening: a game may close a socket and open the next
			menu.SetOnline(onlineMenu);
			ps5::ui::InGameChoice choice = menu.Update(in, std::clamp(dt, 0.f, 0.1f));
			if (choice == ps5::ui::InGameChoice::ReturnToLibrary || choice == ps5::ui::InGameChoice::RestartGame || choice == ps5::ui::InGameChoice::StartState)
			{
				if (saveGate.Saving() && leaving == ps5::ui::InGameChoice::None)
					ps5::bootlog::Line("game: it is saving; it ends when the save is complete");
				leaving = choice;
			}
			else if (choice != ps5::ui::InGameChoice::None || !menu.Open())
				leaving = ps5::ui::InGameChoice::None; // the player went back to the game
			if (leaving != ps5::ui::InGameChoice::None)
				choice = paused && !saveGate.Saving() ? leaving : ps5::ui::InGameChoice::None;
			{
				std::lock_guard lock(s_game.mutex);
				s_game.view = menu.Snapshot();
			}
			if (const bool busy = menu.Snapshot().stateBusy; std::exchange(stateBusy, busy) != busy)
				LogMemory(busy ? "before a save state" : "after a save state");
			if (menu.Open() && !wasOpen)
				ps5::bootlog::Line("menu: open (%.1f FPS before the pause; the TV shows the %s screen)", frameRate, LatteGPUState.isDRCPrimary ? "GamePad's" : "TV's");
			if (menu.Open() != menuMirrored)
			{
				menuMirrored = menu.Open();
				ps5::phone::MirrorMenu(menuMirrored);
			}
			goesOn = onlineMenu && leaving == ps5::ui::InGameChoice::None && menu.Snapshot().page == ps5::ui::MenuPage::None;
			if (menu.Open())
				setPaused(true, "the in-game menu");
			// The Wii U software keyboard: while a game shows it, the pad types on it (and the game sees no
			// other input), as the PC's keyboard types on Cemu's
			{
				ps5::ui::GameKeyboardView keyboard;
				sint32 maxLength = 0;
				keyboard.open = swkbd_ps5State(keyboard.text, sizeof(keyboard.text), maxLength);
				keyboard.maxLength = maxLength;
				if (keyboard.open != keyboardUp)
				{
					keyboardUp = keyboard.open;
					keyCursor = {};
					hub.SetGameInputBlocked(keyboardUp);
					NativeWiimoteController::ps5_game(true, keyboardUp || paused);
					ps5::phone::BlockTouch(keyboardUp || paused);
					BlockRealGamePad(keyboardUp || paused, keyboardUp && !paused);
					ps5::bootlog::Line("game: the software keyboard is %s", keyboardUp ? "up" : "gone");
				}
				if (keyboardUp && !menu.Open() && !wasOpen)
				{
					char typed = 0;
					switch (ps5::ui::KeyboardInput(in, keyCursor, false, typed))
					{
					case ps5::ui::KeyAction::Type: swkbd_keyInput(static_cast<uint8_t>(typed)); break;
					case ps5::ui::KeyAction::Delete:
					case ps5::ui::KeyAction::Cancel: swkbd_keyInput(8); break; // Circle deletes, as Cemu's pad does
					case ps5::ui::KeyAction::Done: swkbd_keyInput(13); break;
					case ps5::ui::KeyAction::None: break;
					}
					sint32 unused = 0;
					swkbd_ps5State(keyboard.text, sizeof(keyboard.text), unused);
				}
				keyboard.cursor = keyCursor;
				std::lock_guard lock(s_game.mutex);
				s_game.keyboard = keyboard;
			}
			if (choice == ps5::ui::InGameChoice::ShortOptions)
				hub.PulseGameButton(0, ps5::input::kTouchPadRightClick, 100000); // Hold Options: a short press is the GamePad's +
			if (choice == ps5::ui::InGameChoice::ToggleScreen)
			{
				LatteGPUState.isDRCPrimary = !LatteGPUState.isDRCPrimary; // Cemu's "toggle screen"
				ps5::bootlog::Line("game: the %s screen is on the TV", LatteGPUState.isDRCPrimary ? "GamePad's" : "TV's");
				if (LatteGPUState.isDRCPrimary && padPictures() == 0)
					ps5::bootlog::Line("screen: the game has sent no GamePad picture yet: the TV's picture stays");
				else if (LatteGPUState.isDRCPrimary)
				{
					const uint32_t size = g_ps5PadPictureSize.load(std::memory_order_relaxed);
					ps5::bootlog::Line("screen: the GamePad's screen (%llu pictures so far, the last %ux%u)", static_cast<unsigned long long>(padPictures()), size >> 16,
									   size & 0xFFFF);
				}
			}
			if (choice == ps5::ui::InGameChoice::Resume)
			{
				ps5::bootlog::Line("game: Resume");
				setPaused(false, "Resume");
			}
			if (choice == ps5::ui::InGameChoice::StateLoaded)
				setPaused(false, "a save state was loaded");
			if (choice == ps5::ui::InGameChoice::TouchTag)
			{
				setPaused(false, "an NFC tag");
				showNotice(services.TouchTag());
			}
			if (choice == ps5::ui::InGameChoice::CaptureFrame)
			{
				// The game goes on, and the first frame it starts from here is recorded (vulkan/DrawCapture.cpp)
				std::string error;
				const std::string folder = ps5::vulkan::drawcapture::Request(error);
				ps5::bootlog::Line("menu: Capture Frame: %s%s", folder.empty() ? "not possible: " : "the next whole frame goes to ", folder.empty() ? error.c_str() : folder.c_str());
				if (folder.empty())
					showNotice("The frame cannot be captured: " + error + ".");
				setPaused(false, "Capture Frame");
			}
			if (std::string captured; ps5::vulkan::drawcapture::TakeResult(captured, captureWhole))
			{
				ps5::bootlog::Line("game: Capture Frame: %s", captured.c_str());
				showNotice(captured);
			}
			if (choice == ps5::ui::InGameChoice::SaveBootLog)
			{
				ps5::bootlog::Line("menu: Save Boot Log");
				const bool written = ps5::bootlog::WriteOut("Save Boot Log in the In-Game Menu");
				menu.ShowMessage(written ? "The boot log was saved to cemu-boot.log in the title folder." : "The boot log could not be saved.");
			}
			if (choice == ps5::ui::InGameChoice::RestartGame)
			{
				ps5::bootlog::Line("menu: Restart Game: the title is shut down and started again");
				result.returned = true;
				result.restart = true;
				return true;
			}
			if (choice == ps5::ui::InGameChoice::StartState)
			{
				result.startsState = menu.Snapshot().stateFocus;
				ps5::bootlog::Line("menu: slot %d has other Community Patches: the title is shut down and started again with them", result.startsState + 1);
				result.returned = true;
				result.restart = true;
				return true;
			}
			if (choice == ps5::ui::InGameChoice::ReturnToLibrary)
			{
				ps5::bootlog::Line("game: Return to Library: the title is shut down");
				result.returned = true;
				return true;
			}
			return false;
		};

		if (LauncherSettings().cpuProfiler)
			ps5::profiler::Start(_pathToUtf8(ActiveSettings::GetExecutablePath().parent_path()).c_str()); // the game's threads join it as they start
		ps5::stuck::g_neverEnds = &CloseApp;
		const GuestRunResult ran = RunGuestProgram(run);
		fromState.Join();
		ps5::profiler::Stop();
		ps5::cpu::EndLayout();
		if (!paused)
			perf.Report();
		PS5_ShaderCacheSummary("new since then, to the title's end");
		PS5_SkippedDrawsSummary("the title ended"); // the draws skipped while a pipeline compiled (VulkanRendererCore.cpp)
		// The title is shut down and the GPU thread has ended: the hooks go.
		g_ps5BackbufferHook = nullptr;
		g_ps5OverlayHook = nullptr;
		g_ps5BeforeOverlayHook = nullptr;
		ForgetStatePictures();
		EndLoadingScreen();
		g_ps5GpuStopHook = nullptr;
		g_ps5GpuStallHook = nullptr;
		g_ps5WriteOutHook = nullptr;
		g_ps5GpuPausedHook = nullptr;
		g_ps5VpadReadHook = nullptr;
		g_ps5KpadReadHook = nullptr;
		RealGamePadGame(false);
		if (menuMirrored)
			ps5::phone::MirrorScreen(ps5::phone::Mirror::Off);
		EndBesideGamePad();
		ps5::phone::GameEnds();
		ps5::vulkan::drawcapture::Cancel(); // a frame asked for that never came
		g_ps5SwkbdOwnKeyboard = false;
		hub.SetGameInputBlocked(false);
		NativeWiimoteController::ps5_game(false, false);
		hub.SetMenuOpen(false);
		hub.SetPlayerLights(false);
		if (s_game.stallStreamed.exchange(false))
			ps5::bootlog::StopStreaming("the game ended");
		EndGameValues();
		if (ownControllers || GameControllersInUse() || GameProfileControllers())
			UseGlobalControllers("after the game");
		ps5::vulkan::SetGuestPacing(0); // the launcher: a new frame at each refresh
		if (g_renderer)
		{
			// The GPU thread deletes it at the title's end; one still here never ran (or the title never launched).
			ps5::bootlog::Line("game: the renderer was not deleted by the GPU thread; released here");
			ps5::frontend::DeleteRenderer();
		}

		result.launched = ran.launched;
		result.exited = ran.exited;
		result.startsTitle = result.returned || s_game.stopped.load() ? 0 : ran.startsTitle;
		result.timedOut = ran.timedOut;
		result.seconds = ran.seconds;
		result.pictures = s_game.pictures.load();
		// An error the GPU thread met after the poll's last look (the title already being shut down)
		if (s_game.stopped.load())
			result.faulted = true;
		Clock::time_point firstPictureAt, lastPictureAt;
		{
			std::lock_guard lock(s_game.mutex);
			firstPictureAt = s_game.firstPictureAt;
			lastPictureAt = s_game.lastPictureAt;
			s_game.capture.reset();
		}
		if (capture)
		{
			// The screenshot's thread writes it after the picture: it may still be at it (a late one writes
			// to this run's file and state only).
			for (int i = 0; i < 500 && !capture->done.load(); ++i)
				std::this_thread::sleep_for(std::chrono::milliseconds(10));
			result.captured = capture->done.load() && capture->ok.load();
		}
		const char* why = result.faulted ? "an error on the GPU thread"
						  : !ran.launchError.empty() ? "its executable could not be loaded"
						  : result.returned ? "Return to Library"
						  : result.startsTitle ? "it starts another title"
						  : result.exited ? "it ended by itself"
						  : result.timedOut ? "its time limit"
						  : ran.launched ? "the title was stopped"
										 : "it was not started";
		// The game's rate from its first picture to its last (the display's pacing: about 59.94 a second)
		char rate[64] = "";
		if (result.pictures > 1 && firstPictureAt != Clock::time_point{})
		{
			const double span = std::chrono::duration<double>(lastPictureAt - firstPictureAt).count();
			if (span > 0.0)
				std::snprintf(rate, sizeof(rate), " (%.2f a second from the first to the last)", (result.pictures - 1) / span);
		}
		ps5::bootlog::Line("game: ended (%s) after %.1f s, %llu pictures%s; the renderer is gone; %s", why, result.seconds,
						   static_cast<unsigned long long>(result.pictures), rate, CafeSystem::IsTitleRunning() ? "the title is STILL RUNNING" : "the title is shut down");
		GiveHeapBack();
		LogMemory("at the end");

		if (!ran.prepared)
		{
			result.messageTitle = "The game could not be started";
			result.message = std::string(title.empty() ? "The game" : title) + ": " + PrepareFailure(ran.prepareStatus, request.titleId) +
							 " The details are in cemu-boot.log in the title folder.";
			ps5::bootlog::WriteOut("the game could not be prepared");
		}
		else if (!ran.launchError.empty())
		{
			result.messageTitle = "The game could not be started";
			result.message = std::string(title.empty() ? "The game" : title) + ": " + PrepareFailure(static_cast<int>(CafeSystem::PREPARE_STATUS_CODE::INVALID_RPX)) +
							 " (" + ran.launchError + ") The details are in cemu-boot.log in the title folder.";
			ps5::bootlog::WriteOut("the game's executable could not be loaded");
		}
		else if (!ran.launched)
		{
			result.messageTitle = "The game could not be started";
			result.message = "The graphics renderer could not be made" + (rendererError.empty() ? std::string(".") : ": " + rendererError + ".") +
							 " The details are in cemu-boot.log in the title folder.";
			ps5::bootlog::WriteOut("the game's renderer could not be made");
		}
		else if (result.faulted)
		{
			std::string stopWhat;
			{
				std::lock_guard lock(s_game.mutex);
				stopWhat = s_game.stopWhat;
			}
			result.messageTitle = "The game stopped";
			result.message = "A graphics error stopped " + (title.empty() ? std::string("the game") : title) + ": " + stopWhat +
							 ". The details are in cemu-boot.log in the title folder.";
			ps5::bootlog::WriteOut("an error stopped the game's GPU thread");
		}
		return result;
	}

	bool RunGraphicsTest(ps5::ui::PadHubPS5& hub, const char* dataFolder, const char* titleFolder, int width, int height)
	{
		const std::string program = std::string(dataFolder) + "/tests/cemu-gfx-test.rpx";
		struct stat st;
		if (stat(program.c_str(), &st) != 0)
		{
			ps5::bootlog::Line("gfx test: %s is not there (ps5/tests/guest/build.sh makes it; copy it there over FTP)", program.c_str());
			return false;
		}
		bool passed = true;
		for (const char* scene : {"2d", "3d"})
		{
			GameRequest request;
			request.program = program;
			request.arguments = std::string("scene=") + scene + " frames=90";
			request.name = std::string("graphics test ") + scene;
			request.timeoutSeconds = 120;
			request.testProgram = true;
			request.menu = false;
			request.capturePicture = 60; // the program's frame 59, as on the PC (run-gfx-test.py)
			request.captureFile = std::string(titleFolder) + "/gfx-" + scene + ".png";
			std::remove(request.captureFile.c_str()); // never last run's picture
			const GameResult ran = RunGame(request, hub, width, height);
			const bool ok = ran.exited && ran.captured && !ran.faulted;
			ps5::bootlog::Line("gfx test: %s: %s after %.1f s, %llu pictures; picture 60 %s %s: %s", scene, ran.exited ? "exited" : ran.faulted ? "STOPPED BY AN ERROR" : ran.timedOut ? "TIME LIMIT" : "did not run",
							   ran.seconds, static_cast<unsigned long long>(ran.pictures), ran.captured ? "written to" : "NOT written to",
							   request.captureFile.c_str(), ok ? "passed" : "FAILED");
			passed = passed && ok;
		}
		ps5::bootlog::Line("gfx test: %s (compare the pictures with ps5/tests/guest/expected: run-gfx-test.py --compare)", passed ? "PASSED" : "FAILED");
		return passed;
	}
}
