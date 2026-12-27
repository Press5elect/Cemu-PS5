// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Phone GamePad: the QR code a phone's camera opens the GamePad's screen with, whether a phone is there, and
// a new key. The code is shown inside what opens it, only while that is open: its row in Settings > Controls, or its
// tile in the In-Game Menu (ui/WiiUInGame.cpp). Opening it turns Phone GamePad on. IPhonePad does the work
// (frontend/PhoneServices, a made-up one in the PC preview).
#pragma once

#include "ui/Input.h"
#include "ui/Widgets.h"

#include <cstdint>
#include <string>

namespace ps5::ui
{
	// A QR code, as plain data (the In-Game Menu's View is copied to the GPU thread).
	struct QrCode
	{
		static constexpr int kMost = 45; // modules a side: version 7, more than an address with its key needs
		uint8_t size = 0;				 // 0: none
		uint8_t bits[(kMost * kMost + 7) / 8] = {};
		bool Dark(int x, int y) const { return bits[(y * size + x) / 8] >> ((y * size + x) % 8) & 1; }
		static QrCode Of(const std::string& text);
	};
	// Black on white with its quiet zone, whatever the theme is: a camera has to read it.
	void DrawQrCode(ImDrawList* dl, const Rect& square, const QrCode& code, float alpha = 1.f);

	struct PhonePadInfo
	{
		bool on = false;	// the setting
		std::string link;	// what the QR code holds; "" while no phone could open it
		std::string status; // in words
	};

	class IPhonePad
	{
	public:
		virtual ~IPhonePad() = default;
		virtual PhonePadInfo Info() = 0;
		virtual void SetOn(bool on) = 0;
		virtual void NewKey() = 0; // phones with the old code are let go
	};

	// The words of the page's rows, in Settings and in the In-Game Menu.
	extern const char* const kPhonePadLabel;
	extern const char* const kPhonePadHelp;
	extern const char* const kPhonePadScan;
	extern const char* const kPhonePadNewKey;
	extern const char* const kPhonePadNewKeyMade;

	class PhonePadUI
	{
	public:
		void Bind(IPhonePad* phone) { m_phone = phone; }
		void Open();
		bool Active() const { return m_open; }
		const char* State() const { return m_info.link.empty() ? "" : m_info.status.c_str(); } // a phone is there, or not yet
		void Close() { m_open = false; }
		// Cross or Circle hides the code, Square turns Phone GamePad off as well, Triangle makes a new key.
		void Input(const NavFrame& in, float dt);
		// Inside the opened row: from `y0` to `y1` between `x0` and `x1` of the 1080p layout.
		void Draw(Ctx& ctx, Theme& theme, float x0, float y0, float x1, float y1);

	private:
		void Look();
		IPhonePad* m_phone = nullptr;
		bool m_open = false;
		float m_looked = 0.f;
		bool m_newKey = false; // made since the page was opened
		PhonePadInfo m_info;
		QrCode m_code;
		std::string m_codeOf;
	};
}
