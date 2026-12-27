// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a program that saves slowly and goes on, for cemu-guest-host --save-close-test: 16 KiB in 16 writes, half a
// second of its own work, 16 KiB more under another name that is then changed, and a file it never closes.
#include <coreinit/filesystem.h>
#include <coreinit/thread.h>
#include <coreinit/time.h>
#include <nn/save.h>

#include <malloc.h>
#include <string.h>

static FSClient s_client;
static FSCmdBlock s_block;

static void pause_ms(int ms) { OSSleepTicks(OSMillisecondsToTicks(ms)); }

static FSFileHandle put(const char* path, uint8_t* data, int chunks, int size)
{
	FSFileHandle handle = 0;
	if (FSOpenFile(&s_client, &s_block, path, "w", &handle, FS_ERROR_FLAG_ALL) != FS_STATUS_OK)
		return 0;
	for (int i = 0; i < chunks; ++i)
	{
		FSWriteFile(&s_client, &s_block, data, 1, size, handle, 0, FS_ERROR_FLAG_ALL);
		pause_ms(60);
	}
	return handle;
}

int main(int argc, char** argv)
{
	FSInit();
	FSAddClient(&s_client, FS_ERROR_FLAG_ALL);
	FSInitCmdBlock(&s_block);
	SAVEInit();
	SAVEInitSaveDir(255); // the save all accounts share
	FSMakeDir(&s_client, &s_block, "/vol/save/common", FS_ERROR_FLAG_ALL);
	uint8_t* data = (uint8_t*)memalign(0x40, 1024);
	memset(data, 's', 1024);
	pause_ms(300);
	FSCloseFile(&s_client, &s_block, put("/vol/save/common/one.sav", data, 16, 1024), FS_ERROR_FLAG_ALL);
	pause_ms(500);
	FSCloseFile(&s_client, &s_block, put("/vol/save/common/two.tmp", data, 16, 1024), FS_ERROR_FLAG_ALL);
	FSRename(&s_client, &s_block, "/vol/save/common/two.tmp", "/vol/save/common/two.sav", FS_ERROR_FLAG_ALL);
	put("/vol/save/common/open.sav", data, 1, 100);
	for (;;)
		pause_ms(100);
}
