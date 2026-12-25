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
	const char* const kPhonePadNewKeyHelp = "Changes the code, so that a phone which has the old one cannot connect any more.";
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
		if (!m_info.on)
			m_focus = 0;
	}

	void PhonePadUI::Open()
	{
		if (!m_phone)
			return;
		m_open = true;
		m_focus = 0;
		m_newKey = false;
		Look();
	}

	void PhonePadUI::Input(const NavFrame& in, float dt)
	{
		if (!m_open)
			return;
		m_looked += dt;
		if (in.Pressed(kCircle))
			m_open = false;
		else if ((in.Repeat(kUp) || in.Repeat(kDown)) && m_info.on)
			m_focus ^= 1;
		else if (m_focus == 0 && (in.Pressed(kCross) || in.Pressed(kLeft) || in.Pressed(kRight)))
		{
			m_phone->SetOn(!m_info.on);
			m_newKey = false;
			Look();
		}
		else if (m_focus == 1 && in.Pressed(kCross))
		{
			m_phone->NewKey();
			m_newKey = true;
			Look();
		}
		else if (m_looked > 0.5f)
			Look(); // a phone came or went
	}

	void PhonePadUI::Draw(Ctx& ctx, Theme& theme)
	{
		if (!m_open)
			return;
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		ImFont* regular = ctx.F(Weight::Regular, theme.m.fontBody);
		ImFont* small = ctx.F(Weight::Regular, theme.m.fontSmall);
		const float size = theme.S(theme.m.fontBody), smallSize = theme.S(theme.m.fontSmall);
		dl->AddRectFilled(ImVec2(0, 0), ImVec2(theme.OutputW(), theme.OutputH()), p.dim);
		constexpr float x0 = 330.f, y0 = 190.f, x1 = 1590.f, y1 = 850.f, left = x0 + 50.f, leftW = 620.f, codeSize = 440.f;
		const float codeX = x1 - 50.f - codeSize, codeY = y0 + 126.f;
		widget::Dialog(ctx, x0, y0, x1, y1, kPhonePadLabel);

		const float rows = codeY;
		const Rect toggle = ctx.R(left, rows, left + leftW, rows + 70.f);
		widget::ActionRow(ctx, toggle, Icon::Gamepad, kPhonePadLabel, true, m_focus == 0 ? 1.f : 0.f);
		const char* value = m_info.on ? "Enabled" : "Disabled";
		const ImVec2 vs = kit::TextSize(regular, size, value);
		kit::Text(dl, regular, size, ImVec2(toggle.x1 - theme.S(30.f) - vs.x, toggle.Centre().y - vs.y * 0.5f), m_info.on ? p.accentText : p.textSecondary, value);
		widget::ActionRow(ctx, ctx.R(left, rows + 84.f, left + leftW, rows + 154.f), Icon::Refresh, kPhonePadNewKey, m_info.on, m_focus == 1 ? 1.f : 0.f);
		kit::TextWrapped(dl, regular, size, theme.P(left, rows + 186.f), theme.S(leftW), p.text, !m_code.size ? kPhonePadHelp : m_newKey ? kPhonePadNewKeyMade : kPhonePadScan);
		if (m_info.on)
		{
			kit::TextWrapped(dl, ctx.F(Weight::SemiBold, theme.m.fontBody), size, theme.P(left, rows + 290.f), theme.S(leftW), p.accentText, m_info.status.c_str());
			kit::TextWrapped(dl, small, smallSize, theme.P(left, rows + 350.f), theme.S(leftW), p.textSecondary, m_focus == 1 ? kPhonePadNewKeyHelp : m_code.size ? kPhonePadHelp : "");
		}
		const Rect code = ctx.R(codeX, codeY, codeX + codeSize, codeY + codeSize);
		if (m_code.size)
		{
			DrawQrCode(dl, code, m_code);
			const ImVec2 ls = kit::TextSize(small, smallSize * 0.82f, m_info.link.c_str());
			kit::TextEllipsis(dl, small, smallSize * 0.82f, ImVec2(std::max(code.x0, code.Centre().x - ls.x * 0.5f), code.y1 + theme.S(10.f)), code.W(), p.textSecondary, m_info.link.c_str());
		}
		else
			kit::RoundedRectOutline(dl, code, theme.S(18.f), p.hairline, theme.S(3.f));
		if (!m_code.size)
			DrawIcon(dl, Icon::Gamepad, code.Centre(), theme.S(150.f), p.disabled, p.panel);
		widget::CloseBar(ctx, 960.f, y1, Glyph::Circle, "Back");
	}
}
