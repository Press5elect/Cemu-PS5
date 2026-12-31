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

extern std::atomic<bool (*)(const VPADController* controller, bool touching, glm::vec2& position)> g_ps5PhoneTouchHook; // VPADController.cpp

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
		// The game's GamePad picture for the phone and for a real GamePad, each when it can take one.
		class Readers final : public PS5PadPictureHook
		{
		public:
			bool Wanted(bool again) override
			{
				m_wanted[0] = m_phone.Wanted(again);
				m_wanted[1] = m_real.Wanted(again);
				return m_wanted[0] || m_wanted[1];
			}
			void Picture(LatteTextureView* view) override
			{
				if (m_wanted[0])
					m_phone.Picture(view);
				if (m_wanted[1])
					m_real.Picture(view);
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
			CemuPS5PadCapture m_phone{TheServer()}, m_real{ps5::frontend::RealGamePadPictures()};
			bool m_wanted[2] = {};
		};
		Readers& Pictures()
		{
			static Readers& pictures = *new Readers;
			return pictures;
		}
		std::atomic<bool> s_blocked{false};

		// VPADRead, on a guest core: the first GamePad's touch screen
		bool OnTouch(const VPADController* controller, bool touching, glm::vec2& position)
		{
			static std::mutex mutex; // a game may read the GamePad on two cores
			static TouchOwner owner;
			if (!touching && ps5::frontend::RealGamePadTouch(controller, position))
				return true;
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

	void GameStarts()
	{
		s_blocked.store(false);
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
