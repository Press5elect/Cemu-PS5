// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a real Wii U GamePad in the title. See RealGamePad.h.
#include "frontend/RealGamePad.h"

#include "diag/bootlog.h"
#include "gamepad/Host.h"
#include "gamepad/RadioFirmware.h"
#include "ui/DrawKit.h"
#include "vulkan/PadPictureHook.h"

#include "config/ActiveSettings.h"
#include "input/InputManager.h"
#include "input/emulated/VPADController.h"
#include "input/motion/MotionHandler.h"
#include "util/helpers/helpers.h"

#include <openssl/rand.h>
#include <pugixml.hpp>

extern std::atomic<bool (*)(const VPADController*, uint32&, bool&, glm::vec2&, glm::vec2&)> g_ps5RealPadHook; // VPADController.cpp
extern std::atomic<bool (*)(const VPADController*, MotionSample&)> g_ps5RealPadMotionHook;
extern std::atomic<bool (*)(const VPADController*, bool)> g_ps5RealPadRumbleHook;
namespace snd_core
{
	extern std::atomic<void (*)(const sint16* samples, uint32 frames, uint32 channels)> g_ps5RealPadSoundHook; // ax_out.cpp
}

namespace ps5::frontend
{
	using ps5::gamepad::Host;
	using ps5::gamepad::Input;
	using ps5::gamepad::Pairing;
	using ps5::gamepad::Session;

#if defined(CEMU_GUEST_TEST_HOST)
	std::shared_ptr<Session> g_testGamePad; // the input test's own
#endif

	namespace
	{
		std::mutex s_lock; // the pointer; taken for a moment
		std::shared_ptr<Host> s_host;
		bool s_leftSandbox = false;
		std::atomic<bool> s_blocked{false}, s_playing{false};
		std::atomic<bool> s_letGo{false}; // the button that closed a page is still held: the game gets none until all are let go
		bool s_typing = false;			  // the software keyboard is up (the main thread's)

		std::shared_ptr<Session> Talk()
		{
#if defined(CEMU_GUEST_TEST_HOST)
			if (g_testGamePad)
				return g_testGamePad;
#endif
			std::lock_guard lock(s_lock);
			return s_host ? s_host->Current() : nullptr;
		}

		fs::path File() { return ActiveSettings::GetConfigPath("gamePad.xml"); }

		template<size_t N>
		std::string Hex(const std::array<uint8_t, N>& bytes)
		{
			std::string text;
			for (const uint8_t b : bytes)
				text += fmt::format("{:02x}", b);
			return text;
		}
		template<size_t N>
		bool FromHex(std::string_view text, std::array<uint8_t, N>& bytes)
		{
			if (text.size() != N * 2)
				return false;
			for (size_t i = 0; i < N; ++i)
				if (std::from_chars(text.data() + i * 2, text.data() + i * 2 + 2, bytes[i], 16).ptr != text.data() + i * 2 + 2)
					return false;
			return true;
		}

		std::optional<Pairing> Load()
		{
			pugi::xml_document file;
			if (!file.load_file(File().c_str()))
				return {};
			const auto node = file.child("gamePad");
			Pairing pairing;
			if (!FromHex(node.attribute("console").value(), pairing.console) || !FromHex(node.attribute("gamePad").value(), pairing.gamepad) ||
				!FromHex(node.attribute("key").value(), pairing.key) || !pairing.Valid())
				return {};
			return pairing;
		}

		void Save(const std::optional<Pairing>& pairing)
		{
			std::error_code ec;
			const fs::path path = File();
			if (!pairing)
			{
				fs::remove(path, ec);
				return;
			}
			pugi::xml_document file;
			auto node = file.append_child("gamePad");
			node.append_attribute("console").set_value(Hex(pairing->console).c_str());
			node.append_attribute("gamePad").set_value(Hex(pairing->gamepad).c_str());
			node.append_attribute("key").set_value(Hex(pairing->key).c_str());
			// another file first: a console switched off meanwhile must not leave half of one
			fs::path fresh = path;
			fresh += ".new";
			const bool written = file.save_file(fresh.c_str());
			if (written)
				fs::rename(fresh, path, ec);
			if (!written || ec)
				ps5::bootlog::Line("gamepad: the pairing could NOT be saved");
		}

		// The first GamePad of the emulated ones is the real one's.
		bool First(const VPADController* controller)
		{
			return InputManager::instance().get_vpad_controller(0).get() == controller;
		}

		bool Newest(Input& input)
		{
			const auto talk = Talk();
			return talk && talk->Latest(input);
		}

		bool OnRead(const VPADController* controller, uint32& hold, bool& home, glm::vec2& left, glm::vec2& right)
		{
			Input input;
			if (!First(controller) || !Newest(input))
				return false;
			hold = 0;
			home = false; // the menu's (AddRealGamePad)
			left = right = {};
			if (s_blocked.load(std::memory_order_relaxed))
				return true;
			if (s_letGo.load(std::memory_order_relaxed))
			{
				if (input.buttons)
					return true;
				s_letGo.store(false, std::memory_order_relaxed);
			}
			hold = (input.buttons & 0xFFFC) | (input.buttons & 0x800000 ? 0x00040000 : 0) | (input.buttons & 0x400000 ? 0x00020000 : 0);
			left = {input.leftX, input.leftY};
			right = {input.rightX, input.rightY};
			return true;
		}

		bool OnMotion(const VPADController* controller, MotionSample& motion)
		{
			static std::mutex mutex; // a game may read the GamePad on two cores
			static WiiUMotionHandler handler;
			static uint64_t last = 0;
			Input input;
			if (!First(controller) || !Newest(input))
				return false;
			std::lock_guard lock(mutex);
			if (input.atNs > last)
			{
				const float dt = static_cast<float>(static_cast<double>(input.atNs - last) / 1e9);
				last = input.atNs;
				if (dt < 1.f) // the first one after a while only starts the clock
				{
					// the axes of the DualSense's (PS5PadController.cpp), which is held the same way
					constexpr float kRadians = 3.14159265f / 180.f;
					const auto& a = input.acceleration;
					const auto& r = input.rotation;
					handler.processMotionSample(dt, r[0] * kRadians, -r[1] * kRadians, -r[2] * kRadians, -a[0], a[1], a[2]);
				}
			}
			motion = handler.getMotionSample();
			return true;
		}

		bool OnRumble(const VPADController* controller, bool on)
		{
			const auto talk = First(controller) ? Talk() : nullptr;
			if (talk)
				talk->Vibrate(on && !s_blocked.load(std::memory_order_relaxed));
			return talk != nullptr;
		}

		void OnSound(const sint16* samples, uint32 frames, uint32 channels)
		{
			const auto talk = Talk();
			if (!talk || !talk->Ready())
				return;
			if (channels == 2)
			{
				talk->Sound({samples, static_cast<size_t>(frames) * 2});
				return;
			}
			sint16 stereo[2048];
			if (channels == 0 || frames > std::size(stereo) / 2)
				return;
			for (uint32 i = 0; i < frames; ++i)
			{
				stereo[i * 2] = samples[i * channels];
				stereo[i * 2 + 1] = samples[i * channels + (channels > 1 ? 1 : 0)];
			}
			talk->Sound({stereo, static_cast<size_t>(frames) * 2});
		}

		class Pictures final : public PS5PadPictureSink
		{
		public:
			bool WantPicture() const override
			{
				const auto talk = Talk();
				return talk && talk->Ready() && talk->WantPicture();
			}
			bool NeedsPicture() const override { return WantPicture() && !m_given.load(std::memory_order_relaxed); }
			void PictureSeen() override {}
			void Give(const uint8_t* rgba, int width, int height, std::atomic<bool>* inUse) override
			{
				const auto talk = Talk();
				if (!talk)
				{
					inUse->store(false, std::memory_order_release);
					return;
				}
				inUse->store(true, std::memory_order_release);
				m_given.store(true, std::memory_order_relaxed);
				{
					std::lock_guard lock(m_mutex);
					m_reader = talk;
				}
				talk->Give(rgba, width, height, inUse);
			}
			void Withdraw() override
			{
				// who was given one, connected or not: a GamePad that is gone may still have its last picture read
				std::shared_ptr<Session> reader;
				{
					std::lock_guard lock(m_mutex);
					reader = m_reader.lock();
				}
				if (reader)
					reader->Withdraw();
			}
			void Fresh() { m_given.store(false, std::memory_order_relaxed); }

		private:
			std::atomic<bool> m_given{false};
			std::mutex m_mutex;
			std::weak_ptr<Session> m_reader;
		};
		Pictures& ThePictures()
		{
			static Pictures& pictures = *new Pictures; // never destroyed: the title ends with its threads running
			return pictures;
		}
	}

	void StartRealGamePad(bool leftSandbox)
	{
		std::lock_guard lock(s_lock);
		s_leftSandbox = leftSandbox;
		if (s_host || !leftSandbox)
			return;
		ps5::gamepad::SetFirmware(ps5::gamepad::RadioFirmware);
		Host::Options options;
		options.pairing = Load();
		options.save = Save;
		options.random = [](std::array<uint8_t, 32>& bytes) { return RAND_bytes(bytes.data(), static_cast<int>(bytes.size())) == 1; };
		options.log = [](const char* line) { ps5::bootlog::Line("%s", line); };
		options.thread = [] { SetThreadName("GamePad"); };
		s_host = std::make_shared<Host>(std::move(options));
	}

	void StopRealGamePad()
	{
		std::shared_ptr<Host> host;
		{
			std::lock_guard lock(s_lock);
			host = std::move(s_host);
		}
		host.reset();
		ps5::gamepad::StopRadioFirmware();
	}

	void RealGamePadRests(bool rests)
	{
		std::lock_guard lock(s_lock);
		if (s_host)
			s_host->Rest(rests);
	}

	void PairRealGamePad(bool on)
	{
		std::lock_guard lock(s_lock);
		if (s_host)
			s_host->Pair(on);
	}

	void ForgetRealGamePad()
	{
		std::lock_guard lock(s_lock);
		if (s_host)
			s_host->Forget();
	}

	void RealGamePadView(ps5::ui::RealGamePad& view)
	{
		view = {};
		std::shared_ptr<Session> talk;
		{
			std::lock_guard lock(s_lock);
			view.sandboxed = !s_leftSandbox;
			if (!s_host)
				return;
			const Host::View now = s_host->Look();
			static_assert(static_cast<int>(ps5::ui::RealGamePad::State::Failed) == static_cast<int>(Host::State::Failed));
			view.state = static_cast<ps5::ui::RealGamePad::State>(now.state);
			view.paired = now.paired;
			view.adapter = now.adapter;
			view.detail = now.detail;
			view.symbols = now.symbols;
			view.secondsLeft = now.secondsLeft;
			talk = s_host->Current();
		}
		if (Input input; talk && talk->Latest(input))
			view.battery = std::min<int>(input.battery, 6);
	}

	PS5PadPictureSink& RealGamePadPictures() { return ThePictures(); }

	void RealGamePadGame(bool starts)
	{
		s_blocked.store(false);
		s_letGo.store(starts); // the A that started the game
		s_typing = false;
		s_playing.store(starts);
		ThePictures().Fresh();
		g_ps5RealPadHook.store(starts ? &OnRead : nullptr, std::memory_order_release);
		g_ps5RealPadMotionHook.store(starts ? &OnMotion : nullptr, std::memory_order_release);
		g_ps5RealPadRumbleHook.store(starts ? &OnRumble : nullptr, std::memory_order_release);
		snd_core::g_ps5RealPadSoundHook.store(starts ? &OnSound : nullptr, std::memory_order_release);
		if (!starts)
			if (const auto talk = Talk())
				talk->Vibrate(false);
	}

	void BlockRealGamePad(bool blocked, bool typing)
	{
		s_typing = typing;
		if (!blocked && s_blocked.load())
			s_letGo.store(true); // before it is the game's again
		if (s_blocked.exchange(blocked) != blocked && blocked)
			if (const auto talk = Talk())
				talk->Vibrate(false);
	}

	bool RealGamePadPlays()
	{
		Input input;
		return s_playing.load() && Newest(input);
	}

	bool RealGamePadTouch(const VPADController* controller, bool& touched, glm::vec2& position)
	{
		Input input;
		if (!First(controller) || !Newest(input))
			return false;
		touched = input.touched && !s_blocked.load(std::memory_order_relaxed);
		if (touched)
			position = {input.touchX, input.touchY};
		return true;
	}

	void AddRealGamePad(ps5::ui::PadState& pad)
	{
		Input input;
		// The pages show the buttons of the one that is used: the GamePad's from when it connects until the first DualSense
		// is used, and the other way round.
		static bool there = false;
		if (!Newest(input))
		{
			if (std::exchange(there, false))
				ps5::ui::kit::ShowWiiUButtons(false);
			return;
		}
		if (!std::exchange(there, true) || (input.buttons & 0xC0FFFE) || input.touched || std::max({std::abs(input.leftX), std::abs(input.leftY), std::abs(input.rightY)}) > 0.5f)
			ps5::ui::kit::ShowWiiUButtons(true);
		else if (pad.first)
			ps5::ui::kit::ShowWiiUButtons(false);
		++pad.connected;
		static constexpr std::pair<uint32_t, uint32_t> map[] = {
			{0x8000, ps5::ui::kCross}, {0x4000, ps5::ui::kCircle}, {0x2000, ps5::ui::kTriangle}, {0x1000, ps5::ui::kSquare}, {0x0800, ps5::ui::kLeft},
			{0x0400, ps5::ui::kRight}, {0x0200, ps5::ui::kUp}, {0x0100, ps5::ui::kDown}, {0x0080, ps5::ui::kL2}, {0x0040, ps5::ui::kR2}, {0x0020, ps5::ui::kL1},
			{0x0010, ps5::ui::kR1}, {0x0008, ps5::ui::kOptions}, {0x0002, ps5::ui::kHome}, {0x800000, ps5::ui::kL3}, {0x400000, ps5::ui::kR3}};
		for (const auto& [its, ours] : map)
			// + is the game's: only HOME opens the menu over it. On the software keyboard it is Done, as on a Wii U.
			if ((input.buttons & its) && !(ours == ps5::ui::kOptions && s_playing.load() && !s_typing))
				pad.buttons |= ours;
		if (std::abs(input.leftX) > std::abs(pad.leftX))
			pad.leftX = input.leftX;
		if (std::abs(input.leftY) > std::abs(pad.leftY))
			pad.leftY = -input.leftY; // down is positive there
		if (std::abs(input.rightY) > std::abs(pad.rightY))
			pad.rightY = -input.rightY;
		if (input.touched) // its screen shows the pages
			pad.touch = {true, false, input.touchX, input.touchY};
	}

	void ReportRealGamePad()
	{
		const auto talk = Talk();
		if (!talk)
			return;
		const Session::Stats s = talk->TakeStats();
		ps5::bootlog::Line("gamepad: %llu pictures sent (%llu new, %llu not ready in time, %llu whole ones, %llu asked for by the GamePad), %.1f KB each, the biggest predicted one %.1f KB, QP %.1f; %.2f ms each to encode (worst %.2f); %llu sound packets, %llu input packets; signal %d dBm (weakest %d), the picture goes at MCS %d (slowest %d, %d changes)",
						   static_cast<unsigned long long>(s.pictures), static_cast<unsigned long long>(s.news), static_cast<unsigned long long>(s.late), static_cast<unsigned long long>(s.idr), static_cast<unsigned long long>(s.asked), static_cast<double>(s.bytes) / 1000 / static_cast<double>(std::max<uint64_t>(s.pictures, 1)), static_cast<double>(s.biggest) / 1000, s.qp, s.encodeMs, s.encodeWorstMs,
						   static_cast<unsigned long long>(s.audio), static_cast<unsigned long long>(s.input), s.signal, s.weakest, s.mcs, s.slowest, s.changes);
	}
}
