#include "imgui_extension.h"
#include "WindowSystem.h"
#include "Cafe/HW/Latte/Renderer/Renderer.h"
#include "resource/IconsFontAwesome5.h"
#include "resource/resource.h"
#ifdef ENABLE_OPENGL
#include "imgui_impl_opengl3.h"
#endif
#ifdef ENABLE_VULKAN
#include "imgui_impl_vulkan.h"
#endif
#include "input/InputManager.h"

// <imgui_internal.h>
template<typename T> static T ImMin(T lhs, T rhs) { return lhs < rhs ? lhs : rhs; }
template<typename T> static T ImMax(T lhs, T rhs) { return lhs >= rhs ? lhs : rhs; }
static ImVec2 ImRotate(const ImVec2& v, float cos_a, float sin_a) { return ImVec2(v.x * cos_a - v.y * sin_a, v.x * sin_a + v.y * cos_a); }

int rotation_start_index;
void ImRotateStart()
{
	rotation_start_index = ImGui::GetWindowDrawList()->VtxBuffer.Size;
}

ImVec2 ImRotationCenter()
{
	ImVec2 l(FLT_MAX, FLT_MAX), u(-FLT_MAX, -FLT_MAX); // bounds

	const auto& buf = ImGui::GetWindowDrawList()->VtxBuffer;
	for (int i = rotation_start_index; i < buf.Size; i++)
		l = ImMin(l, buf[i].pos), u = ImMax(u, buf[i].pos);

	return ImVec2((l.x + u.x) / 2, (l.y + u.y) / 2); // or use _ClipRectStack?
}

void ImRotateEnd(float rad, ImVec2 center)
{
	const float s = sin(rad);
	const float c = cos(rad);
	center = ImRotate(center, s, c) - center;

	auto& buf = ImGui::GetWindowDrawList()->VtxBuffer;
	for (int i = rotation_start_index; i < buf.Size; i++)
		buf[i].pos = ImRotate(buf[i].pos, s, c) - center;
}

uint8* extractCafeDefaultFont(sint32* size);
sint32 g_font_size = 0;
uint8* g_font_data = nullptr;
#if !BOOST_OS_WINDOWS
extern int const g_fontawesome_size;
extern char const g_fontawesome_data[];
#endif
std::unordered_map<int, ImFont*> g_imgui_fonts;
std::stack<int> g_font_requests;

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
static std::vector<unsigned char> s_interface_font, s_interface_names_font;
static std::array<std::vector<unsigned char>, 2> s_interface_buttons; // the DualSense's, the Wii U GamePad's
static float s_interface_buttons_size, s_interface_buttons_drop; // in the text's size
static std::vector<ImWchar> s_interface_ranges, s_interface_names_ranges;
constexpr int kInterfaceFont = 100000; // the keys of its sizes in g_imgui_fonts start here

void ImGui_SetInterfaceFont(std::vector<unsigned char> file, std::vector<ImWchar> ranges, std::vector<unsigned char> namesFile, std::vector<ImWchar> namesRanges,
							 std::array<std::vector<unsigned char>, 2> buttonsFiles, float buttonsSize, float buttonsDrop)
{
	s_interface_font = std::move(file);
	s_interface_ranges = std::move(ranges);
	s_interface_names_font = std::move(namesFile);
	s_interface_names_ranges = std::move(namesRanges);
	s_interface_buttons = std::move(buttonsFiles);
	s_interface_buttons_size = buttonsSize;
	s_interface_buttons_drop = buttonsDrop;
}

ImFont* ImGui_GetInterfaceFont(float size)
{
	return ImGui_GetFont(s_interface_font.empty() ? size : (float)(kInterfaceFont + (int)size));
}
#endif

void ImGui_PrecacheFonts()
{
	while (!g_font_requests.empty())
	{
		const int size = g_font_requests.top();
		g_font_requests.pop();
		
		auto& io = ImGui::GetIO();
		cemu_assert(io.Fonts->Locked == false);

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		if (size >= kInterfaceFont)
		{
			if (g_imgui_fonts.find(size) != g_imgui_fonts.cend())
				continue;
			void* data = IM_ALLOC(s_interface_font.size()); // the atlas frees it
			std::memcpy(data, s_interface_font.data(), s_interface_font.size());
			ImFontConfig config{};
			config.OversampleH = 2;
			config.OversampleV = 1;
			g_imgui_fonts[size] = io.Fonts->AddFontFromMemoryTTF(data, (int)s_interface_font.size(), (float)(size - kInterfaceFont), &config, s_interface_ranges.data());
			for (size_t i = 0; i < s_interface_buttons.size(); ++i)
			{
				const std::vector<unsigned char>& file = s_interface_buttons[i];
				if (file.empty())
					continue;
				void* buttons = IM_ALLOC(file.size());
				std::memcpy(buttons, file.data(), file.size());
				static const ImWchar kButtons[2][3] = {{0xE000, 0xE03F, 0}, {0xE040, 0xE07F, 0}}; // ui/Icons.h kGlyphRange, kWiiUGlyphRange
				ImFontConfig merged{};
				merged.MergeMode = true;
				merged.GlyphOffset.y = (float)(size - kInterfaceFont) * s_interface_buttons_drop;
				io.Fonts->AddFontFromMemoryTTF(buttons, (int)file.size(), (float)(size - kInterfaceFont) * s_interface_buttons_size, &merged, kButtons[i]);
			}
			if (!s_interface_names_font.empty())
			{
				void* names = IM_ALLOC(s_interface_names_font.size());
				std::memcpy(names, s_interface_names_font.data(), s_interface_names_font.size());
				config.MergeMode = true;
				io.Fonts->AddFontFromMemoryTTF(names, (int)s_interface_names_font.size(), (float)(size - kInterfaceFont), &config, s_interface_names_ranges.data());
			}
			g_renderer->Flush(true);
			g_renderer->DeleteFontTextures();
			continue;
		}
#endif
		if (g_font_size == 0)
			g_font_data = extractCafeDefaultFont(&g_font_size);

		ImFontConfig cfg{};
		cfg.FontDataOwnedByAtlas = false;
		//cfg.FontData = g_font_data;
		//cfg.FontDataSize = g_font_size;
		//cfg.SizePixels = size;
		ImFont* font = io.Fonts->AddFontFromMemoryTTF(g_font_data, g_font_size, (float)size, &cfg);

		ImFontConfig cfgmerge{};
		cfgmerge.FontDataOwnedByAtlas = false;
		cfgmerge.MergeMode = true;
		cfgmerge.GlyphMinAdvanceX = 20.0f;
		//cfgmerge.GlyphOffset = { 2,2 };

		static const ImWchar icon_ranges[] = { ICON_MIN_FA, ICON_MAX_FA, 0 };

#if BOOST_OS_WINDOWS
		const auto hinstance = GetModuleHandle(nullptr);
		const HRSRC res = FindResource(hinstance, MAKEINTRESOURCE(IDR_FONTAWESOME), RT_RCDATA);
		if (res)
		{
			const HGLOBAL mem = ::LoadResource(hinstance, res);
			if (mem)
			{
				void* data = LockResource(mem);
				const size_t len = SizeofResource(hinstance, res);

				io.Fonts->AddFontFromMemoryTTF(data, (int)len, (float)size, &cfgmerge, icon_ranges);
			}
		}
#else
		io.Fonts->AddFontFromMemoryTTF((void*)g_fontawesome_data, (int)g_fontawesome_size, (float)size, &cfgmerge, icon_ranges);
#endif

		g_imgui_fonts[(int)size] = font;

		// Vulkan doesn't let us destroy resources that are still being used, so we flush here
		g_renderer->Flush(true);
		g_renderer->DeleteFontTextures();
	}
}

void ImGui_ClearFonts()
{
    g_imgui_fonts.clear();
}

ImFont* ImGui_GetFont(float size)
{
	const auto it = g_imgui_fonts.find((int)size);
	if (it != g_imgui_fonts.cend())
		return it->second;

	g_font_requests.emplace((int)size);
	return nullptr; // will create the font in next precache call
}

void ImGui_UpdateWindowInformation(bool mainWindow)
{
	static std::map<uint32, ImGuiKey> keyboard_mapping;
	auto& windowInfo = WindowSystem::GetWindowInfo();
	static uint32 current_key = 0;
	ImGuiIO& io = ImGui::GetIO();
	io.BackendFlags |= ImGuiBackendFlags_HasMouseCursors;
	io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
#if BOOST_OS_WINDOWS
	ImGui::GetMainViewport()->PlatformHandleRaw = mainWindow ? windowInfo.window_main.surface : windowInfo.window_pad.surface;
#endif

	auto& instance = InputManager::instance();

	const auto mousePos = instance.get_mouse_position(!mainWindow);
	io.AddMousePosEvent((float)mousePos.x, (float)mousePos.y);

	bool padDown;
	const auto pos = instance.get_left_down_mouse_info(&padDown);
	io.AddMouseButtonEvent(0, padDown != mainWindow && pos.has_value());

	auto get_mapping = [&](uint32 key_code)
	{
		auto key = keyboard_mapping.find(key_code);
		if (key != keyboard_mapping.end())
			return key->second;
		ImGuiKey mapped_key = (ImGuiKey)((uint32)current_key + ImGuiKey_NamedKey_BEGIN);
		current_key = (current_key + 1) % (uint32)ImGuiKey_NamedKey_COUNT;
		keyboard_mapping[key_code] = mapped_key;
		return mapped_key;
	};
	windowInfo.iter_keystates([&](auto&& el){ io.AddKeyEvent(get_mapping(el.first), el.second); });

	// printf("%f %f %d\n", io.MousePos.x, io.MousePos.y, io.MouseDown[0]);

	// gamepad navigation: the state of every controller, as key events (Dear ImGui 1.87+)
	io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
	bool start = false, a = false, b = false, left = false, right = false, up = false, down = false;
	for (auto i = 0; i < InputManager::kMaxController; ++i)
	{
		const auto controller = instance.get_controller(i);
		if (!controller)
			continue;
		start |= controller->is_start_down();
		a |= controller->is_a_down();
		b |= controller->is_b_down();
		left |= controller->is_left_down();
		right |= controller->is_right_down();
		up |= controller->is_up_down();
		down |= controller->is_down_down();
	}
	io.AddKeyEvent(ImGuiKey_GamepadFaceUp, start);
	io.AddKeyEvent(ImGuiKey_GamepadFaceDown, a);
	io.AddKeyEvent(ImGuiKey_GamepadFaceRight, b);
	io.AddKeyEvent(ImGuiKey_GamepadDpadLeft, left);
	io.AddKeyEvent(ImGuiKey_GamepadDpadRight, right);
	io.AddKeyEvent(ImGuiKey_GamepadDpadUp, up);
	io.AddKeyEvent(ImGuiKey_GamepadDpadDown, down);
}
