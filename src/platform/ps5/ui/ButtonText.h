// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the buttons as characters of a sentence, in the order of Icons.h's Glyph. UI_...: U+E000 + n, the DualSense's
// or, while a real Wii U GamePad is what the first player uses (kit::ShowWiiUButtons), the GamePad's. DUALSENSE_...: U+E080 + n,
// always the DualSense's, for sentences about that one. ui/DrawKit.cpp puts the font's own characters in their place.
#pragma once

#define UI_CROSS "\xEE\x80\x80"
#define UI_CIRCLE "\xEE\x80\x81"
#define UI_SQUARE "\xEE\x80\x82"
#define UI_TRIANGLE "\xEE\x80\x83"
#define UI_DPAD "\xEE\x80\x84"
#define UI_OPTIONS "\xEE\x80\x85"
#define UI_TOUCHPAD_LEFT "\xEE\x80\x87"
#define UI_TOUCHPAD_RIGHT "\xEE\x80\x88"
#define UI_L1 "\xEE\x80\x89"
#define UI_R1 "\xEE\x80\x8A"
#define UI_L2 "\xEE\x80\x8B"
#define UI_R2 "\xEE\x80\x8C"
#define UI_LEFT_STICK "\xEE\x80\x8D"
#define UI_RIGHT_STICK "\xEE\x80\x8E"
#define UI_R3 "\xEE\x80\x90"

#define DUALSENSE_CROSS "\xEE\x82\x80"
#define DUALSENSE_CIRCLE "\xEE\x82\x81"
#define DUALSENSE_SQUARE "\xEE\x82\x82"
#define DUALSENSE_TRIANGLE "\xEE\x82\x83"
#define DUALSENSE_DPAD "\xEE\x82\x84"
#define DUALSENSE_OPTIONS "\xEE\x82\x85"
#define DUALSENSE_TOUCHPAD_LEFT "\xEE\x82\x87"
#define DUALSENSE_TOUCHPAD_RIGHT "\xEE\x82\x88"
#define DUALSENSE_L1 "\xEE\x82\x89"
#define DUALSENSE_R1 "\xEE\x82\x8A"
#define DUALSENSE_L2 "\xEE\x82\x8B"
#define DUALSENSE_R2 "\xEE\x82\x8C"
#define DUALSENSE_LEFT_STICK "\xEE\x82\x8D"
#define DUALSENSE_RIGHT_STICK "\xEE\x82\x8E"
#define DUALSENSE_R3 "\xEE\x82\x90"
