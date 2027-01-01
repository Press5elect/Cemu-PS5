// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher on a PC: every screen drawn, pictured and walked through, with made-up titles.
//
// After Crux2's ps5/tests/bigpicture/preview.cpp (Press5elect, GPL-3.0-or-later): the launcher's code
// (src/platform/ps5/ui) is built unchanged with Cemu's own Dear ImGui (dependencies/imgui, 1.89.5), fed a
// folder of made-up test titles (make-test-titles.py, DirectoryLibrary), and ImGui's draw lists are
// rasterised in software (triangles, vertex colours, bilinear textures, the clip rectangles, alpha
// blending: what a GPU would do with them) into PNG pictures. This is a test tool, not part of the title.
//
//   preview shots RESOURCES TITLES OUT [WIDTHxHEIGHT [dark|blue|green|...]]   the screens, one PNG each
//   preview bench RESOURCES TITLES                       a frame's cost and heap allocations in a steady state
//
// RESOURCES is laid out as the title folder's resources/ (fonts/, ui/cemu-banner.png, ui/cemu-button.png).

#include "DirectoryLibrary.h"
#include "FakeControllerSettings.h"
#include "FakeFolderServices.h"
#include "FakeGraphicPacks.h"
#include "FakePhonePad.h"
#include "FakeMods.h"
#include "FakeSaves.h"
#include "FakeStates.h"
#include "FakeUpdates.h"
#include "FakeSystemUpdates.h"
#include "FakeShaderCaches.h"
#include "FakeInGameServices.h"
#include "XmlSettingsStore.h"

#include "input/RemotePointer.h"
#include "ui/Folders.h"
#include "ui/InGameMenu.h"
#include "ui/WiiUInGame.h"
#include "ui/OnScreenKeyboard.h"
#include "ui/Launcher.h"

#include "imgui.h"
#include "imgui_internal.h" // ImFontAtlasUpdateNewFrame

#include <png.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <new>
#include <set>
#include <string>
#include <vector>

// ---- heap allocations, counted while g_counting is set (operator new, and ImGui's allocator)
static bool g_counting = false;
static unsigned long long g_allocations = 0;

void* operator new(std::size_t size)
{
	if (g_counting)
		g_allocations++;
	void* p = std::malloc(size ? size : 1);
	if (!p)
		throw std::bad_alloc();
	return p;
}
void* operator new[](std::size_t size)
{
	return operator new(size);
}
void operator delete(void* p) noexcept
{
	std::free(p);
}
void operator delete[](void* p) noexcept
{
	std::free(p);
}
void operator delete(void* p, std::size_t) noexcept
{
	std::free(p);
}
void operator delete[](void* p, std::size_t) noexcept
{
	std::free(p);
}

static void* ImAlloc(size_t size, void*)
{
	if (g_counting)
		g_allocations++;
	return std::malloc(size);
}
static void ImFree(void* p, void*)
{
	std::free(p);
}

// Cemu's embedded Lato (src/resource/CafeDefaultFont.cpp), the launcher's fallback font.
using uint8 = uint8_t;
using sint32 = int32_t;
uint8* extractCafeDefaultFont(sint32* size);

namespace
{
	using namespace ps5::ui;

	// ---------------------------------------------------------------- textures on the CPU

	struct Pixels
	{
		int width = 0, height = 0;
		std::vector<uint8_t> rgba;
	};

	std::set<const Pixels*> g_live;

	class CpuTextures final : public ITextureHost
	{
	public:
		Texture Create(const Image& image) override
		{
			auto* p = new Pixels{image.width, image.height, image.rgba};
			g_live.insert(p);
			++created;
			return Texture{static_cast<ImTextureID>(p), image.width, image.height};
		}
		void Destroy(const Texture& texture) override
		{
			auto* p = static_cast<Pixels*>(texture.id);
			g_live.erase(p);
			delete p;
			++destroyed;
		}
		unsigned created = 0, destroyed = 0;
	};

	struct Frame
	{
		int width, height;
		std::vector<float> rgb;
		Frame(int w, int h) : width(w), height(h), rgb(static_cast<size_t>(w) * h * 3, 0.f) {}
	};

	unsigned g_badTextures = 0;

	inline void Sample(const Pixels& t, float u, float v, float out[4])
	{
		const float x = std::clamp(u, 0.f, 1.f) * t.width - 0.5f, y = std::clamp(v, 0.f, 1.f) * t.height - 0.5f;
		const int x0 = std::clamp(static_cast<int>(std::floor(x)), 0, t.width - 1), y0 = std::clamp(static_cast<int>(std::floor(y)), 0, t.height - 1);
		const int x1 = std::min(x0 + 1, t.width - 1), y1 = std::min(y0 + 1, t.height - 1);
		const float fx = std::clamp(x - x0, 0.f, 1.f), fy = std::clamp(y - y0, 0.f, 1.f);
		const uint8_t* a = &t.rgba[(static_cast<size_t>(y0) * t.width + x0) * 4];
		const uint8_t* b = &t.rgba[(static_cast<size_t>(y0) * t.width + x1) * 4];
		const uint8_t* c = &t.rgba[(static_cast<size_t>(y1) * t.width + x0) * 4];
		const uint8_t* d = &t.rgba[(static_cast<size_t>(y1) * t.width + x1) * 4];
		for (int i = 0; i < 4; i++)
			out[i] = (a[i] * (1 - fx) + b[i] * fx) * (1 - fy) + (c[i] * (1 - fx) + d[i] * fx) * fy;
	}

	// What ImGui hands over, drawn (after Crux2's preview.cpp rasterise(), for ImGui 1.89's draw data).
	void Rasterise(ImDrawData* data, Frame& frame)
	{
		for (int l = 0; l < data->CmdListsCount; ++l)
		{
			const ImDrawList* list = data->CmdLists[l];
			const ImDrawVert* vtx = list->VtxBuffer.Data;
			const ImDrawIdx* idx = list->IdxBuffer.Data;
			for (const ImDrawCmd& cmd : list->CmdBuffer)
			{
				if (cmd.UserCallback)
					continue;
				const auto* tex = static_cast<const Pixels*>(cmd.GetTexID());
				if (!tex || !g_live.count(tex))
				{
					++g_badTextures;
					continue;
				}
				const int cx0 = std::max(0, static_cast<int>(cmd.ClipRect.x)), cy0 = std::max(0, static_cast<int>(cmd.ClipRect.y));
				const int cx1 = std::min(frame.width, static_cast<int>(std::ceil(cmd.ClipRect.z)));
				const int cy1 = std::min(frame.height, static_cast<int>(std::ceil(cmd.ClipRect.w)));
				for (unsigned e = 0; e + 2 < cmd.ElemCount; e += 3)
				{
					const ImDrawVert& a = vtx[idx[cmd.IdxOffset + e] + cmd.VtxOffset];
					const ImDrawVert& b = vtx[idx[cmd.IdxOffset + e + 1] + cmd.VtxOffset];
					const ImDrawVert& c = vtx[idx[cmd.IdxOffset + e + 2] + cmd.VtxOffset];
					const float area = (b.pos.x - a.pos.x) * (c.pos.y - a.pos.y) - (b.pos.y - a.pos.y) * (c.pos.x - a.pos.x);
					if (area == 0)
						continue;
					const int x0 = std::max(cx0, static_cast<int>(std::floor(std::min({a.pos.x, b.pos.x, c.pos.x}))));
					const int x1 = std::min(cx1, static_cast<int>(std::ceil(std::max({a.pos.x, b.pos.x, c.pos.x}))));
					const int y0 = std::max(cy0, static_cast<int>(std::floor(std::min({a.pos.y, b.pos.y, c.pos.y}))));
					const int y1 = std::min(cy1, static_cast<int>(std::ceil(std::max({a.pos.y, b.pos.y, c.pos.y}))));
					if (x0 >= x1 || y0 >= y1)
						continue;
					const bool flatUv = a.uv.x == b.uv.x && a.uv.x == c.uv.x && a.uv.y == b.uv.y && a.uv.y == c.uv.y;
					float flat[4] = {255, 255, 255, 255};
					if (flatUv)
						Sample(*tex, a.uv.x, a.uv.y, flat);
					const ImU32 cols[3] = {a.col, b.col, c.col};
					float col[3][4];
					for (int k = 0; k < 3; k++)
					{
						col[k][0] = static_cast<float>((cols[k] >> IM_COL32_R_SHIFT) & 0xff);
						col[k][1] = static_cast<float>((cols[k] >> IM_COL32_G_SHIFT) & 0xff);
						col[k][2] = static_cast<float>((cols[k] >> IM_COL32_B_SHIFT) & 0xff);
						col[k][3] = static_cast<float>((cols[k] >> IM_COL32_A_SHIFT) & 0xff);
					}
					const float inv = 1.f / area;
					for (int y = y0; y < y1; y++)
					{
						const float py = y + 0.5f;
						float* out = frame.rgb.data() + (static_cast<size_t>(y) * frame.width + x0) * 3;
						for (int x = x0; x < x1; x++, out += 3)
						{
							const float px = x + 0.5f;
							const float w0 = ((b.pos.x - px) * (c.pos.y - py) - (b.pos.y - py) * (c.pos.x - px)) * inv;
							const float w1 = ((c.pos.x - px) * (a.pos.y - py) - (c.pos.y - py) * (a.pos.x - px)) * inv;
							const float w2 = 1.f - w0 - w1;
							if (w0 < 0 || w1 < 0 || w2 < 0)
								continue;
							float t[4];
							if (flatUv)
								std::memcpy(t, flat, sizeof(t));
							else
								Sample(*tex, a.uv.x * w0 + b.uv.x * w1 + c.uv.x * w2, a.uv.y * w0 + b.uv.y * w1 + c.uv.y * w2, t);
							const float alpha = (col[0][3] * w0 + col[1][3] * w1 + col[2][3] * w2) * t[3] / (255.f * 255.f);
							if (alpha <= 0.001f)
								continue;
							for (int k = 0; k < 3; k++)
							{
								const float src = (col[0][k] * w0 + col[1][k] * w1 + col[2][k] * w2) * t[k] / 255.f;
								out[k] = src * alpha + out[k] * (1 - alpha);
							}
						}
					}
				}
			}
		}
	}

	bool WritePng(const std::string& path, const Frame& frame)
	{
		FILE* f = std::fopen(path.c_str(), "wb");
		if (!f)
			return false;
		png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
		png_infop info = png_create_info_struct(png);
		if (setjmp(png_jmpbuf(png)))
		{
			png_destroy_write_struct(&png, &info);
			std::fclose(f);
			return false;
		}
		png_init_io(png, f);
		png_set_IHDR(png, info, frame.width, frame.height, 8, PNG_COLOR_TYPE_RGB, PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT,
					 PNG_FILTER_TYPE_DEFAULT);
		png_write_info(png, info);
		std::vector<uint8_t> row(static_cast<size_t>(frame.width) * 3);
		for (int y = 0; y < frame.height; ++y)
		{
			for (int x = 0; x < frame.width * 3; ++x)
				row[x] = static_cast<uint8_t>(std::clamp(frame.rgb[static_cast<size_t>(y) * frame.width * 3 + x] + 0.5f, 0.f, 255.f));
			png_write_row(png, row.data());
		}
		png_write_end(png, nullptr);
		png_destroy_write_struct(&png, &info);
		std::fclose(f);
		return true;
	}

	bool FallbackFont(std::vector<uint8_t>& out)
	{
		sint32 size = 0;
		uint8* data = extractCafeDefaultFont(&size);
		if (!data || size <= 0)
			return false;
		out.assign(data, data + size);
		std::free(data);
		return true;
	}

	bool FixedClock(int& hour, int& minute)
	{
		hour = 22;
		minute = 17;
		return true;
	}

	// ---------------------------------------------------------------- the harness

	// Play: taken, as the console's frontend takes it (frontend/LauncherDisplay.cpp's GameLaunch).
	class PreviewLaunch final : public ILaunchRequest
	{
	public:
		bool Available(char*, size_t) const override { return true; }
		bool Request(uint64_t titleId, int state, char*, size_t) override
		{
			requested = titleId;
			fromState = state;
			++count;
			return true;
		}
		uint64_t requested = 0;
		int count = 0, fromState = -1;
	};

	struct Harness
	{
		int width, height;
		std::string resources, titles, out;
		int quits = 0;
		std::unique_ptr<DirectoryLibrary> library;
		struct FakeHomeOrder final : IHomeOrder
		{
			std::string text; // as the config keeps it
			int saves = 0;
			std::vector<uint64_t> Load() override { return HomeOrderFrom(text); }
			bool Save(const std::vector<uint64_t>& arranged) override
			{
				text = HomeOrderText(arranged);
				++saves;
				return true;
			}
		} homeOrder;
		CpuTextures textures;
		PreviewLaunch launch;
		// The launcher shown again after a game (frontend/LauncherDisplay.cpp's later showings).
		bool skipSplash = false;
		bool atStart = false; // the start's questions (the data folder) and the graphic packs' check
		uint8_t startTab = 0;
		uint64_t focusTitle = 0;
		const char* messageTitle = "";
		const char* message = "";
		// The in-game menu's pictures: Cemu's embedded font (Lato) as the game's ImGui has one, and a
		// picture drawn instead of the launcher.
		bool cemuFont = false;
		ImFont* gameFont = nullptr;
		ImFont* gameLarge = nullptr;
		std::function<void(ImDrawList*)> custom;
		ps5::preview::FakeFolderServices folders;
		ps5::preview::FakeGraphicPacks packs;
		ps5::preview::FakeMods mods;
		ps5::preview::FakeSaves saves;
		ps5::preview::FakeStates states;
		ps5::preview::FakeUpdates updates;
		ps5::preview::FakeSystemUpdates system;
		ps5::preview::FakeShaderCaches shaderCaches;
		ps5::preview::FakePhonePad phonePad;
		ps5::preview::FakeControllerSettings controllers;
		ps5::preview::FakeGameSettings gameSettings;
		std::unique_ptr<ps5::preview::XmlSettingsStore> store;
		Launcher launcher;
		NavInput nav;
		PadState pad;
		Pixels fontPixels;
		double cpuMs = 0;
		unsigned frames = 0;
		int vertices = 0;
		// As on the console (Cemu's Renderer::Initialize): one atlas made outside the contexts and shared by
		// the TV and pad contexts, owned by neither, so it is updated before each NewFrame with a count that
		// only increases (Renderer::ImguiUpdateFontAtlas).
		ImFontAtlas* atlas = nullptr;
		ImGuiContext* tv = nullptr;
		ImGuiContext* padContext = nullptr;
		int atlasFrame = 0;

		ThemeId theme = ThemeId::White; // the one saved before the launcher starts
		bool checkUpdates = true; // the setting
		bool scannedFirst = false; // the library is complete before the launcher starts (a stored title list)

		// The characters of the games' names that one of the interface's fonts does not have
		int NameCharactersMissing(int& looked)
		{
			std::vector<LibraryEntry> all;
			library->Snapshot(all);
			int missing = 0;
			for (ImFont* font : atlas->Fonts)
			{
				if (std::strstr(font->GetDebugName(), "MPLUS1") == nullptr)
					continue;
				ImFontBaked* baked = font->GetFontBaked(font->LegacySize);
				for (const LibraryEntry& game : all)
					for (const char* c = game.name.c_str(); *c;)
					{
						unsigned int code = 0;
						c += ImTextCharFromUtf8(&code, c, nullptr);
						++looked;
						if (!baked->FindGlyphNoFallback(static_cast<ImWchar>(code)))
						{
							if (missing++ < 5)
								std::printf("names: %s has no U+%04X\n", font->GetDebugName(), code);
						}
					}
			}
			return missing;
		}

		uint64_t TitleOf(const char* name)
		{
			std::vector<LibraryEntry> all;
			library->Snapshot(all);
			for (const LibraryEntry& e : all)
				if (e.name == name)
					return e.titleId;
			return 0;
		}

		// startNotice: the start's message (frontend/LauncherDisplay.cpp gives one when L1 and R1 were held).
		bool Init(bool reducedMotion, const char* startNotice = "")
		{
			IMGUI_CHECKVERSION();
			ImGui::SetAllocatorFunctions(ImAlloc, ImFree);
			atlas = IM_NEW(ImFontAtlas)();
			atlas->AddFontDefault();
			tv = ImGui::CreateContext(atlas);
			padContext = ImGui::CreateContext(atlas);
			ImGui::SetCurrentContext(tv);
			ImGuiIO& io = ImGui::GetIO();
			io.IniFilename = nullptr;
			io.LogFilename = nullptr;
			io.DisplaySize = ImVec2(static_cast<float>(width), static_cast<float>(height));
			io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
			library = std::make_unique<DirectoryLibrary>(titles);
			library->Start();
			if (scannedFirst)
				library->WaitForScan();
			store = std::make_unique<ps5::preview::XmlSettingsStore>(out + "/settings.xml");
			if (reducedMotion || !checkUpdates || theme != UiSettings{}.theme)
			{
				UiSettings s;
				s.motion = reducedMotion ? Motion::Reduced : Motion::Full;
				s.theme = theme;
				s.checkUpdates = checkUpdates;
				store->Save(s);
			}
			else
				std::remove((out + "/settings.xml").c_str());
			LauncherEnv env;
			env.library = library.get();
			env.textures = &textures;
			env.launch = &launch;
			env.settings = store.get();
			env.folders = &folders;
			env.gameSettings = &gameSettings;
			env.graphicPacks = &packs;
			env.mods = &mods;
			env.saves = &saves;
			env.states = &states;
			env.homeOrder = &homeOrder;
			env.updates = &updates;
			env.systemUpdates = &system;
			env.shaderCaches = &shaderCaches;
			env.phonePad = &phonePad;
			env.requestQuit = [](void* user) { ++*static_cast<int*>(user); };
			env.quitUser = &quits;
			env.controllers = &controllers;
			env.resourceFolder = resources;
			env.fallbackFont = FallbackFont;
			env.version = "0.1.0";
			env.buildIdentity = "preview";
			env.titleId = "PPSA99250";
			env.platformNote = "PC preview";
			env.clock = FixedClock;
			env.startNotice = startNotice;
			env.skipSplash = skipSplash;
			env.atStart = atStart;
			env.startTab = startTab;
			env.focusTitleId = focusTitle;
			env.messageTitle = messageTitle;
			env.message = message;
			if (!launcher.Init(env, io.Fonts, static_cast<float>(width), static_cast<float>(height)))
				return false;
			if (cemuFont)
			{
				// as GameSession.cpp makes them
				static const ImWchar ranges[] = {0x0020, 0x017F, 0x2000, 0x206F, 0x20AC, 0x20AC, 0};
				std::vector<uint8_t> file;
				if (LoadFile(resources + "/fonts/MPLUS1-Medium.ttf", file))
					for (const auto& [font, size] : {std::pair{&gameFont, kGameTextFont}, std::pair{&gameLarge, kGameLargeFont}})
					{
						void* data = IM_ALLOC(file.size()); // the atlas frees it
						std::memcpy(data, file.data(), file.size());
						const float pixels = std::round(size * height / 1080.f);
						*font = io.Fonts->AddFontFromMemoryTTF(data, static_cast<int>(file.size()), pixels, nullptr, ranges);
						ImFontConfig merged;
						merged.MergeMode = true;
						merged.GlyphOffset.y = pixels * kGlyphDrop;
						io.Fonts->AddFontFromFileTTF((resources + "/fonts/PS5Buttons.ttf").c_str(), pixels * kGlyphInText, &merged, kGlyphRange);
						io.Fonts->AddFontFromFileTTF((resources + "/fonts/WiiUButtons.ttf").c_str(), pixels * kGlyphInText, &merged, kWiiUGlyphRange);
					}
			}
			unsigned char* pixels = nullptr;
			int w = 0, h = 0;
			io.Fonts->GetTexDataAsRGBA32(&pixels, &w, &h);
			fontPixels.width = w;
			fontPixels.height = h;
			fontPixels.rgba.assign(pixels, pixels + static_cast<size_t>(w) * h * 4);
			g_live.insert(&fontPixels);
			io.Fonts->SetTexID(static_cast<ImTextureID>(&fontPixels));
			// A frame of the pad context first (its frame count then runs ahead of the TV context's).
			ImGui::SetCurrentContext(padContext);
			ImGui::GetIO().IniFilename = nullptr;
			ImGui::GetIO().DisplaySize = ImVec2(854.f, 480.f);
			ImFontAtlasUpdateNewFrame(atlas, ++atlasFrame, false);
			ImGui::NewFrame();
			ImGui::Render();
			ImGui::SetCurrentContext(tv);
			pad.connected = 1;
			std::printf("fonts: %s\nlogo: %s\nfont atlas: %dx%d\n", launcher.FontNote(), launcher.LogoNote(), w, h);
			return true;
		}

		// One frame; `buttons` held during it.
		void Step(uint32_t buttons, bool picture = false, const char* name = nullptr)
		{
			const float dt = 1.f / 60.f;
			ImGuiIO& io = ImGui::GetIO();
			io.DeltaTime = dt;
			pad.buttons = buttons;
			const NavFrame in = nav.Update(pad, dt);
			const auto t0 = std::chrono::steady_clock::now();
			ImFontAtlasUpdateNewFrame(atlas, ++atlasFrame, false);
			ImGui::NewFrame();
			if (custom)
				custom(ImGui::GetBackgroundDrawList());
			else
				launcher.Frame(in, dt, ImGui::GetBackgroundDrawList());
			ImGui::Render();
			const auto t1 = std::chrono::steady_clock::now();
			cpuMs += std::chrono::duration<double, std::milli>(t1 - t0).count();
			++frames;
			vertices = ImGui::GetDrawData()->TotalVtxCount;
			if (picture)
			{
				Frame frame(width, height);
				Rasterise(ImGui::GetDrawData(), frame);
				const std::string path = out + "/" + name;
				std::printf("%s %s (%d vertices)\n", WritePng(path, frame) ? "wrote" : "COULD NOT WRITE", path.c_str(), vertices);
			}
		}
		void Press(uint32_t button, int times = 1)
		{
			for (int i = 0; i < times; ++i)
			{
				Step(button);
				Step(0);
			}
		}
		// Until the artwork is in and the animations have ended.
		void Settle()
		{
			for (int i = 0; i < 2000 && !launcher.Idle(); ++i)
				Step(0);
			for (int i = 0; i < 50; ++i)
				Step(0);
		}
		void Close()
		{
			launcher.Shutdown();
			ImGui::DestroyContext(padContext);
			ImGui::DestroyContext(tv);
			IM_DELETE(atlas);
			atlas = nullptr;
		}
		void Shot(const char* name)
		{
			Settle();
			Step(0, true, name);
		}
	};
}

// Play, the launcher shown again after a game, and the in-game menu, each on a harness of its own (the
// console makes a launcher for each showing). False when one of the checks failed.
static bool PlayShots(const Harness& base)
{
	bool ok = true;
	auto check = [&ok](bool passed, const char* what) {
		std::printf("play: %s: %s\n", what, passed ? "ok" : "FAILED");
		ok = ok && passed;
	};
	auto fresh = [&base](Harness& h) {
		h.width = base.width;
		h.height = base.height;
		h.resources = base.resources;
		h.titles = base.titles;
		h.theme = base.theme;
		h.out = base.out;
	};
	uint64_t played = 0;
	std::string playedName = "Test Title 01";
	{
		Harness h;
		fresh(h);
		if (!h.Init(false))
			return false;
		h.library->WaitForScan();
		h.Settle();
		h.Press(kRight); // the second game
		h.Press(kDown);
		h.Press(kDown); // its Play
		h.Press(kCross);
		h.Step(0);
		h.Step(0);
		h.Step(0, true, "home-starting-in.png"); // it comes up over the launcher
		for (int i = 0; i < 12; ++i)
			h.Step(0);
		h.Step(0, true, "home-starting.png"); // "Starting...", the game's name
		check(h.launch.requested != 0 && !h.launcher.Left(), "the launcher stays while Starting is shown");
		int out = 0;
		for (; out < 60 && !h.launcher.Left(); ++out)
			h.Step(0);
		check(out > 5 && out < 30, "Starting goes out, then the launcher can end");
		played = h.launch.requested;
		std::vector<LibraryEntry> entries;
		h.library->Snapshot(entries);
		for (const LibraryEntry& e : entries)
			if (e.titleId == played)
				playedName = e.name;
		check(played != 0 && h.launcher.Starting(), "Play is taken and the launcher shows Starting");
		h.Press(kCircle);
		check(h.launcher.Starting(), "the Starting screen takes no input");
		h.Close();
	}
	{
		// a game started from a save state
		Harness h;
		fresh(h);
		if (!h.Init(false))
			return false;
		h.library->WaitForScan();
		h.Settle();
		h.Press(kSquare);
		h.Press(kDown, 2);
		h.Press(kCross);
		h.Press(kRight);
		h.Press(kCross);
		for (int i = 0; i < 80; ++i)
			h.Step(0);
		check(h.launch.requested != 0 && h.launch.count == 1 && h.launch.fromState == 1, "Cross on a save state starts the game from it");
		h.Close();
	}
	// the game's shader caches, looked for before it starts: installed, skipped, no answer
	for (int way = 0; way < 3; ++way)
	{
		using ps5::ui::CacheDownloadStage;
		Harness h;
		fresh(h);
		if (!h.Init(false))
			return false;
		h.library->WaitForScan();
		h.Settle();
		auto& c = h.shaderCaches;
		c.beforeStart = true;
		h.Press(kDown);
		h.Press(kDown);
		h.Press(kCross);
		h.Step(0);
		check(c.askedFor != 0 && h.launcher.Starting() && h.launch.requested == 0, "Play looks for the game's shader caches first");
		if (way == 0)
		{
			c.status.stage = CacheDownloadStage::Downloading;
			c.status.bytes = 30700789;
			c.status.progress = 0.4f;
			for (int i = 0; i < 14; ++i)
				h.Step(0);
			h.Step(0, true, "home-starting-caches.png");
			check(!h.launcher.Left(), "the launcher stays while the shader caches come");
			c.status.stage = CacheDownloadStage::Installing;
			h.Press(kCircle);
			check(h.launch.requested == 0 && c.cancels == 0, "installing is not cut short");
			c.status.stage = CacheDownloadStage::Finished;
			h.Step(0);
			h.Step(0);
			check(h.launch.requested == c.askedFor && c.cancels == 0, "the game starts once they are installed");
		}
		else if (way == 1)
		{
			c.status.stage = CacheDownloadStage::Downloading;
			h.Press(kCircle);
			check(h.launch.requested == c.askedFor && c.cancels == 1, "Circle starts the game without them");
		}
		else
		{
			for (int i = 0; i < 1200 && h.launch.requested == 0; ++i)
				h.Step(0);
			check(h.launch.requested == c.askedFor && c.cancels == 1, "no answer: the game starts by itself");
		}
		h.Close();
	}
	{
		// The first start: where the data goes, who plays, then the community graphic packs' check.
		Harness h;
		fresh(h);
		h.skipSplash = true;
		h.atStart = true;
		h.folders.data = {"/data/cemu", "412 GB free", false, ""};
		h.folders.dataHave = 0; // a new installation
		h.folders.askAccount = true;
		h.packs.automaticNotices = {"Downloading the community patches..."};
		if (!h.Init(false))
			return false;
		h.library->WaitForScan();
		h.Settle();
		h.Shot("start-data-folder.png");
		check(h.packs.automaticCalls == 0, "the community patches' check waits for the data folder's question");
		h.Press(kCircle);
		h.Press(kCross); // Console Storage: taken without a question, there is nothing to move
		for (int i = 0; i < 6; ++i)
			h.Step(0);
		check(h.folders.data.chosen && h.folders.dataUses == 1 && h.folders.dataMoves == 0, "the first start's question is not left with Circle, and Cross answers it");
		h.Shot("start-data-folder-done.png");
		h.Press(kCross); // OK
		h.Settle();
		h.Shot("start-account.png");
		check(h.packs.automaticCalls == 0 && h.folders.accountAnswers == 0, "the account comes next, and the community patches wait for it");
		h.Press(kCircle);
		h.Press(kCross); // Mii name: "default" is not there to delete
		h.Press(kTriangle);
		h.Press(kDown);
		h.Press(kCross); // Q
		h.Press(ps5::ui::kR1);
		check(h.folders.accounts.size() == 1 && h.folders.accounts[0].miiName == "Q", "Circle does not leave it; the name goes to the account that is there");
		h.Press(kDown, 3); // Gender
		h.Press(kCross);
		h.Press(kDown); // Country, by name: Not set, Japan, Poland
		h.Press(kCross);
		h.Press(kDown, 2);
		h.Shot("start-account-country.png");
		h.Press(kCross);
		check(h.folders.accounts[0].gender == 1 && h.folders.accounts[0].countryCode == "PL", "the gender and the country are the ones chosen");
		h.Press(kDown);
		h.Settle();
		h.Shot("start-account-done.png");
		h.Press(kCross); // Done
		check(h.folders.accountAnswers == 1, "Done answers it once");
		for (int i = 0; i < 20; ++i)
			h.Step(0);
		h.Step(0, true, "start-graphic-packs.png");
		check(h.packs.automaticCalls > 0, "then the community patches are checked");
		h.Close();
	}
	{
		// The data folder's drive is not there.
		Harness h;
		fresh(h);
		h.skipSplash = true;
		h.atStart = true;
		h.folders.data = {"/data/cemu", "412 GB free", true, "/mnt/usb0/Cemu"};
		h.folders.askAccount = true;
		if (!h.Init(false))
			return false;
		h.library->WaitForScan();
		h.Settle();
		h.Shot("start-data-missing.png");
		h.Press(kCross); // Try Again
		h.Shot("start-data-missing-still.png");
		h.Press(kDown);
		h.Press(kCross); // Continue Without It
		h.Settle();
		check(h.folders.accountAnswers == 0 && h.packs.automaticCalls > 0, "no account is asked for while the data is not there");
		check(h.folders.dataForNow == 1 && h.folders.data.missing == "/mnt/usb0/Cemu" && h.packs.automaticCalls > 0, "Continue Without It goes on, the choice kept");
		h.Close();
	}
	{
		// The games' names: every character is there in each font (the trade mark sign, a Japanese name).
		Harness h;
		fresh(h);
		h.skipSplash = true;
		h.scannedFirst = true;
		if (!h.Init(false))
			return false;
		h.Settle();
		int looked = 0;
		const int missing = h.NameCharactersMissing(looked);
		std::printf("names: %d of %d characters missing in the fonts\n", missing, looked);
		check(looked > 0 && missing == 0, "every character of the games' names is in the fonts");
		h.Shot("names-home.png");
		h.Press(ps5::ui::kR1);
		h.Settle();
		h.Press(kDown, 29); // the two names are the last
		h.Settle();
		h.Shot("names-library.png");
		h.Close();
	}
	{
		// A later start: nothing is asked.
		Harness h;
		fresh(h);
		h.skipSplash = true;
		h.atStart = true;
		if (!h.Init(false))
			return false;
		h.Settle();
		check(h.packs.automaticCalls > 0, "a later start asks nothing");
		check(h.system.automaticCalls > 0, "and looks for a newer Cemu PS5");
		h.Close();
	}
	{
		// The first start after an update; "Automatically check for updates" is off.
		Harness h;
		fresh(h);
		h.skipSplash = true;
		h.atStart = true;
		h.system.sinceLastStart = ps5::preview::FakeSystemUpdates::Notes("0.0.2");
		h.checkUpdates = false;
		if (!h.Init(false))
			return false;
		h.Settle();
		h.Shot("system-updates-new.png");
		const int calls = h.packs.automaticCalls;
		h.Settle();
		check(h.packs.automaticCalls == calls, "What's New is shown first after an update");
		h.Press(kCross);
		h.Settle();
		check(h.packs.automaticCalls > calls && h.system.automaticCalls == 0, "then the start goes on; no check for updates when it is off");
		h.Close();
	}
	{
		// Back from the game, which an error stopped (GameSession.cpp's message).
		Harness h;
		fresh(h);
		h.skipSplash = true;
		h.focusTitle = played;
		h.messageTitle = "The game stopped";
		const std::string message = "A graphics error stopped " + playedName +
									": Failed to allocate descriptor sets. The details are in cemu-boot.log in the title folder.";
		h.message = message.c_str();
		if (!h.Init(false))
			return false;
		h.library->WaitForScan();
		h.Settle();
		h.Shot("home-back-message.png");
		h.Press(kCross);
		h.Shot("home-back.png"); // the game it came from is focused
		h.Press(kCross);
		check(h.launch.requested == played, "back from the game, its title is focused (Play starts it again)");
		h.Close();
	}
	{
		// The loading screen of a game's stored shaders, which follows Starting.
		Harness h;
		fresh(h);
		h.cemuFont = true;
		if (!h.Init(false))
			return false;
		Image picture;
		std::vector<uint8_t> file;
		Texture boot;
		if (LoadFile(h.titles + "/test-title-01/meta/bootTvTex.tga", file) && DecodeTga(file.data(), file.size(), picture))
			boot = h.textures.Create(picture);
		check(boot.Valid(), "the test title's boot picture is there");
		LoadingView view;
		auto shot = [&](const char* name) {
			h.custom = [&](ImDrawList* dl) {
				DrawLoadingScreen(dl, h.gameFont, h.gameLarge, static_cast<float>(h.width), static_cast<float>(h.height), view);
			};
			h.Step(0);
			h.Step(0, true, name);
		};
		view.game = playedName.c_str();
		view.picture = boot.id;
		view.doing = "Compiling cached shaders...";
		view.loaded = 1204;
		view.total = 3127;
		view.vertexShaders = 418;
		view.pixelShaders = 779;
		view.geometryShaders = 7;
		shot("loading-shaders.png");
		view.doing = "Loading cached pipelines...";
		view.loaded = 0;
		view.total = 0; // none stored: no bar
		view.game = "Test Title with a name that is much longer than a name should be, and a subtitle that makes it longer still: The Second Part";
		view.picture = nullptr;
		shot("loading-none.png");
		view.loaded = 2890;
		view.total = 2911;
		shot("loading-pipelines.png");
		view.game = playedName.c_str();
		view.picture = boot.id;
		view.doing = "";
		shot("loading-done.png");
		view.into = 0.35f;
		shot("loading-into-1.png");
		view.into = 0.55f;
		shot("loading-into-2.png");
		view.into = 1.f;
		shot("loading-into-3.png");
		view.into = 0.f;
		view.shown = 0.4f;
		shot("loading-fades-in.png");
		// over the game's first picture, and without a boot picture
		Image gamePicture;
		std::vector<uint8_t> gameFile;
		Texture game;
		if (LoadFile(h.resources + "/ui/game-picture.png", gameFile) && DecodePng(gameFile.data(), gameFile.size(), gamePicture))
			game = h.textures.Create(gamePicture);
		for (const bool with : {true, false})
		{
			h.custom = [&](ImDrawList* dl) {
				const float w = static_cast<float>(h.width), y = static_cast<float>(h.height);
				if (game.Valid())
					dl->AddImage(game.id, ImVec2(0, 0), ImVec2(w, y));
				DrawBootPicture(dl, w, y, with ? boot.id : nullptr, false, 0.5f);
			};
			h.Step(0);
			h.Step(0, true, with ? "loading-over-game.png" : "loading-over-game-none.png");
		}
		h.Close();
	}
	{
		// The in-game menu over a game's picture (the graphics test's 3D reference picture).
		Harness h;
		fresh(h);
		h.cemuFont = true;
		if (!h.Init(false))
			return false;
		Image picture;
		std::vector<uint8_t> file;
		Texture game;
		if (LoadFile(h.resources + "/ui/game-picture.png", file) && DecodePng(file.data(), file.size(), picture))
			game = h.textures.Create(picture);
		ps5::preview::FakeInGameServices services;
		InGameMenu menu;
		menu.SetServices(&services);
		menu.SetTitle(playedName.c_str());
		NavFrame in;
		auto step = [&](uint32_t pressed, const char* shot = nullptr) {
			in = NavFrame{};
			in.pressed = in.repeated = in.held = pressed;
			const InGameChoice choice = menu.Update(in, 1.f / 60.f);
			const InGameMenu::View view = menu.Snapshot();
			h.custom = [&, view](ImDrawList* dl) {
				if (game.Valid())
					dl->AddImage(game.id, ImVec2(0, 0), ImVec2(static_cast<float>(h.width), static_cast<float>(h.height)));
				DrawInGameMenu(dl, h.gameFont, static_cast<float>(h.width), static_cast<float>(h.height), view, h.gameLarge);
			};
			h.Step(0, shot != nullptr, shot);
			return choice;
		};
		auto settle = [&] {
			for (int i = 0; i < 20; ++i)
				step(0);
		};
		step(kOptions);
		settle();
		step(0, "ingame-menu.png"); // the header, the six tiles, NOW and More
		menu.SetOnline(true);
		step(0, "ingame-menu-online.png");
		menu.SetOnline(false);
		check(menu.Open() && menu.Snapshot().zone == 0 && menu.Snapshot().tile == 0, "Options opens the menu on Resume");
		check(menu.Snapshot().more == 9, "More shows its nine entries as it comes");
		if (!kit::WiiUButtons())
		{
			// the first player takes a real Wii U GamePad, and the DualSense again: the tiles alone, and all as before
			kit::ShowWiiUButtons(true);
			step(0, "ingame-menu-gamepad.png");
			step(kDown);
			check(menu.Snapshot().tilesOnly && menu.Snapshot().zone == 0 && menu.Snapshot().tile == 3, "a real GamePad: the tiles alone, in two rows, and down is the second");
			step(kDown);
			check(menu.Snapshot().tile == 3, "a real GamePad: there is no third");
			step(kUp);
			check(menu.Snapshot().tile == 0, "a real GamePad: up is the first row");
			step(kTriangle);
			step(0, "ingame-menu-gamepad-more.png");
			check(menu.Snapshot().zone == 1 && menu.Snapshot().moreFocus == 0, "a real GamePad: X opens More");
			step(kUp);
			check(menu.Snapshot().zone == 1, "a real GamePad: up stays in More");
			step(kTriangle);
			step(0, "ingame-menu-gamepad-edit.png");
			check(menu.Snapshot().zone == 3, "a real GamePad: X in More chooses its entries");
			step(kCircle);
			while (menu.Snapshot().zone == 1)
				step(kCircle);
			check(menu.Open() && menu.Snapshot().zone == 0, "a real GamePad: B in More is back at the tiles");
			kit::ShowWiiUButtons(false);
			step(0);
			check(!menu.Snapshot().tilesOnly, "the DualSense: the panels are there again");
		}
		const auto openMore = [&] { step(kit::WiiUButtons() ? kTriangle : kDown); };
		{
			// Save States: three slots with a picture, one of them from another version
			const auto fill = [&](int slot, const char* when, bool usable) {
				StateSlot& s = services.states[static_cast<size_t>(slot)];
				s.used = true;
				s.usable = usable;
				std::snprintf(s.when, sizeof(s.when), "%s", when);
				s.texture = game;
			};
			fill(0, "2026-12-29, 18:05", true);
			fill(1, "2026-12-28, 21:40", true);
			fill(3, "2026-12-20, 09:12", false);
			step(kRight);
			step(0, "ingame-menu-states-tile.png");
			step(kCross);
			check(menu.Snapshot().page == MenuPage::SaveStates, "the Save States tile opens the slots");
			step(0, "ingame-menu-states.png");
			step(kCross);
			check(services.stateStarts == 0 && menu.Snapshot().stateAsked, "a slot in use is replaced only when it is asked twice");
			step(0, "ingame-menu-states-replace.png");
			step(kRight);
			check(!menu.Snapshot().stateAsked, "another slot takes the question back");
			step(kRight);
			step(kSquare);
			step(kTriangle);
			check(!menu.Snapshot().stateAsked, "an empty slot is not loaded or deleted");
			step(kCross);
			check(services.stateStarts == 1 && services.stateSlot == 2 && menu.Snapshot().stateBusy, "an empty slot is saved to at once");
			step(0, "ingame-menu-states-saving.png");
			step(kCircle);
			step(kCross);
			check(menu.Snapshot().page == MenuPage::SaveStates && services.stateStarts == 1, "no button does anything meanwhile");
			services.stateOver = true;
			step(kCircle);
			check(!menu.Snapshot().stateBusy && menu.Snapshot().state[2].used && std::string(menu.Snapshot().message) == "Slot 3 saved.", "then the slot is shown and the menu says so");
			step(0, "ingame-menu-states-saved.png");
			step(kDown);
			step(kLeft);
			step(kLeft);
			check(menu.Snapshot().stateFocus == 3, "the slots are two rows of three");
			step(kSquare);
			check(!menu.Snapshot().stateAsked, "a state of another version is not loaded");
			step(0, "ingame-menu-states-version.png");
			step(kTriangle);
			step(kTriangle);
			services.stateOver = true;
			step(0);
			check(services.stateAction == StateAction::Delete && !menu.Snapshot().state[3].used, "it can be deleted");
			step(kUp);
			// made with other Community Patches: the menu says so, and the game is started again from it
			services.states[0].restarts = true;
			step(kSquare);
			check(std::strstr(menu.Snapshot().help, "other Community Patches") != nullptr, "the menu says that the game restarts with the state's patches");
			step(0, "ingame-menu-states-patches.png");
			step(kSquare);
			services.stateOver = true;
			check(step(0) == InGameChoice::StartState && menu.Snapshot().stateFocus == 0, "a state with other Community Patches starts the game again");
			services.states[0].restarts = false;
			step(kSquare);
			step(0, "ingame-menu-states-load.png");
			step(kSquare);
			services.stateOver = true;
			check(step(0) == InGameChoice::StateLoaded && !menu.Open(), "a loaded state closes the menu, and the game goes on");
			step(kOptions);
			settle();
			services.leaves = 0;
			for (int i = 0; i < 300; ++i)
				step(0); // the message goes
			step(kRight);
		}
		step(kRight);
		check(step(kCross) == InGameChoice::ToggleScreen && menu.Open() && menu.Snapshot().gamepadScreen,
			  "the screen tile shows the GamePad's screen and the menu stays open");
		step(0, "ingame-menu-screen.png");
		step(kRight); // Phone GamePad
		check(!services.phone.on, "Phone GamePad is off until it is asked for");
		step(kCross);
		check(menu.Snapshot().page == MenuPage::Phone && services.phone.on && menu.Snapshot().code.size > 0, "one press on the Phone GamePad tile turns it on and shows the code");
		step(0, "ingame-menu-phone.png");
		services.phone.phone = true;
		for (int i = 0; i < 40; ++i)
			step(0);
		check(std::string(menu.Snapshot().row[2].value) == "A phone is connected.", "a phone that connects is told without a button");
		step(kTriangle);
		check(services.phone.keys == 1 && std::string(menu.Snapshot().codeText) == services.phone.Info().link, "Triangle makes a new code");
		step(0, "ingame-menu-phone-key.png");
		step(kCross);
		check(menu.Snapshot().zone == 0 && menu.Snapshot().tile == 3 && services.phone.on, "Cross hides the code, and it stays on");
		step(kCross);
		check(menu.Snapshot().page == MenuPage::Phone && services.phone.on && menu.Snapshot().code.size > 0, "Cross again shows it");
		services.phone.network = false;
		for (int i = 0; i < 40; ++i)
			step(0);
		step(0, "ingame-menu-phone-no-network.png");
		services.phone.network = true;
		step(kSquare);
		check(!services.phone.on && menu.Snapshot().zone == 0, "Square turns it off and closes the tile");
		step(kCross);
		step(kCircle);
		check(services.phone.on && menu.Snapshot().zone == 0 && menu.Open(), "Circle hides the code and the menu stays open");
		for (int i = 0; i < 300; ++i)
			step(0); // the message goes
		step(kRight);
		step(kCross); // Graphic packs: the page
		check(menu.Snapshot().zone == 2 && menu.Snapshot().page == MenuPage::GraphicPacks, "the Community patches tile opens the game's packs");
		step(0, "ingame-menu-packs.png");
		step(kDown);
		step(kRight); // Resolution's preset: Cemu needs a restart for it
		check(std::string(menu.Snapshot().message) == kPackRestartRequired, "a preset that needs a restart says so");
		step(0, "ingame-menu-packs-restart.png");
		step(kCircle);
		check(menu.Snapshot().zone == 0 && services.leaves == 4, "Circle closes the page (its changes saved once)");
		step(kRight);
		step(0, "ingame-menu-return.png");
		openMore(); // More: Controls
		check(menu.Snapshot().zone == 1 && std::string(menu.Snapshot().entry[0].id) == "controls", "down from the tiles is More, with Controls first");
		step(kCross);
		step(0, "ingame-menu-controls.png"); // what each player holds
		check(std::string(menu.Snapshot().row[menu.Snapshot().rowFocus].value) == "Wii U GamePad", "Controls starts with what Player 1 holds");
		step(kRight);
		check(services.held[0] == ps5::ui::held::Pro, "right changes it while the game is paused");
		step(kLeft);
		step(kCircle);
		step(kDown); // Scan NFC tag/amiibo from file
		step(0, "ingame-menu-nfc-entry.png");
		step(kCross);
		check(menu.Snapshot().page == MenuPage::NfcTags && menu.Snapshot().rows == 5, "Scan NFC tag/amiibo from file lists the player's files");
		step(0, "ingame-menu-nfc.png");
		step(kDown);
		step(kCross);
		check(menu.Snapshot().rows == 3 && menu.Snapshot().rowFocus == 0 && services.nfcFolder == "Racers", "Cross opens a folder");
		step(kCircle);
		check(menu.Snapshot().page == MenuPage::NfcTags && menu.Snapshot().rowFocus == 1, "Circle goes up to the folder it came from");
		step(kCross);
		step(kDown);
		check(step(kCross) == InGameChoice::TouchTag && !menu.Open() && services.nfcTag == "Racers/1", "Cross on a file closes the menu, and the figure is held to the GamePad");
		step(kOptions);
		settle();
		openMore();
		for (int i = 0; i < 12 && std::string(menu.Snapshot().entry[menu.Snapshot().moreFocus].id) != "nfc"; ++i)
			step(menu.Snapshot().moreFocus ? kUp : kDown);
		step(kDown); // Edit game profile
		step(kCross);
		step(kDown);
		step(kDown); // Use Update
		step(kDown); // Mode
		check(std::string(menu.Snapshot().row[menu.Snapshot().rowFocus].value) == "Use Global Setting (Auto)", "Mode follows Settings, and says with what");
		step(kRight);
		step(0, "ingame-menu-profile.png");
		check(services.game.mode == 0 && services.profileChanged, "Game Settings: Mode changes with right");
		check(menu.Snapshot().row[menu.Snapshot().rowFocus].own && std::string(menu.Snapshot().putBack) == "Use Global Setting", "and is the game's own: Triangle puts it back");
		step(kTriangle);
		check(services.game.mode == -1 && !menu.Snapshot().anyOwn, "Triangle: Mode follows Settings again");
		step(kRight);
		step(kSquare);
		check(services.game.mode == 0 && std::string(menu.Snapshot().message) == kGameSettingsAsk, "Square asks first");
		step(kDown);
		step(kSquare);
		check(services.game.mode == 0, "another button takes the question back");
		step(kSquare);
		check(services.game.mode == -1 && std::string(menu.Snapshot().message) == kGameSettingsRemoved, "Square twice removes all of the game's own");
		for (int i = 0; i < 300; ++i)
			step(0); // the message goes
		step(kRight); // Thread quantum
		check(std::string(menu.Snapshot().message).empty(), "a setting used at once asks for no restart");
		step(0, "ingame-menu-at-once.png");
		step(kTriangle);
		step(kCircle);
		step(kDown); // Screen Layout
		step(kCross);
		check(menu.Snapshot().rows == 1, "One Screen: no rows for the second screen");
		step(kRight);
		check(menu.Snapshot().rows == 3, "they come with a layout that shows it");
		step(0, "ingame-menu-layout.png");
		check(services.screen.screenLayout == 1, "Screen Layout changes with right (Side by Side)");
		step(kDown);
		step(kDown);
		step(kRight);
		check(services.screen.secondScreenSize == 3, "and the second screen's size with it (40%)");
		step(kCircle);
		step(kDown); // Overlay
		step(kCross);
		step(kRight);
		step(0, "ingame-menu-overlay.png");
		check(services.position == 2, "the overlay's Position changes with right (Top center)");
		step(kCircle);
		step(kDown); // Audio
		step(kCross);
		step(kRight);
		step(0, "ingame-menu-audio.png");
		check(services.tv == 55, "the TV's Volume changes in steps of 5%");
		step(kCircle);
		step(kDown); // Save Boot Log
		check(step(kCross) == InGameChoice::SaveBootLog && menu.Open(), "Save Boot Log is chosen and the menu stays open");
		step(kDown); // Capture Frame
		step(0, "ingame-menu-capture.png");
		check(std::string(menu.Snapshot().entry[menu.Snapshot().moreFocus].id) == "capture", "Capture Frame is under Save Boot Log");
		step(kDown); // Restart Game: a change waits for it
		step(0, "ingame-menu-more.png");
		check(menu.Snapshot().entry[8].accent, "Restart Game is marked while a change waits for a restart");
		check(step(kCross) == InGameChoice::RestartGame, "Restart Game is chosen with Cross");
		step(kTriangle); // choosing what More shows
		step(0, "ingame-menu-edit.png");
		check(menu.Snapshot().zone == 3, "Triangle chooses what More shows");
		step(kDown);
		step(kDown);
		step(kCross); // Edit game profile: not shown
		step(kDown);
		step(kRight); // Screen Layout one place down
		step(kTriangle);
		check(services.layout == "controls,nfc,overlay,layout,audio,savelog,capture,restart", "the layout is kept: profile hidden, Screen Layout moved down");
		check(menu.Snapshot().more == 8, "More shows the eight entries chosen");
		step(0, "ingame-menu-more-chosen.png");
		if (kit::WiiUButtons())
			step(kCircle);
		while (menu.Snapshot().zone != 0)
			step(kUp);
		for (int i = 0; i < 5; ++i)
			step(kRight);
		in = NavFrame{};
		in.pressed = kCross;
		check(menu.Update(in, 1.f / 60.f) == InGameChoice::ReturnToLibrary, "Return to Library is chosen with Cross");
		{
			InGameMenu capture;
			capture.SetServices(&services);
			capture.OpenNow();
			auto press = [&](uint32_t button) {
				NavFrame n;
				n.pressed = n.repeated = button;
				return capture.Update(n, 1.f / 60.f);
			};
			press(kit::WiiUButtons() ? kTriangle : kDown);
			while (std::string(capture.Snapshot().entry[capture.Snapshot().moreFocus].id) != "capture" && capture.Snapshot().moreFocus + 1 < capture.Snapshot().more)
				press(kDown);
			check(press(kCross) == InGameChoice::CaptureFrame && !capture.Open(), "Capture Frame closes the menu (the game's next frame is recorded)");
			h.custom = [&](ImDrawList* dl) {
				if (game.Valid())
					dl->AddImage(game.id, ImVec2(0, 0), ImVec2(static_cast<float>(h.width), static_cast<float>(h.height)));
				DrawInGameMessage(dl, h.gameFont, static_cast<float>(h.width), static_cast<float>(h.height),
								  "Frame captured: 1240 draws, 96.4 MB. It is in /data/cemu/dump/captures/1.", 5.f);
			};
			h.Step(0, true, "ingame-captured.png");
			// who plays, as a game starts: one player; two, one with a profile of their own; it comes in
			GameStartView start;
			start.name = "Player";
			start.player[0] = {1, HeldArt::GamePad, "Wii U GamePad", ""};
			start.players = 1;
			float at = 2.f;
			h.custom = [&](ImDrawList* dl) {
				if (game.Valid())
					dl->AddImage(game.id, ImVec2(0, 0), ImVec2(static_cast<float>(h.width), static_cast<float>(h.height)));
				DrawGameStart(dl, h.gameFont, static_cast<float>(h.width), static_cast<float>(h.height), start, at);
			};
			h.Step(0, true, "ingame-start.png");
			start.player[1] = {2, HeldArt::Pro, "Wii U Pro Controller", "Racing"};
			start.players = 2;
			h.Step(0, true, "ingame-start-two.png");
			// each controller has its own picture
			start.player[2] = {3, HeldArt::Classic, "Wii U Classic Controller", ""};
			start.player[3] = {4, HeldArt::WiiRemote, "Wiimote", ""};
			start.player[4] = {5, HeldArt::WiiRemoteSideways, "Wiimote", ""};
			start.player[5] = {6, HeldArt::WiiRemoteNunchuck, "Wiimote", ""};
			start.players = 6;
			h.Step(0, true, "ingame-start-all.png");
			start.players = 2;
			at = 0.1f;
			h.Step(0, true, "ingame-start-in.png");
		}
		{
			// the game saves as the menu opens: it still runs, and leaving waits
			InGameMenu saving;
			saving.SetServices(&services);
			saving.SetTitle("Sample Game");
			saving.SetSaving(true, false);
			saving.OpenNow();
			auto press = [&](uint32_t button) {
				NavFrame n;
				n.pressed = n.repeated = button;
				return saving.Update(n, 0.2f);
			};
			for (int i = 0; i < 4; ++i)
				press(kRight);
			press(kCross);
			check(saving.Open() && saving.Snapshot().zone == 0 && std::string(saving.Snapshot().paused).starts_with("SAVING"), "while the game saves no page opens");
			press(kRight);
			check(press(kCross) == InGameChoice::ReturnToLibrary && saving.Open(), "and Return to Library can be chosen");
			saving.SetSaving(true, true);
			h.custom = [&](ImDrawList* dl) {
				if (game.Valid())
					dl->AddImage(game.id, ImVec2(0, 0), ImVec2(static_cast<float>(h.width), static_cast<float>(h.height)));
				DrawInGameMenu(dl, h.gameFont, static_cast<float>(h.width), static_cast<float>(h.height), saving.Snapshot(), h.gameLarge);
			};
			h.Step(0, true, "ingame-saving.png");
			saving.SetSaving(false, false);
			check(std::string(saving.Snapshot().paused).starts_with("PAUSED") && !saving.Snapshot().message[0], "the save complete, the menu says paused");
		}
		{
			InGameMenu opened;
			opened.OpenNow();
			check(opened.Open() && opened.Snapshot().focus == 0, "the console's menu over the game opens the menu (OpenNow)");
			NavFrame circle;
			circle.pressed = kCircle;
			check(opened.Update(circle, 1.f / 60.f) == InGameChoice::Resume && !opened.Open(), "Circle resumes the game");
		}
		{
			// The Wii Remote in the menu and on the software keyboard, drawn as on the GPU's thread
			InGameMenu remote;
			services.layout.clear(); // More with all its entries again
			remote.SetServices(&services);
			remote.SetTitle(playedName.c_str());
			remote.Configure(MenuButton::HoldOptions);
			InGameChoice chose = InGameChoice::None;
			GameKeyboardView keys;
			keys.maxLength = 16;
			std::string typed;
			const auto at = [&](float x, float y, uint32_t pressed, const char* shot = nullptr) {
				NavFrame n;
				n.pressed = n.repeated = n.held = pressed;
				n.dt = 1.f / 60.f;
				n.pointer = {true, x / 1920.f, y / 1080.f, -0.2f, (pressed & kCross) != 0};
				n = GamePointer().Apply(n, [&](const Pointer::Target& t) {
					if (t.kind != kTargetKey)
						remote.Aim(t.kind, t.value);
					else
					{
						keys.cursor.row = t.value / 100;
						keys.cursor.col = t.value % 100;
					}
				});
				if (keys.open)
				{
					char c = 0;
					const KeyAction action = KeyboardInput(n, keys.cursor, false, c);
					if (action == KeyAction::Type)
						typed.push_back(c);
					else if (action == KeyAction::Done)
						typed.push_back('!');
				}
				else
					chose = remote.Update(n, 1.f / 60.f);
				h.custom = [&, view = remote.Snapshot()](ImDrawList* dl) {
					if (game.Valid())
						dl->AddImage(game.id, ImVec2(0, 0), ImVec2(static_cast<float>(h.width), static_cast<float>(h.height)));
					if (keys.open)
						DrawGameKeyboard(dl, h.gameFont, static_cast<float>(h.width), static_cast<float>(h.height), keys, h.gameLarge);
					else
						DrawInGameMenu(dl, h.gameFont, static_cast<float>(h.width), static_cast<float>(h.height), view, h.gameLarge);
				};
				h.Step(0, shot != nullptr, shot);
			};
			// a finger on the GamePad's screen, or (pad) on the DualSense's touch pad
			const auto touch = [&](TouchState finger) {
				NavFrame n;
				n.connected = 1;
				n.dt = 1.f / 60.f;
				n.touch = finger;
				n = GamePointer().Apply(n, [&](const Pointer::Target& target) { remote.Aim(target.kind, target.value); });
				SlideToButtons(n);
				const InGameChoice choice = remote.Update(n, 1.f / 60.f);
				h.custom = [&, view = remote.Snapshot()](ImDrawList* dl) { DrawInGameMenu(dl, h.gameFont, static_cast<float>(h.width), static_cast<float>(h.height), view, h.gameLarge); };
				h.Step(0);
				return choice;
			};
			const auto tap = [&](float x, float y) {
				InGameChoice got = InGameChoice::None;
				for (int i = 0; i < 10; ++i)
					if (const InGameChoice c = touch({i < 5, false, x / 1920.f, y / 1080.f}); c != InGameChoice::None)
						got = c;
				return got;
			};
			// opened with the DualSense, then a finger on the GamePad: its first touch only changes the look
			const bool wiiU = kit::WiiUButtons();
			kit::ShowWiiUButtons(false);
			at(960.f, 1070.f, kHome);
			for (int i = 0; i < 20; ++i)
				at(960.f, 1070.f, 0);
			tap(1200.f, 473.f);
			check(remote.Snapshot().page == MenuPage::Controls, "touch: the DualSense's look: an entry of More opens");
			tap(100.f, 980.f);
			check(remote.Snapshot().zone == 1 && remote.Open(), "touch: and closes");
			kit::ShowWiiUButtons(true);
			check(tap(1750.f, 520.f) == InGameChoice::None && remote.Open() && remote.Snapshot().tilesOnly && remote.Snapshot().zone == 1, "touch: the touch that changes the look chooses nothing");
			tap(100.f, 980.f);
			check(remote.Snapshot().zone == 0 && remote.Open(), "touch: Back from More");
			tap(1540.f, 680.f);
			check(remote.Snapshot().tile == 5 && remote.Open(), "touch: a tile is chosen");
			tap(960.f, 498.f);
			check(remote.Snapshot().tile == 5 && remote.Snapshot().zone == 0, "touch: beside everything nothing happens");
			tap(960.f, 300.f);
			check(remote.Snapshot().page == MenuPage::SaveStates, "touch: Save States opens");
			tap(100.f, 980.f);
			check(remote.Snapshot().zone == 0 && remote.Open(), "touch: the Back corner closes it");
			for (int i = 0; i < 12; ++i)
				touch({i < 10, true, 0.3f + 0.03f * static_cast<float>(std::min(i, 9)), 0.5f});
			for (int i = 0; i < 4; ++i)
				touch({});
			check(remote.Snapshot().tile == 2, "touch pad: a slide to the right goes to the next tile");
			check(tap(370.f, 300.f) == InGameChoice::Resume && !remote.Open(), "touch: Resume");
			at(960.f, 1070.f, kHome);
			kit::ShowWiiUButtons(wiiU);
			check(remote.Open(), "a Wii Remote's HOME opens the menu, whatever button of the pad does");
			for (int i = 0; i < 20; ++i)
				at(960.f, 1070.f, 0);
			std::set<int> tiles, more;
			const auto everywhere = [&](std::set<int>& seen) {
				for (int y = 40; y < 1000; y += 20)
					for (int x = 40; x < 1900; x += 60)
					{
						at(static_cast<float>(x), static_cast<float>(y), 0);
						if (GamePointer().Over() == kCross)
							seen.insert(remote.Snapshot().zone == 0 ? remote.Snapshot().tile : remote.Snapshot().moreFocus);
					}
			};
			if (wiiU)
			{
				everywhere(tiles);
				at(960.f, 20.f, kTriangle);
				everywhere(more);
				at(960.f, 20.f, kCircle);
			}
			else
			{
				for (int y = 40; y < 1060; y += 20)
					for (int x = 40; x < 1900; x += 60)
					{
						at(static_cast<float>(x), static_cast<float>(y), 0);
						if (GamePointer().Over())
							(remote.Snapshot().zone == 0 ? tiles : more).insert(remote.Snapshot().zone == 0 ? remote.Snapshot().tile : remote.Snapshot().moreFocus);
					}
				// More has six of its nine on the screen: past its edge it goes on
				for (float y = 560.f; y < 900.f && remote.Snapshot().moreFocus < 8; y += 4.f)
					for (int i = 0; i < 3 || (GamePointer().Over() == kDown && i < 40); ++i)
					{
						at(1200.f, y, 0);
						if (remote.Snapshot().zone == 1)
							more.insert(remote.Snapshot().moreFocus);
					}
				for (float y = 830.f; y > 700.f; y -= 10.f)
				{
					at(1200.f, y, 0);
					more.insert(remote.Snapshot().moreFocus);
				}
			}
			check(tiles.size() == 6 && more.size() == 9, "every tile and every entry of More can be pointed at");
			for (int y = 40; y < 1060 && !(remote.Snapshot().zone == 0 && remote.Snapshot().tile == 1 && GamePointer().Over()); y += 20)
				for (int x = 40; x < 1900 && !(remote.Snapshot().zone == 0 && remote.Snapshot().tile == 1 && GamePointer().Over()); x += 60)
					at(static_cast<float>(x), static_cast<float>(y), 0);
			const ImVec2 tile = GamePointer().At();
			at(tile.x, tile.y, 0, "ingame-pointer.png");
			at(tile.x, tile.y, kCross);
			check(remote.Snapshot().page == MenuPage::SaveStates, "A opens the tile it is on");
			at(tile.x, tile.y, 0);
			std::set<int> slots;
			for (int y = 40; y < 1060; y += 40)
				for (int x = 40; x < 1900; x += 80)
				{
					at(static_cast<float>(x), static_cast<float>(y), 0);
					slots.insert(remote.Snapshot().stateFocus);
				}
			check(slots.size() == static_cast<size_t>(kStateSlots), "every slot can be pointed at");
			at(960.f, 1070.f, kHome);
			at(960.f, 1070.f, 0);
			check(chose == InGameChoice::None || !remote.Open(), "HOME closes it");
			keys.open = true;
			at(960.f, 1070.f, 0);
			std::set<std::pair<int, int>> reached;
			for (int y = 300; y < 1000; y += 25)
				for (int x = 40; x < 1900; x += 40)
				{
					at(static_cast<float>(x), static_cast<float>(y), 0);
					reached.emplace(keys.cursor.row, keys.cursor.col);
				}
			int rowCount = 0;
			const char* const* rows = KeyboardRows(false, false, rowCount);
			size_t all = 0;
			for (int i = 0; i < rowCount; ++i)
				all += std::strlen(rows[i]);
			check(reached.size() == all, "every key can be pointed at");
			ImVec2 key{}, done{};
			for (int y = 300; y < 1000; y += 25)
				for (int x = 40; x < 1900; x += 40)
				{
					at(static_cast<float>(x), static_cast<float>(y), 0);
					if (GamePointer().Over() == kCross && keys.cursor.row == 1 && keys.cursor.col == 2)
						key = GamePointer().At();
					if (GamePointer().Over() == kR1)
						done = GamePointer().At();
				}
			at(key.x, key.y, 0, "ingame-keyboard-pointer.png");
			at(key.x, key.y, kCross);
			at(done.x, done.y, 0);
			at(done.x, done.y, kCross);
			check(typed == std::string(1, rows[1][2]) + "!", "A types the key it is on, and Done under the keys is Done");
			at(0.f, 0.f, 0);
		}
		InGameMenu hold;
		hold.Configure(MenuButton::HoldOptions);
		NavFrame held;
		held.held = kOptions;
		held.pressed = kOptions;
		hold.Update(held, 1.f / 60.f);
		held.pressed = 0;
		for (int i = 0; i < 20; ++i)
			hold.Update(held, 1.f / 60.f);
		check(!hold.Open() && hold.Snapshot().hold > 0.f, "Hold Options: a short hold does not open it");
		{
			InGameMenu tap;
			tap.Configure(MenuButton::HoldOptions);
			NavFrame t;
			t.held = t.pressed = kOptions;
			tap.Update(t, 1.f / 60.f);
			t = NavFrame{};
			check(tap.Update(t, 1.f / 60.f) == InGameChoice::ShortOptions && !tap.Open(),
				  "Hold Options: a short press let go is the game's + (ShortOptions)");
		}
		for (int i = 0; i < 30; ++i)
			hold.Update(held, 1.f / 60.f);
		check(hold.Open(), "Hold Options: held for 0.6 s, it opens");
		held = NavFrame{};
		for (int i = 0; i < 5; ++i)
			hold.Update(held, 1.f / 60.f); // let go
		held.held = held.pressed = kOptions;
		hold.Update(held, 1.f / 60.f); // a press of Options closes it...
		held.pressed = 0;
		for (int i = 0; i < 60; ++i)
			hold.Update(held, 1.f / 60.f); // ...and held on for 1 s, it stays closed
		check(!hold.Open() && hold.Snapshot().hold == 0.f, "Hold Options: the press that closed it does not open it again");
		{
			// The Wii U software keyboard in a game (frontend/GameSession.cpp), typed on with the pad
			GameKeyboardView kb;
			kb.open = true;
			kb.maxLength = 16;
			std::string typedText;
			auto key = [&](uint32_t button) {
				NavFrame k;
				k.pressed = k.repeated = button;
				char c = 0;
				const KeyAction a = KeyboardInput(k, kb.cursor, false, c);
				if (a == KeyAction::Type)
					typedText.push_back(c);
				if ((a == KeyAction::Delete || a == KeyAction::Cancel) && !typedText.empty())
					typedText.pop_back();
				return a;
			};
			key(kDown);
			key(kTriangle);
			key(kCross); // Q
			key(kTriangle);
			key(kRight);
			key(kCross); // w
			key(kSquare);
			key(kCross); // w again
			key(kL1);
			key(kCross); // a symbol (the same place on the symbols page)
			check(typedText == "Qw@", "the software keyboard types with Cross, deletes with Square, shifts with Triangle, L1 symbols");
			key(kL1);
			check(key(kR1) == KeyAction::Done, "R1 is Done (Cemu's return)");
			std::snprintf(kb.text, sizeof(kb.text), "Player %s", typedText.c_str());
			h.custom = [&, kb](ImDrawList* dl) {
				if (game.Valid())
					dl->AddImage(game.id, ImVec2(0, 0), ImVec2(static_cast<float>(h.width), static_cast<float>(h.height)));
				DrawGameKeyboard(dl, h.gameFont, static_cast<float>(h.width), static_cast<float>(h.height), kb, h.gameLarge);
			};
			h.Step(0, true, "ingame-keyboard.png");
		}
		if (game.Valid())
			h.textures.Destroy(game);
		h.custom = nullptr;
		h.Close();
	}
	return ok;
}

// Home: the tiles, the pages, the dock and what its buttons open.
static int WiiUShots(Harness& h)
{
	h.skipSplash = true;
	if (!h.Init(false))
		return 1;
	// No settings.xml: this is the theme of a first start. Stored values: the ones of themes that are gone (Acrylic 1,
	// Pill 2, Cemu 3) give it too; the others are what was chosen.
	bool ok = UiSettings{}.theme == ThemeId::White;
	const ps5::ui::SettingInfo& info = ps5::ui::Info(ps5::ui::SettingId::Theme);
	const ThemeId was[] = {ThemeId::White, ThemeId::White, ThemeId::White, ThemeId::White, ThemeId::Dark, ThemeId::Blue,
						   ThemeId::Green, ThemeId::Orange, ThemeId::Red, ThemeId::Pink, ThemeId::Purple};
	for (int stored = 0; stored < static_cast<int>(std::size(was)); ++stored)
	{
		const int choice = static_cast<int>(was[stored]);
		ok = ok && ps5::ui::ChoiceOfStored(info, stored) == choice;
		ok = ok && ps5::ui::StoredValue(info, choice) == (stored >= 1 && stored <= 3 ? 0 : stored);
	}
	std::printf("theme: the default, and what older settings give: %s\n", ok ? "ok" : "FAILED");
	h.library->WaitForScan();
	for (int i = 0; i < 60; ++i)
		h.Step(0);
	h.Settle();
	h.Shot("wiiu-home.png");
	kit::ShowWiiUButtons(true); // a real GamePad is what the first player uses
	h.Shot("wiiu-home-gamepad.png");
	kit::ShowWiiUButtons(false);
	h.Press(kRight, 2);
	h.Press(kDown, 2);
	h.Shot("wiiu-home-start.png");
	h.Press(kDown);
	h.Press(kRight, 2);
	h.Shot("wiiu-dock.png");
	h.Press(kCross);
	h.Shot("system-updates.png");
	h.Press(kDown);
	h.Press(kCross);
	h.Shot("wiiu-patches.png");
	h.Press(kCircle);
	h.Press(kCross); // OK
	h.Press(kCircle);
	h.Press(kLeft, 2);
	h.Press(kCross);
	h.Shot("wiiu-library.png");
	h.Press(kL1);
	h.Press(kDown, 4);
	h.Press(kRight, 4);
	h.Press(kCross);
	h.Shot("wiiu-folders.png");
	h.Press(kL1, 2);
	h.Press(kUp);
	h.Press(kR2);
	h.Shot("wiiu-page2.png");
	h.Press(kSquare);
	h.Shot("wiiu-options.png");
	h.Press(kCircle);
	// The corner's controller: games 21 and 22 support one of the two, 23 both, and 21 gets its own.
	h.Press(kLeft, 2); // 21: the GamePad alone
	h.controllers.SetType(0, 2);
	h.Shot("wiiu-corner-gamepad-only.png");
	h.controllers.SetType(0, 1);
	h.Press(kRight); // 22: the Pro Controller alone
	h.Shot("wiiu-corner-pro-only.png");
	h.Press(kRight); // 23: both, player 1 on the GamePad
	h.Shot("wiiu-corner-both-gamepad.png");
	h.controllers.SetType(0, 2);
	h.Shot("wiiu-corner-both-pro.png");
	h.controllers.SetType(0, 1);
	h.controllers.ownTitle = h.TitleOf("Test Title 24");
	h.controllers.ownType = 2;
	h.Press(kRight); // 24: its own controllers say the Pro Controller
	h.Shot("wiiu-corner-own-pro.png");
	// System Updates: every state of the updater, and the dock's button while an update waits.
	{
		using State = ps5::titleupdate::State;
		auto check = [&ok](bool good, const char* what) {
			std::printf("system updates: %s: %s\n", what, good ? "ok" : "FAILED");
			ok = ok && good;
		};
		auto& u = h.system;
		h.Press(kCircle);
		h.Press(kLeft, 7);
		u.status.state = State::Available;
		u.status.version = "0.0.2";
		for (int i = 0; i < 160; ++i) // one round of the jumps
			h.Step(0, i % 8 == 0, i % 8 == 0 ? ("system-updates-jump-" + std::to_string(100 + i / 8) + ".png").c_str() : "");
		h.Press(kRight, 2);
		h.Shot("system-updates-dock.png");
		const int before = u.checks;
		h.Press(kCross);
		h.Shot("system-updates-available.png");
		check(u.checks == before, "one that is known is not looked for again");
		h.Press(kCross);
		h.Shot("system-updates-question.png");
		h.Press(kCircle);
		check(u.downloads == 0, "Circle says no");
		h.Press(kCross);
		h.Press(kCross);
		check(u.downloads == 1, "Cross downloads it");
		u.status.state = State::Downloading;
		u.status.done = 21000000;
		u.status.total = 48000000;
		u.status.speed = 5200000.;
		h.Step(0);
		h.Shot("system-updates-downloading.png");
		h.Press(kCircle);
		check(u.cancels == 1, "Circle cancels the download");
		u.status.state = State::Verifying;
		h.Step(0);
		h.Shot("system-updates-verifying.png");
		u.status.state = State::Ready;
		h.Step(0);
		h.Step(0, true, "system-updates-installing.png");
		check(u.installs == 0, "Installing... is shown first");
		for (int i = 0; i < 5; ++i)
			h.Step(0);
		check(u.installs == 1, "then it is installed, once");
		h.Shot("system-updates-installed.png");
		h.Press(kCircle);
		check(u.status.state == State::Installed && u.checks == before, "Circle does not leave it: the title has to close");
		u.status.state = State::Failed;
		u.status.error = "GitHub did not answer. Is the console online?";
		h.Step(0);
		h.Shot("system-updates-failed.png");
		h.Press(kCross);
		h.Press(kCross);
		check(u.checks == before + 1, "after a failure it looks again");
		u.status = {.state = State::UpToDate, .version = "0.0.1", .reinstall = true};
		h.Step(0);
		h.Shot("system-updates-newest.png");
		h.Press(kSquare);
		check(u.reinstalls == 1, "Square installs it again");
		h.Press(kCross);
		h.Press(kDown, 2);
		h.Press(kCross);
		h.Press(kDown, 3);
		h.Shot("system-updates-changes.png");
		h.Press(kCircle);
		h.Press(kCircle);
	}
	h.Close();
	return ok ? 0 : 1;
}

static int Shots(Harness& h)
{
	// As the console starts after L1 and R1 were held (Graphics > Refresh Rate was 120 Hz).
	if (!h.Init(false, "L1 and R1 were held at startup, so the refresh rate is set to 60 Hz."))
		return 1;
	for (int i = 0; i < 30; ++i)
		h.Step(0);
	h.Step(0, true, "splash.png");
	h.library->WaitForScan();
	for (int i = 0; i < 150; ++i) // the splash gone, the message shown (6 s)
		h.Step(0);
	h.Step(0, true, "home-start-notice.png");
	h.Settle();
	h.Shot("home.png"); // focus on the first tile
	// the header logo's glow, a quarter of its 4 s apart
	for (int k = 1; k <= 4; ++k)
	{
		for (int i = 0; i < 59; ++i) // 1 s at 60 frames a second, with the shot's own frame
			h.Step(0);
		char name[32];
		std::snprintf(name, sizeof(name), "logo-phase-%d.png", k);
		h.Step(0, true, name);
	}
	// Home arranged: a game picked up with a long Cross, moved, put down, put back, and by name again
	int homeOrderFailures = 0;
	{
		auto check = [&homeOrderFailures](bool ok, const char* what) {
			std::printf("home order: %s: %s\n", what, ok ? "ok" : "FAILED");
			homeOrderFailures += !ok;
		};
		const std::vector<uint64_t> games{1, 2, 3, 4};
		HomeOrder order;
		check(order.Places(games) == std::vector<int>{0, 1, 2, 3}, "by name before anything is moved");
		order.Move(games, 0, 2);
		check(order.arranged == std::vector<uint64_t>{2, 3, 1, 4}, "a game moves on, those between move up");
		order.Move(games, 3, 0);
		check(order.arranged == std::vector<uint64_t>{4, 2, 3, 1}, "and to the front");
		check(order.Places({1, 3, 4, 9}) == std::vector<int>{2, 1, 0, 3}, "one is away and one is new: the new one is last");
		order.Move({1, 3, 4, 9}, 3, 1);
		check(order.arranged == std::vector<uint64_t>{4, 2, 9, 3, 1}, "the one that is away keeps its place");
		check(HomeOrderFrom(HomeOrderText(order.arranged)) == order.arranged && HomeOrderFrom("x").empty() && HomeOrderFrom("").empty(), "kept as text");

		const auto hold = [&h](uint32_t button, int frames) {
			for (int i = 0; i < frames; ++i)
				h.Step(button);
			h.Step(0);
		};
		const int requests = h.launch.count;
		hold(kCross, 40);
		check(h.launch.count == requests, "a long Cross does not start the game");
		h.Press(kRight, 2);
		for (int i = 0; i < 4; ++i)
			h.Step(0);
		h.Step(kDown, true, "home-arrange-slide.png"); // the others on their way
		h.Step(0);
		h.Shot("home-arrange.png");
		h.Press(kDown, 4);
		h.Press(kOptions);
		h.Press(kSquare);
		check(h.homeOrder.saves == 0, "nothing is written before it is put down");
		h.Press(kCircle);
		check(h.homeOrder.saves == 0, "Circle puts it back");
		hold(kCross, 40);
		h.Press(kRight, 3);
		h.Press(kCross);
		check(h.homeOrder.saves == 1 && h.launch.count == requests, "Cross puts it down, once written, and starts nothing");
		const std::vector<uint64_t> now = HomeOrderFrom(h.homeOrder.text);
		check(now.size() > 4 && now[3] < now[0] && now[0] < now[1] && now[1] < now[2], "it is the fourth now");
		hold(kCross, 40);
		h.Press(kR2);
		h.Shot("home-arrange-page2.png");
		h.Press(kCross);
		h.Press(kSquare);
		h.Shot("home-arrange-menu.png");
		h.Press(kLeft); // the last entry
		h.Press(kCross);
		check(h.homeOrder.text.empty() && h.homeOrder.saves == 3, "Sort by Name");
		h.Press(kSquare);
		h.Press(kCircle);
		h.Press(kLeft, 12);
		h.Press(kUp, 2);
		h.Press(kL2);
		h.Press(kLeft, 12);
	}
	// The Wii Remote's cursor: where it points (RemotePointer.h), and the pages with it (Pointer.h)
	int pointerFailures = 0;
	{
		auto check = [&pointerFailures](bool ok, const char* what) {
			std::printf("pointer: %s: %s\n", what, ok ? "ok" : "FAILED");
			pointerFailures += !ok;
		};
		using ps5::input::RemotePointer;
		const float dt = 1.f / 60.f;
		const auto run = [dt](RemotePointer& p, RemotePointer::Sample s, float seconds) {
			for (float t = 0.f; t < seconds; t += dt)
				p.Step(s, dt);
		};
		{
			RemotePointer p;
			run(p, {}, 0.5f);
			check(!p.Shown(), "nothing seen, no MotionPlus: no cursor");
			run(p, {true, 0.5f, 0.5f}, 0.5f);
			check(p.Shown() && !p.ByGyro() && std::abs(p.X() - 0.5f) < 0.01f && std::abs(p.Y() - 0.5f) < 0.01f, "the sensor bar in the middle: the screen's middle");
			run(p, {true, 0.7f, 0.4f}, 1.f);
			const float x = p.X(), y = p.Y();
			check(std::abs(x - 0.77f) < 0.01f && y < 0.4f, "to the right and up");
			run(p, {true, 0.702f, 0.4f}, dt);
			check(std::abs(p.X() - x) < 0.001f, "a hand that trembles does not move it");
			p.Step({true, 0.2f, 0.4f}, dt);
			for (int i = 0; i < 4; ++i)
				p.Step({true, 0.2f, 0.4f}, dt);
			check(p.X() < 0.25f, "a fast movement is followed within five frames");
			const float before = p.X();
			p.Step({false, 0.f, 0.f, true, 0.f, 0.f}, dt);
			check(p.Shown() && p.ByGyro() && std::abs(p.X() - before) < 0.01f, "out of the bar's sight the MotionPlus goes on from there");
			run(p, {false, 0.f, 0.f, true, 0.f, -34.f}, 0.5f);
			check(std::abs(p.X() - before - 0.5f) < 0.03f, "17 degrees to the right: half the screen");
			const float edge = p.X();
			p.Step({true, 0.2f, 0.4f}, dt);
			check(std::abs(p.X() - edge) < 0.06f, "the bar is back: no jump");
			run(p, {true, 0.2f, 0.4f}, 1.5f);
			check(std::abs(p.X() - 0.095f) < 0.02f, "and soon where it points");
		}
		{
			RemotePointer p;
			run(p, {false, 0.f, 0.f, true, 1.1f, 0.9f}, 5.f); // a MotionPlus that is a little off
			const float x = p.X(), y = p.Y();
			run(p, {false, 0.f, 0.f, true, 1.1f, 0.9f}, 0.9f);
			check(std::abs(p.X() - x) + std::abs(p.Y() - y) < 0.004f, "a MotionPlus that is a little off does not drift");
			run(p, {false, 0.f, 0.f, true, 20.f, 0.9f, 1.5707963f}, 0.5f);
			check(p.X() > x + 0.2f && std::abs(p.Y() - y) < 0.12f, "on its right side, its up is the screen's right");
			p.Centre();
			check(p.X() == 0.5f && p.Y() == 0.5f, "in the middle again");
			run(p, {false, 0.f, 0.f, true, 1.1f, 0.9f}, 7.f);
			check(!p.Shown(), "put down: it goes");
			RemotePointer low;
			run(low, {true, 0.5f, 0.95f}, 0.5f);
			const float past = low.Y();
			run(low, {true, 0.5f, 0.75f}, 0.5f);
			check(past > 0.99f && low.Y() < 0.8f, "a sensor bar over the TV: the height follows");
		}
		const auto point = [&h](float x, float y, bool a = false) {
			h.pad.pointer = {true, x / 1920.f, y / 1080.f, 0.f, a};
			h.Step(a ? static_cast<uint32_t>(kCross) : 0u);
		};
		const auto click = [&](float x, float y) {
			point(x, y);
			point(x, y, true);
			point(x, y);
		};
		const int starts = h.launch.count;
		point(960.f, 500.f);
		h.pad.pointer.roll = -0.25f;
		h.Shot("pointer-home.png");
		for (int i = 0; i < 6; ++i)
			point(960.f, 500.f, true);
		for (int i = 0; i < 6; ++i)
			point(960.f + 60.f * i, 500.f, true);
		point(1300.f, 500.f);
		check(h.launch.count == starts, "A let go beside the game it was pressed on starts nothing");
		for (int i = 0; i < 40; ++i)
			point(960.f, 500.f, true);
		for (int i = 0; i < 20; ++i)
			point(960.f + 24.f * i, 500.f + 13.f * i, true);
		for (int i = 0; i < 20; ++i)
			point(1416.f, 747.f, true);
		h.Step(kCross, true, "pointer-carry.png");
		const int saved = h.homeOrder.saves;
		point(1416.f, 747.f);
		const std::vector<uint64_t> placed = HomeOrderFrom(h.homeOrder.text);
		// the test games' ids follow their names there: the eighth is the fifteenth now, those between moved up
		const bool there = placed.size() > 15 && placed[14] > placed[6] && placed[14] < placed[7] && placed[13] < placed[15] && std::is_sorted(placed.begin(), placed.begin() + 14);
		check(h.homeOrder.saves == saved + 1 && there && h.launch.count == starts, "held, carried and let go: it stays there");
		// A finger: on the real GamePad's screen, and (pad) on the DualSense's touch pad
		{
			const auto finger = [&h](TouchState touch, const char* name = nullptr) {
				h.pad.touch = touch;
				h.Step(0, name != nullptr, name);
			};
			const auto lift = [&] { for (int i = 0; i < 6; ++i) finger({}); };
			const auto slide = [&](bool pad, float x0, float y0, float x1, float y1) {
				for (int i = 0; i <= 10; ++i)
					finger({true, pad, x0 + (x1 - x0) * static_cast<float>(i) / 10.f, y0 + (y1 - y0) * static_cast<float>(i) / 10.f});
				lift();
				h.Settle();
			};
			h.pad.pointer = {};
			const int page = h.launcher.HomePage();
			for (const bool pad : {false, true})
			{
				slide(pad, 0.7f, 0.5f, 0.35f, 0.52f);
				check(h.launcher.HomePage() == page + 1, "touch: a slide to the left brings the next page");
				slide(pad, 0.35f, 0.5f, 0.7f, 0.5f);
				check(h.launcher.HomePage() == page, "touch: and to the right the one before");
			}
			slide(false, 0.5f, 0.4f, 0.5f, 0.7f);
			check(h.launch.count == starts && h.launcher.HomePage() == page, "touch: a slide starts nothing");
			// a finger that rests picks the game up, and carries it
			const int kept = h.homeOrder.saves;
			const auto carry = [&](float x, float y, int frames, const char* name = nullptr) {
				for (int i = 0; i < frames; ++i)
					finger({true, false, x / 1920.f, y / 1080.f}, i + 1 == frames ? name : nullptr);
			};
			carry(678.f, 246.f, 40);
			carry(960.f, 510.f, 20, "touch-carry.png");
			lift();
			h.Settle();
			check(h.homeOrder.saves == kept + 1 && HomeOrderFrom(h.homeOrder.text).size() > 7 && h.launch.count == starts, "touch: held, carried and lifted: the game stays there");
			// the page turns while a game is held at the side: the nearer to the edge the sooner
			const auto turns = [&](float x) {
				carry(678.f, 246.f, 40);
				int frames = 0;
				for (; frames < 200 && h.launcher.HomePage() == page; ++frames)
					carry(x, 510.f, 1);
				const int turned = h.launcher.HomePage();
				if (turned != page)
					for (int i = 0; i < 200 && h.launcher.HomePage() != page; ++i)
						carry(5.f, 510.f, 1);
				carry(678.f, 246.f, 60);
				lift();
				h.Settle();
				return turned == page ? 1000 : frames;
			};
			const int edge = turns(1915.f), near = turns(1760.f), away = turns(1660.f);
			std::printf("pointer: a page turns after %d frames at the edge, %d near it\n", edge, near);
			check(edge < 25 && near > edge * 2 && near < 70 && away == 1000, "touch: the nearer to the edge the finger is, the faster the pages turn");
			// on the touch pad it is the chosen game, from where it is
			for (int i = 0; i < 40; ++i)
				finger({true, true, 0.4f, 0.5f});
			const int before = h.homeOrder.saves;
			lift();
			h.Settle();
			check(h.homeOrder.saves == before && h.launch.count == starts, "touch pad: held and let go, the game is where it was");
			h.pad.touch = {};
		}
		click(1806.f, 536.f);
		h.Settle();
		h.Shot("pointer-page2.png");
		click(114.f, 536.f);
		h.Settle();
		click(1806.f, 1000.f);
		h.Settle();
		point(960.f, 480.f);
		h.Shot("pointer-menu.png");
		click(960.f, 40.f); // beside it
		h.Settle();
		check(h.launch.count == starts, "A beside everything does nothing");
		// + and - of the Remote turn the page, also while the hand moves over the games that slide past, or over the next page's edge
		{
			const auto turn = [&](uint32_t button, float x) {
				h.pad.pointer = {true, x / 1920.f, 520.f / 1080.f, 0.f, false};
				h.Step(button);
				for (int i = 0; i < 90; ++i)
					point(x + (i % 2 ? 60.f : 0.f), 520.f + (i % 3) * 15.f);
				return h.launcher.HomePage();
			};
			h.pad.pointer = {};
			h.Press(kCircle);
			const int before = turn(0, 960.f), next = turn(kR2, 960.f), back = turn(kL2, 960.f);
			check(before == 0 && next == 1 && back == 0, "+ and - turn the page while the hand moves");
			for (int i = 0; i < 90; ++i)
				point(1860.f + (i % 2 ? 20.f : 0.f), 260.f);
			check(h.launcher.HomePage() == 0, "the next page's edge under the hand does not turn it");
			h.pad.pointer = {};
			// Circle held on Home asks whether to close Cemu PS5
			const auto hold = [&](uint32_t button, int frames) {
				for (int i = 0; i < frames; ++i)
					h.Step(button);
				h.Step(0);
			};
			h.Press(kCircle);
			h.Settle();
			h.Press(kCircle); // to the dock and back, as before
			h.Settle();
			h.Shot("home-hints.png");
			hold(kCircle, 60);
			h.Settle();
			h.Shot("home-close.png");
			check(h.quits == 0, "a long Circle only asks");
			h.Press(kCircle);
			h.Settle();
			check(h.quits == 0, "Circle is no");
			hold(kCircle, 60);
			h.Press(kCross);
			check(h.quits == 1, "Cross is yes");
			h.Settle();
		}
		h.pad.pointer = {};
		h.Press(kCircle);
		// the settings: the dock's button, a category, a row
		click(1374.f, 990.f);
		h.Settle();
		point(1200.f, 290.f);
		h.Shot("pointer-settings.png");
		h.pad.pointer = {};
		h.Press(kCircle, 3);
		h.Settle();
		h.homeOrder.text.clear();
		h.Press(kSquare);
		h.Press(kLeft);
		h.Press(kCross);
		h.Press(kUp, 4);
		h.Press(kL2);
		h.Press(kLeft, 12);
	}
	h.Press(kRight, 2);
	h.Press(kDown);
	h.Shot("home-focus-tile09.png");
	h.Press(kUp);
	h.Press(kRight, 2);
	h.Shot("home-missing-art.png"); // Test Title 05 has neither icon nor boot picture
	h.Press(kR2);
	h.Shot("home-page2.png");
	h.Press(kL2);
	h.Press(kLeft, 4);
	h.Press(kDown);
	h.Press(kDown);
	h.Shot("home-actions.png"); // the Play button focused (Play itself: PlayShots, after these)
	h.Press(kUp);
	h.Press(kUp);
	h.Press(kTriangle);
	h.Shot("game-info.png");
	h.Press(kCircle);
	h.Press(kSquare);
	h.Shot("context-menu.png");
	// the game's own settings (the context menu's second item)
	int gameSettingsFailures = 0;
	{
		auto check = [&gameSettingsFailures](bool ok, const char* what) {
			std::printf("game settings: %s: %s\n", what, ok ? "ok" : "FAILED");
			if (!ok)
				++gameSettingsFailures;
		};
		auto& g = h.gameSettings;
		h.Press(kRight);
		h.Press(kCross);
		check(g.titleId != 0, "the page opens for the game");
		h.Shot("game-settings.png"); // nothing of its own
		h.Press(kDown, 2); // Use Update
		h.Press(kCross);
		check(g.own.useUpdate == 0, "the update can be left out");
		h.Shot("game-settings-update.png");
		h.Press(kTriangle);
		check(g.own.useUpdate == -1, "and used again");
		h.Press(kDown);
		h.Press(kRight, 3); // Mode: Multi-core recompiler
		check(g.mode == 2, "Mode is stepped from the value in use");
		h.Press(kDown, 3); // past Screen Layout: One Screen has no second screen to place
		h.Press(kRight, 2); // Upscale filter: FSR1
		check(g.own.Get(SettingId::UpscaleFilter) == 4 && g.global.upscaleFilter == 2, "FSR1 for this game");
		h.Shot("game-settings-upscale.png");
		h.Press(kDown);
		h.Press(kCross); // Async shader compile: off for this game
		check(g.own.Get(SettingId::AsyncShaderCompile) == 0 && g.global.asyncShaderCompile, "a toggle is the game's own, Settings is not changed");
		h.Press(kDown);
		h.Press(kCross); // Full sync at GX2DrawDone(): off for this game
		check(g.own.Get(SettingId::DrawDoneSync) == 0 && g.global.drawDoneSync, "Full sync at GX2DrawDone() for this game");
		h.Shot("game-settings-sync.png");
		h.Press(kUp, 5);
		h.Shot("game-settings-own.png");
		h.Press(kDown, 10); // TV: Volume
		h.Press(kRight, 4);
		check(g.own.Get(SettingId::TvVolume) == 70, "the volume in steps of 5%");
		h.Press(kTriangle);
		check(!g.own.Has(SettingId::TvVolume), "Triangle: it follows Settings again");
		h.Press(kRight, 4);
		const auto has = [&g](const char* label) {
			std::vector<GameSettingRow> rows;
			g.Rows(rows);
			return std::any_of(rows.begin(), rows.end(), [label](const GameSettingRow& row) { return row.label == label; });
		};
		check(!has("Gamepad: Volume") && !has("Second Screen Size"), "a device that is off has no volume, One Screen no second screen");
		h.Press(kDown, 2); // Own Controllers
		check(!has("Input settings"), "Input settings is not there while Own Controllers is off");
		h.Press(kCross);
		check(has("Input settings"), "and comes with it");
		h.Press(kDown);
		h.Shot("game-settings-controllers.png");
		h.Press(kCross);
		check(g.editing, "Input settings opens the game's own controllers");
		h.Shot("game-settings-input.png");
		h.Press(kCircle);
		check(!g.editing, "and gives everyone's back when it closes");
		h.Press(kSquare);
		check(g.AnyOwn(), "Square asks first");
		h.Shot("game-settings-reset.png");
		h.Press(kSquare);
		check(!g.AnyOwn(), "Square again removes all of them");
		h.Press(kCircle);
		check(g.saves == 1, "saved once, on leaving");
		h.Press(kSquare);
		h.Press(kRight);
	}
	// the game's Community Patches (the third item): Cemu's graphic packs window for one game
	h.Press(kRight);
	h.Press(kCross);
	h.Shot("graphic-packs.png"); // Graphics: Resolution (on) and its Active preset, Shadows, Mods: FPS++ ...
	h.Press(kDown);
	h.Press(kRight);
	h.Shot("graphic-packs-preset.png"); // Resolution's Active preset moved to 2560x1440
	h.Press(kDown, 2);
	h.Shot("graphic-packs-off.png"); // FPS++ focused: its description
	h.Press(kDown, 20);
	h.Shot("graphic-packs-download-row.png"); // the last row: Download latest community graphic packs
	h.Press(kCross);
	h.Step(0);
	h.Step(0);
	h.Step(0);
	h.Shot("graphic-packs-download-question.png"); // v1233 downloaded before: Cemu's question, Yes / No
	h.Press(kCross);
	for (int i = 0; i < 8; ++i)
		h.Step(0);
	h.packs.holdDownload = true;
	h.Shot("graphic-packs-downloading.png"); // Downloading graphic packs... with its bar, Cancel
	h.packs.holdDownload = false;
	for (int i = 0; i < 40; ++i)
		h.Step(0);
	h.Shot("graphic-packs-download-done.png"); // The graphic packs of v1234 are installed. OK
	h.Press(kCross);
	h.Press(kCircle); // the page closes, the settings written once
	std::printf("community patches: saved %d time(s) on leaving: %s\n", h.packs.saves, h.packs.saves == 1 ? "ok" : "FAILED");
	// the game's Mods (the fourth item)
	int modFailures = 0;
	{
		using Stage = ps5::ui::ModWork::Stage;
		auto check = [&modFailures](bool ok, const char* what) {
			std::printf("mods: %s: %s\n", what, ok ? "ok" : "FAILED");
			if (!ok)
				++modFailures;
		};
		auto& m = h.mods;
		h.Press(kSquare);
		h.Press(kRight, 3);
		h.Shot("game-menu.png");
		h.Press(kCross);
		h.Press(kDown);
		h.Shot("mods.png");
		h.Press(kCross);
		check(!m.rows[1].enabled, "Cross turns a mod off");
		h.Press(kCross);
		h.Press(ps5::ui::kL1);
		h.Press(ps5::ui::kL1);
		check(m.rows[0].name == "HD Textures" && m.rows[1].name == "Orchestral Music", "L1 moves it up, not past the top");
		h.Press(ps5::ui::kR1);
		check(m.rows[1].name == "HD Textures", "R1 moves it down");
		h.Press(kDown, 5);
		h.Shot("mods-add-row.png");
		h.Press(kCross); // the places
		h.Press(kDown);
		h.Press(kCross); // USB Drive 1: choose, up, keys, mods, wiiu
		h.Press(kDown, 3);
		h.Press(kCross);
		h.Press(kDown, 3);
		h.Shot("mods-browser.png"); // the folder and the ZIP files, no readme.txt
		h.Press(kCircle);
		check(m.added.empty(), "the browser left: nothing is added");
		h.Press(kCross);
		h.Press(kDown);
		h.Press(kCross);
		h.Press(kDown, 3);
		h.Press(kCross);
		h.Press(kDown, 4);
		h.Press(kCross);
		check(m.added == "/mnt/usb0/mods/Voices.ZIP", "a ZIP file is taken, whatever the case of its name");
		m.work.progress = 0.4f;
		h.Shot("mods-adding.png");
		h.Press(kCircle);
		check(m.cancels == 1, "Circle cancels");
		m.rows.push_back({"New Courses", true});
		m.work = {Stage::Done, 1.f, "New Courses is added and on."};
		h.Step(0);
		h.Step(0);
		h.Shot("mods-added.png");
		h.Press(kCross);
		h.Press(kDown, 5);
		h.Press(kCross);
		h.Press(kDown);
		h.Press(kCross);
		h.Press(kDown, 3);
		h.Press(kCross);
		h.Press(kDown, 2);
		h.Press(kCross);
		h.Press(kCross); // Choose This Folder
		check(m.added == "/mnt/usb0/mods/HD Textures", "a folder is taken");
		m.work = {Stage::Failed, 0.f, "No mod was found in it. A mod has a folder called content (or aoc) with the files it replaces."};
		h.Step(0);
		h.Step(0);
		h.Shot("mods-failed.png");
		h.Press(kCross);
		h.Press(kUp);
		h.Press(kSquare);
		h.Shot("mods-delete.png");
		h.Press(kCircle);
		check(m.rows.size() == 4, "Delete asks first");
		h.Press(kSquare);
		h.Press(kCross);
		h.Step(0);
		check(m.rows.size() == 3, "and deletes it");
		// a .cemod mod: off until the player allows what it asks for
		m.rows = {{"Orchestral Music", true}, {"Free Camera.cemod", false, true}, {"HD Textures", true}};
		h.Press(kCircle);
		h.Press(kSquare);
		h.Press(kRight, 3);
		h.Press(kCross);
		h.Press(kDown);
		h.Shot("mods-cemod.png");
		h.Press(kCross);
		h.Shot("mods-cemod-allow.png");
		h.Press(kCircle);
		check(!m.rows[1].enabled && m.allowed.empty(), "Circle: a .cemod mod stays off");
		h.Press(kCross);
		h.Press(kCross);
		check(m.rows[1].enabled && m.allowed == "Free Camera.cemod", "Allow turns it on");
		h.Shot("mods-cemod-on.png");
		h.Press(kCross);
		h.Press(kCross);
		check(m.rows[1].enabled, "one that was allowed is not asked about again");
		m.rows.clear();
		h.Press(kCircle);
		h.Press(kSquare);
		h.Press(kRight, 3);
		h.Press(kCross);
		h.Shot("mods-none.png");
		h.Press(kCircle);
	}
	// the game's Update (the fifth item)
	int updateFailures = 0;
	{
		using Stage = ps5::ui::UpdateStatus::Stage;
		auto check = [&updateFailures](bool ok, const char* what) {
			std::printf("update: %s: %s\n", what, ok ? "ok" : "FAILED");
			if (!ok)
				++updateFailures;
		};
		auto& u = h.updates;
		h.Press(kSquare);
		h.Press(kRight, 4);
		h.Shot("game-menu-update.png");
		h.Press(kCross);
		check(u.checks == 1, "looked for when it is opened");
		h.Shot("update-checking.png");
		h.Press(kCircle);
		check(u.cancels == 1 && u.answer == -1, "Circle cancels the check");
		u.status.stage = Stage::Question;
		u.status.version = 208;
		u.status.installed = true;
		u.status.installedVersion = 64;
		u.status.total = 3253469184ull;
		h.Step(0);
		h.Shot("update-question.png");
		h.Press(kCross);
		check(u.answer == 1, "Cross says yes");
		u.status.stage = Stage::Downloading;
		u.status.done = 800000000;
		for (int i = 0; i < 200; ++i)
			h.Step(0);
		u.status.done = 900000000;
		for (int i = 0; i < 200; ++i)
			h.Step(0);
		h.Shot("update-downloading.png");
		h.Press(kCircle);
		check(u.cancels == 2, "Circle cancels the download");
		u.status.stage = Stage::Finished;
		u.status.message = "Update v208 is installed.";
		h.Step(0);
		h.Shot("update-done.png");
		h.Press(kCross);
		h.Press(kSquare);
		h.Press(kRight, 4);
		h.Press(kCross);
		u.status.stage = Stage::Question;
		h.Step(0);
		h.Press(kCircle);
		check(u.checks == 2 && u.answer == 0, "Circle says no and closes it");
		h.Press(kSquare);
		h.Press(kRight, 4);
		h.Press(kCross);
		check(u.checks == 3, "it opens again");
		u.status.stage = Stage::Failed;
		u.status.message = "The update was not installed: there is not enough space: it needs 3.2 GB, and 1.1 GB are free. Nothing was changed.";
		h.Step(0);
		h.Shot("update-failed.png");
		h.Press(kCircle);
	}
	// the game's Shader Caches (the sixth item)
	int shaderCacheFailures = 0;
	{
		using ps5::ui::CacheDownloadStage;
		auto check = [&shaderCacheFailures](bool ok, const char* what) {
			std::printf("shader caches: %s: %s\n", what, ok ? "ok" : "FAILED");
			if (!ok)
				++shaderCacheFailures;
		};
		auto& c = h.shaderCaches;
		h.Press(kSquare);
		h.Press(kRight, 5);
		h.Press(kCross);
		h.Shot("shader-caches.png"); // what is cached, Download and Remove
		h.Press(kCross);
		check(c.downloads == 1, "Download asks the collection");
		c.status.stage = CacheDownloadStage::Question;
		c.status.bytes = 39804258;
		h.Shot("shader-caches-question.png");
		h.Press(kCross);
		check(c.answer == 1, "Yes downloads");
		c.status.stage = CacheDownloadStage::Downloading;
		c.status.progress = 0.4f;
		h.Shot("shader-caches-downloading.png");
		h.Press(kCircle);
		check(c.cancels == 1, "Circle cancels");
		c.status.stage = CacheDownloadStage::Finished;
		c.status.message = "13294 shaders and 22668 pipelines were added. The next start of the game compiles them once and can take several minutes.";
		c.info = {14106, 23872, true};
		h.Shot("shader-caches-done.png");
		h.Press(kCross);
		h.Press(kDown);
		h.Press(kCross);
		check(c.info.files, "Remove asks first");
		h.Shot("shader-caches-remove.png");
		h.Press(kCross);
		check(!c.info.files, "Yes removes them");
		h.Press(kCross);
		h.Shot("shader-caches-none.png");
		h.Press(kCircle);
	}
	h.Press(kCircle);
	h.Press(kCircle); // to the tabs
	h.Shot("home-tabs-focus.png");
	h.Press(kDown);
	h.Press(kR1);
	h.Press(kDown, 4);
	h.Shot("library.png");
	h.Press(kRight); // the saves
	h.Press(kDown, 2);
	h.Shot("library-saves.png");
	int saveFailures = 0;
	{
		using Stage = ps5::ui::SaveWork::Stage;
		auto check = [&saveFailures](bool ok, const char* what) {
			std::printf("saves: %s: %s\n", what, ok ? "ok" : "FAILED");
			if (!ok)
				++saveFailures;
		};
		auto& v = h.saves;
		const auto end = [&](Stage stage, const char* message) {
			v.work = {stage, 1.f, message};
			h.Step(0);
			v.work = {};
			h.Step(0);
		};
		h.Press(kCross);
		h.Shot("saves.png");
		h.Press(kCross);
		h.Shot("saves-actions.png");
		h.Press(kCross);
		h.Shot("saves-copy.png");
		h.Press(kCross); // Guest has one
		check(v.did.empty(), "copying over another save asks first");
		h.Shot("saves-replace.png");
		h.Press(kCircle);
		check(v.did.empty(), "Circle: nothing is copied");
		h.Press(kDown);
		h.Press(kCross); // Family has none
		check(v.did == "copy 1 3", "to an account without one: at once");
		v.work.progress = 0.6f;
		h.Shot("saves-copying.png");
		h.Press(kCircle);
		check(v.cancels == 1, "Circle cancels");
		end(Stage::Done, "The save was copied.");
		h.Shot("saves-copied.png");
		h.Press(kCross);
		h.Press(kCross);
		h.Press(kDown);
		h.Press(kCross); // Export: the places
		h.Shot("saves-export-place.png");
		h.Press(kDown);
		h.Press(kCross);
		h.Press(kCross); // Choose This Folder
		check(v.did.rfind("export 1 /mnt/usb0 ", 0) == 0 && v.did.size() > 11 && v.did.substr(v.did.size() - 9) == " - Player", "Export: a folder on the USB drive, the game's and the account's name");
		end(Stage::Done, "Exported to /mnt/usb0/A Game - Player 2026-12-27.zip.");
		h.Shot("saves-exported.png");
		h.Press(kCross);
		h.Press(kDown);
		h.Press(kCross);
		h.Shot("saves-delete.png");
		h.Press(kCircle);
		check(v.did.rfind("export", 0) == 0, "Delete asks first");
		h.Press(kCross);
		h.Press(kCross);
		check(v.did == "delete 1", "and deletes it");
		end(Stage::Done, "The save was deleted.");
		h.Press(kCross);
		h.Press(kDown, 2);
		h.Press(kCross); // the shared files
		h.Shot("saves-shared.png");
		h.Press(kCircle);
		h.Press(kDown, 5);
		h.Shot("saves-import-row.png");
		h.Press(kCross);
		h.Press(kDown);
		h.Press(kCross);
		h.Press(kDown, 3);
		h.Press(kCross);
		h.Press(kDown, 4);
		h.Press(kCross);
		h.Shot("saves-import-to.png");
		h.Press(kDown, 2);
		h.Press(kCross);
		check(v.did == "import 3 /mnt/usb0/mods/Voices.ZIP", "Import: a ZIP file, for an account without a save");
		end(Stage::OtherGame, "This save is of another game, or of the same game from another region: its title ID is 0005000010AABC00, and this game's is 0005000010AABB00.");
		h.Shot("saves-other-game.png");
		h.Press(kCross);
		check(v.did == "import 3 /mnt/usb0/mods/Voices.ZIP anyway", "another game's: only when it is said again");
		end(Stage::Failed, "The ZIP file is damaged.");
		h.Shot("saves-import-failed.png");
		h.Press(kCross);
		h.Press(kCircle);
		h.Press(kCircle);
		check(v.did.find("anyway") != std::string::npos, "and back in the Library");
		// from the game's menu, one that has no save yet
		h.Press(kLeft);
		h.Press(kSquare);
		h.Press(kDown, 2);
		h.Press(kRight);
		h.Shot("game-menu-saves.png");
		v.rows.clear();
		h.Press(kCross);
		h.Shot("saves-none.png");
		h.Press(kCircle);
		// the same menu's Save States, before Saves
		h.Press(kSquare);
		h.Press(kDown, 2);
		h.Press(kCross);
		h.Step(0);
		h.Step(0);
		h.Shot("states.png");
		h.Press(kTriangle);
		h.Shot("states-delete.png");
		check(h.states.there.size() == 3, "states: a state is not deleted at the first press");
		h.Press(kTriangle);
		check(h.states.there.size() == 2, "states: the second press deletes it");
		h.Press(kCross);
		check(h.launch.count == 0, "states: an empty slot starts nothing");
		h.Press(kDown);
		h.Press(kCross);
		check(h.launch.count == 0, "states: another version's starts nothing");
		h.Shot("states-version.png");
		h.states.there.clear();
		h.Press(kCircle);
		h.Press(kSquare);
		h.Press(kDown, 2);
		h.Press(kCross);
		h.Shot("states-none.png");
		h.Press(kCircle);
		h.states.missing = "/mnt/usb0/Cemu";
		h.Press(kSquare);
		h.Press(kDown, 2);
		h.Press(kCross);
		h.Shot("states-missing.png");
		h.states.missing.clear();
		h.Press(kCircle);
		h.states.there.push_back({4, "2026-12-29, 18:05", true, 60});
		h.states.reading = true;
		h.Press(kSquare);
		h.Press(kDown, 2);
		h.Press(kCross);
		h.Shot("states-reading.png");
		h.Press(kCross);
		h.states.reading = false;
		h.Step(0);
		h.Shot("states-read.png");
		h.states.there.clear();
		h.Press(kCircle);
		h.Press(kRight);
	}
	h.Press(kLeft); // back to the games
	// The next category, and into its rows: Left and Right turn the categories.
	const auto category = [&](int steps) {
		h.Press(kRight, steps);
		h.Press(kCross);
	};
	h.Press(kR1);
	h.Shot("settings-category.png");
	h.Press(kCross);
	h.Shot("settings.png");
	const int themes = ps5::ui::Info(ps5::ui::SettingId::Theme).choiceCount;
	for (int i = 1; i < themes; ++i) // the theme changes at once, and around to the first
	{
		h.Press(kRight);
		h.Shot(("settings-theme-" + std::to_string(i) + ".png").c_str());
	}
	h.Press(kRight);
	const unsigned writesBefore = h.store->Writes();
	h.Press(kDown);
	h.Press(kDown);
	h.Press(kRight); // Clock changed
	h.Shot("settings-changed.png");
	const unsigned writesInCategory = h.store->Writes() - writesBefore;
	h.Press(kCircle); // leaving the category saves once
	const unsigned writesLeavingCategory = h.store->Writes() - writesBefore;
	h.Press(kR1); // leaving Settings with nothing more changed: no write
	h.Shot("about.png");
	const unsigned writesLeavingSettings = h.store->Writes() - writesBefore;
	h.Press(kL1); // back to Settings: Clock set back to its default
	h.Press(kCross);
	h.Press(kDown);
	h.Press(kDown);
	h.Press(kLeft);
	h.Press(kCircle); // back to the categories: saved once more
	const unsigned writesSetBack = h.store->Writes() - writesBefore;
	int settingsFailures = 0;
	const auto settingsCheck = [&](bool ok, const char* what) {
		std::printf("settings: %s %s\n", ok ? "ok  " : "FAIL", what);
		settingsFailures += !ok;
	};
	{
		UiSettings v;
		settingsCheck(!SettingApplies(v, SettingId::VariableRefreshRate) && !SettingApplies(v, SettingId::SecondScreenSize) && !SettingApplies(v, SettingId::PadVolume) &&
						  SettingApplies(v, SettingId::TvVolume),
					  "at 60 Hz, with One Screen and the Gamepad's sound off, their settings are left out");
		v.refreshRate = RefreshRate::Hz120;
		v.screenLayout = 1;
		v.padDevice = 1;
		v.tvDevice = 0;
		settingsCheck(SettingApplies(v, SettingId::VariableRefreshRate) && SettingApplies(v, SettingId::SecondScreenPosition) && SettingApplies(v, SettingId::PadVolume) &&
						  !SettingApplies(v, SettingId::TvVolume) && !SettingApplies(v, SettingId::TvChannels),
					  "and are there when they do something");
	}
	h.Press(kCross);
	h.Press(kDown, 20);
	h.Shot("settings-general-end.png"); // Mode, Active account and the community patches, the last rows
	h.Press(kUp, 20);
	h.Press(kCircle);
	category(1);
	h.Shot("settings-graphics.png"); // Graphics: Display Resolution focused
	h.Press(kDown);
	h.Press(kRight); // Refresh Rate: 120 Hz (it applies at the next start: the restart mark and status line)
	h.Shot("settings-graphics-refresh.png");
	h.Press(kDown);
	h.Shot("settings-graphics-vrr.png"); // Variable Refresh Rate (VRR) focused, its description below
	h.Press(kDown);
	h.Press(kRight); // Screen Layout: Side by Side, and the second screen's rows come
	h.Shot("settings-graphics-layout.png");
	h.Press(kLeft);
	h.Press(kDown);
	h.Press(kRight, 2);
	h.Shot("settings-graphics-upscale.png"); // Upscale filter: FSR1
	h.Press(kLeft, 2);
	h.Press(kUp, 2);
	h.Press(kUp);
	h.Press(kLeft); // Refresh Rate back to 60 Hz
	h.Press(kCircle);
	category(1);
	h.Press(kDown);
	h.Shot("settings-audio.png"); // Audio: Cemu's Audio tab, the TV's Device focused (its box drawn before the label)
	h.Press(kCircle);
	category(1);
	h.Shot("settings-controls.png"); // Controls: Input settings, Phone GamePad and In-Game Menu Button
	h.Press(kDown);
	h.Press(kCross);
	h.Shot("phone-gamepad.png"); // on: the code
	std::printf("phone gamepad: the row turns it on and shows the code: %s\n", h.phonePad.on ? "ok" : "FAILED");
	h.phonePad.phone = true;
	for (int i = 0; i < 40; ++i)
		h.Step(0);
	h.Press(kTriangle);
	h.Shot("phone-gamepad-new-key.png"); // a phone connected, a new key made
	std::printf("phone gamepad: Triangle makes a new key: %s\n", h.phonePad.keys == 1 ? "ok" : "FAILED");
	h.phonePad.network = false;
	for (int i = 0; i < 40; ++i)
		h.Step(0);
	h.Shot("phone-gamepad-no-network.png");
	h.phonePad.network = true;
	h.Press(kCross);
	h.Shot("phone-gamepad-hidden.png"); // the row as it was, Enabled
	std::printf("phone gamepad: Cross hides the code, and it stays on: %s\n", h.phonePad.on ? "ok" : "FAILED");
	h.Press(kCross);
	h.Press(kSquare);
	std::printf("phone gamepad: Square turns it off: %s\n", !h.phonePad.on ? "ok" : "FAILED");
	h.Press(kUp);
	// Settings > Controls > Input settings (Cemu's input settings window), with made-up players
	int controllerFailures = 0;
	auto controllerCheck = [&](bool ok, const char* what) {
		std::printf("controllers: %s %s\n", ok ? "ok  " : "FAIL", what);
		if (!ok)
			++controllerFailures;
	};
	h.Press(kCross);
	controllerCheck(h.launcher.ControllersOpen(), "Input settings opens from Controls");
	h.Shot("controllers.png"); // the four players: what each holds and with which DualSense
	// a picture chosen: Player 2 gets a Wii Remote, held sideways, then the Nunchuck; saved at once
	h.Press(kRight);
	h.Press(kCross);
	h.Press(kRight, 2); // from the Pro Controller past the Classic Controller
	controllerCheck(h.launcher.ControllersOpen() && h.controllers.players[1].type == 2, "looking through the pictures changes nothing");
	h.Shot("controllers-choose.png");
	h.Press(kCross);
	controllerCheck(h.controllers.players[1].type == 4 && !h.controllers.players[1].sideways && h.controllers.players[1].motion[0], "Cross on the Wii Remote: pointed at the TV, with motion");
	controllerCheck(h.controllers.saves == 1, "and saved at once");
	h.Press(kCross);
	h.Press(kRight);
	h.Press(kCross);
	controllerCheck(h.controllers.players[1].sideways, "Wii Remote Sideways");
	h.Press(kCross);
	h.Press(kRight);
	h.Press(kCross);
	controllerCheck(h.controllers.players[1].extensions[1] && !h.controllers.players[1].sideways, "Wii Remote + Nunchuck");
	h.Shot("controllers-nunchuck.png");
	h.Press(kCross);
	h.Press(kCross);
	controllerCheck(h.controllers.saves == 3, "what the player has already is not written again");
	h.Press(kCross);
	h.Press(kRight);
	h.Press(kCross);
	controllerCheck(h.controllers.players[1].type == 0, "after the last picture the first: No Controller");
	h.Press(kCross);
	h.Press(kRight, 2);
	h.Press(kCross);
	controllerCheck(h.controllers.players[1].type == 2 && h.controllers.saves == 5, "and the Pro Controller again");
	h.Press(kLeft);
	h.controllers.players[1].motion[0] = false;
	h.controllers.saves = 0;
	h.Press(kOptions);
	h.Shot("controllers-player.png"); // More Settings: Profile, Emulated controller, Controller, Second Controller, Rumble, Use motion
	h.Press(kCircle);
	h.Press(kTriangle);
	for (int i = 0; i < 300; ++i) // the message before it is gone
		h.Step(0);
	h.Shot("controllers-buttons.png"); // Remap Buttons, A in focus
	h.Step(kCross);
	h.Step(0, true, "controllers-remap.png"); // "Press..."
	for (int i = 0; i < 5; ++i)
		h.Step(0);
	controllerCheck(h.controllers.captures == 1 && h.controllers.players[0].rows[0].value == "Circle", "a mapping takes the button pressed");
	controllerCheck(h.launcher.ControllersFocus() == 2, "after a mapping the focus moves to the next one, as in Cemu");
	h.Press(kSquare);
	controllerCheck(h.controllers.clears == 1 && h.controllers.players[0].rows[1].value.empty(), "Square clears a mapping");
	h.Press(kRight, 3); // the Right Axis
	h.Press(kDown, 4);
	h.Press(kCross);
	{
		const auto& rows = h.controllers.players[0].rows;
		controllerCheck(rows[16].value == "Y-Rotation+" && rows[17].value == "Y-Rotation-", "Invert: the right stick's up and down change places");
		h.Press(kDown);
		h.Press(kCross);
		controllerCheck(rows[18].value == "X-Rotation+" && rows[19].value == "X-Rotation-", "and its left and right");
		h.Shot("controllers-inverted.png");
		h.Press(kCross);
		h.Press(kUp);
		h.Press(kCross);
		controllerCheck(rows[16].value == "Y-Rotation-" && rows[17].value == "Y-Rotation+" && rows[18].value == "X-Rotation-" && rows[19].value == "X-Rotation+",
						"pressed again, both as they were");
	}
	h.Press(kLeft, 2); // the D-pad's column
	h.Press(kUp, 6);
	h.Press(kCircle);
	controllerCheck(h.controllers.saves == 1, "leaving a changed player saves it once (Cemu's \"profile saved\")");
	h.Shot("controllers-saved.png");
	h.Press(kTriangle);
	h.Press(kCircle);
	controllerCheck(h.controllers.saves == 1, "leaving an unchanged player writes nothing");
	// a second controller for Controller 1: DualSense 1 is skipped, a button of it, its own Rumble
	h.Press(kOptions);
	h.Press(kDown, 3);
	h.Press(kRight);
	controllerCheck(h.controllers.players[0].pads[0] == 0 && h.controllers.players[0].pads[1] == 1, "Second Controller: DualSense 2 (the first one's own is skipped)");
	h.Press(kDown, 3); // the second one's Rumble
	h.Press(kRight, 3);
	controllerCheck(h.controllers.players[0].rumble[1] == 30 && h.controllers.players[0].rumble[0] == 0, "each controller has its own Rumble row");
	h.Press(kUp, 3);
	h.Shot("controllers-second.png"); // Second Controller focused
	h.Press(kCircle);
	h.Press(kTriangle); // A
	h.controllers.captureFrom = 1;
	h.controllers.captureButton = "Up";
	h.Step(kCross);
	for (int i = 0; i < 6; ++i)
		h.Step(0);
	h.controllers.captureFrom = 0;
	h.controllers.captureButton = "Circle";
	h.Shot("controllers-second-buttons.png"); // A is DualSense 2's Up
	h.Press(kCircle);
	h.Press(kOptions);
	// its profile: Save As with the keyboard, a name that exists, load, delete
	h.Press(kCross);
	controllerCheck(h.launcher.ControllersFocus() == 0, "Profile is the page's first row, as in Cemu's window");
	h.Press(kCross);
	h.Press(kTriangle); // Shift
	h.Press(kDown);
	h.Press(kCross); // Q
	h.Shot("controllers-profile-name.png");
	h.Press(kR1);
	controllerCheck(h.controllers.profileSaves == 1 && h.controllers.profiles.count("Q") == 1, "Save As writes the profile typed");
	h.Shot("controllers-profiles.png");
	h.Press(kTriangle);
	controllerCheck(h.controllers.profileSaves == 1, "Triangle asks before it saves over a profile");
	h.Press(kTriangle);
	controllerCheck(h.controllers.profileSaves == 2, "and saves over it the second time");
	h.Press(kSquare);
	controllerCheck(h.controllers.profileDeletes == 0, "Square asks before it deletes one");
	h.Press(kUp); // another row: the question is gone
	h.Press(kDown);
	h.Press(kSquare);
	h.Press(kSquare);
	controllerCheck(h.controllers.profileDeletes == 1 && h.controllers.profiles.size() == 2, "and deletes it the second time");
	h.Press(kUp); // "One pad"
	h.Press(kCross);
	controllerCheck(h.controllers.profileLoads == 1 && h.controllers.players[0].pads[1] == -1 && h.controllers.used[0] == "One pad", "Cross loads a profile for the player");
	h.Press(kCircle);
	controllerCheck(h.controllers.saves == 4, "and the player is saved when its page is left"); // the second controller, its button, and now
	const int savesSoFar = h.controllers.saves;
	// every emulated controller of Cemu's list, in its order: Controller 3 from Disabled
	h.Press(kRight, 2);
	h.Press(kTriangle);
	h.Press(kOptions);
	h.Press(kDown); // Emulated controller
	h.Press(kRight);
	controllerCheck(h.controllers.players[2].type == 1, "Disabled, then Wii U GamePad (a second GamePad is allowed)");
	h.Press(kRight);
	controllerCheck(h.controllers.players[2].type == 2, "then Wii U Pro Controller");
	h.Press(kRight);
	controllerCheck(h.controllers.players[2].type == 3, "then Wii U Classic Controller");
	h.Shot("controllers-classic.png"); // the Classic Controller's rows
	h.Press(kRight);
	controllerCheck(h.controllers.players[2].type == 4, "then Wiimote");
	h.Shot("controllers-wiimote.png"); // Extensions: MotionPlus, Nunchuck; the sideways D-pad
	h.Press(kDown, 4); // Extensions: Nunchuck
	h.Press(kCross);
	controllerCheck(h.controllers.players[2].extensions[1] && !h.controllers.players[2].extensions[0], "Cross attaches the Nunchuck (and only it)");
	h.Press(kCircle);
	h.Press(kTriangle);
	h.Shot("controllers-wiimote-nunchuck.png"); // the upright D-pad and the Nunchuck's C, Z and stick
	h.Press(kCircle);
	controllerCheck(h.controllers.saves == savesSoFar + 1, "the Wiimote is saved when its page is left");
	// Cemu's limit of two GamePads: Controller 4 takes the second, then Controller 3 cannot have a third
	h.Press(kRight);
	h.Press(kOptions);
	h.Press(kDown); // Emulated controller
	h.Press(kRight);
	controllerCheck(h.controllers.players[3].type == 1, "Controller 4: a second Wii U GamePad");
	h.Press(kCircle);
	h.Press(kLeft);
	h.Press(kOptions);
	h.Press(kDown);
	h.Press(kLeft, 3);
	controllerCheck(h.controllers.players[2].type == 0, "Controller 3 back from Wiimote: Classic, Pro, then Disabled (no third GamePad, as in Cemu's list)");
	h.Press(kCircle);
	// the real Wii U GamePad's page: Square on the players, then R1
	{
		using Pad = ps5::ui::RealGamePad;
		h.Press(kSquare);
		h.Press(kR1);
		h.Shot("controllers-gamepad.png");
		h.Press(kCross);
		controllerCheck(h.controllers.gamePad.state == Pad::State::Pairing, "Cross pairs a GamePad");
		h.Shot("controllers-gamepad-pairing.png");
		h.Press(kCircle);
		controllerCheck(h.controllers.gamePad.state == Pad::State::Idle, "leaving the page stops the pairing");
		h.controllers.gamePad.state = Pad::State::Connected;
		h.controllers.gamePad.paired = true;
		h.controllers.gamePad.battery = 4;
		h.controllers.gamePad.adapter = "TP-Link 802.11ac WLAN Adapter";
		h.Press(kSquare);
		h.Press(kR1);
		h.Shot("controllers-gamepad-connected.png");
		h.Press(kSquare);
		controllerCheck(h.controllers.gamePadForgets == 0, "Square asks first");
		h.Press(kSquare);
		controllerCheck(h.controllers.gamePadForgets == 1, "and then forgets the GamePad");
		h.Press(kL1);
		h.Press(kCircle);
		h.Step(5.f);
	}
	// the real Wii Remotes' page: Square on the players
	{
		using Real = ps5::ui::RealRemotes;
		Real& real = h.controllers.real;
		h.Press(kSquare);
		for (int i = 0; i < 300; ++i) // the message before it is gone
			h.Step(0);
		h.Shot("controllers-real-no-adapter.png");
		h.Press(kCross);
		controllerCheck(h.controllers.pairs == 0, "without an adapter Pair does nothing");
		real.radio = Real::Radio::BarMode;
		h.Shot("controllers-real-bar-mode.png");
		real.radio = Real::Radio::Ready;
		real.bar = true;
		h.Shot("controllers-real-bar.png");
		real.result = Real::Result::Searching;
		real.secondsLeft = 48;
		h.Shot("controllers-real-bar-sync.png");
		real.places[0] = {true, false, false, 1};
		h.Press(kDown, 2);
		h.Press(kSquare, 2);
		controllerCheck(h.controllers.forgets == 0, "a DolphinBar's Remote is not Cemu's to forget");
		h.Press(kUp, 2);
		real = {};
		real.radio = Real::Radio::NeedsFirmware;
		real.adapter = "0bda:8771";
		h.Shot("controllers-real-firmware.png");
		real.adapter = "2357:0604";
		real.radio = Real::Radio::FirmwareMissing;
		h.Shot("controllers-real-firmware-missing.png");
		real.radio = Real::Radio::FirmwareComing;
		h.Shot("controllers-real-firmware-coming.png");
		real.sandboxed = true;
		h.Shot("controllers-real-sandbox.png");
		real.sandboxed = false;
		real.radio = Real::Radio::Ready;
		h.Press(kCross);
		controllerCheck(h.controllers.pairs == 1, "Cross searches");
		h.Shot("controllers-real-pairing.png");
		real.result = Real::Result::Connected;
		real.place = 0;
		real.places[0] = {true, true, false, 1};
		real.places[1] = {false, true, false, -1};
		h.Shot("controllers-real-connected.png");
		h.Press(kDown);
		h.Press(kCross);
		controllerCheck(!real.consoleRadio, "the console's Bluetooth: a question first");
		h.Shot("controllers-real-console.png");
		h.Press(kCircle);
		controllerCheck(h.launcher.ControllersOpen() && !real.consoleRadio, "Circle leaves it off");
		h.Press(kCross);
		h.Press(kCross);
		controllerCheck(real.consoleRadio, "Cross turns it on");
		h.Press(kCross);
		controllerCheck(!real.consoleRadio, "and off again without a question");
		h.Press(kDown, 2);
		h.Press(kSquare);
		controllerCheck(h.controllers.forgets == 0, "Square asks before it forgets one");
		h.Press(kSquare);
		controllerCheck(h.controllers.forgets == 1 && !real.places[1].paired && real.places[0].connected, "and forgets it the second time");
		h.Press(kCircle);
		controllerCheck(h.launcher.ControllersOpen(), "Circle goes back to the players");
		const auto before = h.controllers.players[1];
		h.controllers.players[1].type = 4;
		h.controllers.players[1].sideways = false;
		h.controllers.players[1].pads[0] = 4;
		h.Press(kLeft);
		for (int i = 0; i < 300; ++i) // the message before it is gone
			h.Step(0);
		h.Shot("controllers-real-player.png");
		h.controllers.players[1] = before;
		real = {};
	}
	h.Press(kCircle);
	controllerCheck(!h.launcher.ControllersOpen(), "Circle closes Input settings");
	h.Press(kCircle);
	h.Press(kLeft, 3);
	h.Press(kCross);
	h.Press(kDown, 6);
	h.Shot("settings-account.png"); // General: Active account, whose page Cross opens
	int accountFailures = 0;
	auto accountCheck = [&](bool ok, const char* what) {
		std::printf("account: %s %s\n", ok ? "ok  " : "FAIL", what);
		accountFailures += !ok;
	};
	auto account = [&]() -> const ps5::ui::AccountRow& {
		for (const auto& a : h.folders.accounts)
			if (a.active)
				return a;
		return h.folders.accounts.front();
	};
	h.Press(kCross);
	h.Press(kDown); // Mii name
	h.Shot("account.png");
	h.Press(kCross);
	h.Press(kSquare, 7); // "default" deleted
	h.Press(kTriangle); // Shift
	h.Press(kDown);
	h.Press(kCross); // Q
	h.Press(kTriangle);
	h.Press(kRight, 2);
	h.Press(kCross, 12); // e, ten at most
	h.Shot("account-name.png");
	h.Press(kR1);
	accountCheck(account().miiName == "Qeeeeeeeee", "the Mii name is typed, ten characters at most");
	h.Press(kDown); // Mii: the browser, M.2 Storage's files
	h.Press(kCross);
	h.Press(kDown, 2);
	h.Press(kCross);
	h.Press(kDown, 2); // notes.txt
	h.Press(kCross);
	h.Press(kDown, 8); // the answer comes; no row moves meanwhile
	accountCheck(!account().ownMii, "a file that is no Mii changes nothing");
	h.Press(kUp, 8);
	h.Press(kDown, 2);
	h.Press(kCross);
	h.Press(kDown, 2);
	h.Press(kCross);
	h.Press(kDown); // Player.ffsd
	h.Press(kCross);
	for (int i = 0; i < 12; ++i)
		h.Step(0);
	accountCheck(account().ownMii, "a Mii file is given to the account");
	h.Press(kSquare);
	accountCheck(account().ownMii, "Square asks before the Mii goes");
	h.Press(kSquare);
	accountCheck(!account().ownMii, "and gives back the default one the second time");
	h.Press(kDown, 2); // Gender
	h.Press(kCross);
	accountCheck(account().gender == 1, "Gender: Male");
	h.Press(kDown, 2); // Country
	h.Press(kCross);
	h.Press(kDown, 2); // by name: Not set, Japan, Poland, United Kingdom, United States
	h.Shot("account-country.png");
	h.Press(kCross);
	accountCheck(account().countryCode == "PL", "Country picked from Cemu's list");
	h.Press(kDown); // Network Service: nothing of a Wii U is there
	h.Press(kCross);
	accountCheck(h.folders.online.service == 0, "no online service without the files of a Wii U");
	h.Shot("account-online-not-set-up.png");
	h.Press(kDown); // Online play requirements: the folder they are in
	h.Shot("account-online-requirements.png");
	h.Press(kCross);
	h.Shot("account-online-folder.png");
	h.Press(kCross); // Console Storage
	h.Press(kCross); // Choose This Folder
	h.Step(0, true, "account-online-searching.png");
	for (int i = 0; i < 12; ++i)
		h.Step(0);
	accountCheck(h.folders.online.files && !h.folders.online.ready, "the files are taken from the folder chosen");
	h.Shot("account-online-found.png");
	h.Press(kDown); // Pretendo Network ID
	h.Shot("account-online-sign-in.png");
	const auto typePassword = [&](int qs) {
		h.Press(kDown);
		h.Press(kCross, qs); // q
		h.Press(kRight);
		h.Press(kCross); // w
	};
	h.Press(kCross);
	h.Press(kDown);
	h.Press(kCross, 3); // qqq
	h.Press(kR1);
	typePassword(3);
	h.Shot("account-online-password.png");
	h.Press(kR1);
	h.Step(0, true, "account-online-signing-in.png");
	for (int i = 0; i < 12; ++i)
		h.Step(0);
	accountCheck(h.folders.online.accountId.empty(), "a wrong password does not sign in");
	h.Shot("account-online-wrong-password.png");
	h.Press(kCross);
	h.Press(kDown);
	h.Press(kCross, 3);
	h.Press(kR1);
	typePassword(2);
	h.Press(kCircle);
	accountCheck(!h.folders.Running() && h.folders.online.accountId.empty(), "Circle at the password signs nobody in");
	h.Press(kCross);
	h.Press(kDown);
	h.Press(kCross, 3);
	h.Press(kR1);
	typePassword(2);
	h.Press(kR1);
	for (int i = 0; i < 12; ++i)
		h.Step(0);
	accountCheck(h.folders.online.accountId == "qqq" && h.folders.online.service == 2, "the right one does, and Pretendo is chosen");
	h.Shot("account-online-signed-in.png");
	h.Press(kSquare);
	accountCheck(!h.folders.online.accountId.empty(), "Square asks before it signs out");
	h.Press(kSquare);
	accountCheck(h.folders.online.accountId.empty() && h.folders.online.service == 0, "and signs out the second time");
	h.Press(kCross);
	h.Press(kDown);
	h.Press(kCross, 3);
	h.Press(kR1);
	typePassword(2);
	h.Press(kR1);
	for (int i = 0; i < 12; ++i)
		h.Step(0);
	h.Press(kUp, 2); // Network Service
	h.Press(kLeft);
	accountCheck(h.folders.online.service == 0, "Offline can be chosen");
	h.Press(kRight);
	accountCheck(h.folders.online.service == 2, "and Pretendo again");
	h.Press(kUp);
	h.Press(kDown); // its own line again
	h.Shot("account-online-pretendo.png");
	h.Press(kLeft);
	accountCheck(h.folders.online.service == 0, "and Offline again");
	h.Press(kDown, 4); // Delete, with one account
	h.Press(kCross);
	accountCheck(h.folders.accounts.size() == 1, "the only account is not deleted");
	h.Press(kUp); // Create new account
	h.Press(kCross);
	h.Press(kDown);
	h.Press(kCross); // q
	h.Press(kR1);
	accountCheck(h.folders.accounts.size() == 2 && account().miiName == "q", "an account made is the active one");
	h.Press(kDown);
	h.Press(kCross);
	h.Shot("account-delete.png");
	h.Press(kCircle);
	accountCheck(h.folders.accounts.size() == 2, "No keeps it");
	h.Press(kCross);
	h.Press(kCross);
	accountCheck(h.folders.accounts.size() == 1 && account().miiName == "Qeeeeeeeee", "Yes deletes it, and the other one is active");
	h.Press(kCircle);
	h.Press(kCircle);
	// Settings > Folders (the way Crux2's Settings > Folders works), drawn over the Settings screen. The
	// screens are pictured, and what they ask of the folder services is checked (folderFailures).
	int folderFailures = 0;
	auto folderCheck = [&](bool ok, const char* what) {
		std::printf("folders: %s %s\n", ok ? "ok  " : "FAIL", what);
		if (!ok)
			++folderFailures;
	};
	auto runJobs = [&] {
		for (int i = 0; i < 12; ++i) // the fake's jobs end after a few polls
			h.Step(0);
	};
	h.folders.Supply("keys"); // a keys.txt copied in earlier: Restore is offered for it
	category(4); // Folders
	h.Shot("settings-folders.png"); // Game Paths, Search USB Drives, Network Shares, Community Patch Folders, System Files, Custom MLC path, Data Folder
	h.Press(kCross); // open Game Paths
	h.Shot("folders-game-paths.png");
	h.Press(kDown, 2); // the "Add a Game Folder..." row
	h.Press(kCross); // the folder browser: the places
	h.Shot("folders-browser-places.png"); // Console Storage (/data), USB Drive 1, M.2 Storage, the share
	h.Press(kCross); // into Console Storage
	h.Shot("folders-browser.png"); // "Choose This Folder", "Up One Folder", the sub-folders
	h.Press(kDown); // "Up One Folder"
	h.Press(kCross); // back to the places
	h.Press(kDown, 3); // the share
	h.Press(kCross); // a share's folder is read as a job: "Reading the folder..." meanwhile
	h.Step(0, true, "folders-browser-reading.png");
	folderCheck(!h.folders.kinds.empty() && h.folders.kinds.back() == ps5::ui::FolderJobKind::ListFolder, "a share's folder is listed as a job");
	runJobs();
	h.Shot("folders-browser-share.png");
	h.Press(kCircle); // close the browser
	h.Press(kCircle); // close Game Paths → the Folders rows
	h.Press(kDown, 5); // Custom MLC path
	h.Press(kCross);
	h.Press(kCross); // "Choose a folder..." → the places
	h.Press(kDown, 3); // the share
	h.Press(kCross);
	runJobs();
	h.Press(kCross); // "Choose This Folder" on a share
	folderCheck(h.folders.MlcPath().empty(), "a share is refused as the MLC");
	for (int i = 0; i < 300; ++i) // the refusal's message runs out (4 s) before the next shots
		h.Step(0);
	h.Press(kCircle); // close the browser
	h.Press(kCircle); // close the MLC page → the Folders rows
	h.Press(kUp, 3); // Network Shares
	h.Press(kCross); // open Network Shares
	h.Shot("folders-shares.png"); // the shares, "Add a Network Share...", the default account's user and password
	h.Press(kCross); // edit the first share in the form
	h.Shot("folders-share-form.png"); // Type, Server, Share/Folder, Name, User, Password, Test, Save
	h.Press(kDown); // Server
	h.Press(kCross); // the on-screen keyboard
	h.Shot("folders-keyboard.png");
	h.Press(kL1); // the symbols page
	h.Shot("folders-keyboard-symbols.png");
	h.Press(kCircle); // cancel the keyboard
	h.Press(kUp); // Type
	h.Press(kCross); // NFS
	h.Shot("folders-share-form-nfs.png"); // Type, Server, Export, Name, User ID, Group ID, Test, Save
	h.Press(kDown, 20); // to the last row, and no further
	const int savesBefore = h.folders.shareSaves, accountBefore = h.folders.accountSaves;
	h.Press(kCross); // the last row is Save (an NFS share's uid and gid saved with it)
	folderCheck(h.folders.shareSaves == savesBefore + 1, "the NFS form's last row saves the share");
	folderCheck(h.folders.accountSaves == accountBefore + 1, "an NFS share's uid and gid are saved");
	// the form closed: Network Shares again; the default account's password row (2 shares, Add, User, Password)
	h.Press(kDown, 4);
	h.Press(kCross);
	h.Press(kCross); // type "1"
	h.Press(kR1); // done
	folderCheck(h.folders.accountSaves == accountBefore + 2 && h.folders.DefaultAccount().password == "1", "the default share account's password is saved");
	// A new share from the servers found and the server's shares (Crux2's FindNetShareServers and
	// PickFromNetShareServer): Triangle finds servers on every row, and lists the shares on Share / Folder.
	h.Press(kUp, 2); // "Add a Network Share..."
	h.Press(kCross); // a new SMB share
	h.Press(kDown, 2); // Share / Folder
	const size_t kindsBefore = h.folders.kinds.size();
	h.Press(kTriangle); // no server yet: refused, nothing asked of the network
	folderCheck(h.folders.kinds.size() == kindsBefore, "the shares are not listed before a server is given");
	for (int i = 0; i < 300; ++i) // its message runs out (4 s) before the next shots
		h.Step(0);
	h.Press(kUp); // Server
	h.Press(kTriangle); // Find Servers: "working..."
	h.Step(0, true, "folders-share-form-working.png");
	folderCheck(h.folders.kinds.back() == FolderJobKind::DiscoverServers && h.folders.Running() == 1, "Find Servers runs as a job");
	h.Press(kCircle); // cancels it, and the form stays
	folderCheck(h.folders.Running() == 0, "Circle cancels Find Servers");
	h.Press(kTriangle); // again
	runJobs();
	h.Shot("folders-server-pick.png"); // NAS (SMB and NFS), 192.168.1.31 (NFS), DESKTOP-PC (SMB)
	h.Press(kDown); // 192.168.1.31, NFS only
	h.Press(kCross);
	h.Press(kDown); // Export
	h.Press(kTriangle); // the server's exports
	runJobs();
	folderCheck(h.folders.lastJob.kind == FolderJobKind::ListShares && h.folders.lastJob.share.host == "192.168.1.31" && h.folders.lastJob.share.nfs,
				"picking an NFS-only server fills the server and the type; its exports are asked for");
	h.Press(kCircle); // the exports list closed, nothing picked
	h.Press(kUp); // Server
	h.Press(kTriangle);
	runJobs();
	h.Press(kDown, 2); // DESKTOP-PC, SMB only
	h.Press(kCross);
	h.Press(kDown, 3); // User
	h.Press(kCross);
	h.Press(kCross); // type "1"
	h.Press(kR1);
	h.Press(kUp, 2); // Share / Folder
	h.Press(kTriangle); // the server's shares, asked as the form's user
	runJobs();
	folderCheck(h.folders.lastJob.kind == FolderJobKind::ListShares && h.folders.lastJob.share.host == "192.168.1.40" && !h.folders.lastJob.share.nfs &&
					h.folders.lastJob.share.user == "1" && h.folders.lastJob.share.path.empty(),
				"picking an SMB-only server sets SMB; the shares are asked with the form's server and account");
	h.Shot("folders-share-pick.png"); // Games, Media, Public
	h.Press(kDown); // Media
	h.Press(kCross);
	h.Shot("folders-share-picked.png"); // the share filled in, and the hint to add the games' folder after it
	h.Press(kDown, 20); // Save
	h.Press(kCross);
	folderCheck(h.folders.lastSaved.host == "192.168.1.40" && !h.folders.lastSaved.nfs && h.folders.lastSaved.path == "Media" && h.folders.lastSaved.user == "1",
				"the share picked is saved with the server picked");
	h.Press(kCircle); // close Shares → the Folders rows
	h.Press(kDown, 2); // System Files
	h.Press(kCross); // open System Files
	h.Shot("folders-system-files.png"); // keys.txt (copied in: Restore offered), the shared fonts, otp.bin, seeprom.bin
	h.Press(kDown, 10);
	h.Shot("folders-system-files-mii.png"); // the four Mii files, the last rows
	h.Press(kUp, 10);
	h.Press(kSquare); // Restore asks first
	h.Shot("folders-system-files-restore.png");
	folderCheck(h.folders.restores == 0, "Restore asks before it deletes");
	h.Press(kSquare); // and deletes the copy on the second press
	folderCheck(h.folders.restores == 1, "Restore deletes the copy on the second press");
	h.Press(kCircle); // close System Files → the Folders rows
	h.Press(kUp); // Community Patch Folders
	h.Press(kCross);
	h.Shot("folders-graphic-pack-folders.png"); // the folder, "Add a Community Patch Folder..."
	h.Press(kSquare); // asks first
	h.Shot("folders-remove-asks.png");
	folderCheck(h.folders.GraphicPackFolders().size() == 1, "Square asks before a Community Patch Folder is removed");
	h.Press(kSquare);
	folderCheck(h.folders.GraphicPackFolders().empty(), "Square removes a Community Patch Folder");
	h.Press(kCircle); // close Graphic Pack Folders → the Folders rows
	h.Press(kDown, 3); // Save State Folder
	h.Shot("settings-folders-states.png");
	h.Press(kCross);
	h.Shot("folders-states.png");
	h.Press(kDown, 2); // M.2 Storage
	h.Press(kCross);
	h.folders.holdStates = true;
	for (int i = 0; i < 8; ++i)
		h.Step(0);
	h.Shot("folders-states-moving.png");
	folderCheck(h.folders.stateFolder.empty() && h.folders.dataMoves == 0, "Save State Folder: the folder in use changes once they are there");
	h.folders.holdStates = false;
	for (int i = 0; i < 30; ++i)
		h.Step(0);
	h.Shot("folders-states-done.png");
	folderCheck(h.folders.stateFolder == "/mnt/ext1/Cemu" && h.folders.stateMoves == 1, "Save State Folder: Cross moves the save states to the place");
	h.Press(kCross);
	h.folders.stateGone = "/mnt/ext1/Cemu";
	h.Press(kCircle);
	h.Press(kCross);
	h.Shot("folders-states-gone.png");
	h.folders.stateGone.clear();
	h.Press(kCircle);
	h.Press(kDown); // NFC Tag Folder
	h.Shot("settings-folders-nfc.png");
	h.Press(kCross);
	h.Shot("folders-nfc.png");
	h.Press(kCross);
	h.Press(kDown);
	h.Press(kCross);
	h.Press(kSquare);
	h.Press(kCross);
	folderCheck(h.folders.nfcFolder == "/mnt/usb0", "NFC Tag Folder: a folder is chosen");
	h.Shot("folders-nfc-after.png");
	h.Press(kCircle);
	h.Press(kDown); // Data Folder
	h.Shot("settings-folders-data.png");
	h.Press(kCross);
	h.Shot("folders-data.png"); // the folder in use, the places with their free space, "Another Folder..."
	h.Press(kDown); // USB Drive 1
	h.Press(kCross);
	h.Step(0);
	h.Step(0);
	h.Step(0);
	h.Shot("folders-data-question.png"); // move the data, or start there empty
	folderCheck(h.folders.dataMoves == 0 && h.folders.dataUses == 0, "Data Folder: nothing moves before the answer");
	h.Press(kCircle); // back to the places
	h.folders.dataThere = 900ull << 20;
	h.Press(kCross);
	for (int i = 0; i < 4; ++i)
		h.Step(0);
	h.Shot("folders-data-question-there.png"); // the folder holds Cemu data already
	h.Press(kCross); // "Move the Data There"
	folderCheck(h.folders.dataMoves == 1, "Data Folder: Move the Data There moves it");
	for (int i = 0; i < 12; ++i)
		h.Step(0);
	h.folders.holdData = true;
	h.Shot("folders-data-moving.png");
	h.Press(kCross); // nothing to choose while it moves
	h.folders.holdData = false;
	h.Press(kCircle); // Cancel
	h.Shot("folders-data-cancelled.png");
	folderCheck(h.folders.data.path == "/data/cemu", "Data Folder: a cancelled move leaves the folder");
	h.Press(kCross); // OK → the places, the first focused again or the one before
	h.Press(kUp, 5);
	h.Press(kDown);
	h.Press(kCross);
	for (int i = 0; i < 4; ++i)
		h.Step(0);
	h.Press(kCross);
	for (int i = 0; i < 80; ++i)
		h.Step(0);
	h.Shot("folders-data-done.png");
	folderCheck(h.folders.data.path == "/mnt/usb0/Cemu", "Data Folder: the data moved to the drive");
	h.Press(kCross);
	h.Press(kDown, 5); // "Another Folder..."
	h.Press(kCross);
	h.Press(kDown, 3); // the share
	h.Press(kCross);
	runJobs();
	h.Press(kCross); // "Choose This Folder" on a share
	h.Shot("folders-data-refused.png");
	folderCheck(h.folders.data.path == "/mnt/usb0/Cemu" && h.folders.dataMoves == 2, "Data Folder: a share is refused");
	h.Press(kCircle); // close Data Folder → the Folders rows
	h.Press(kCircle); // the Folders actions → the category list
	category(1);
	h.Shot("settings-debug.png"); // Debug: Boot Log focused, its description below
	h.Press(kRight); // Boot Log changed: it applies at the next start (the restart mark and status line)
	h.Shot("settings-debug-restart.png");
	h.Press(kLeft); // and back
	h.Press(kDown, 3);
	h.Shot("settings-debug-capability.png"); // Debug: Capability Dump focused
	h.Press(kDown);
	h.Shot("settings-debug-cpu-test.png"); // Debug: CPU Test Program focused
	h.Press(kDown);
	h.Shot("settings-debug-title-test.png"); // Debug: Title Mount Test focused
	h.Press(kDown, 2);
	h.Shot("settings-debug-guest-crash.png"); // Debug: Guest Crash Test focused
	h.Press(kUp, 7);
	h.Press(kCircle); // Debug actions → the category list

	h.Press(kL1);
	h.Press(kL1);
	h.Press(kOptions);
	h.Shot("main-menu.png");
	h.Press(kCross);
	controllerCheck(h.launcher.ControllersOpen(), "Options, then Cross: the controllers");
	h.Press(kCircle);
	h.Press(kOptions);
	h.Press(kRight);
	h.Press(kCross);
	h.Shot("phone-gamepad-from-home.png");
	controllerCheck(h.phonePad.on && h.launcher.CurrentTab() == Tab::Settings, "Options, Phone GamePad: its row in Settings, opened");
	h.Press(kCross);
	controllerCheck(h.launcher.CurrentTab() == Tab::Home, "hiding the code goes back to Home");
	h.pad.connected = 0;
	h.Shot("no-controller.png");
	h.pad.connected = 1;
	h.Settle();
	// The visits after the set-back each change a value and change it back: nothing to save.
	const unsigned writesAtEnd = h.store->Writes() - writesBefore;
	std::printf("settings writes: %u in the category, %u after leaving it, %u after leaving Settings, %u after the set-back, %u at the end "
				"(want 0, 1, 1, 2, 2)\n",
				writesInCategory, writesLeavingCategory, writesLeavingSettings, writesSetBack, writesAtEnd);
	std::printf("textures: %u created, %u destroyed; bad texture references in draw data: %u\n", h.textures.created, h.textures.destroyed,
				g_badTextures);
	h.Close();
	const bool writesRight = writesInCategory == 0 && writesLeavingCategory == 1 && writesLeavingSettings == 1 && writesSetBack == 2 && writesAtEnd == 2;
	// The share form's pick lists on their own (FoldersUI with a fake of its own), for what the screens say.
	{
		ps5::preview::FakeFolderServices fake;
		FoldersUI ui;
		ui.Bind(&fake);
		ui.Open(FoldersUI::Page::Shares);
		auto press = [&](uint32_t button, int times = 1) {
			for (int i = 0; i < times; ++i)
			{
				NavFrame in;
				in.pressed = in.repeated = button;
				ui.Input(in, 1.f / 60.f);
				ui.Input(NavFrame{}, 1.f / 60.f);
			}
		};
		auto finish = [&] {
			for (int i = 0; i < 12; ++i)
				ui.Input(NavFrame{}, 1.f / 60.f);
		};
		press(kDown, 2); // "Add a Network Share..."
		press(kCross);
		press(kDown, FoldersUI::kShareFormPathRow);
		press(kTriangle);
		folderCheck(ui.Message() == "Give the share's server first." && !ui.JobRunning(), "listing the shares with no server says to give it first");
		press(kUp);
		fake.noServers = true;
		press(kTriangle);
		finish();
		folderCheck(!ui.Picking() && ui.JobText() == "No computer answered on the SMB or NFS port on this network. Type its address instead.",
					"no server found: says so, and to type its address");
		fake.noServers = false;
		press(kTriangle);
		folderCheck(ui.JobRunning() && ui.JobText() == "working...", "Find Servers: working...");
		press(kCircle);
		folderCheck(!ui.JobRunning() && fake.Running() == 0 && ui.Active() && !ui.Picking() && ui.JobText() == "Cancelled.",
					"Circle cancels the job and the form stays");
		press(kTriangle);
		finish();
		folderCheck(ui.Picking(), "the servers found are a pick list");
		press(kDown);
		press(kCross);
		folderCheck(!ui.Picking() && ui.Form().host == "192.168.1.31" && ui.Form().nfs, "the server picked fills the server and the type (NFS only)");
		press(kDown);
		fake.noShares = true;
		press(kTriangle);
		finish();
		folderCheck(!ui.Picking() && ui.JobText() == "The server exports no folder.", "an empty export list says so");
		fake.noShares = false;
		press(kTriangle);
		finish();
		press(kCircle);
		folderCheck(ui.Active() && !ui.Picking() && ui.Form().path.empty(), "Circle backs out of the exports, nothing picked");
		press(kTriangle);
		finish();
		press(kCross);
		folderCheck(ui.Form().path == "/volume1/games" && ui.JobText() == "Add a folder inside the export to the path if the games are in one.",
					"the export picked fills the path, and the hint follows");
		press(kUp);
		fake.moreServers = 40;
		press(kTriangle);
		finish();
		press(kDown, 60); // to the last row of a long list, and no further
		press(kCross);
		folderCheck(ui.Form().host == "192.168.1.139" && !ui.Form().nfs, "a long server list scrolls to its last row; an SMB-only server sets SMB");
		press(kDown);
		fake.noShares = true;
		press(kTriangle);
		finish();
		folderCheck(ui.JobText() == "The server shares no folder this account can see.", "an empty share list says so");
		fake.noShares = false;
		press(kTriangle);
		finish();
		press(kCross);
		folderCheck(ui.Form().path == "Games" && ui.JobText() == "Add the folder with the games after the share (Games/WiiU) if they are in one.",
					"the share picked fills the path, and the hint follows");
		ui.Close();
	}
	std::printf("folders: %s\n", folderFailures == 0 ? "all checks passed" : "FAILED");
	const bool playRight = PlayShots(h);
	std::printf("controllers: %s\n", controllerFailures == 0 ? "all checks passed" : "FAILED");
	std::printf("account: %s\n", accountFailures == 0 ? "all checks passed" : "FAILED");
	return (writesRight && g_badTextures == 0 && settingsFailures == 0 && folderFailures == 0 && controllerFailures == 0 && accountFailures == 0 && gameSettingsFailures == 0 && shaderCacheFailures == 0 && modFailures == 0 && saveFailures == 0 && homeOrderFailures == 0 && pointerFailures == 0 && updateFailures == 0 && playRight) ? 0 : 2;
}

static int Bench(Harness& h)
{
	if (!h.Init(false))
		return 1;
	h.library->WaitForScan();
	h.Settle();
	// Steady state on Home: nothing pressed.
	h.cpuMs = 0;
	h.frames = 0;
	g_allocations = 0;
	g_counting = true;
	for (int i = 0; i < 600; ++i)
		h.Step(0);
	g_counting = false;
	const unsigned long long idleAllocs = g_allocations;
	const double idleMs = h.cpuMs / h.frames;
	const int idleVertices = h.vertices;
	// Moving across the first page (its art already loaded), then the Library list.
	for (int i = 0; i < 6; ++i)
		h.Press(kRight);
	h.Press(kLeft, 6);
	h.Settle();
	h.cpuMs = 0;
	h.frames = 0;
	g_allocations = 0;
	g_counting = true;
	for (int round = 0; round < 20; ++round)
	{
		for (int i = 0; i < 5; ++i)
		{
			h.Step(kRight);
			for (int k = 0; k < 6; ++k)
				h.Step(0);
		}
		for (int i = 0; i < 5; ++i)
		{
			h.Step(kLeft);
			for (int k = 0; k < 6; ++k)
				h.Step(0);
		}
	}
	g_counting = false;
	const unsigned long long navAllocs = g_allocations;
	const double navMs = h.cpuMs / h.frames;
	// The textures the atlas grew out of are freed by the per-frame update: one is left.
	const int atlasTextures = h.atlas->TexList.Size;
	std::printf("font atlas textures kept: %d (want 1)\n", atlasTextures);
	std::printf("home, idle:       %.3f ms a frame (UI code + ImGui, no rasteriser), %d vertices, %llu heap allocations in 600 frames\n", idleMs,
				idleVertices, idleAllocs);
	std::printf("home, navigating: %.3f ms a frame, %llu heap allocations in %u frames\n", navMs, navAllocs, h.frames);
	h.Close();
	return (idleAllocs == 0 && navAllocs == 0 && atlasTextures == 1) ? 0 : 3;
}

int main(int argc, char** argv)
{
	if (argc < 4)
	{
		std::fprintf(stderr, "usage: preview shots RESOURCES TITLES OUT [WxH] | preview bench RESOURCES TITLES\n");
		return 64;
	}
	Harness h;
	h.width = 1920;
	h.height = 1080;
	h.resources = argv[2];
	h.titles = argv[3];
	const std::string mode = argv[1];
	if (std::getenv("PREVIEW_WIIU_BUTTONS"))
		kit::ShowWiiUButtons(true);
	if (mode == "shots")
	{
		if (argc < 5)
			return 64;
		h.out = argv[4];
		if (argc > 5)
			std::sscanf(argv[5], "%dx%d", &h.width, &h.height);
		if (argc > 6)
		{
			static constexpr std::pair<const char*, ThemeId> names[] = {
				{"white", ThemeId::White}, {"dark", ThemeId::Dark}, {"blue", ThemeId::Blue}, {"green", ThemeId::Green},
				{"orange", ThemeId::Orange}, {"red", ThemeId::Red}, {"pink", ThemeId::Pink}, {"purple", ThemeId::Purple}};
			for (const auto& [name, id] : names)
				if (std::strcmp(argv[6], name) == 0)
					h.theme = id;
		}
		if (argc > 7 && std::strcmp(argv[7], "home") == 0)
			return WiiUShots(h);
		return Shots(h);
	}
	if (mode == "bench")
	{
		h.out = "/tmp";
		if (const char* tmp = std::getenv("TMPDIR"))
			h.out = tmp;
		return Bench(h);
	}
	return 64;
}
