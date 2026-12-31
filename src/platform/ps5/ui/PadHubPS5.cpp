// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the console's pad hub (PadHubPS5.h). Built for the console only.

#include "ui/PadHubPS5.h"

#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <cstring>

extern "C"
{
	// No SDK header declares these; the signatures are the ones Crux2 (ps5_input_source.cpp:67-77),
	// PS5_VulkanTemplate's PS5 layer and PSFlycast (shell/ps5/ps5_pad.cpp) call.
	int sceUserServiceInitialize(const void* params);
	int sceUserServiceGetInitialUser(int32_t* userId);
	int sceUserServiceGetLoginUserIdList(int32_t* userIds); // four ids, -1 for an empty slot
	int scePadInit(void);
	int scePadOpen(int32_t userId, int32_t portType, int32_t index, const void* params);
	int scePadGetHandle(int32_t userId, int32_t portType, int32_t index);
	int scePadClose(int32_t handle);
	int scePadRead(int32_t handle, void* samples, int32_t capacity);
	int scePadSetVibrationMode(int32_t handle, int32_t mode);
	int scePadSetVibration(int32_t handle, const void* param);
	int scePadSetLightBar(int32_t handle, const void* colour);
	int scePadResetLightBar(int32_t handle);
	int scePadSetMotionSensorState(int32_t handle, bool enabled);
	int scePadGetControllerInformation(int32_t handle, void* information);
}

namespace ps5::bootlog
{
	void Line(const char* format, ...) __attribute__((format(printf, 1, 2)));
}

namespace ps5::ui
{
	namespace
	{
		// One sample as the console writes it: 120 bytes (Crux2 ps5_input_source.cpp:89-117).
		struct PadSample
		{
			uint32_t buttons;
			uint8_t leftX, leftY, rightX, rightY, l2, r2;
			uint8_t padding[2];
			float orientation[4];
			float acceleration[3];	  // 0x1c, g
			float angularVelocity[3]; // 0x28, rad/s
			uint8_t touchCount;
			uint8_t touchReserved[3];
			uint32_t touchReserved2;
			struct
			{
				uint16_t x, y;
				uint8_t id;
				uint8_t reserved[3];
			} touch[2];
			int32_t connected;
			uint64_t timestampUs;
			uint8_t extension[16];
			uint8_t connectedCount;
			uint8_t remaining[15];
		};
		static_assert(sizeof(PadSample) == 120, "the console's pad samples are 120 bytes");
		static_assert(offsetof(PadSample, connected) == 0x4c, "the connection state sits at 0x4c");
		static_assert(offsetof(PadSample, acceleration) == 0x1c, "the acceleration sits at 0x1c");
		static_assert(offsetof(PadSample, angularVelocity) == 0x28, "the angular velocity sits at 0x28");
		static_assert(offsetof(PadSample, touch) == 0x3c, "the touches sit at 0x3c");

		namespace in = ps5::input;

		uint64_t NowUs()
		{
			return static_cast<uint64_t>(
				std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
		}

		float Axis(uint8_t v)
		{
			const float f = (static_cast<float>(v) - 128.f) / 127.f;
			return f < -1.f ? -1.f : f > 1.f ? 1.f : f;
		}

		uint32_t MapButtons(const PadSample& s)
		{
			const struct
			{
				uint32_t from, to;
			} map[] = {{in::kPadUp, kUp},		{in::kPadDown, kDown},		 {in::kPadLeft, kLeft},		  {in::kPadRight, kRight},
					   {in::kPadCross, kCross}, {in::kPadCircle, kCircle},	 {in::kPadSquare, kSquare},	  {in::kPadTriangle, kTriangle},
					   {in::kPadL1, kL1},		{in::kPadR1, kR1},			 {in::kPadOptions, kOptions}, {in::kPadTouchPad, kTouchPad},
					   {in::kPadL3, kL3},		{in::kPadR3, kR3}};
			uint32_t out = 0;
			for (const auto& m : map)
			{
				if (s.buttons & m.from)
					out |= m.to;
			}
			// L2/R2 from the triggers' travel (as Crux2 reads them), half-way down.
			if (s.l2 > 128)
				out |= kL2;
			if (s.r2 > 128)
				out |= kR2;
			return out;
		}

		in::RawPad ToRaw(const PadSample& s)
		{
			in::RawPad r;
			r.buttons = s.buttons;
			r.lx = s.leftX;
			r.ly = s.leftY;
			r.rx = s.rightX;
			r.ry = s.rightY;
			r.l2 = s.l2;
			r.r2 = s.r2;
			for (int i = 0; i < 3; ++i)
			{
				r.accel[i] = s.acceleration[i];
				r.gyro[i] = s.angularVelocity[i];
			}
			r.touchCount = s.touchCount > 2 ? 2 : s.touchCount;
			for (int i = 0; i < 2; ++i)
			{
				r.touch[i].x = s.touch[i].x;
				r.touch[i].y = s.touch[i].y;
				r.touch[i].id = s.touch[i].id;
			}
			r.connected = s.connected != 0;
			r.timestampUs = s.timestampUs;
			return r;
		}
	}

	namespace
	{
		std::atomic<PadHubPS5*> s_hub{nullptr}; // the one hub, for the DualSense speaker's user
	}

	PadHubPS5::~PadHubPS5()
	{
		if (ps5::input::PadSource() == this)
			ps5::input::SetPadSource(nullptr);
		PadHubPS5* self = this;
		s_hub.compare_exchange_strong(self, nullptr);
		m_quit = true;
		if (m_thread.joinable())
			m_thread.join();
	}

	bool PadHubPS5::Init()
	{
		m_initUser = sceUserServiceInitialize(nullptr);
		m_initPad = scePadInit();
		{
			std::lock_guard lock(m_mutex);
			FindUsers();
		}
		ps5::input::SetPadSource(this);
		s_hub.store(this);
		m_thread = std::thread([this] { Run(); });
		return m_initPad >= 0;
	}

	void PadHubPS5::Run()
	{
		while (!m_quit.load(std::memory_order::relaxed))
		{
			{
				std::lock_guard lock(m_mutex);
				const uint64_t now = NowUs();
				bool missing = false;
				for (const Slot& slot : m_slots)
					missing = missing || slot.user < 0 || slot.handle < 0;
				if (missing && now - m_lastScanUs >= 2000000)
					FindUsers();
				for (int i = 0; i < kSlots; ++i)
				{
					ReadSlot(m_slots[i], now);
					ShowLight(m_slots[i], i);
				}
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
	}

	void PadHubPS5::FindUsers()
	{
		m_lastScanUs = NowUs();
		int32_t initial = -1;
		if (sceUserServiceGetInitialUser(&initial) < 0)
			initial = -1;
		int32_t listed[16];
		for (int32_t& id : listed)
			id = -1;
		if (sceUserServiceGetLoginUserIdList(listed) < 0)
		{
			for (int32_t& id : listed)
				id = -1;
		}
		int32_t users[kSlots] = {-1, -1, -1, -1};
		int count = 0;
		if (initial >= 0)
			users[count++] = initial;
		for (int i = 0; i < 4 && count < kSlots; ++i)
		{
			if (listed[i] >= 0 && listed[i] != initial)
				users[count++] = listed[i];
		}
		// Slots whose user changed first, then the opens (Crux2's order: a user who moved slots keeps the
		// handle just taken for the new slot).
		for (int i = 0; i < kSlots; ++i)
		{
			Slot& slot = m_slots[i];
			if (slot.user == users[i])
				continue;
			if (slot.handle >= 0)
				scePadClose(slot.handle);
			slot = Slot();
			slot.user = users[i];
		}
		for (int i = 0; i < kSlots; ++i)
		{
			if (m_slots[i].user >= 0 && m_slots[i].handle < 0)
				Open(m_slots[i], i);
		}
		UpdateDescription();
	}

	void PadHubPS5::Open(Slot& slot, int index)
	{
		slot.handle = scePadOpen(slot.user, 0, 0, nullptr);
		if (slot.handle < 0)
		{
			const int existing = scePadGetHandle(slot.user, 0, 0);
			slot.handle = existing >= 0 ? existing : -1;
		}
		if (slot.handle < 0)
			return;
		// rumble, not haptics (PSFlycast, after PS5SX2's testers); the motion sensors on; the touch pad's size
		const int mode = scePadSetVibrationMode(slot.handle, 2);
		const int motion = scePadSetMotionSensorState(slot.handle, true);
		alignas(8) uint8_t information[256] = {};
		const int info = scePadGetControllerInformation(slot.handle, information);
		uint16_t width = 0, height = 0;
		std::memcpy(&width, information + 4, 2);
		std::memcpy(&height, information + 6, 2);
		if (info == 0 && width >= 100 && height >= 100)
		{
			slot.touchConfig.width = width;
			slot.touchConfig.height = height;
		}
		slot.touch.Configure(slot.touchConfig);
		slot.lightShown = -1;
		ps5::bootlog::Line("input: player %d: user 0x%x, pad handle %d, vibration mode %#x, motion sensors %#x, touch pad %ux%u%s", index + 1,
						   static_cast<unsigned>(slot.user), slot.handle, static_cast<unsigned>(mode), static_cast<unsigned>(motion),
						   slot.touchConfig.width, slot.touchConfig.height, info == 0 ? "" : " (assumed: the size could not be read)");
	}

	void PadHubPS5::ReadSlot(Slot& slot, uint64_t nowUs)
	{
		if (slot.handle < 0)
			return;
		static PadSample samples[16];
		const int count = scePadRead(slot.handle, samples, 16);
		if (count < 0)
		{
			slot.connected = false;
			slot.frame = ps5::input::PadFrame();
			scePadClose(slot.handle);
			slot.handle = -1;
			++m_reopens;
			UpdateDescription();
			return;
		}
		for (int n = 0; n < count && n < 16; ++n)
		{
			const PadSample& s = samples[n];
			if (s.buttons & in::kPadIntercepted)
			{
				// the shell has the pad: no input (and nothing said about the connection)
				slot.navButtons = 0;
				slot.raw = 0;
				slot.lx = slot.ly = slot.ry = 0;
				slot.finger = {};
				const bool connected = slot.frame.connected;
				slot.frame = ps5::input::PadFrame();
				slot.frame.connected = connected;
				slot.touch.Reset();
				continue;
			}
			const in::RawPad raw = ToRaw(s);
			const bool wasConnected = slot.connected;
			slot.connected = raw.connected;
			if (slot.connected != wasConnected)
				ps5::bootlog::Line("input: player %d %s", static_cast<int>(&slot - m_slots) + 1, slot.connected ? "connected" : "disconnected");
			slot.raw = slot.connected ? s.buttons : 0;
			slot.navButtons = slot.connected ? MapButtons(s) : 0;
			slot.navLatched |= slot.navButtons;
			slot.lx = Axis(s.leftX);
			slot.ly = Axis(s.leftY);
			slot.ry = Axis(s.rightY);
			slot.frame = in::MakeFrame(raw, slot.touchConfig.width);
			const bool finger = raw.touchCount > 0;
			slot.finger = {slot.connected && finger, true, static_cast<float>(raw.touch[0].x) / static_cast<float>(std::max<int>(slot.touchConfig.width, 1)),
						   static_cast<float>(raw.touch[0].y) / static_cast<float>(std::max<int>(slot.touchConfig.height, 1))};
			slot.touch.Update(nowUs, finger, raw.touch[0].x, raw.touch[0].y, (s.buttons & in::kPadTouchPad) != 0, slot.frame.touching,
							  slot.frame.touchX, slot.frame.touchY);
			// after the In-Game Menu: the pad is the game's again once every button on it is let go
			if (slot.connected && slot.gate.Sample(slot.raw != 0 || slot.frame.buttons != 0))
			{
				slot.touch.Reset(); // a finger still down from the menu starts a new touch
				ps5::bootlog::Line("input: player %d: every button is let go; the game has the pad again", static_cast<int>(&slot - m_slots) + 1);
			}
			if (slot.connected && raw.timestampUs != slot.lastMotionUs)
			{
				slot.lastMotionUs = raw.timestampUs;
				ps5::input::MotionSample& m = slot.motion[(slot.motionHead + slot.motionCount) % 64];
				m.timestampUs = raw.timestampUs;
				m.motion = in::ToSdlMotion(raw);
				if (slot.motionCount < 64)
					slot.motionCount++;
				else
					slot.motionHead = (slot.motionHead + 1) % 64; // the oldest goes
			}
		}
	}

	void PadHubPS5::ShowLight(Slot& slot, int index)
	{
		if (slot.handle < 0)
			return;
		const int wanted = m_playerLights && slot.connected ? index + 1 : 0;
		if (wanted == slot.lightShown)
			return;
		slot.lightShown = wanted;
		if (wanted)
		{
			uint8_t colour[4] = {};
			ps5::input::PlayerColour(wanted, colour);
			scePadSetLightBar(slot.handle, colour);
		}
		else
			scePadResetLightBar(slot.handle);
	}

	void PadHubPS5::Poll(PadState& out)
	{
		out = PadState();
		std::lock_guard lock(m_mutex);
		for (Slot& slot : m_slots)
		{
			if (!slot.connected)
			{
				slot.navLatched = 0;
				continue;
			}
			++out.connected;
			out.buttons |= slot.navButtons | slot.navLatched; // a press that came and went since the last poll is seen once
			if (&slot == &m_slots[0])
				out.first = (slot.navButtons | slot.navLatched) || std::max({std::abs(slot.lx), std::abs(slot.ly), std::abs(slot.ry)}) > 0.5f || slot.finger.down;
			slot.navLatched = 0;
			if (slot.finger.down && !out.touch.down)
				out.touch = slot.finger;
			if (std::abs(slot.lx) > std::abs(out.leftX))
				out.leftX = slot.lx;
			if (std::abs(slot.ly) > std::abs(out.leftY))
				out.leftY = slot.ly;
			if (std::abs(slot.ry) > std::abs(out.rightY))
				out.rightY = slot.ry;
		}
	}

	uint32_t PadHubPS5::RawButtons(int slot) const
	{
		std::lock_guard lock(m_mutex);
		return slot >= 0 && slot < kSlots ? m_slots[slot].raw : 0;
	}

	int32_t PadHubPS5::UserId(int slot) const
	{
		std::lock_guard lock(m_mutex);
		return slot >= 0 && slot < kSlots ? m_slots[slot].user : -1;
	}

	bool PadHubPS5::Frame(int slot, ps5::input::PadFrame& out)
	{
		std::lock_guard lock(m_mutex);
		if (slot < 0 || slot >= kSlots || m_slots[slot].handle < 0)
		{
			out = ps5::input::PadFrame();
			return false;
		}
		const Slot& s = m_slots[slot];
		if (!s.gate.GameSees())
		{
			// the In-Game Menu, or the press that closed it still down: nothing pressed, the sticks centred,
			// no touch (TakeMotion gives no motion)
			out = ps5::input::PadFrame();
			out.connected = s.connected;
			out.menuHold = true;
			return true;
		}
		if (m_blocked)
		{
			out = ps5::input::PadFrame();
			out.connected = s.connected;
			return true;
		}
		out = s.frame;
		if (s.pulseButton && NowUs() < s.pulseUntil)
			out.buttons |= 1u << (s.pulseButton - 1);
		return true;
	}

	int PadHubPS5::TakeMotion(int slot, ps5::input::MotionSample* out, int capacity)
	{
		std::lock_guard lock(m_mutex);
		if (slot < 0 || slot >= kSlots)
			return 0;
		Slot& s = m_slots[slot];
		if (!s.gate.GameSees())
		{
			// held from the game (MenuGate): the samples go, so none is given late once the pad is free
			s.motionHead = s.motionCount = 0;
			return 0;
		}
		int n = 0;
		while (s.motionCount > 0 && n < capacity)
		{
			out[n++] = s.motion[s.motionHead];
			s.motionHead = (s.motionHead + 1) % 64;
			s.motionCount--;
		}
		return n;
	}

	void PadHubPS5::SetRumble(int slot, uint8_t large, uint8_t small)
	{
		std::lock_guard lock(m_mutex);
		if (slot < 0 || slot >= kSlots)
			return;
		Slot& s = m_slots[slot];
		if (m_blocked || !s.gate.GameSees())
			large = small = 0;
		if (s.handle < 0 || (s.rumbleLarge == large && s.rumbleSmall == small))
			return;
		const uint8_t param[2] = {large, small}; // { large motor, small motor }
		scePadSetVibration(s.handle, param);
		s.rumbleLarge = large;
		s.rumbleSmall = small;
	}

	ps5::input::TouchConfig PadHubPS5::Touch(int slot) const
	{
		std::lock_guard lock(m_mutex);
		return slot >= 0 && slot < kSlots ? m_slots[slot].touchConfig : ps5::input::TouchConfig();
	}

	void PadHubPS5::SetGameInputBlocked(bool blocked)
	{
		std::lock_guard lock(m_mutex);
		if (blocked == m_blocked)
			return;
		m_blocked = blocked;
		if (blocked)
			for (Slot& s : m_slots)
			{
				if (s.handle >= 0 && (s.rumbleLarge || s.rumbleSmall))
				{
					const uint8_t off[2] = {0, 0};
					scePadSetVibration(s.handle, off);
					s.rumbleLarge = s.rumbleSmall = 0;
				}
				s.touch.Reset();
			}
	}

	void PadHubPS5::SetMenuOpen(bool open)
	{
		std::lock_guard lock(m_mutex);
		if (open == m_menuOpen)
			return;
		m_menuOpen = open;
		int waiting = 0;
		for (Slot& s : m_slots)
		{
			if (open)
			{
				s.gate.MenuOpened();
				s.touch.Reset();
				s.motionHead = s.motionCount = 0;
				if (s.handle >= 0 && (s.rumbleLarge || s.rumbleSmall))
				{
					const uint8_t off[2] = {0, 0};
					scePadSetVibration(s.handle, off);
					s.rumbleLarge = s.rumbleSmall = 0;
				}
				continue;
			}
			s.gate.MenuClosed(s.handle >= 0 && s.connected);
			waiting += s.gate.WaitingForRelease();
		}
		if (!open)
			ps5::bootlog::Line("input: the In-Game Menu closed; the game gets the pad again once every button is let go (%d pad(s) to let go)", waiting);
	}

	void PadHubPS5::PulseGameButton(int slot, uint32_t button, uint64_t durationUs)
	{
		std::lock_guard lock(m_mutex);
		if (slot < 0 || slot >= kSlots || button >= 32)
			return;
		m_slots[slot].pulseButton = button + 1;
		m_slots[slot].pulseUntil = NowUs() + durationUs;
	}

	void PadHubPS5::SetPlayerLights(bool on)
	{
		std::lock_guard lock(m_mutex);
		m_playerLights = on;
	}

	void PadHubPS5::UpdateDescription()
	{
		int users = 0, handles = 0;
		for (const Slot& slot : m_slots)
		{
			users += slot.user >= 0;
			handles += slot.handle >= 0;
		}
		std::snprintf(m_description, sizeof(m_description),
					  "sceUserServiceInitialize 0x%x, scePadInit 0x%x; %d user(s), %d pad handle(s), %u reopen(s)",
					  static_cast<unsigned>(m_initUser), static_cast<unsigned>(m_initPad), users, handles, m_reopens);
	}
}

// The user of player `slot`'s DualSense, for the DualSense speaker (audio/PS5AudioAPI.cpp); -1: none.
int CemuPS5_PadUserId(int slot)
{
	ps5::ui::PadHubPS5* hub = ps5::ui::s_hub.load();
	return hub ? hub->UserId(slot) : -1;
}
