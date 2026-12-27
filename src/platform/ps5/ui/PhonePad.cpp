// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Phone GamePad's page. See PhonePad.h.
#include "ui/PhonePad.h"

#include "qrcodegen.hpp"

#include <algorithm>
#include <cmath>

namespace ps5::ui
{
	const char* const kPhonePadLabel = "Phone GamePad";
	const char* const kPhonePadHelp =
		"Shows the GamePad's screen on a phone in the same network, and uses the phone's touch screen as the GamePad's. The TV keeps showing the TV's screen.";
	const char* const kPhonePadScan = "Scan the code with your phone's camera and open the link. Hold the phone sideways.";
	const char* const kPhonePadNewKey = "Make a New Key";
	const char* const kPhonePadNewKeyMade = "The old code no longer works. Scan this one.";

	QrCode QrCode::Of(const std::string& text)
	{
		QrCode code;
		if (text.empty())
			return code;
		const auto qr = qrcodegen::QrCode::encodeText(text.c_str(), qrcodegen::QrCode::Ecc::MEDIUM);
		if (qr.getSize() > kMost)
			return code;
		code.size = static_cast<uint8_t>(qr.getSize());
		for (int y = 0; y < code.size; ++y)
			for (int x = 0; x < code.size; ++x)
				if (qr.getModule(x, y))
					code.bits[(y * code.size + x) / 8] |= static_cast<uint8_t>(1u << ((y * code.size + x) % 8));
		return code;
	}

	void DrawQrCode(ImDrawList* dl, const Rect& square, const QrCode& code, float alpha)
	{
		if (!code.size)
			return;
		const ImU32 white = Rgb(0xFFFFFF, static_cast<uint8_t>(255.f * alpha)), black = Rgb(0x000000, static_cast<uint8_t>(255.f * alpha));
		kit::RoundedRect(dl, square, square.W() * 0.04f, white);
		// whole pixels a module, so no line shows between two; four modules of white around them
		const float module = std::max(1.f, std::floor(square.W() / static_cast<float>(code.size + 8)));
		const float x0 = std::floor(square.Centre().x - module * code.size * 0.5f), y0 = std::floor(square.Centre().y - module * code.size * 0.5f);
		const ImDrawListFlags flags = dl->Flags;
		dl->Flags &= ~ImDrawListFlags_AntiAliasedFill;
		for (int y = 0; y < code.size; ++y)
			for (int x = 0; x < code.size;)
			{
				int end = x;
				while (end < code.size && code.Dark(end, y))
					++end;
				if (end > x)
					dl->AddRectFilled(ImVec2(x0 + module * x, y0 + module * y), ImVec2(x0 + module * end, y0 + module * (y + 1)), black);
				x = end + 1;
			}
		dl->Flags = flags;
	}

	void PhonePadUI::Look()
	{
		m_looked = 0.f;
		m_info = m_phone->Info();
		if (m_info.link != m_codeOf)
		{
			m_codeOf = m_info.link;
			m_code = QrCode::Of(m_codeOf);
		}
	}

	void PhonePadUI::Open()
	{
		if (!m_phone)
			return;
		m_open = true;
		m_newKey = false;
		if (!m_phone->Info().on)
			m_phone->SetOn(true); // one press to the code; Square turns it off
		Look();
	}

	void PhonePadUI::Input(const NavFrame& in, float dt)
	{
		if (!m_open)
			return;
		m_looked += dt;
		if (in.Pressed(kCircle) || in.Pressed(kCross))
			m_open = false;
		else if (in.Pressed(kSquare))
		{
			m_phone->SetOn(false);
			m_open = false;
		}
		else if (in.Pressed(kTriangle))
		{
			m_phone->NewKey();
			m_newKey = true;
			Look();
		}
		else if (m_looked > 0.5f)
			Look(); // a phone came or went
	}

	void PhonePadUI::Draw(Ctx& ctx, Theme& theme, float x0, float y0, float x1, float y1)
	{
		if (!m_open)
			return;
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		constexpr float kText = 26.f, kLink = 20.f, kWords = 110.f; // under the code: the link, then two lines
		const float x = x0 + 28.f, w = x1 - x0 - 56.f, side = y1 - y0 - kWords - 30.f, mid = (x0 + x1) * 0.5f;
		ImFont* bold = ctx.F(Weight::SemiBold, kText);
		if (!m_code.size) // no phone could open it: why
		{
			kit::TextWrapped(dl, bold, theme.S(kText), theme.P(x, y0 + 10.f), theme.S(w), p.accentText, m_info.status.c_str());
			return;
		}
		DrawQrCode(dl, ctx.R(mid - side * 0.5f, y0, mid + side * 0.5f, y0 + side), m_code);
		ImFont* small = ctx.F(Weight::Regular, kLink);
		const float lw = kit::TextSize(small, theme.S(kLink), m_info.link.c_str()).x;
		kit::Text(dl, small, theme.S(kLink), ImVec2(theme.P(mid, 0).x - lw * 0.5f, theme.P(0, y0 + side + 8.f).y), p.textSecondary, m_info.link.c_str());
		kit::TextWrapped(dl, ctx.F(Weight::Regular, kText), theme.S(kText), theme.P(x, y0 + side + 48.f), theme.S(w), p.text, m_newKey ? kPhonePadNewKeyMade : kPhonePadScan);
	}
}
