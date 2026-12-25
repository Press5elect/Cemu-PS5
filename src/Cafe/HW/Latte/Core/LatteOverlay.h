#pragma once

void LatteOverlay_init();
void LatteOverlay_render(bool pad_view);
void LatteOverlay_updateStats(double fps, sint32 drawcalls, sint32 fastDrawcalls);

void LatteOverlay_pushNotification(const std::string& text, sint32 duration);

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: the colours of the notifications over a game (ImU32); Cemu's own look while not set.
struct PS5NotificationColours
{
	bool set = false;
	uint32 face = 0, rim = 0, text = 0;
};
extern PS5NotificationColours g_ps5NotificationColours;
#endif
