// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the save state test (run-state-test.py): some thirty threads on the three cores that wait for each other in
// every way coreinit has, count, and check what they get, for about four seconds; a few have files open, one listens to every
// sample of its own sound, and the last ones hold other libraries to what they were told. The results at the end depend on
// nothing but the program: a run that goes on from a save state must end with the same ones as a run without.
#include "../src/report.h"

#include <coreinit/alarm.h>
#include <coreinit/condition.h>
#include <coreinit/core.h>
#include <coreinit/dynload.h>
#include <coreinit/event.h>
#include <coreinit/fastcondition.h>
#include <coreinit/fastmutex.h>
#include <coreinit/filesystem.h>
#include <coreinit/ios.h>
#include <coreinit/messagequeue.h>
#include <coreinit/mutex.h>
#include <coreinit/rendezvous.h>
#include <coreinit/semaphore.h>
#include <coreinit/thread.h>
#include <coreinit/threadqueue.h>
#include <coreinit/time.h>
#include <nfc/nfc.h>
#include <nn/save.h>
#include <proc_ui/procui.h>
#include <coreinit/cache.h>
#include <sndcore2/core.h>
#include <sndcore2/device.h>
#include <sndcore2/voice.h>
#include <vpad/input.h>

#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define ANY OS_THREAD_ATTRIB_AFFINITY_ANY
#define ROUNDS 700

static void pause_us(int us) { OSSleepTicks(OSMicrosecondsToTicks(us)); }

// ---- threads ----

typedef struct
{
	const char* name;
	OSThreadEntryPointFn entry;
	int argument, affinity, priority;
	OSThread thread __attribute__((aligned(16)));
	uint8_t stack[8192] __attribute__((aligned(16)));
	uint64_t result;
	volatile uint32_t wrong; // the line of the first thing that was
} Worker;

static Worker* self(void) { return (Worker*)OSGetThreadSpecific(OS_THREAD_SPECIFIC_0); }

static void add(uint64_t* h, uint64_t v)
{
	*h = (*h ^ v) * 0x100000001b3ull;
}

static void expect_line(int ok, int line)
{
	if (!ok && !self()->wrong)
		self()->wrong = line;
}
#define expect(ok) expect_line(ok, __LINE__)

// ---- mutexes: three threads, the lock taken twice, held over a sleep now and then ----

static OSMutex s_mutex;
static OSFastMutex s_fastMutex;
static volatile uint32_t s_inMutex, s_inFastMutex, s_mutexCount, s_fastMutexCount;

static int mutex_worker(int argc, void* argv)
{
	for (int i = 0; i < ROUNDS; i++)
	{
		OSLockMutex(&s_mutex);
		OSLockMutex(&s_mutex);
		expect(s_inMutex++ == 0);
		s_mutexCount++;
		if (i % 3 == 0)
			pause_us(900);
		expect(--s_inMutex == 0);
		OSUnlockMutex(&s_mutex);
		OSUnlockMutex(&s_mutex);
		if (i % 7 == 0)
			pause_us(1500);
	}
	return 0;
}

static int fast_mutex_worker(int argc, void* argv)
{
	for (int i = 0; i < ROUNDS; i++)
	{
		OSFastMutex_Lock(&s_fastMutex);
		OSFastMutex_Lock(&s_fastMutex);
		expect(s_inFastMutex++ == 0);
		s_fastMutexCount++;
		if (i % 3 == 1)
			pause_us(900);
		expect(--s_inFastMutex == 0);
		OSFastMutex_Unlock(&s_fastMutex);
		OSFastMutex_Unlock(&s_fastMutex);
		if (i % 7 == 0)
			pause_us(1500);
	}
	return 0;
}

// ---- conditions: one place, a number put in and taken out in turn; the lock is held twice while waiting ----

static OSCondition s_condition;
static OSMutex s_conditionMutex;
static volatile uint32_t s_place, s_full;
static OSFastCondition s_fastCondition;
static OSFastMutex s_fastConditionMutex;
static volatile uint32_t s_fastPlace, s_fastFull;

static int condition_worker(int taker, void* argv)
{
	for (uint32_t i = 0; i < ROUNDS * 2; i++)
	{
		OSLockMutex(&s_conditionMutex);
		OSLockMutex(&s_conditionMutex);
		while (s_full != (uint32_t)taker)
			OSWaitCond(&s_condition, &s_conditionMutex);
		if (taker)
			add(&self()->result, s_place);
		else
			s_place = i * 2654435761u;
		s_full = !taker;
		OSSignalCond(&s_condition);
		OSUnlockMutex(&s_conditionMutex);
		OSUnlockMutex(&s_conditionMutex);
		if (!taker && i % 4 == 0) // the taker is in its wait most of the time
			pause_us(2000);
	}
	return 0;
}

static int fast_condition_worker(int taker, void* argv)
{
	for (uint32_t i = 0; i < ROUNDS * 2; i++)
	{
		OSFastMutex_Lock(&s_fastConditionMutex);
		while (s_fastFull != (uint32_t)taker)
			OSFastCond_Wait(&s_fastCondition, &s_fastConditionMutex);
		if (taker)
			add(&self()->result, s_fastPlace);
		else
			s_fastPlace = i * 2246822519u;
		s_fastFull = !taker;
		OSFastCond_Signal(&s_fastCondition);
		OSFastMutex_Unlock(&s_fastConditionMutex);
		if (!taker && i % 4 == 2)
			pause_us(2000);
	}
	return 0;
}

// ---- semaphores and events: two threads in turn ----

static OSSemaphore s_semaphores[2];
static OSEvent s_turns[2];
static volatile uint32_t s_semaphoreTurn, s_eventTurn;

static int semaphore_worker(int side, void* argv)
{
	for (uint32_t i = 0; i < ROUNDS * 2; i++)
	{
		expect(OSWaitSemaphore(&s_semaphores[side]) == 1);
		expect(s_semaphoreTurn == i * 2 + side);
		s_semaphoreTurn++;
		if (i % 5 == (uint32_t)side)
			pause_us(2500);
		OSSignalSemaphore(&s_semaphores[!side]);
	}
	return 0;
}

static int event_worker(int side, void* argv)
{
	for (uint32_t i = 0; i < ROUNDS * 2; i++)
	{
		OSWaitEvent(&s_turns[side]);
		expect(s_eventTurn == i * 2 + side);
		s_eventTurn++;
		if (i % 5 == (uint32_t)side)
			pause_us(2500);
		OSSignalEvent(&s_turns[!side]);
	}
	return 0;
}

// ---- events with a limit: one never comes, one always does ----

static OSEvent s_never, s_asked, s_answered;

static int event_limit_worker(int argc, void* argv)
{
	for (int i = 0; i < ROUNDS / 3; i++)
	{
		const OSTime before = OSGetTime();
		expect(!OSWaitEventWithTimeout(&s_never, 9000000)); // in ns
		const OSTime waited = OSGetTime() - before;
		expect(waited >= (OSTime)OSMillisecondsToTicks(8) && waited < (OSTime)OSSecondsToTicks(2));
		OSSignalEvent(&s_asked);
		expect(OSWaitEventWithTimeout(&s_answered, 20000000000ll));
	}
	return 0;
}

static int event_answer_worker(int argc, void* argv)
{
	for (int i = 0; i < ROUNDS / 3; i++)
	{
		OSWaitEvent(&s_asked);
		pause_us(6000);
		OSSignalEventAll(&s_answered);
	}
	return 0;
}

// ---- message queues: a full one and an empty one ----

static OSMessageQueue s_queue;
static OSMessage s_messages[4];

static int message_sender(int argc, void* argv)
{
	for (uint32_t i = 0; i < ROUNDS * 4; i++)
	{
		OSMessage m = {(void*)(uintptr_t)i, {i * 3, i ^ 0x5555, ~i}};
		expect(OSSendMessage(&s_queue, &m, OS_MESSAGE_FLAGS_BLOCKING));
		if (i % 64 == 0)
			pause_us(20000); // the queue runs empty
	}
	return 0;
}

static int message_receiver(int argc, void* argv)
{
	for (uint32_t i = 0; i < ROUNDS * 4; i++)
	{
		OSMessage m;
		expect(OSReceiveMessage(&s_queue, &m, OS_MESSAGE_FLAGS_BLOCKING));
		expect(m.message == (void*)(uintptr_t)i && m.args[2] == ~i);
		add(&self()->result, m.args[0]);
		add(&self()->result, m.args[1]);
		if (i % 64 == 32)
			pause_us(20000); // and full
	}
	return 0;
}

// ---- alarms ----

// (not in wut's headers)
BOOL OSSetAlarmEx(OSAlarm* alarm, OSTime delay, OSAlarmCallback callback, OSAlarmQueue* queue);
BOOL OSGetAlarmFromQueue(OSAlarmQueue* queue, OSAlarm** alarm, OSContext** context, BOOL noWait);
void OSInitAlarmQueue(OSAlarmQueue* queue);

static OSAlarm s_periodic, s_single, s_queued;
static OSAlarmQueue s_alarmQueue;
static OSEvent s_tick, s_singleDone;
static volatile uint32_t s_ticks;

static void on_periodic(OSAlarm* alarm, OSContext* context)
{
	s_ticks++;
	OSSignalEvent(&s_tick);
}

static void on_single(OSAlarm* alarm, OSContext* context)
{
	add((uint64_t*)OSGetAlarmUserData(alarm), 7);
	OSSignalEvent(&s_singleDone);
}

static int periodic_worker(int argc, void* argv)
{
	OSCreateAlarm(&s_periodic);
	OSSetPeriodicAlarm(&s_periodic, OSGetTime() + OSMillisecondsToTicks(3), OSMillisecondsToTicks(4), on_periodic);
	const OSTime before = OSGetTime();
	while (s_ticks < ROUNDS)
		OSWaitEvent(&s_tick);
	const OSTime took = OSGetTime() - before;
	// about 2.8 s of the program's own time, however often it stood still
	expect(took >= (OSTime)OSMillisecondsToTicks(ROUNDS * 4 - 100));
	OSCancelAlarm(&s_periodic);
	return 0;
}

static int single_worker(int argc, void* argv)
{
	static uint64_t sum;
	OSCreateAlarm(&s_single);
	OSSetAlarmUserData(&s_single, &sum);
	for (int i = 0; i < ROUNDS / 2; i++)
	{
		OSSetAlarm(&s_single, OSMillisecondsToTicks(5), on_single);
		OSWaitEvent(&s_singleDone);
	}
	self()->result = sum;
	return 0;
}

static int alarm_queue_worker(int argc, void* argv)
{
	OSInitAlarmQueue(&s_alarmQueue);
	OSCreateAlarm(&s_queued);
	for (int i = 0; i < ROUNDS / 2; i++)
	{
		OSAlarm* alarm = NULL;
		OSContext* context = NULL;
		OSSetAlarmEx(&s_queued, OSMillisecondsToTicks(4), NULL, &s_alarmQueue);
		expect(OSGetAlarmFromQueue(&s_alarmQueue, &alarm, &context, FALSE) && alarm == &s_queued);
	}
	return 0;
}

// ---- threads that end, and are waited for ----

static OSThread s_child __attribute__((aligned(16)));
static uint8_t s_childStack[8192] __attribute__((aligned(16)));

static int child(int argc, void* argv)
{
	pause_us(3000);
	return argc * 17;
}

static int join_worker(int argc, void* argv)
{
	for (int i = 0; i < ROUNDS / 3; i++)
	{
		int got = 0;
		expect(OSCreateThread(&s_child, child, i, NULL, s_childStack + sizeof(s_childStack), sizeof(s_childStack), 15, i % 2 ? ANY : OS_THREAD_ATTRIB_AFFINITY_CPU2));
		OSResumeThread(&s_child);
		expect(OSJoinThread(&s_child, &got) && got == i * 17);
		add(&self()->result, got);
		pause_us(i % 2 ? 2000 : 5000);
	}
	return 0;
}

// ---- threads that stop themselves ----

static volatile uint32_t s_resumed;
static Worker* s_sleeper;

static int suspend_worker(int argc, void* argv)
{
	for (uint32_t i = 0; i < ROUNDS / 2; i++)
	{
		OSSuspendThread(OSGetCurrentThread());
		expect(s_resumed == i + 1);
	}
	return 0;
}

static int resume_worker(int argc, void* argv)
{
	for (int i = 0; i < ROUNDS / 2; i++)
	{
		while (!OSIsThreadSuspended(&s_sleeper->thread))
			pause_us(500);
		pause_us(4000);
		s_resumed++;
		expect(OSResumeThread(&s_sleeper->thread) == 1);
	}
	return 0;
}

static OSThreadQueue s_threadQueue;
static volatile uint32_t s_sleepRound;

static int thread_sleep_worker(int argc, void* argv)
{
	for (uint32_t i = 0; i < ROUNDS / 2; i++)
	{
		s_sleepRound = i + 1;
		OSSleepThread(&s_threadQueue);
	}
	s_sleepRound = 0xffffffff;
	return 0;
}

static int thread_wake_worker(int argc, void* argv)
{
	uint32_t seen = 0;
	while (s_sleepRound != 0xffffffff)
	{
		if (s_sleepRound != seen)
			seen = s_sleepRound;
		pause_us(4000);
		OSWakeupThread(&s_threadQueue);
	}
	return 0;
}

// ---- the three cores meet ----

static OSRendezvous s_rendezvous[3];
static volatile uint32_t s_met[3];

static int rendezvous_worker(int core, void* argv)
{
	for (uint32_t i = 0; i < ROUNDS / 2; i++)
	{
		if (i % 3 == (uint32_t)core)
			pause_us(8000);
		s_met[core] = i;
		if (core == 0)
			OSInitRendezvous(&s_rendezvous[(i + 1) % 3]); // the one of two rounds ago, which all have left
		OSWaitRendezvous(&s_rendezvous[i % 3], 7);
		for (int other = 0; other < 3; other++)
			expect(s_met[other] == i || s_met[other] == i + 1);
	}
	return 0;
}

// ---- threads that never wait: stopped anywhere, with everything in registers ----

static int compute_worker(int seed, void* argv)
{
	uint64_t h = seed;
	double a = seed + 1.25, b = 0.5;
	float f = 1.0f / (seed + 3);
	uint32_t x = seed * 2654435761u + 1;
	uint8_t* memory = NULL;
	for (int i = 0; i < 260; i++)
	{
		for (int k = 0; k < 4000; k++)
		{
			x ^= x << 13;
			x ^= x >> 17;
			x ^= x << 5;
			a = fma(a, 0.999, b);
			b = b * 0.75 + (double)(x & 0xff) / 512.0;
			f = f * 1.5f - (float)(x >> 30);
			if (f > 1000.0f || f < -1000.0f)
				f = 0.25f;
			h = (h ^ x) * 0x100000001b3ull + (h >> 47);
		}
		add(&h, gt_bits64(a));
		add(&h, gt_bits64(b));
		add(&h, gt_bits32(f));
		if (i % 8 == 0)
		{
			memory = (uint8_t*)memalign(64, 70000);
			memset(memory, x & 0xff, 70000);
		}
		if (i % 8 == 7)
		{
			const uint8_t value = memory[0];
			for (int k = 0; k < 70000; k += 7)
				expect(memory[k] == value);
			free(memory);
		}
		if (i % 5 == 0)
			OSYieldThread();
		if (i % 16 == 0)
			expect(OSSetThreadPriority(OSGetCurrentThread(), 20 + i / 16 % 4));
		if (i % 2 == 0)
			pause_us(9000);
	}
	self()->result = h;
	return 0;
}

// ---- files: one read from its start to its end again and again, one written, a folder looked through, reads answered by
// message. Each stays open for the whole run: only the place in it says what comes next. ----

#define FILE_SIZE 20000
#define FILE_FOLDER "/vol/save/common/state"
FSStatus FSIsEof(FSClient* client, FSCmdBlock* block, FSFileHandle file, FSErrorFlag errors); // (not in wut's headers)

static FSClient s_clients[2];

static uint8_t file_byte(uint32_t at) { return (at * 2654435761u) >> 24; }

static void file_prepare(void)
{
	static FSCmdBlock block;
	uint8_t* data = (uint8_t*)memalign(0x40, FILE_SIZE);
	FSInit();
	FSAddClient(&s_clients[0], FS_ERROR_FLAG_ALL);
	FSAddClient(&s_clients[1], FS_ERROR_FLAG_ALL);
	FSInitCmdBlock(&block);
	SAVEInit();
	SAVEInitSaveDir(255);
	FSMakeDir(&s_clients[0], &block, FILE_FOLDER, FS_ERROR_FLAG_ALL);
	for (uint32_t i = 0; i < FILE_SIZE; i++)
		data[i] = file_byte(i);
	for (int i = 0; i < 7; i++)
	{
		char path[64];
		FSFileHandle file;
		sprintf(path, FILE_FOLDER "/%c%d.bin", 'a' + i, i * 37);
		if (FSOpenFile(&s_clients[0], &block, path, "w", &file, FS_ERROR_FLAG_ALL) == FS_STATUS_OK)
		{
			FSWriteFile(&s_clients[0], &block, data, 1, i ? 100 * i : FILE_SIZE, file, 0, FS_ERROR_FLAG_ALL);
			FSCloseFile(&s_clients[0], &block, file, FS_ERROR_FLAG_ALL);
		}
	}
	free(data);
}

static int file_reader(int async, void* argv)
{
	static FSCmdBlock blocks[2];
	static uint8_t buffers[2][1024] __attribute__((aligned(0x40)));
	static OSMessageQueue answers;
	static OSMessage messages[2];
	FSCmdBlock* block = &blocks[async];
	uint8_t* buffer = buffers[async];
	FSFileHandle file = 0;
	uint32_t at = 0;
	FSInitCmdBlock(block);
	if (async)
		OSInitMessageQueue(&answers, messages, 2);
	expect(FSOpenFile(&s_clients[async], block, FILE_FOLDER "/a0.bin", "r", &file, FS_ERROR_FLAG_ALL) == FS_STATUS_OK);
	for (int i = 0; i < ROUNDS; i++)
	{
		FSStatus got;
		if (async)
		{
			OSMessage answer;
			FSAsyncData how = {NULL, 0, &answers};
			expect(FSReadFileAsync(&s_clients[1], block, buffer, 1, 777, file, 0, FS_ERROR_FLAG_ALL, &how) == FS_STATUS_OK);
			OSReceiveMessage(&answers, &answer, OS_MESSAGE_FLAGS_BLOCKING);
			got = FSGetAsyncResult((FSMessage*)&answer)->status;
		}
		else
			got = FSReadFile(&s_clients[0], block, buffer, 1, 1000, file, 0, FS_ERROR_FLAG_ALL);
		expect(got == (int)(FILE_SIZE - at < (async ? 777u : 1000u) ? FILE_SIZE - at : (async ? 777u : 1000u)));
		for (int k = 0; k < got; k++)
			expect(buffer[k] == file_byte(at + k));
		at += got > 0 ? got : 0;
		add(&self()->result, at);
		if (got <= 0 || at == FILE_SIZE)
		{
			expect(FSIsEof(&s_clients[async], block, file, FS_ERROR_FLAG_ALL) == FS_STATUS_END);
			expect(FSSetPosFile(&s_clients[async], block, file, at = async * 5, FS_ERROR_FLAG_ALL) == FS_STATUS_OK);
		}
		if (i % 2 == 0)
			pause_us(9000);
	}
	expect(FSCloseFile(&s_clients[async], block, file, FS_ERROR_FLAG_ALL) == FS_STATUS_OK);
	return 0;
}

static int file_writer(int argc, void* argv)
{
	static FSCmdBlock block;
	static uint8_t buffer[512] __attribute__((aligned(0x40)));
	FSFileHandle file = 0;
	FSInitCmdBlock(&block);
	expect(FSOpenFile(&s_clients[0], &block, "/vol/save/common/written.bin", "w+", &file, FS_ERROR_FLAG_ALL) == FS_STATUS_OK);
	for (uint32_t i = 0; i < ROUNDS / 2; i++)
	{
		const uint32_t size = 1 + i % 511;
		for (uint32_t k = 0; k < size; k++)
			buffer[k] = file_byte(i * 7 + k);
		expect(FSWriteFile(&s_clients[0], &block, buffer, 1, size, file, 0, FS_ERROR_FLAG_ALL) == (int)size);
		pause_us(7000);
	}
	expect(FSSetPosFile(&s_clients[0], &block, file, 0, FS_ERROR_FLAG_ALL) == FS_STATUS_OK);
	for (uint32_t i = 0; i < ROUNDS / 2; i++)
	{
		const uint32_t size = 1 + i % 511;
		expect(FSReadFile(&s_clients[0], &block, buffer, 1, size, file, 0, FS_ERROR_FLAG_ALL) == (int)size);
		for (uint32_t k = 0; k < size; k++)
			expect(buffer[k] == file_byte(i * 7 + k));
	}
	expect(FSCloseFile(&s_clients[0], &block, file, FS_ERROR_FLAG_ALL) == FS_STATUS_OK);
	return 0;
}

static int folder_reader(int argc, void* argv)
{
	static FSCmdBlock block;
	FSDirectoryHandle folder = 0;
	int seen = 0;
	FSInitCmdBlock(&block);
	expect(FSOpenDir(&s_clients[1], &block, FILE_FOLDER, &folder, FS_ERROR_FLAG_ALL) == FS_STATUS_OK);
	for (int i = 0; i < ROUNDS / 2; i++)
	{
		FSDirectoryEntry entry;
		if (FSReadDir(&s_clients[1], &block, folder, &entry, FS_ERROR_FLAG_ALL) != FS_STATUS_OK)
		{
			expect(seen == 7);
			seen = 0;
			expect(FSRewindDir(&s_clients[1], &block, folder, FS_ERROR_FLAG_ALL) == FS_STATUS_OK);
		}
		else
		{
			seen++;
			add(&self()->result, entry.name[0] * 1000 + entry.info.size);
		}
		pause_us(8000);
	}
	expect(FSCloseDir(&s_clients[1], &block, folder, FS_ERROR_FLAG_ALL) == FS_STATUS_OK);
	return 0;
}

// ---- sound: a voice that never stops, whose every sample is known, and one that comes and goes ----

enum { TUNE = 1000, SOUND_FRAMES = 600 }; // samples; 3 ms each

typedef struct
{
	int32_t** channels;
	uint16_t channelCount, samples, devices, channelsOut;
} FinalMix;

static int16_t s_tune[TUNE] __attribute__((aligned(64)));
static OSEvent s_soundFrame;
static volatile uint32_t s_soundFrames, s_auxFrames, s_soundWrong;
static uint32_t s_tuneAt;

// (no sample is 0, and each four in a row are found once only)
static int16_t tune(uint32_t at) { return (int16_t)(((at * 7919u + at * at * 31u) % 20011u) - 10005) | 1; }

static void on_final_mix(void* data)
{
	const FinalMix* mix = (const FinalMix*)data;
	const int32_t* left = mix->channels[0];
	if (s_soundFrames == 0)
	{
		// the first frame with the tune in it, and where in the tune it is
		for (s_tuneAt = 0; s_tuneAt < TUNE; s_tuneAt++)
		{
			uint32_t i = 0;
			while (i < 4 && left[i] == tune((s_tuneAt + i) % TUNE))
				i++;
			if (i == 4)
				break;
		}
		if (s_tuneAt == TUNE)
			return;
	}
	for (uint32_t i = 0; i < mix->samples; i++)
		if (left[i] != tune((s_tuneAt + i) % TUNE) && !s_soundWrong)
			s_soundWrong = s_soundFrames + 1;
	s_tuneAt = (s_tuneAt + mix->samples) % TUNE;
	s_soundFrames++;
	OSSignalEvent(&s_soundFrame);
}

static void on_aux(void* data, void* user)
{
	if (user == (void*)&s_auxFrames)
		s_auxFrames++;
}

static AXVoice* start_voice(int channel)
{
	AXVoice* voice = AXAcquireVoice(20 + channel, NULL, NULL);
	AXVoiceVeData volume = {0x8000, 0};
	AXVoiceDeviceMixData tv[6];
	memset(tv, 0, sizeof(tv));
	tv[channel].bus[0].volume = 0x8000;
	AXVoiceOffsets offsets = {AX_VOICE_FORMAT_LPCM16, AX_VOICE_LOOP_ENABLED, 0, TUNE - 1, 0, s_tune};
	AXVoiceBegin(voice);
	AXSetVoiceType(voice, 0);
	AXSetVoiceVe(voice, &volume);
	AXSetVoiceDeviceMix(voice, AX_DEVICE_TYPE_TV, 0, tv);
	AXSetVoiceSrcType(voice, AX_VOICE_SRC_TYPE_NONE);
	AXSetVoiceSrcRatio(voice, 1.f);
	AXSetVoiceOffsets(voice, &offsets);
	AXSetVoiceState(voice, AX_VOICE_STATE_PLAYING);
	AXVoiceEnd(voice);
	return voice;
}

static int sound_worker(int argc, void* argv)
{
	AXInitParams params;
	memset(&params, 0, sizeof(params));
	params.renderer = AX_INIT_RENDERER_48KHZ;
	for (uint32_t i = 0; i < TUNE; i++)
		s_tune[i] = tune(i);
	DCFlushRange(s_tune, sizeof(s_tune));
	OSInitEvent(&s_soundFrame, FALSE, OS_EVENT_MODE_AUTO);
	AXInitWithParams(&params);
	AXRegisterDeviceFinalMixCallback(AX_DEVICE_TYPE_TV, on_final_mix);
	AXRegisterAuxCallback(AX_DEVICE_TYPE_TV, 0, 0, on_aux, (void*)&s_auxFrames);
	AXVoice* const always = start_voice(0);
	AXVoice* second = NULL;
	while (s_soundFrames < SOUND_FRAMES)
	{
		OSWaitEvent(&s_soundFrame);
		if (s_soundFrames % 20 != 0)
			continue;
		if (second)
			AXFreeVoice(second);
		second = second ? NULL : start_voice(1);
		expect(!second || second->index != always->index);
	}
	expect(s_soundWrong == 0);
	expect(s_auxFrames >= SOUND_FRAMES);
	expect(AXIsVoiceRunning(always));
	add(&self()->result, s_soundFrames >= SOUND_FRAMES);
	AXRegisterDeviceFinalMixCallback(AX_DEVICE_TYPE_TV, NULL);
	AXQuit();
	return 0;
}

// ---- the other libraries: each is told something and must still know it after a state ----

static void* find(const char* library, const char* name)
{
	OSDynLoad_Module module;
	void* function = NULL;
	expect(OSDynLoad_Acquire(library, &module) == OS_DYNLOAD_OK);
	expect(OSDynLoad_FindExport(module, OS_DYNLOAD_EXPORT_FUNC, name, &function) == OS_DYNLOAD_OK && function);
	return function;
}

// ProcUI has a thread of its own on each core, which wait for as long as a program runs. A message to the program has each of
// them call what is registered for its core, and the end of ProcUI ends them.
static volatile uint32_t s_denied[3], s_deniedWrong;

static uint32_t on_denied(void* core)
{
	if (OSGetCoreId() != (uint32_t)core)
		s_deniedWrong = 1;
	s_denied[(uint32_t)core]++;
	return 0;
}

static uint32_t on_save(void* user) { return 0; }

static int process_worker(int argc, void* argv)
{
	uint32_t (*const register_core)(ProcUICallbackType, ProcUICallback, void*, int32_t, uint32_t) = find("proc_ui", "ProcUIRegisterCallbackCore");
	for (int round = 0; round < 2; round++)
	{
		const uint32_t before = s_denied[0];
		ProcUIInitEx(on_save, NULL);
		for (uint32_t core = 0; core < 3; core++)
			register_core(PROCUI_CALLBACK_HOME_BUTTON_DENIED, on_denied, (void*)core, 100, core);
		for (uint32_t i = 1; i <= 60; i++)
		{
			OSMessage message = {NULL, {0xCCC0FFEEu, 0, 0}}; // "the HOME button was denied"
			expect(OSSendMessage(OSGetSystemMessageQueue(), &message, OS_MESSAGE_FLAGS_NONE));
			expect(ProcUIProcessMessages(TRUE) == PROCUI_STATUS_IN_FOREGROUND);
			expect(s_denied[0] == before + i && s_denied[1] == before + i && s_denied[2] == before + i);
			expect(ProcUIIsRunning() && ProcUIInForeground() && !ProcUIInShutdown());
			pause_us(28000);
		}
		ProcUIShutdown();
		expect(!ProcUIIsRunning());
	}
	expect(!s_deniedWrong);
	add(&self()->result, s_denied[0]);
	return 0;
}

// zlib keeps pointers in the program's memory: two streams that are never quite done, one with zlib's own tables
typedef struct
{
	const uint8_t* in;
	uint32_t inLeft, inTotal;
	uint8_t* out;
	uint32_t outLeft, outTotal;
	const char* message;
	void *state, *alloc, *release, *opaque;
	int32_t type;
	uint32_t check, reserved;
} Unpacker;

enum { TEXT = 60000 };

static int unpack_worker(int argc, void* argv)
{
	int32_t (*const pack)(uint8_t*, uint32_t*, const uint8_t*, uint32_t) = find("zlib125", "compress");
	int32_t (*const begin)(Unpacker*, const char*, int32_t) = find("zlib125", "inflateInit_");
	int32_t (*const go_on)(Unpacker*, int32_t) = find("zlib125", "inflate");
	int32_t (*const end)(Unpacker*) = find("zlib125", "inflateEnd");
	uint8_t *plain[2], *packed[2];
	uint32_t size[2] = {TEXT, 90}, packedSize[2], unpacked[2] = {0, 0}, times[2] = {0, 0};
	Unpacker unpacker[2];
	for (int k = 0; k < 2; k++)
	{
		plain[k] = malloc(size[k]);
		uint32_t random = 12345;
		for (uint32_t i = 0; i < size[k]; i++)
		{
			random = random * 1103515245u + 12345u;
			plain[k][i] = i > 300 && (random >> 28) > 3 ? plain[k][i - 1 - (random >> 20) % 300] : (uint8_t)(random >> 16) & (k ? 0x3f : 0xff);
		}
		packedSize[k] = size[k] + 1000;
		packed[k] = malloc(packedSize[k]);
		expect(pack(packed[k], &packedSize[k], plain[k], size[k]) == 0);
		memset(&unpacker[k], 0, sizeof(Unpacker));
		expect(begin(&unpacker[k], "1.2.5", sizeof(Unpacker)) == 0);
		unpacker[k].in = packed[k];
	}
	for (uint32_t i = 0; i < 1400; i++)
	{
		for (int k = 0; k < 2; k++)
		{
			Unpacker* u = &unpacker[k];
			uint8_t part[200];
			u->out = part;
			u->outLeft = k ? 1 + i % 5 : 1 + i % sizeof(part);
			const uint32_t left = packed[k] + packedSize[k] - u->in;
			u->inLeft = k ? 1 + i % 3 : 1 + i % 150;
			if (u->inLeft > left)
				u->inLeft = left;
			const int32_t result = go_on(u, 0);
			const uint32_t got = u->out - part;
			if (result != 0 && result != 1 && result != -5) // more, the end, or nothing to do
			{
				expect(0);
				gt_line("unpack: stream %d, step %u: %d, at %u of %u, %u of %u", k, (unsigned)i, (int)result, (unsigned)(u->in - packed[k]), (unsigned)packedSize[k], (unsigned)unpacked[k], (unsigned)size[k]);
			}
			expect(unpacked[k] + got <= size[k] && memcmp(part, plain[k] + unpacked[k], got) == 0);
			unpacked[k] += got;
			if (result != 1)
				continue;
			expect(unpacked[k] == size[k]);
			times[k]++;
			unpacked[k] = 0;
			expect(end(u) == 0 && begin(u, "1.2.5", sizeof(Unpacker)) == 0);
			u->in = packed[k];
		}
		pause_us(2000);
	}
	add(&self()->result, times[0]);
	add(&self()->result, times[1]);
	for (int k = 0; k < 2; k++)
	{
		expect(times[k] > 0);
		expect(end(&unpacker[k]) == 0);
		free(plain[k]);
		free(packed[k]);
	}
	return 0;
}

// the GamePad's settings, the tag reader, and the friends' service, which is asked for news once and has none until there are some
static void on_news(uint32_t type, uint32_t who, void* user) {}

static int settings_worker(int argc, void* argv)
{
	int32_t (*const friends)(void) = find("nn_fp", "Initialize__Q2_2nn2fpFv");
	uint32_t (*const has_friends)(void) = find("nn_fp", "IsInitialized__Q2_2nn2fpFv");
	int32_t (*const no_friends)(void) = find("nn_fp", "Finalize__Q2_2nn2fpFv");
	int32_t (*const listen)(uint32_t, void*, void*) = find("nn_fp", "SetNotificationHandler__Q2_2nn2fpFUiPFQ3_2nn2fp16NotificationTypeUiPv_vPv");
	VPADSetAccParam(VPAD_CHAN_0, 0.25f, 0.75f);
	VPADSetLStickClampThreshold(VPAD_CHAN_0, 0x300, 0x120);
	expect(NFCInit(VPAD_CHAN_0) == 0);
	expect(friends() >= 0);
	const int32_t listens = listen(0xffffffffu, on_news, NULL);
	if (listens < 0)
	{
		expect(0);
		gt_line("settings: step -1: no news: %08x", (unsigned)listens);
	}
	for (int i = 0; i < 340; i++)
	{
		float radius = 0, sensitivity = 0;
		int32_t largest = 0, smallest = 0;
		VPADGetAccParam(VPAD_CHAN_0, &radius, &sensitivity);
		VPADGetLStickClampThreshold(VPAD_CHAN_0, &largest, &smallest);
		if (radius != 0.25f || sensitivity != 0.75f || largest != 0x300 || smallest != 0x120)
		{
			expect(0);
			gt_line("settings: step %d: %f %f %x %x", i, radius, sensitivity, (unsigned)largest, (unsigned)smallest);
		}
		expect(NFCIsInit(VPAD_CHAN_0));
		NFCProc(VPAD_CHAN_0);
		expect(has_friends());
		pause_us(10000);
	}
	expect(no_friends() >= 0 && !has_friends());
	expect(NFCShutdown(VPAD_CHAN_0) == 0);
	return 0;
}

// The overlay arena is memory a game asks for while it runs, and a service may be opened then too: early states are without
// them, late ones with them, and a program that starts from one of those has neither yet.
static int overlay_worker(int argc, void* argv)
{
	OSDynLoad_Module module;
	uint32_t (*enabled)(void) = NULL;
	void (*enable)(uint32_t, uint32_t*, uint32_t*) = NULL;
	expect(OSDynLoad_Acquire("coreinit", &module) == OS_DYNLOAD_OK);
	expect(OSDynLoad_FindExport(module, OS_DYNLOAD_EXPORT_FUNC, "OSIsEnabledOverlayArena", (void**)&enabled) == OS_DYNLOAD_OK);
	expect(OSDynLoad_FindExport(module, OS_DYNLOAD_EXPORT_FUNC, "OSEnableOverlayArena", (void**)&enable) == OS_DYNLOAD_OK);
	for (int i = 0; i < 100; i++)
	{
		expect(!enabled());
		pause_us(15000);
	}
	uint32_t address = 0, size = 0;
	enable(0, &address, &size);
	expect(enabled() && address && size >= 0x1000000);
	const IOSHandle tags = IOS_Open("/dev/ccr_nfc", 0);
	expect(tags >= 0);
	enum { WORDS = 512 };
	volatile uint32_t* const memory = (volatile uint32_t*)address;
	const uint32_t step = size / 4 / WORDS;
	for (uint32_t i = 0; i < WORDS; i++)
	{
		expect(memory[i * step] == 0);
		memory[i * step] = i * 2654435761u + 1;
	}
	for (int round = 1; round < 120; round++)
	{
		for (uint32_t i = 0; i < WORDS; i++)
		{
			expect(memory[i * step] == i * 2654435761u + round);
			memory[i * step]++;
		}
		pause_us(12000);
	}
	expect(IOS_Close(tags) >= 0);
	for (uint32_t i = 0; i < WORDS; i++)
		add(&self()->result, memory[i * step]);
	return 0;
}

// A game may also load libraries for a while only. So a state has others in it than the program at its start, and than a
// program that goes back to it.
static int libraries_worker(int argc, void* argv)
{
	static const char* const functions[][2] = {
		{"nn_boss", "IsInitialized__Q2_2nn4bossFv"}, {"padscore", "KPADGetMplsWorkSize"}, {"nsyskbd", "KBDGetModState"}, {"camera", "CAMGetMemReq"}, {"erreula", "ErrEulaDestroy__3RplFv"}, {"nsyshid", "HIDDecodeError"}};
	enum { LIBRARIES = sizeof(functions) / sizeof(functions[0]), LOADED = 3 };
	OSDynLoad_Module modules[LOADED] = {0}, again;
	void* before[LIBRARIES] = {0};
	for (int i = 0; i < 180; i++)
	{
		OSDynLoad_Module* module = &modules[i % LOADED];
		if (*module)
			OSDynLoad_Release(*module);
		const int library = i * 5 % LIBRARIES;
		void* function = NULL;
		expect(OSDynLoad_Acquire(functions[library][0], module) == OS_DYNLOAD_OK);
		expect(OSDynLoad_FindExport(*module, OS_DYNLOAD_EXPORT_FUNC, functions[library][1], &function) == OS_DYNLOAD_OK && function);
		expect(!before[library] || before[library] == function);
		before[library] = function;
		if (library == 0)
			expect(((uint32_t (*)(void))function)() == 0);
		pause_us(17000);
		expect(OSDynLoad_IsModuleLoaded(functions[library][0], &again) == OS_DYNLOAD_OK && again == *module);
	}
	for (int i = 0; i < LOADED; i++)
		OSDynLoad_Release(modules[i]);
	add(&self()->result, 180);
	return 0;
}

// And modules of its own (state-lib): now the one, now the other, now both or none, each with memory it changes. A state has
// their code and data where they were, and a program that starts from it has not loaded any.
static int modules_worker(int argc, void* argv)
{
	static const char* const names[2] = {"statelib1", "statelib2"};
	OSDynLoad_Module modules[2] = {0};
	uint32_t (*next[2])(uint32_t) = {0};
	for (int i = 0; i < 90; i++)
	{
		const int which = i % 2, wanted = i % 7 < 4;
		if (modules[which] && !wanted)
		{
			OSDynLoad_Release(modules[which]);
			modules[which] = 0;
			next[which] = NULL;
		}
		else if (!modules[which] && wanted)
		{
			expect(OSDynLoad_Acquire(names[which], &modules[which]) == OS_DYNLOAD_OK);
			expect(OSDynLoad_FindExport(modules[which], OS_DYNLOAD_EXPORT_FUNC, "statelib_next", (void**)&next[which]) == OS_DYNLOAD_OK && next[which]);
		}
		for (int n = 0; n < 4; n++)
		{
			for (int m = 0; m < 2; m++)
				if (next[m])
					add(&self()->result, next[m](i + n));
			pause_us(8000);
		}
	}
	for (int m = 0; m < 2; m++)
		if (modules[m])
			OSDynLoad_Release(modules[m]);
	return 0;
}

// Three cores look the same functions up at once, each from another one on: each function has one address, and no two the same.
#define LOOKUPS 48
static const char* const s_lookups[LOOKUPS] = {
	"OSGetTime", "OSGetSystemTime", "OSGetTick", "OSGetSystemTick", "OSTicksToCalendarTime", "OSCalendarTimeToTicks", "OSInitEvent", "OSInitEventEx", "OSSignalEvent", "OSResetEvent",
	"OSWaitEvent", "OSInitMutex", "OSInitMutexEx", "OSLockMutex", "OSTryLockMutex", "OSUnlockMutex", "OSInitCond", "OSInitCondEx", "OSWaitCond", "OSSignalCond",
	"OSInitSemaphore", "OSInitSemaphoreEx", "OSWaitSemaphore", "OSTryWaitSemaphore", "OSSignalSemaphore", "OSGetSemaphoreCount", "OSInitMessageQueue", "OSInitMessageQueueEx", "OSSendMessage", "OSReceiveMessage",
	"OSPeekMessage", "OSCreateAlarm", "OSCreateAlarmEx", "OSSetAlarm", "OSSetPeriodicAlarm", "OSCancelAlarm", "OSGetCurrentThread", "OSResumeThread", "OSSuspendThread", "OSSetThreadPriority",
	"OSGetThreadPriority", "OSSetThreadAffinity", "OSGetThreadAffinity", "OSSetThreadName", "OSGetThreadName", "OSJoinThread", "OSYieldThread", "OSIsThreadTerminated"};
static void* s_lookedUp[3][LOOKUPS];
static OSRendezvous s_lookupStart, s_lookupEnd;

static int lookup_worker(int core, void* argv)
{
	OSDynLoad_Module module, library;
	expect(OSDynLoad_Acquire("coreinit", &module) == OS_DYNLOAD_OK);
	OSWaitRendezvous(&s_lookupStart, 7);
	for (int i = 0; i < LOOKUPS; i++)
	{
		const int n = (i + core) % LOOKUPS;
		expect(OSDynLoad_FindExport(module, OS_DYNLOAD_EXPORT_FUNC, s_lookups[n], &s_lookedUp[core][n]) == OS_DYNLOAD_OK);
		static const char* const libraries[] = {"nn_ac", "nn_aoc", "nn_ec"};
		if (i % 4 == 0)
		{
			expect(OSDynLoad_Acquire(libraries[(i / 4 + core) % 3], &library) == OS_DYNLOAD_OK);
			OSDynLoad_Release(library);
		}
	}
	OSWaitRendezvous(&s_lookupEnd, 7);
	for (int i = 0; i < LOOKUPS; i++)
	{
		expect(s_lookedUp[core][i] && s_lookedUp[core][i] == s_lookedUp[0][i]);
		for (int k = 0; k < i; k++)
			expect(s_lookedUp[core][k] != s_lookedUp[core][i]);
	}
	add(&self()->result, LOOKUPS);
	return 0;
}

static volatile uint32_t s_working = 1;

static int clock_worker(int argc, void* argv)
{
	OSTime last = OSGetTime(), largest = 0;
	while (s_working)
	{
		pause_us(1000);
		const OSTime now = OSGetTime();
		expect(now > last);
		if (now - last > largest)
			largest = now - last;
		last = now;
	}
	expect(largest < (OSTime)OSSecondsToTicks(1)); // the time a state lay in its file is not seen
	return 0;
}

#define CPU(n) (OS_THREAD_ATTRIB_AFFINITY_CPU0 << (n))
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
static Worker s_workers[] = {
	{"mutex 0", mutex_worker, 0, CPU(0), 16},
	{"mutex 1", mutex_worker, 1, CPU(1), 16},
	{"mutex 2", mutex_worker, 2, ANY, 17},
	{"fast mutex 0", fast_mutex_worker, 0, CPU(0), 16},
	{"fast mutex 1", fast_mutex_worker, 1, CPU(1), 17},
	{"fast mutex 2", fast_mutex_worker, 2, CPU(2), 16},
	{"condition put", condition_worker, 0, CPU(0), 15},
	{"condition take", condition_worker, 1, CPU(2), 15},
	{"fast condition put", fast_condition_worker, 0, CPU(1), 15},
	{"fast condition take", fast_condition_worker, 1, CPU(1), 14},
	{"semaphore 0", semaphore_worker, 0, CPU(1), 14},
	{"semaphore 1", semaphore_worker, 1, CPU(2), 16},
	{"event 0", event_worker, 0, CPU(0), 14},
	{"event 1", event_worker, 1, CPU(0), 16},
	{"event limit", event_limit_worker, 0, ANY, 15},
	{"event answer", event_answer_worker, 0, CPU(2), 15},
	{"message send", message_sender, 0, CPU(1), 16},
	{"message receive", message_receiver, 0, CPU(2), 15},
	{"alarm periodic", periodic_worker, 0, CPU(1), 14},
	{"alarm single", single_worker, 0, CPU(0), 15},
	{"alarm queue", alarm_queue_worker, 0, CPU(2), 15},
	{"join", join_worker, 0, CPU(1), 16},
	{"suspend", suspend_worker, 0, CPU(2), 16},
	{"resume", resume_worker, 0, CPU(0), 16},
	{"thread sleep", thread_sleep_worker, 0, CPU(1), 13},
	{"thread wake", thread_wake_worker, 0, CPU(1), 14},
	{"rendezvous 0", rendezvous_worker, 0, CPU(0), 13},
	{"rendezvous 1", rendezvous_worker, 1, CPU(1), 13},
	{"rendezvous 2", rendezvous_worker, 2, CPU(2), 13},
	{"compute 0", compute_worker, 1, CPU(0), 20},
	{"compute 1", compute_worker, 2, CPU(1), 20},
	{"compute 2", compute_worker, 3, CPU(2), 20},
	{"compute any", compute_worker, 4, ANY, 21},
	{"file read", file_reader, 0, CPU(0), 16},
	{"file read async", file_reader, 1, CPU(1), 16},
	{"file write", file_writer, 0, CPU(2), 16},
	{"folder", folder_reader, 0, ANY, 16},
	{"sound", sound_worker, 0, CPU(0), 14},
	{"process", process_worker, 0, CPU(2), 15},
	{"unpack", unpack_worker, 0, CPU(1), 17},
	{"settings", settings_worker, 0, ANY, 16},
	{"lookup 0", lookup_worker, 0, CPU(0), 11},
	{"lookup 1", lookup_worker, 1, CPU(1), 11},
	{"lookup 2", lookup_worker, 2, CPU(2), 11},
	{"libraries", libraries_worker, 0, CPU(1), 15},
	{"modules", modules_worker, 0, CPU(2), 15},
	{"overlay", overlay_worker, 0, CPU(0), 16},
	{"clock", clock_worker, 0, ANY, 12},
};
#define COUNT (sizeof(s_workers) / sizeof(s_workers[0]))

int main(int argc, char** argv)
{
	file_prepare();
	OSInitMutex(&s_mutex);
	OSInitMutex(&s_conditionMutex);
	OSFastMutex_Init(&s_fastMutex, "fast");
	OSFastMutex_Init(&s_fastConditionMutex, "fast condition");
	OSInitCond(&s_condition);
	OSFastCond_Init(&s_fastCondition, "fast");
	OSInitSemaphore(&s_semaphores[0], 1);
	OSInitSemaphore(&s_semaphores[1], 0);
	OSInitEvent(&s_turns[0], TRUE, OS_EVENT_MODE_AUTO);
	OSInitEvent(&s_turns[1], FALSE, OS_EVENT_MODE_AUTO);
	OSInitEvent(&s_never, FALSE, OS_EVENT_MODE_AUTO);
	OSInitEvent(&s_asked, FALSE, OS_EVENT_MODE_AUTO);
	OSInitEvent(&s_answered, FALSE, OS_EVENT_MODE_AUTO);
	OSInitEvent(&s_tick, FALSE, OS_EVENT_MODE_AUTO);
	OSInitEvent(&s_singleDone, FALSE, OS_EVENT_MODE_AUTO);
	OSInitMessageQueue(&s_queue, s_messages, 4);
	OSInitThreadQueue(&s_threadQueue);
	OSInitRendezvous(&s_lookupStart);
	OSInitRendezvous(&s_lookupEnd);
	OSInitRendezvous(&s_rendezvous[0]);
	OSInitRendezvous(&s_rendezvous[1]);
	OSInitRendezvous(&s_rendezvous[2]);

	for (unsigned i = 0; i < COUNT; i++)
	{
		Worker* w = &s_workers[i];
		if (!strcmp(w->name, "suspend"))
			s_sleeper = w;
		OSCreateThread(&w->thread, w->entry, w->argument, NULL, w->stack + sizeof(w->stack), sizeof(w->stack), w->priority, w->affinity);
		OSSetThreadName(&w->thread, w->name);
		w->result = 0xcbf29ce484222325ull;
		w->thread.specific[0] = w;
	}
	gt_line("state test: %u threads", (unsigned)COUNT);
	for (unsigned i = 0; i < COUNT; i++)
		OSResumeThread(&s_workers[i].thread);
	for (unsigned i = 0; i < COUNT; i++)
	{
		if (!strcmp(s_workers[i].name, "clock"))
			s_working = 0;
		OSJoinThread(&s_workers[i].thread, NULL);
	}
	for (unsigned i = 0; i < COUNT; i++)
	{
		GtHash h;
		gt_hash_init(&h);
		gt_hash_u64(&h, s_workers[i].result);
		gt_sum(s_workers[i].name, &h);
		char what[64];
		sprintf(what, "something else than expected in line %u", (unsigned)s_workers[i].wrong);
		gt_check(s_workers[i].name, s_workers[i].wrong == 0, what);
	}
	gt_check("mutex count", s_mutexCount == 3 * ROUNDS, "");
	gt_check("fast mutex count", s_fastMutexCount == 3 * ROUNDS, "");
	gt_end();
	return 0;
}
