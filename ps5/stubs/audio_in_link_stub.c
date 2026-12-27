// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the names of libSceAudioIn (src/audio/PS5MicrophoneAPI.cpp), which the SDK has no import library for.
// link-title.sh makes one of this file. Only the names are read; nothing in here is part of the title.
#include <stdint.h>

int32_t sceAudioInOpen(int32_t user, uint32_t kind, uint32_t index, uint32_t samples, uint32_t rate, uint32_t format)
{
	return (void)user, (void)kind, (void)index, (void)samples, (void)rate, (void)format, -1;
}

int32_t sceAudioInInput(int32_t handle, void* samples)
{
	return (void)handle, (void)samples, -1;
}

int32_t sceAudioInClose(int32_t handle)
{
	return (void)handle, -1;
}
