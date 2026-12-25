// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Phone GamePad's page (Settings > Controls, and the In-Game Menu's): on or off, the QR code a phone's
// camera opens the GamePad's screen with, whether a phone is there, and a new key. In Settings it is drawn over the
// launcher; the In-Game Menu shows the same as a page of its own. IPhonePad does the work (frontend/PhoneServices,
// a made-up one in the PC preview).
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
	extern const char* const kPhonePadNewKeyHelp;
	extern const char* const kPhonePadNewKeyMade;

	class PhonePadUI
	{
	public:
		void Bind(IPhonePad* phone) { m_phone = phone; }
		void Open();
		bool Active() const { return m_open; }
		void Input(const NavFrame& in, float dt);
		void Draw(Ctx& ctx, Theme& theme);

	private:
		void Look();
		IPhonePad* m_phone = nullptr;
		bool m_open = false;
		int m_focus = 0; // 0 the switch, 1 a new key
		float m_looked = 0.f;
		bool m_newKey = false; // made since the page was opened
		PhonePadInfo m_info;
		QrCode m_code;
		std::string m_codeOf;
	};
}
