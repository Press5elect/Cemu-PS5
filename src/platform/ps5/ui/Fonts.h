// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher's fonts.
//
// M PLUS 1 (SIL OFL 1.1; ps5/resources/fonts, packaged at <title>/resources/fonts) in three weights, baked
// into an ImGui font atlas at the sizes the layout uses, multiplied by the output scale, so text is
// sharp at 1080p and 2160p alike (ImGui 1.89 bakes a font per size). If a file is missing, Cemu's own
// embedded Lato (src/resource/CafeDefaultFont.cpp, SIL OFL 1.1) is used for every weight.
//
// The atlas is the renderer's: on the console (F-M3) the launcher adds its fonts to the atlas of Cemu's
// renderer (Renderer::Initialize makes it) before the font texture is made; the PC preview adds them to
// its own. The sizes are baked once at start-up: a new size later would cost the renderer a font
// texture rebuild and a GPU wait (imgui_extension.cpp ImGui_PrecacheFonts), so none are added at run time.
#pragma once

#include "imgui.h"

#include <cstdint>
#include <string>
#include <vector>

namespace ps5::ui
{
	enum class Weight
	{
		Regular,
		SemiBold,
		Bold,
	};

	// The characters a font is made with: those the interface writes and the usual ones of names (European
	// letters, the trade mark and copyright signs), then every other character of `names`, as ImGui's ranges.
	struct Characters
	{
		std::vector<ImWchar> ranges;	// ends with 0
		std::vector<ImWchar> namesOnly; // the others of the names, ends with 0; {0} when there are none
	};
	Characters CharactersFor(const std::vector<std::string>& names);

	class Fonts
	{
	public:
		// The fallback font's bytes (TTF), asked for only if an M PLUS 1 file is missing.
		using FallbackFn = bool (*)(std::vector<uint8_t>& out);

		// Adds the fonts to `atlas` for output scale `scale`. Returns false if no font could be loaded at
		// all (then ImGui's built-in font is used). `names`: the games' names and publishers; a character of
		// theirs that the interface's fonts do not have (a Japanese name) comes from `namesFont`, a TTF file.
		bool Build(ImFontAtlas* atlas, const std::string& fontFolder, float scale, FallbackFn fallback,
				   const std::vector<std::string>& names = {}, const std::string& namesFont = {});

		// Two fonts another atlas holds (a game's overlay), for every weight, instead of Build.
		void Use(ImFont* text, float textSize, ImFont* large, float largeSize)
		{
			m_baked.clear();
			for (const Weight weight : {Weight::Regular, Weight::SemiBold, Weight::Bold})
			{
				m_baked.push_back({weight, textSize, text});
				m_baked.push_back({weight, largeSize, large});
			}
		}

		// The baked font nearest to `logicalSize` in `weight`; draw it at logicalSize * scale.
		ImFont* Get(Weight weight, float logicalSize) const;
		bool UsingFallback() const { return m_fallback; }
		const char* Describe() const { return m_description; }

	private:
		struct Baked
		{
			Weight weight;
			float logicalSize;
			ImFont* font;
		};
		std::vector<std::vector<uint8_t>> m_files; // kept alive: the atlas does not own them
		std::vector<uint8_t> m_buttons[2]; // PS5Buttons.ttf, kept alive too
		std::vector<Baked> m_baked;
		Characters m_characters; // kept alive, as the files
		bool m_fallback = false;
		char m_description[128] = "none";
	};
}
