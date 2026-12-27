// Cemu-PS5 .cemod test - a mod of the isolated kind: memory of its own, a few instructions a picture, and nothing but
// the cemuextend calls. After FAULT_AT ticks it reads the game's memory, which must stop it and nothing else.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
#include "cex2.h"

int32_t CEX2Open(const void*, uint32_t, uint32_t*);
int32_t CEX2Submit(uint32_t, const void*, uint32_t);
// the numbers the player puts in when the mod is loaded
#define IMPORT(name) __asm__(".section .text\n.globl " #name "\n.type " #name ", @function\n" #name ":\n.long 0x0400ffff\nblr\n.size " #name ", . - " #name "\n")
IMPORT(CEX2Query);
IMPORT(CEX2Open);
IMPORT(CEX2Submit);
IMPORT(CEX2Poll);
IMPORT(CEX2Cancel);
IMPORT(CEX2Close);

static uint32_t s_session, s_ticks;
static struct Cex2Request s_request;

static void say(const char* text)
{
	s_request.data[0] = 2;
	const uint32_t bytes = 1 + cex2_text(s_request.data + 1, text);
	s_request.size = CEX2_HEADER + bytes;
	s_request.id++;
	s_request.service = CEX2_LOG;
	s_request.operation = 1;
	s_request.version = 1;
	CEX2Submit(s_session, &s_request, s_request.size);
}
void cemod_init(void)
{
	const struct Cex2OpenOptions options = {2, 3, 0, 8, 0};
	CEX2Open(&options, sizeof(options), &s_session);
	say("the isolated mod begins");
}
void cemod_tick(void)
{
	if (++s_ticks == 5)
		say("the isolated mod ticks");
#ifdef FAULT_AT
	if (s_ticks == FAULT_AT)
		s_ticks = *(volatile uint32_t*)0x10000000;
#endif
}
void cemod_event(uint32_t event) { (void)event; }
void cemod_shutdown(void) { say("the isolated mod ends"); }
