// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher's draw kit (DrawKit.h).

#include "ui/DrawKit.h"
#include "ui/Icons.h"
#include "ui/Image.h"
#include "ui/Theme.h"

#include "imgui_internal.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <string>

namespace ps5::ui::kit
{
	namespace
	{
		constexpr float kPi = 3.14159265358979f;
		constexpr int kArcSegments = 7; // points per corner arc: 8 (enough for soft edges)
		constexpr int kCornerPoints = kArcSegments + 1;
		constexpr int kRingPoints = kCornerPoints * 4;

		// Unit directions of a rounded rectangle's outline, clockwise from the top-left corner's start,
		// and the corner centre each belongs to (0..3: top-left, top-right, bottom-right, bottom-left).
		struct Outline
		{
			ImVec2 dir[kRingPoints];
			ImVec2 centre[kRingPoints];
		};

		void MakeOutline(const Rect& r, float radius, Outline& o)
		{
			const ImVec2 centres[4] = {ImVec2(r.x0 + radius, r.y0 + radius), ImVec2(r.x1 - radius, r.y0 + radius),
									   ImVec2(r.x1 - radius, r.y1 - radius), ImVec2(r.x0 + radius, r.y1 - radius)};
			const float starts[4] = {kPi, kPi * 1.5f, 0.f, kPi * 0.5f};
			int n = 0;
			for (int c = 0; c < 4; ++c)
			{
				for (int i = 0; i < kCornerPoints; ++i)
				{
					const float a = starts[c] + (kPi * 0.5f) * static_cast<float>(i) / kArcSegments;
					o.dir[n] = ImVec2(std::cos(a), std::sin(a));
					o.centre[n] = centres[c];
					++n;
				}
			}
		}

		// Rings at outline offsets `offsets[k]` (from the rounded edge; negative is inside) with alpha
		// factors `alphas[k]`; optionally the inside of ring 0 filled.
		void Rings(ImDrawList* dl, const Rect& r, float radius, const float* offsets, const float* alphas, int rings, ImU32 colour,
				   bool fill)
		{
			radius = std::max(0.f, std::min(radius, std::min(r.W(), r.H()) * 0.5f));
			Outline o;
			MakeOutline(r, radius, o);
			const ImVec2 uv = dl->_Data->TexUvWhitePixel;
			const int vtxCount = rings * kRingPoints;
			const int idxCount = (rings - 1) * kRingPoints * 6 + (fill ? (kRingPoints - 2) * 3 : 0);
			dl->PrimReserve(idxCount, vtxCount);
			const ImDrawIdx base = static_cast<ImDrawIdx>(dl->_VtxCurrentIdx);
			for (int k = 0; k < rings; ++k)
			{
				const float d = std::max(-radius, offsets[k]);
				const ImU32 c = Fade(colour, alphas[k]);
				for (int i = 0; i < kRingPoints; ++i)
				{
					const ImVec2 p(o.centre[i].x + o.dir[i].x * (radius + d), o.centre[i].y + o.dir[i].y * (radius + d));
					dl->PrimWriteVtx(p, uv, c);
				}
			}
			for (int k = 0; k + 1 < rings; ++k)
			{
				const ImDrawIdx a = static_cast<ImDrawIdx>(base + k * kRingPoints);
				const ImDrawIdx b = static_cast<ImDrawIdx>(base + (k + 1) * kRingPoints);
				for (int i = 0; i < kRingPoints; ++i)
				{
					const int j = (i + 1) % kRingPoints;
					dl->PrimWriteIdx(static_cast<ImDrawIdx>(a + i));
					dl->PrimWriteIdx(static_cast<ImDrawIdx>(b + i));
					dl->PrimWriteIdx(static_cast<ImDrawIdx>(b + j));
					dl->PrimWriteIdx(static_cast<ImDrawIdx>(a + i));
					dl->PrimWriteIdx(static_cast<ImDrawIdx>(b + j));
					dl->PrimWriteIdx(static_cast<ImDrawIdx>(a + j));
				}
			}
			if (fill)
			{
				for (int i = 1; i + 1 < kRingPoints; ++i)
				{
					dl->PrimWriteIdx(base);
					dl->PrimWriteIdx(static_cast<ImDrawIdx>(base + i));
					dl->PrimWriteIdx(static_cast<ImDrawIdx>(base + i + 1));
				}
			}
		}

		const char* NextUtf8(const char* s)
		{
			const unsigned char c = static_cast<unsigned char>(*s);
			if (c < 0x80)
				return s + 1;
			int n = (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 1;
			while (n-- > 0 && *s)
				++s;
			return s;
		}
	}

	void RoundedRect(ImDrawList* dl, const Rect& r, float radius, ImU32 colour)
	{
		dl->AddRectFilled(r.Min(), r.Max(), colour, radius);
	}

	void RoundedRectOutline(ImDrawList* dl, const Rect& r, float radius, ImU32 colour, float thickness)
	{
		// ImGui strokes on the path: inset by half the width so the outline stays inside `r`.
		const float h = thickness * 0.5f;
		dl->AddRect(ImVec2(r.x0 + h, r.y0 + h), ImVec2(r.x1 - h, r.y1 - h), colour, std::max(0.f, radius - h), 0, thickness);
	}

	void GradientRect(ImDrawList* dl, const Rect& r, float radius, ImU32 from, ImU32 to, bool horizontal)
	{
		const int start = dl->VtxBuffer.Size;
		dl->AddRectFilled(r.Min(), r.Max(), IM_COL32_WHITE, radius);
		const int end = dl->VtxBuffer.Size;
		const ImVec2 p0 = r.Min();
		const ImVec2 p1 = horizontal ? ImVec2(r.x1, r.y0) : ImVec2(r.x0, r.y1);
		ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, start, end, p0, p1, from, to);
		// KeepAlpha keeps the white's alpha (the fringe): carry the colours' own alpha too.
		const float alpha = static_cast<float>((from >> IM_COL32_A_SHIFT) & 0xff) / 255.f;
		if (alpha < 1.f)
		{
			for (int i = start; i < end; ++i)
				dl->VtxBuffer[i].col = Fade(dl->VtxBuffer[i].col, alpha);
		}
	}

	void SoftShadow(ImDrawList* dl, const Rect& r, float radius, float blur, ImU32 colour, bool fillInside)
	{
		// A smooth fall-off in four rings (close to a Gaussian's integral).
		if (fillInside)
		{
			const float offsets[5] = {-blur * 0.5f, -blur * 0.15f, blur * 0.2f, blur * 0.55f, blur};
			const float alphas[5] = {1.f, 0.78f, 0.42f, 0.13f, 0.f};
			Rings(dl, r, radius, offsets, alphas, 5, colour, true);
		}
		else
		{
			const float offsets[4] = {0.f, blur * 0.3f, blur * 0.62f, blur};
			const float alphas[4] = {0.62f, 0.32f, 0.1f, 0.f};
			Rings(dl, r, radius, offsets, alphas, 4, colour, false);
		}
	}

	void Glow(ImDrawList* dl, const Rect& r, float radius, float size, ImU32 colour)
	{
		const float offsets[4] = {0.f, size * 0.25f, size * 0.6f, size};
		const float alphas[4] = {0.75f, 0.38f, 0.12f, 0.f};
		Rings(dl, r, radius, offsets, alphas, 4, colour, false);
	}

	Rect FitInside(const Rect& r, float w, float h)
	{
		if (w <= 0 || h <= 0)
			return r;
		const float s = std::min(r.W() / w, r.H() / h);
		const float fw = w * s, fh = h * s;
		const float x = r.x0 + (r.W() - fw) * 0.5f, y = r.y0 + (r.H() - fh) * 0.5f;
		return Rect(x, y, x + fw, y + fh);
	}

	void RoundedImage(ImDrawList* dl, const Texture& texture, const Rect& r, float radius, ImU32 tint, bool cover)
	{
		if (!texture.Valid())
			return;
		ImVec2 uv0(0, 0), uv1(1, 1);
		Rect target = r;
		const float ta = static_cast<float>(texture.width) / std::max(1, texture.height);
		const float ra = r.W() / std::max(1.f, r.H());
		if (cover)
		{
			if (ta > ra) // wider than the slot: crop the sides
			{
				const float keep = ra / ta;
				uv0.x = (1.f - keep) * 0.5f;
				uv1.x = 1.f - uv0.x;
			}
			else if (ta < ra)
			{
				const float keep = ta / ra;
				uv0.y = (1.f - keep) * 0.5f;
				uv1.y = 1.f - uv0.y;
			}
		}
		else
		{
			target = FitInside(r, static_cast<float>(texture.width), static_cast<float>(texture.height));
		}
		dl->AddImageRounded(texture.id, target.Min(), target.Max(), uv0, uv1, tint, radius);
	}

	namespace
	{
		std::atomic<bool> s_wiiU{false};
		// the ones WiiUButtons.ttf has
		constexpr uint64_t Bit(Glyph glyph) { return uint64_t{1} << static_cast<int>(glyph); }
		constexpr uint64_t kOnWiiU = Bit(Glyph::Cross) | Bit(Glyph::Circle) | Bit(Glyph::Square) | Bit(Glyph::Triangle) | Bit(Glyph::DPad) | Bit(Glyph::Options) |
											Bit(Glyph::L1) | Bit(Glyph::R1) | Bit(Glyph::L2) | Bit(Glyph::R2) | Bit(Glyph::LeftStick) | Bit(Glyph::RightStick) |
											Bit(Glyph::L3) | Bit(Glyph::R3) | Bit(Glyph::Create);

		// A text with the buttons that are shown now (ButtonText.h) as the font has them. Nearly every text has none and is
		// taken as it is.
		struct Shown
		{
			const char *text, *end;
			Shown(const char* from, const char* to) : text(from), end(to ? to : from + std::strlen(from))
			{
				const bool wiiU = s_wiiU.load(std::memory_order_relaxed);
				for (const char* s = text; (s = static_cast<const char*>(std::memchr(s, 0xEE, static_cast<size_t>(end - s)))) != nullptr && end - s >= 3; s += 3)
				{
					const int button = static_cast<unsigned char>(s[2]) - 0x80;
					const char page = s[1] == '\x82' || (s[1] == '\x80' && !(wiiU && kOnWiiU >> button & 1)) ? '\x80' : s[1] == '\x80' ? '\x81' : s[1];
					if (page == s[1])
						continue;
					if (m_own.empty())
					{
						m_own.assign(text, end);
						s = m_own.data() + (s - text);
						text = m_own.data();
						end = text + m_own.size();
					}
					m_own[static_cast<size_t>(s - text) + 1] = page;
				}
			}
			Shown(const Shown&) = delete;

		private:
			std::string m_own;
		};
	}
	void ShowWiiUButtons(bool on) { s_wiiU.store(on, std::memory_order_relaxed); }
	bool WiiUButtons() { return s_wiiU.load(std::memory_order_relaxed); }

	ImVec2 TextSize(ImFont* font, float size, const char* text, const char* end)
	{
		const Shown shown(text, end);
		return font->CalcTextSizeA(size, 1e9f, 0.f, shown.text, shown.end);
	}

	void Text(ImDrawList* dl, ImFont* font, float size, ImVec2 pos, ImU32 colour, const char* text, const char* end)
	{
		const Shown shown(text, end);
		dl->AddText(font, size, ImVec2(std::floor(pos.x + 0.5f), std::floor(pos.y + 0.5f)), colour, shown.text, shown.end);
	}

	void TextEllipsis(ImDrawList* dl, ImFont* font, float size, ImVec2 pos, float maxWidth, ImU32 colour, const char* text)
	{
		const float full = TextSize(font, size, text).x;
		if (full <= maxWidth)
		{
			Text(dl, font, size, pos, colour, text);
			return;
		}
		static const char kEllipsis[] = "\xE2\x80\xA6"; // U+2026
		const float ellipsis = TextSize(font, size, kEllipsis).x;
		const char* cut = text;
		const char* s = text;
		while (*s)
		{
			const char* next = NextUtf8(s);
			if (TextSize(font, size, text, next).x + ellipsis > maxWidth)
				break;
			cut = next;
			s = next;
		}
		// No space before the ellipsis.
		while (cut > text && cut[-1] == ' ')
			--cut;
		Text(dl, font, size, pos, colour, text, cut);
		const float w = TextSize(font, size, text, cut).x;
		Text(dl, font, size, ImVec2(pos.x + w, pos.y), colour, kEllipsis);
	}

	void TextCentred(ImDrawList* dl, ImFont* font, float size, ImVec2 centre, ImU32 colour, const char* text)
	{
		const ImVec2 s = TextSize(font, size, text);
		Text(dl, font, size, ImVec2(centre.x - s.x * 0.5f, centre.y - s.y * 0.5f), colour, text);
	}

	float TextWrapped(ImDrawList* dl, ImFont* font, float size, ImVec2 pos, float width, ImU32 colour, const char* text)
	{
		const Shown shown(text, nullptr);
		dl->AddText(font, size, ImVec2(std::floor(pos.x), std::floor(pos.y)), colour, shown.text, shown.end, width);
		return font->CalcTextSizeA(size, 1e9f, width, shown.text, shown.end).y;
	}

	float WrappedHeight(ImFont* font, float size, float width, const char* text)
	{
		const Shown shown(text, nullptr);
		return font->CalcTextSizeA(size, 1e9f, width, shown.text, shown.end).y;
	}
}
