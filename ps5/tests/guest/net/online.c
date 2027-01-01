// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - what a game does to play online: requests over HTTPS with the console's certificates (nlibcurl, NSSL), the account's
// tokens (nn_act), and the friends server (nn_fp). See run-online-test.py.
#include "../src/report.h"

#include <coreinit/dynload.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>

#include <stdio.h>
#include <string.h>

static void* find(const char* module, const char* name)
{
	OSDynLoad_Module handle = NULL;
	void* address = NULL;
	if (OSDynLoad_Acquire(module, &handle) != 0 || OSDynLoad_FindExport(handle, OS_DYNLOAD_EXPORT_FUNC, name, &address) != 0)
		gt_check(name, 0, "not there");
	return address;
}
#define GET(type, name, module, symbol) type name = (type)find(module, symbol)
typedef int (*Call)(...);
typedef void* (*New)(void);

static char s_text[4096];
static int s_length, s_writes;
static int take(const char* data, int size, int count, void* user)
{
	const int n = size * count;
	if (s_length + n < (int)sizeof(s_text))
		memcpy(s_text + s_length, data, n);
	s_length += n;
	++s_writes;
	s_text[s_length < (int)sizeof(s_text) ? s_length : (int)sizeof(s_text) - 1] = 0;
	return n;
}
static volatile int s_loggedIn = -1;
static void logged_in(const int* result, void* user) { s_loggedIn = *result; }
static void pause_ms(int ms) { OSSleepTicks(OSMillisecondsToTicks(ms)); }

static char s_token[0x260];

int online(int port, const char* kind)
{
	char url[128];
	GET(Call, act_init, "nn_act.rpl", "Initialize__Q2_2nn3actFv");
	GET(Call, act_network, "nn_act.rpl", "IsNetworkAccount__Q2_2nn3actFv");
	GET(Call, act_pid, "nn_act.rpl", "GetPrincipalId__Q2_2nn3actFv");
	GET(Call, act_nex, "nn_act.rpl", "AcquireNexServiceToken__Q2_2nn3actFP26ACTNexAuthenticationResultUi");
	GET(Call, act_service, "nn_act.rpl", "AcquireIndependentServiceToken__Q2_2nn3actFPcPCc");
	GET(Call, fp_init, "nn_fp.rpl", "Initialize__Q2_2nn2fpFv");
	GET(Call, fp_login, "nn_fp.rpl", "LoginAsync__Q2_2nn2fpFPFQ2_2nn6ResultPv_vPv");
	GET(Call, fp_online, "nn_fp.rpl", "IsOnline__Q2_2nn2fpFv");
	GET(Call, fp_list, "nn_fp.rpl", "GetFriendListAll__Q2_2nn2fpFPUiT1UiT3");
	GET(Call, fp_name, "nn_fp.rpl", "GetFriendAccountId__Q2_2nn2fpFPA17_cPCUiUi");
	act_init();
	gt_check("the account is an online one", act_network() & 1, "");
	gt_check("its principal id", act_pid() == 1750000001, "");

	if (!strcmp(kind, "early")) // the game is closed while the friends server has not answered
	{
		fp_init();
		fp_login(logged_in, NULL);
		pause_ms(1500);
		gt_check("not online, and not answered yet", !fp_online() && s_loggedIn == -1, "");
		gt_end();
		return 0;
	}

	if (!strcmp(kind, "typed")) // signed in with an id and a password: the login is good for a game's token
	{
		gt_check("a token", act_nex(s_token, 0x12345678) >= 0 && !strcmp(s_token, "nex-token-12345678"), s_token);
		gt_end();
		return 0;
	}

	if (kind[0]) // "refused": the login is answered all the same, and the game goes on offline
	{
		gt_check("no token", act_nex(s_token, 0x12345678) < 0, "");
		fp_init();
		fp_login(logged_in, NULL);
		for (int i = 0; i < 300 && s_loggedIn == -1; ++i)
			pause_ms(10);
		gt_check("the login is over", s_loggedIn == 0 && !fp_online(), "");
		gt_end();
		return 0;
	}

	GET(Call, nssl_init, "nsysnet.rpl", "NSSLInit");
	GET(Call, nssl_create, "nsysnet.rpl", "NSSLCreateContext");
	GET(Call, nssl_client, "nsysnet.rpl", "NSSLSetClientPKI");
	GET(Call, nssl_server, "nsysnet.rpl", "NSSLAddServerPKI");
	GET(Call, curl_start, "nlibcurl.rpl", "curl_global_init");
	GET(New, curl_init, "nlibcurl.rpl", "curl_easy_init");
	GET(Call, curl_set, "nlibcurl.rpl", "curl_easy_setopt");
	GET(Call, curl_go, "nlibcurl.rpl", "curl_easy_perform");
	GET(Call, curl_info, "nlibcurl.rpl", "curl_easy_getinfo");
	GET(Call, curl_end, "nlibcurl.rpl", "curl_easy_cleanup");
	nssl_init();
	const int context = nssl_create(0);
	gt_check("an NSSL context", context >= 0, "");
	gt_check("the console's certificate", nssl_client(context, 1) == 0 && nssl_server(context, 102) == 0, "");
	curl_start(3);
	for (int i = 0; i < 2; ++i) // a question, and an answer with the console's certificate shown
	{
		void* curl = curl_init();
		snprintf(url, sizeof(url), "https://127.0.0.1:%d/%s", port, i ? "certificate" : "large");
		curl_set(curl, 10002, url);
		curl_set(curl, 20011, take);
		curl_set(curl, 10001, NULL);
		curl_set(curl, 210, context);
		curl_set(curl, 211, 0); // as Cemu's patch for a service without Nintendo's certificates leaves it
		if (i)
			curl_set(curl, 10015, "one=1");
		s_length = s_writes = 0;
		const int result = curl_go(curl);
		int code = 0;
		curl_info(curl, 0x200002, &code);
		char detail[160];
		snprintf(detail, sizeof(detail), "result %d code %d, %d bytes: %.60s", result, code, s_length, i ? s_text : "");
		gt_check(i ? "a request with the console's certificate" : "a large answer", result == 0 && code == 200 && (i ? !strcmp(s_text, "one=1 test-client") : s_length == 300000 && s_writes > 1), detail);
		curl_end(curl);
	}

	OSTime began = OSGetTime();
	int result = act_nex(s_token, 0x12345678);
	gt_check("a game server's token", result >= 0 && !strcmp(s_token, "nex-token-12345678") && !strcmp(s_token + 0x204, "nexpassword") && !strcmp(s_token + 0x248, "127.0.0.1"), s_token);
	result = act_nex(s_token, 0x00000BAD);
	gt_check("a game server that is not there", result < 0, "");
	result = act_service(s_token, "0123456789abcdef0123456789abcdef");
	gt_check("a service token", result >= 0 && !strcmp(s_token, "service-token-0123456789abcdef0123456789abcdef"), s_token);
	gt_line("note tokens %d ms", (int)OSTicksToMilliseconds(OSGetTime() - began));

	fp_init();
	began = OSGetTime();
	fp_login(logged_in, NULL);
	unsigned friends[10] = {0}, count = 0;
	for (int i = 0; i < 1000 && (!fp_online() || count == 0 || s_loggedIn == -1); ++i)
	{
		pause_ms(10);
		fp_list(friends, &count, 0, 10);
	}
	gt_line("note friends %d ms", (int)OSTicksToMilliseconds(OSGetTime() - began));
	gt_check("logged in", s_loggedIn >= 0 && (fp_online() & 1), "");
	gt_check("the friends list", count == 2 && friends[0] == 1750000002 && friends[1] == 1750000003, "");
	char names[2][17] = {{0}};
	gt_check("a friend's name", fp_name(names, friends, 2) >= 0 && !strcmp(names[0], "friend-one") && !strcmp(names[1], "friend-two"), names[0]);
	pause_ms(300);
	gt_end();
	return 0; // with the connection open, as a game is closed
}
