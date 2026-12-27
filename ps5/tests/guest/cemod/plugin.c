// Cemu-PS5 .cemod test - a WUPS plugin: OSGetTime answers a time before the epoch once the game asks (the real one is
// called through), and each hook of the plugin's life says that it ran. Its three sections are written out by hand,
// and build.sh names them to the linker, which would leave them out.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
#include <coreinit/debug.h>
#include <coreinit/dynload.h>
#include <coreinit/memdefaultheap.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>

#define SECTION(name) __attribute__((used, section(name)))
SECTION(".wups.meta") char g_meta[] = "name=Test Plugin\0author=Press5elect\0version=1.0\0wups=0.9.1";

int rpl_entry(OSDynLoad_Module module, OSDynLoad_EntryReason reason) { return 0; }

static OSTime (*s_realTime)(void) = 0;
static int s_calls;
static OSTime time_replacement(void)
{
	s_calls++;
	const OSTime real = s_realTime();
	return real > 0 ? -real : real;
}
static void started(void)
{
	void* memory = MEMAllocFromDefaultHeap(256);
	OSReport("plugin: the game starts, memory %s\n", memory ? "ok" : "MISSING");
	MEMFreeToDefaultHeap(memory);
}
static void ended(void) { OSReport("plugin: the game ends, the time was asked for: %s\n", s_calls ? "yes" : "no"); }
static void init(void) { OSReport("plugin: init\n"); }
static void deinit(void)
{
	OSReport("plugin: deinit\n");
#ifdef NEVER_ENDS
	for (;;)
		OSSleepTicks(OSMillisecondsToTicks(1));
#endif
}

struct Hook { uint32_t type; void (*function)(void); };
SECTION(".wups.hooks") struct Hook g_hooks[] = {{15, init}, {16, deinit}, {17, started}, {21, ended}};
struct Replacement { uint32_t type, physical, address; const char* name; uint32_t library; const char* own; void* function; void* real; uint32_t process; };
SECTION(".wups.load") struct Replacement g_replacements[] = {{1, 0, 0, "OSGetTime", 2, "time_replacement", time_replacement, &s_realTime, 15}};
