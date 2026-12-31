// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Phone GamePad in the title. See PhoneGamePad.h.

#include "phone/PhoneGamePad.h"

#include "frontend/RealGamePad.h"
#include "phone/PhoneServer.h"
#include "vulkan/PadCapture.h"

#include "input/InputManager.h"
#include "input/emulated/VPADController.h"

#if defined(__PROSPERO__)
#include "diag/bootlog.h"
#endif

extern std::atomic<bool (*)(const VPADController* controller, bool& touching, glm::vec2& position)> g_ps5PhoneTouchHook; // VPADController.cpp

namespace ps5::phone
{
	namespace
	{
		void LogLine(const char* line)
		{
#if defined(__PROSPERO__)
			ps5::bootlog::Line("%s", line);
#else
			std::printf("%s\n", line);
#endif
		}

		// Never destroyed: the title ends by the shell's exit, with its threads running.
		Server& TheServer()
		{
			static Server& server = *new Server(&LogLine);
			return server;
		}
		// Whether a real GamePad shows what the TV shows (the frontend; a title's start), or that once more and then the game's.
		std::atomic<Mirror> s_mirror{Mirror::Off};
		std::atomic<bool> s_menuGone{false};	  // the In-Game Menu was mirrored: the game's last picture is due, though it was given before
		std::atomic<bool> s_background{false}; // its boot picture in place of that

#if defined(CEMU_GUEST_TEST_HOST)
		// CEMU_TEST_PAD_OUT=PREFIX: what a real GamePad would be given, as PPM files: the first 60 that differ from the one before.
		class Files final : public PS5PadPictureSink
		{
		public:
			explicit Files(const char* prefix) : m_prefix(prefix) {}
			bool WantPicture() const override { return true; }
			bool NeedsPicture() const override { return m_count == 0; }
			void PictureSeen() override {}
			void Give(const uint8_t* rgba, int width, int height, std::atomic<bool>* inUse) override
			{
				inUse->store(false);
				std::string picture(reinterpret_cast<const char*>(rgba), static_cast<size_t>(width) * height * 4);
				if (m_count == 60 || picture == m_last)
					return;
				m_last = std::move(picture);
				if (FILE* const file = std::fopen(fmt::format("{}-{}.ppm", m_prefix, ++m_count).c_str(), "wb"))
				{
					std::fprintf(file, "P6 %d %d 255\n", width, height);
					for (int i = 0; i < width * height; ++i)
						std::fwrite(rgba + i * 4, 1, 3, file);
					std::fclose(file);
				}
			}
			void Withdraw() override {}

		private:
			std::string m_prefix, m_last;
			int m_count = 0;
		};
#endif
		PS5PadPictureSink& RealPad()
		{
#if defined(CEMU_GUEST_TEST_HOST)
			if (const char* const prefix = std::getenv("CEMU_TEST_PAD_OUT"))
				return *new Files(prefix);
#endif
			return ps5::frontend::RealGamePadPictures();
		}

		// The game's GamePad picture for the phone and for a real GamePad, each when it can take one.
		class Readers final : public PS5PadPictureHook
		{
		public:
			bool Wanted(bool again) override
			{
				m_wanted[0] = m_phone.Wanted(again);
				m_wanted[1] = s_mirror.load() != Mirror::On && m_real.Wanted(again && !s_menuGone.load());
				return m_wanted[0] || m_wanted[1];
			}
			void Picture(LatteTextureView* view) override
			{
				if (m_wanted[0])
					m_phone.Picture(view);
				if (m_wanted[1])
				{
					s_menuGone.store(false);
					m_real.Picture(view);
				}
			}
			void Screen(VulkanRenderer& vk) override
			{
				const Mirror mirror = s_mirror.load();
				if (mirror == Mirror::Off)
					return;
				// 60 a second are enough; the last one is always taken
				const auto now = std::chrono::steady_clock::now();
				if (mirror != Mirror::Once && now - m_mirrored < std::chrono::microseconds(15500))
					return;
				if (s_background.load())
				{
					// a GamePad that connects meanwhile gets it too; the one that has it needs it no more often
					if ((mirror == Mirror::Once || now - m_mirrored > std::chrono::milliseconds(250)) && m_realSink.WantPicture() && !m_backgroundInUse.load(std::memory_order_acquire))
					{
						m_mirrored = now;
						m_realSink.Give(m_background.data(), m_backgroundWidth, m_backgroundHeight, &m_backgroundInUse);
					}
				}
				else if (m_realSink.WantPicture())
				{
					m_mirrored = now;
					m_real.Screen(vk);
				}
				if (mirror == Mirror::Once)
				{
					s_mirror.store(Mirror::Off);
					s_background.store(false);
				}
			}
			void Background(const uint8_t* rgb, int width, int height) override
			{
				if (width <= 0 || height <= 0)
					return;
				m_realSink.Withdraw(); // the last title's
				m_background.resize(static_cast<size_t>(width) * height * 4);
				uint8_t* to = m_background.data();
				for (int y = height - 1; y >= 0; --y)
				{
					const uint8_t* from = rgb + static_cast<size_t>(y) * width * 3;
					for (int x = 0; x < width; ++x, from += 3, to += 4)
						to[0] = from[0], to[1] = from[1], to[2] = from[2], to[3] = 255;
				}
				m_backgroundWidth = width;
				m_backgroundHeight = height;
				m_mirrored = {};
				s_background.store(true);
			}
			void Finished() override
			{
				m_phone.Finished();
				m_real.Finished();
			}
			void RendererGoes() override
			{
				m_phone.RendererGoes();
				m_real.RendererGoes();
			}

		private:
			PS5PadPictureSink& m_realSink = RealPad();
			CemuPS5PadCapture m_phone{TheServer()}, m_real{m_realSink};
			bool m_wanted[2] = {};
			std::chrono::steady_clock::time_point m_mirrored{};
			std::vector<uint8_t> m_background; // RGBA
			int m_backgroundWidth = 0, m_backgroundHeight = 0;
			std::atomic<bool> m_backgroundInUse{false};
		};
		Readers& Pictures()
		{
			static Readers& pictures = *new Readers;
			return pictures;
		}
		std::atomic<bool> s_blocked{false};

		// VPADRead, on a guest core: the first GamePad's touch screen
		bool OnTouch(const VPADController* controller, bool& touching, glm::vec2& position)
		{
			static std::mutex mutex; // a game may read the GamePad on two cores
			static TouchOwner owner;
			if (bool finger = false; ps5::frontend::RealGamePadTouch(controller, finger, position))
			{
				if (finger)
					return true;
				touching = false; // not the DualSense's touch pad: the GamePad is the real one alone
			}
			Server& server = TheServer();
			if (!server.Running() || InputManager::instance().get_vpad_controller(0).get() != controller)
				return false;
			const uint64_t nowUs = std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
			TouchPoint phone = server.Touch().Get(nowUs);
			if (s_blocked.load(std::memory_order_relaxed))
				phone.down = false;
			std::lock_guard lock(mutex);
			if (owner.Update(touching, phone.down) != TouchOwner::Who::Phone)
				return false;
			position = {phone.x, phone.y};
			return true;
		}
	}

	void Use(bool on, const std::string& key)
	{
		if (on == TheServer().Running())
			return;
		if (on)
			TheServer().Start(kPort, key);
		else
			TheServer().Stop();
	}

	void ChangeKey(const std::string& key)
	{
		TheServer().SetKey(key);
	}

	bool On()
	{
		return TheServer().Running();
	}

	bool Connected()
	{
		return TheServer().Connected();
	}

	void MirrorScreen(Mirror mirror)
	{
		if (mirror == Mirror::Off)
			s_background.store(false);
		s_mirror.store(mirror);
	}

	void MirrorMenu(bool on)
	{
		s_menuGone.store(!on);
		MirrorScreen(on ? Mirror::On : Mirror::Off);
	}

	void FrontendShown(bool shown)
	{
		g_ps5PadPictureHook.store(shown ? &Pictures() : nullptr, std::memory_order_release);
		MirrorScreen(shown ? Mirror::On : Mirror::Off);
	}

	void GameStarts()
	{
		s_blocked.store(false);
		s_menuGone.store(false);
		TheServer().TakeStats();
		TheServer().SetState(GameState::NoPicture);
		g_ps5PadPictureHook.store(&Pictures(), std::memory_order_release);
		g_ps5PhoneTouchHook.store(&OnTouch, std::memory_order_release);
	}

	void GameEnds()
	{
		Report();
		g_ps5PhoneTouchHook.store(nullptr, std::memory_order_release);
		g_ps5PadPictureHook.store(nullptr, std::memory_order_release);
		TheServer().SetState(GameState::NoGame);
	}

	void BlockTouch(bool blocked)
	{
		if (!blocked && s_blocked.load())
			TheServer().Touch().Clear(); // what the finger did meanwhile was not for the game
		s_blocked.store(blocked);
	}

	void Report()
	{
		const Stats s = TheServer().TakeStats();
		if (s.sent + s.same + s.touches == 0 || s.seconds <= 0)
			return;
		char line[300];
		std::snprintf(line, sizeof(line),
					  "phone: %.1f pictures a second sent over %.0f s (%.1f Mbit/s, %.0f KiB each), %llu unchanged ones not sent; JPEG %.2f ms each; "
					  "on the phone's screen after %.0f ms (worst %.0f); %llu touch events",
					  s.sent / s.seconds, s.seconds, s.bytes * 8 / s.seconds / 1e6, s.sent ? s.bytes / 1024.0 / s.sent : 0.0, static_cast<unsigned long long>(s.same),
					  s.encodeMs, s.shownMs, s.shownWorstMs, static_cast<unsigned long long>(s.touches));
		LogLine(line);
	}
}
