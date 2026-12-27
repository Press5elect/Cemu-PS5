// Cemu-PS5 .cemod test - a request to the cemuextend library, built by hand: the numbers and layouts of its interface.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <stdint.h>
typedef int32_t (*Cex2Open)(const void* options, uint32_t size, uint32_t* session);
typedef int32_t (*Cex2Submit)(uint32_t session, const void* request, uint32_t size);
typedef int32_t (*Cex2Poll)(uint32_t session, void* response, uint32_t capacity, uint32_t* size);
typedef int32_t (*Cex2Close)(uint32_t session);
struct Cex2OpenOptions { uint16_t major, minor; uint32_t flags, pending, reserved; };
struct Cex2Request { uint32_t size, id; uint16_t service, operation, version, flags; uint8_t data[112]; };
struct Cex2Response { uint32_t size, id; uint16_t service, operation, status, flags; uint8_t data[1024]; };
enum { CEX2_HEADER = 16, CEX2_INPUT = 2, CEX2_LOG = 3, CEX2_CONFIG = 4, CEX2_FILE = 5, CEX2_CLIPBOARD = 6, CEX2_HTTP = 10 };

// the number, then the characters
static inline uint32_t cex2_text(uint8_t* out, const char* text)
{
	uint32_t n = 0;
	while (text[n])
	{
		out[4 + n] = (uint8_t)text[n];
		n++;
	}
	out[0] = out[1] = 0;
	out[2] = (uint8_t)(n >> 8);
	out[3] = (uint8_t)n;
	return 4 + n;
}
