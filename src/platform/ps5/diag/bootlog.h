// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the boot log (cemu-boot.log in the title folder).
//
// After Crux2's boot log (ps5/frontend/ps5_platform.cpp, "the boot log kept in memory", from
// OGBox 0.0.7). Every start-up step is logged with its result. Line 1 names the title and its
// version, line 2 the build identity (build-identity.txt's digest). The lines are kept in RAM
// (the first 512 KiB and the last 4 MiB of a session) and written to the title folder only on
// exit, on a crash, or when asked (a write-out writes the whole log at once and the lines go on in
// memory; only Stream sends the lines to the file as the session goes, from a thread of the log's own): the console's internal NVMe is not written to
// during a normal run (write policy, ps5/docs/ARCHITECTURE.md 4.11 and 4.13). The previous run's log is
// kept as cemu-boot.previous.log. Outside a game each line also goes to klog (sceKernelDebugOutText), from a thread of the log's own.
#pragma once

#include <cstddef>

namespace ps5::bootlog
{
	// Start the session's log: the title folder it will be written to (no file is touched).
	void Begin(const char* titleFolder);

	// The title folder found again after leaving the sandbox (/app0 is gone then): the file is written
	// there from now on. Call before the log is first written out.
	void SetTitleFolder(const char* titleFolder);

	// One line, printf-style. Thread-safe; never waits for the file or for klog.
	void Line(const char* format, ...) __attribute__((format(printf, 1, 2)));

	// klog takes 5 ms for a usual line, so a game's lines don't go there: from its start (true) to its end (false).
	void GameRuns(bool runs);
	// For a run the test harness asked for: they do, it waits for them there.
	void KlogInGames();

	// How a session ended, from the last lines of its log: what the next session's log says of it.
	void DescribeEnd(const char* tail, char* text, size_t room);
	// Which session a log is, from its start: " (started 2026-12-25 05:42:25 UTC, build cd6ea8c6)", or "".
	void DescribeSession(const char* start, char* text, size_t room);

	// Write the session's log to <title folder>/cemu-boot.log now (the first time in a session the last
	// run's log is renamed to cemu-boot.previous.log first; later write-outs replace this session's file).
	// The lines after it stay in memory (the next write-out, or the exit, writes them): one error in a game
	// does not turn the rest of the session into a line-by-line write. While streaming, nothing to do.
	// Returns false if the file could not be written.
	bool WriteOut(const char* why);

	// As WriteOut, then every later line goes to the file within about a tenth of a second (Debug > Boot Log: Always, a run
	// the test harness asked for, a GPU that has not finished its work for 10 s): a hang or a power-off
	// still leaves the log (it is forced to the disk every five seconds). Returns false if the file could not be written.
	bool Stream(const char* why);

	// Back to memory after Stream (the GPU finished after all): the file stays as it is until the next
	// write-out or the exit.
	void StopStreaming(const char* why);

	// While streaming: waits until the lines logged so far are in the file and on the disk, for at most this long (false:
	// they are not). For the title's end, and before what may take the console down.
	bool Flush(double seconds);

	// While streaming: the lines logged so far go to the file now, not with the next write; does not wait.
	void Hurry();

	// Lines go to the file as the session goes (Stream), or at once (the crash reporter).
	bool Streaming();

	// The file was written in this session (by WriteOut or Stream): the exit writes it again, so it ends
	// with the session's end.
	bool WrittenOut();

	// For the crash reporter (a signal handler): the log file's descriptor after the in-memory
	// lines were written to it, without taking a lock the interrupted thread may hold.
	int CrashFd();

	// Seconds since Begin().
	double Uptime();

	// The bytes this session wrote to the console's storage through the log.
	unsigned long long BytesWritten();
}
