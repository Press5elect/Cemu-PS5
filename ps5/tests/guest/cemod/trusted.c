// Cemu-PS5 .cemod test - a mod of the trusted kind: its bootstrap table names one instruction of the game (the numbers
// come from run-cemod-test.py, which reads the program), and this function runs in place of it.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
#include "cex2.h"
#include "game.h"

static uint32_t s_calls;
static struct Cex2Request s_request;
static struct Cex2Response s_response;

int handler(int n, const struct GameApi* api);
struct Bootstrap { uint32_t magic; uint16_t version, record; uint32_t count; struct { uint32_t module, target, expected, mask; void* handler; uint32_t flags; } first; };
__attribute__((used, section(".cemod.bootstrap"))) const struct Bootstrap g_bootstrap = {
	0x434d4231, 1, 24, 1, {GAME_MODULE, GAME_TARGET, GAME_EXPECTED, 0xffffffff, (void*)handler, 0}};

static int ask(Cex2Submit submit, Cex2Poll poll, uint32_t session, uint16_t service, uint16_t operation, uint32_t bytes)
{
	static uint32_t s_id;
	uint32_t size = 0;
	s_request.size = CEX2_HEADER + bytes;
	s_request.id = ++s_id;
	s_request.service = service;
	s_request.operation = operation;
	s_request.version = 1;
	s_request.flags = 0;
	int32_t result = submit(session, &s_request, s_request.size);
	for (int i = 0; result == 0 && i < 2000000; i++)
	{
		result = poll(session, &s_response, sizeof(s_response), &size);
		if (result == 0 && size)
			return s_response.id == s_id ? s_response.status : -100;
		if (result == -8) // nothing yet
			result = 0;
	}
	return result ? result : -101;
}

static void services(const struct GameApi* api)
{
	OSDynLoad_Module library = 0;
	Cex2Open open = 0;
	Cex2Submit submit = 0;
	Cex2Poll poll = 0;
	Cex2Close close = 0;
	const char* const names[] = {"CEX2Open", "CEX2Submit", "CEX2Poll", "CEX2Close"};
	void** const calls[] = {(void**)&open, (void**)&submit, (void**)&poll, (void**)&close};
	uint32_t failed = api->acquire("cemuextend", &library);
	for (int i = 0; i < 4 && !failed; i++)
		if (api->find(library, OS_DYNLOAD_EXPORT_FUNC, names[i], calls[i]))
			failed = i + 1;
	if (failed)
	{
		api->report("trusted-mod: no cemuextend (%x)\n", failed);
		return;
	}
	const struct Cex2OpenOptions options = {2, 3, 0, 8, 0};
	uint32_t session = 0;
	const int opened = open(&options, sizeof(options), &session);
	s_request.data[0] = 2; // information
	const int log = ask(submit, poll, session, CEX2_LOG, 1, 1 + cex2_text(s_request.data + 1, "a line of the trusted mod"));
	uint32_t at = cex2_text(s_request.data, "note.txt"); // the file's name, where in it, and the bytes
	for (int i = 0; i < 8; i++)
		s_request.data[at++] = 0;
	for (const char* text = "written by the mod"; *text; text++)
		s_request.data[at++] = (uint8_t)*text;
	const int file = ask(submit, poll, session, CEX2_FILE, 4, at);
	const int network = ask(submit, poll, session, CEX2_HTTP, 3, 4);
	const int clipboard = ask(submit, poll, session, CEX2_CLIPBOARD, 1, 0);
	api->report("trusted-mod: open %d, log %d, file %d, network %d, clipboard %d, close %d\n", opened, log, file, network, clipboard, close(session));
}

int handler(int n, const struct GameApi* api)
{
	if (s_calls++ == 0)
		services(api);
	return 1000 + n;
}
