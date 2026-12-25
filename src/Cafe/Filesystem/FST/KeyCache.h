#pragma once

void KeyCache_Prepare();

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: keys.txt read again after Settings > Folders copied one in; keys are added, never removed.
void KeyCache_PS5Reload();
#endif

uint8* KeyCache_GetAES128(sint32 index);