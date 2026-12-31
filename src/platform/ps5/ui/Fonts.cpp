// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher's fonts (Fonts.h).

#include "ui/Fonts.h"
#include "ui/Icons.h"
#include "ui/Image.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

namespace ps5::ui
{
	namespace
	{
		// Basic Latin, Latin-1, Latin Extended-A (names in European languages), General Punctuation (the
		// ellipsis, bullet, dashes and quotes the interface writes), superscripts, currencies, Letterlike Symbols
		// (the trade mark sign). make-fonts.sh cuts M PLUS 1 to the same.
		const ImWchar kRanges[] = {0x0020, 0x017F, 0x2000, 0x209F, 0x20A0, 0x20CF, 0x2100, 0x214F, 0};

		struct Wanted
		{
			Weight weight;
			float sizes[8];
		};
		// The sizes the layout uses (Theme.h Metrics), per weight; 0 ends a list.
		const Wanted kWanted[] = {
			{Weight::Regular, {18.f, 22.f, 26.f, 28.f, 0, 0, 0, 0}},
			{Weight::SemiBold, {18.f, 22.f, 26.f, 28.f, 30.f, 38.f, 44.f, 0}},
			{Weight::Bold, {18.f, 22.f, 26.f, 30.f, 38.f, 44.f, 0, 0}},
		};
		// M PLUS 1: the letters nearest to the console's among free fonts
		const char* const kFiles[] = {"MPLUS1-Regular.ttf", "MPLUS1-Medium.ttf", "MPLUS1-Bold.ttf"};
		// Home's large sizes (the bubble, "Start"), per weight
		constexpr float kHomeSizes[] = {0.f, 72.f, 48.f};
	}

	Characters CharactersFor(const std::vector<std::string>& names)
	{
		Characters out;
		out.ranges.assign(std::begin(kRanges), std::end(kRanges) - 1);
		std::vector<ImWchar> others;
		for (const std::string& name : names)
		{
			const auto* c = reinterpret_cast<const unsigned char*>(name.c_str());
			while (*c)
			{
				// one UTF-8 character; a broken one is passed over
				const int more = *c < 0x80 ? 0 : (*c & 0xE0) == 0xC0 ? 1 : (*c & 0xF0) == 0xE0 ? 2 : (*c & 0xF8) == 0xF0 ? 3 : -1;
				uint32_t code = more <= 0 ? *c : *c & (0x3Fu >> more);
				++c;
				for (int i = 0; i < more; ++i, ++c)
				{
					if ((*c & 0xC0) != 0x80)
					{
						code = 0;
						break;
					}
					code = (code << 6) | (*c & 0x3Fu);
				}
				if (more < 0 || code < 0x20 || code > 0xFFFF)
					continue;
				bool known = false;
				for (size_t i = 0; kRanges[i]; i += 2)
					known = known || (code >= kRanges[i] && code <= kRanges[i + 1]);
				if (!known)
					others.push_back(static_cast<ImWchar>(code));
			}
		}
		std::sort(others.begin(), others.end());
		others.erase(std::unique(others.begin(), others.end()), others.end());
		for (const ImWchar code : others)
		{
			out.ranges.insert(out.ranges.end(), 2, code);
			out.namesOnly.insert(out.namesOnly.end(), 2, code);
		}
		out.ranges.push_back(0);
		out.namesOnly.push_back(0);
		return out;
	}

	bool Fonts::Build(ImFontAtlas* atlas, const std::string& fontFolder, float scale, FallbackFn fallback,
					  const std::vector<std::string>& names, const std::string& namesFont)
	{
		m_characters = CharactersFor(names);
		std::vector<uint8_t> namesFile;
		if (m_characters.namesOnly.size() > 1 && !namesFont.empty())
			LoadFile(namesFont, namesFile);
		LoadFile(fontFolder + "/PS5Buttons.ttf", m_buttons[0]);
		LoadFile(fontFolder + "/WiiUButtons.ttf", m_buttons[1]);
		// After each font: the controllers' buttons, and the names' characters it does not have itself
		const auto addNames = [&](float pixels) {
			for (int i = 0; i < 2; ++i)
			{
				if (m_buttons[i].empty())
					continue;
				ImFontConfig config;
				config.FontDataOwnedByAtlas = false;
				config.MergeMode = true;
				config.GlyphOffset.y = pixels * kGlyphDrop;
				atlas->AddFontFromMemoryTTF(m_buttons[i].data(), static_cast<int>(m_buttons[i].size()), pixels * kGlyphInText, &config, i ? kWiiUGlyphRange : kGlyphRange);
			}
			if (namesFile.empty())
				return;
			ImFontConfig config;
			config.FontDataOwnedByAtlas = false;
			config.MergeMode = true;
			config.OversampleH = 2;
			config.OversampleV = 1;
			atlas->AddFontFromMemoryTTF(namesFile.data(), static_cast<int>(namesFile.size()), pixels, &config, m_characters.namesOnly.data());
		};
		m_files.clear();
		m_baked.clear();
		m_fallback = false;
		m_files.resize(3);
		bool all = true;
		for (int i = 0; i < 3; ++i)
		{
			if (!LoadFile(fontFolder + "/" + kFiles[i], m_files[i]))
				all = false;
		}
		if (!all)
		{
			m_files.assign(1, {});
			if (!fallback || !fallback(m_files[0]) || m_files[0].empty())
			{
				m_files.clear();
				std::snprintf(m_description, sizeof(m_description), "ImGui's built-in font (no M PLUS 1, no fallback)");
				return false;
			}
			m_fallback = true;
		}
		for (const Wanted& wanted : kWanted)
		{
			std::vector<uint8_t>& file = m_files[m_fallback ? 0 : static_cast<size_t>(wanted.weight)];
			const auto add = [&](float size) {
				ImFontConfig config;
				config.FontDataOwnedByAtlas = false;
				config.OversampleH = 2;
				config.OversampleV = 1;
				std::snprintf(config.Name, sizeof(config.Name), "%s %.0f", kFiles[static_cast<int>(wanted.weight)], size);
				if (ImFont* font = atlas->AddFontFromMemoryTTF(file.data(), static_cast<int>(file.size()), std::round(size * scale), &config, m_characters.ranges.data()))
				{
					m_baked.push_back({wanted.weight, size, font});
					addNames(std::round(size * scale));
				}
			};
			for (float size : wanted.sizes)
				if (size > 0)
					add(size);
			if (const float large = kHomeSizes[static_cast<int>(wanted.weight)]; large > 0)
				add(large);
		}
		std::snprintf(m_description, sizeof(m_description), "%s, %zu sizes at scale %.3g; %zu more characters for the games' names%s",
					  m_fallback ? "Lato (Cemu's embedded font; M PLUS 1 missing)" : "M PLUS 1 Regular/Medium/Bold", m_baked.size(), scale,
					  m_characters.namesOnly.size() / 2, m_characters.namesOnly.size() > 1 && namesFile.empty() ? " (their font is missing)" : "");
		if (!namesFile.empty())
			m_files.push_back(std::move(namesFile)); // the bytes stay where they are
		return !m_baked.empty();
	}

	ImFont* Fonts::Get(Weight weight, float logicalSize) const
	{
		ImFont* best = nullptr;
		float bestDistance = std::numeric_limits<float>::max();
		for (const Baked& baked : m_baked)
		{
			// Same weight first; a size above the asked one is preferred to one below (downscaled text
			// stays sharp).
			float distance = std::fabs(baked.logicalSize - logicalSize) + (baked.logicalSize < logicalSize ? 0.5f : 0.f);
			if (baked.weight != weight)
				distance += 1000.f;
			if (distance < bestDistance)
			{
				bestDistance = distance;
				best = baked.font;
			}
		}
		if (!best)
			best = ImGui::GetIO().Fonts->Fonts.Size > 0 ? ImGui::GetIO().Fonts->Fonts[0] : nullptr;
		return best;
	}
}
