// Cemu-PS5 guest test - the system section: the title's mounts and its save, seen from the game.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
//
// Run only when the program is started as a title (its cos.xml gives "system=1"; see
// ps5/tests/titles/make-test-titles.py), never by the CPU test. It reads what each part of the title
// put in its content, through the paths a game uses, and writes and reads back a file in its save:
//   /vol/content/cemu-test/base.txt         the base title's content
//   /vol/content/cemu-test/version.txt      "base", or "update" when the update is mounted over it
//                                           ("update=1": the update must win, its priority is higher)
//   /vol/content/cemu-test/order            a folder: its entries come in the order of the names
//   /vol/aoc<id>/cemu-test/dlc.txt          the DLC's content ("aoc=<16 hex digits>")
//   the save of account slot 1              cemu-test.txt, "runs=<n>": n goes up by one each run
// Lines: "system <name> <text>" (not compared) and a check for each (counted in "end").

#include "report.h"

#include <coreinit/filesystem.h>
#include <nn/save.h>

#include <malloc.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static FSClient s_client;
static FSCmdBlock s_block;

// A whole small file (up to 255 bytes) into `out`, 0-terminated; the length, or -1.
static int read_file(const char* path, char* out, int size)
{
	FSFileHandle handle;
	if (FSOpenFile(&s_client, &s_block, path, "r", &handle, FS_ERROR_FLAG_ALL) != FS_STATUS_OK)
		return -1;
	uint8_t* buffer = (uint8_t*)memalign(0x40, 0x100); // FS buffers are aligned to 64 bytes
	int got = (int)FSReadFile(&s_client, &s_block, buffer, 1, 0xFF, handle, 0, FS_ERROR_FLAG_ALL);
	FSCloseFile(&s_client, &s_block, handle, FS_ERROR_FLAG_ALL);
	if (got < 0)
		got = -1;
	else
	{
		if (got > size - 1)
			got = size - 1;
		memcpy(out, buffer, (size_t)got);
		out[got] = '\0';
		while (got > 0 && (out[got - 1] == '\n' || out[got - 1] == '\r'))
			out[--got] = '\0';
	}
	free(buffer);
	return got;
}

static void expect_file(const char* name, const char* path, const char* want)
{
	char text[256];
	const int got = read_file(path, text, sizeof(text));
	gt_line("system %s %s: %s", name, path, got < 0 ? "(not found)" : text);
	char detail[320];
	snprintf(detail, sizeof(detail), "%s: wanted \"%s\", read \"%s\"", path, want, got < 0 ? "(not found)" : text);
	gt_check(name, got >= 0 && strcmp(text, want) == 0, detail);
}

// Some titles take a folder's first entry for the file whose name sorts first (a disc's file table is sorted).
static void check_order(void)
{
	FSDirectoryHandle handle;
	if (FSOpenDir(&s_client, &s_block, "/vol/content/cemu-test/order", &handle, FS_ERROR_FLAG_ALL) != FS_STATUS_OK)
	{
		gt_check("folder-order", 0, "FSOpenDir failed");
		return;
	}
	FSDirectoryEntry entry;
	char last[256] = "";
	int count = 0, sorted = 1;
	while (FSReadDir(&s_client, &s_block, handle, &entry, FS_ERROR_FLAG_ALL) == FS_STATUS_OK)
	{
		gt_line("system folder-order %s", entry.name);
		if (count++ && strcasecmp(last, entry.name) >= 0)
			sorted = 0;
		snprintf(last, sizeof(last), "%s", entry.name);
	}
	FSCloseDir(&s_client, &s_block, handle, FS_ERROR_FLAG_ALL);
	gt_check("folder-order", count == 9 && sorted, "not 9 entries in the order of their names");
}

// The save: read the run count, write it one higher, read it back.
static void check_save(void)
{
	if (SAVEInit() != SAVE_STATUS_OK)
	{
		gt_check("save-init", 0, "SAVEInit failed");
		return;
	}
	const int initDir = SAVEInitSaveDir(1);
	gt_check("save-dir", initDir == SAVE_STATUS_OK, "SAVEInitSaveDir(1) failed");
	unsigned runs = 0;
	FSFileHandle handle;
	uint8_t* buffer = (uint8_t*)memalign(0x40, 0x40);
	memset(buffer, 0, 0x40);
	if (SAVEOpenFile(&s_client, &s_block, 1, "cemu-test.txt", "r", &handle, FS_ERROR_FLAG_ALL) == FS_STATUS_OK)
	{
		const int got = (int)FSReadFile(&s_client, &s_block, buffer, 1, 0x3F, handle, 0, FS_ERROR_FLAG_ALL);
		FSCloseFile(&s_client, &s_block, handle, FS_ERROR_FLAG_ALL);
		if (got > 5 && strncmp((const char*)buffer, "runs=", 5) == 0)
			runs = (unsigned)strtoul((const char*)buffer + 5, NULL, 10);
	}
	char text[32];
	const int length = snprintf(text, sizeof(text), "runs=%u\n", runs + 1);
	memset(buffer, 0, 0x40);
	memcpy(buffer, text, (size_t)length);
	int wrote = -1;
	if (SAVEOpenFile(&s_client, &s_block, 1, "cemu-test.txt", "w", &handle, FS_ERROR_FLAG_ALL) == FS_STATUS_OK)
	{
		wrote = (int)FSWriteFile(&s_client, &s_block, buffer, 1, (uint32_t)length, handle, 0, FS_ERROR_FLAG_ALL);
		FSCloseFile(&s_client, &s_block, handle, FS_ERROR_FLAG_ALL);
	}
	gt_check("save-write", wrote == length, "SAVEOpenFile or FSWriteFile failed");
	unsigned again = 0;
	memset(buffer, 0, 0x40);
	if (SAVEOpenFile(&s_client, &s_block, 1, "cemu-test.txt", "r", &handle, FS_ERROR_FLAG_ALL) == FS_STATUS_OK)
	{
		const int got = (int)FSReadFile(&s_client, &s_block, buffer, 1, 0x3F, handle, 0, FS_ERROR_FLAG_ALL);
		FSCloseFile(&s_client, &s_block, handle, FS_ERROR_FLAG_ALL);
		if (got > 5 && strncmp((const char*)buffer, "runs=", 5) == 0)
			again = (unsigned)strtoul((const char*)buffer + 5, NULL, 10);
	}
	gt_line("system save runs %u (read back %u)", runs + 1, again);
	gt_check("save-read", again == runs + 1, "the save's run count did not read back");
	free(buffer);
	SAVEShutdown();
}

void gt_run_system(int update, const char* aoc)
{
	FSInit();
	FSAddClient(&s_client, FS_ERROR_FLAG_ALL);
	FSInitCmdBlock(&s_block);
	gt_line("system begin update=%d aoc=%s", update, aoc ? aoc : "none");
	expect_file("content-base", "/vol/content/cemu-test/base.txt", "cemu-test base");
	expect_file("content-version", "/vol/content/cemu-test/version.txt", update ? "update" : "base");
	if (aoc)
	{
		char path[96];
		snprintf(path, sizeof(path), "/vol/aoc%s/cemu-test/dlc.txt", aoc);
		expect_file("content-dlc", path, "cemu-test dlc");
	}
	check_order();
	check_save();
	FSDelClient(&s_client, FS_ERROR_FLAG_ALL);
	gt_line("system end");
}
