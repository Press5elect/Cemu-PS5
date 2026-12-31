#pragma once
#include "imgui.h"

void ImRotateStart();
ImVec2 ImRotationCenter();
void ImRotateEnd(float rad, ImVec2 center = ImRotationCenter());

inline ImVec2 operator-(const ImVec2& l, const ImVec2& r) { return{ l.x - r.x, l.y - r.y }; }
inline bool operator<(const ImVec2& lhs, const ImVec2& rhs) { return lhs.x < rhs.x; }
inline bool operator>=(const ImVec2& lhs, const ImVec2& rhs) { return lhs.x >= rhs.x; }

bool ImGui_BeginPadDistinct(const char* name, bool* p_open, ImGuiWindowFlags flags, bool pad);

void ImGui_PrecacheFonts();
void ImGui_ClearFonts();
ImFont* ImGui_GetFont(float size);
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: the interface's own typeface for the In-Game Menu, beside Cemu's. `file` is a TTF with the
// characters `ranges` (ImGui's, 0 at the end), `namesFile` one for those of `namesRanges` it does not have (may be
// empty); Cemu's is used while none is set. As with ImGui_GetFont, a new size is there at the next frame.
#include <array>
#include <vector>
void ImGui_SetInterfaceFont(std::vector<unsigned char> file, std::vector<ImWchar> ranges, std::vector<unsigned char> namesFile, std::vector<ImWchar> namesRanges,
							 std::array<std::vector<unsigned char>, 2> buttonsFiles, float buttonsSize, float buttonsDrop);
ImFont* ImGui_GetInterfaceFont(float size);
#endif
void ImGui_UpdateWindowInformation(bool mainWindow);