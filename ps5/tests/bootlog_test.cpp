// Cemu-PS5 - the boot log (src/platform/ps5/diag/bootlog.cpp), on the PC.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// What is checked (bug hunt 5): nothing is written until a write-out; a write-out writes the whole log
// at once and the lines after it stay in memory (the file does not grow line by line); the next
// write-out writes them; the last run's log is kept as cemu-boot.previous.log once per session, not
// replaced by this session's own earlier write-out; Stream sends the lines to the file from a thread of
// the log's own, so a file whose writes take a second does not hold back the threads that log, and
// StopStreaming keeps them in memory again; the crash reporter's descriptor takes each line at once; no
// thread that logs waits for klog, and a game's lines are not sent there.
#include "host_check.h"
#include "diag/bootlog.h"

#include <atomic>
#include <chrono>
#include <cstdlib>
#include <thread>
#include <unistd.h>
#include <vector>
#include <fstream>
#include <mutex>
#include <sstream>
#include <string>

// libkernel's klog writer (ps5platform/klog.h), at the console's speed: 43 microseconds a character
static std::mutex s_klogLock;
static std::string& s_klog = *new std::string; // the log's thread may still write as the test ends
extern "C" int sceKernelDebugOutText(int, const char* text)
{
	const size_t n = std::string(text).size();
	std::this_thread::sleep_for(std::chrono::microseconds(43 * n));
	std::lock_guard lock(s_klogLock);
	s_klog += text;
	return 0;
}
static std::string Klog()
{
	std::lock_guard lock(s_klogLock);
	return s_klog;
}

// The title's writes held back by the console: each takes this long (-Wl,--wrap=write)
static std::atomic<int> s_writeMs{0}, s_writes{0}, s_syncs{0};
extern "C" ssize_t __real_write(int, const void*, size_t);
extern "C" ssize_t __wrap_write(int fd, const void* data, size_t n)
{
	++s_writes;
	if (s_writeMs)
		std::this_thread::sleep_for(std::chrono::milliseconds(s_writeMs));
	return __real_write(fd, data, n);
}

extern "C" int __real_fsync(int);
extern "C" int __wrap_fsync(int fd)
{
	++s_syncs;
	return __real_fsync(fd);
}

namespace
{
	double Seconds()
	{
		return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	std::string Read(const std::string& path)
	{
		std::ifstream in(path, std::ios::binary);
		std::stringstream text;
		text << in.rdbuf();
		return text.str();
	}
}

int main(int argc, char** argv)
{
	const std::string folder = std::string(argc > 1 ? argv[1] : "/tmp") + "/bootlog-test";
	(void)!std::system(("rm -rf '" + folder + "' && mkdir -p '" + folder + "'").c_str());
	const std::string log = folder + "/cemu-boot.log", previous = folder + "/cemu-boot.previous.log";
	{
		std::ofstream(log) << "the last run's log\n";
	}

	ps5::bootlog::Begin(folder.c_str());
	ps5::bootlog::Line("line one");
	CHECK(Read(log) == "the last run's log\n", "nothing written before a write-out");
	CHECK(!ps5::bootlog::WrittenOut() && !ps5::bootlog::Streaming(), "not written out, not streaming at the start");

	{
		const std::string wide(200, 'x');
		const auto burst = [&wide](const char* what) { // as a game's start: hundreds of lines one after the other
			const double began = Seconds();
			for (int i = 0; i < 200; ++i)
				ps5::bootlog::Line("%s %d %s", what, i, wide.c_str());
			return Seconds() - began;
		};
		CHECK(burst("before a game") < 0.2, "200 lines before a game don't wait for klog (1.8 s of it)");
		std::this_thread::sleep_for(std::chrono::milliseconds(3500));
		CHECK(Klog().find("[Cemu] line one\n[Cemu] before a game 0 ") != std::string::npos && Klog().find("before a game 199 ") != std::string::npos, "and all are in klog, in order");
		ps5::bootlog::GameRuns(true);
		CHECK(burst("in a game") < 0.2, "nor do 200 lines in a game");
		std::this_thread::sleep_for(std::chrono::milliseconds(300));
		CHECK(Klog().find("a game runs") != std::string::npos && Klog().find("in a game ") == std::string::npos, "klog says a game runs and gets none of them");
		ps5::bootlog::GameRuns(false);
		ps5::bootlog::Line("after a game");
		std::this_thread::sleep_for(std::chrono::milliseconds(300));
		CHECK(Klog().find("after a game") != std::string::npos, "after it klog gets the lines again");
	}
	CHECK(ps5::bootlog::WriteOut("the first error"), "the first write-out");
	const std::string first = Read(log);
	CHECK(first.find("line one") != std::string::npos && first.find("in a game 199 ") != std::string::npos && first.find("the first error") != std::string::npos, "the log and why");
	CHECK(Read(previous) == "the last run's log\n", "the last run's log kept as .previous");
	CHECK(ps5::bootlog::WrittenOut() && !ps5::bootlog::Streaming(), "written out, and back in memory");
	CHECK(s_syncs == 1, "and forced to the disk");
	const unsigned long long bytes = ps5::bootlog::BytesWritten();

	for (int i = 0; i < 100; ++i)
		ps5::bootlog::Line("a line after the write-out %d", i);
	CHECK(Read(log) == first, "the lines after a write-out are not written one by one");
	CHECK(ps5::bootlog::BytesWritten() == bytes, "no bytes written for them");

	CHECK(ps5::bootlog::WriteOut("the second error"), "the second write-out");
	const std::string second = Read(log);
	CHECK(second.find("a line after the write-out 99") != std::string::npos && second.find("line one") != std::string::npos,
		  "the second write-out has the whole log");
	CHECK(Read(previous) == "the last run's log\n", "the last run's log is still .previous (not this session's first write-out)");

	CHECK(ps5::bootlog::Stream("a GPU stall"), "streaming");
	CHECK(ps5::bootlog::Streaming(), "streaming on");
	CHECK(ps5::bootlog::Flush(5.0) && Read(log).find("the session before this one: it was cut off") != std::string::npos &&
			  Read(log).find("Its last line: the last run's log\n") != std::string::npos, "says how the last session ended");
	const auto end = [](const char* tail) {
		char text[320];
		ps5::bootlog::DescribeEnd(tail, text, sizeof(text));
		return std::string(text);
	};
	CHECK(end("a\n[ 1.000] exit status 0: asking the shell to close the title") == "it closed as it should", "a normal end");
	CHECK(end("[ 1.000] core: shut down\n[ 1.001] boot log: written to x (asked); later lines are kept in memory until") == "it closed as it should",
		  "a normal end, the log written once");
	CHECK(end("==== end of the report ====\n  asking the shell to close the title (sceSystemServiceLoadExec 0)").find("it crashed") == 0, "a crash");
	CHECK(end("[ 1.000] boot log: written to x (a stall); later lines are kept in memory until the next").find("not known") == 0, "a part of a log");
	const auto session = [](const char* start) {
		char text[96] = "?";
		ps5::bootlog::DescribeSession(start, text, sizeof(text));
		return std::string(text);
	};
	CHECK(session("[   0.003] Cemu-PS5 0.0.1 (PPSA99250), Cemu c9f3f1b4, starts 2026-12-25 05:42:25 UTC\n[   0.006] build: 55d4ef4fdf9866c2 (source cd6ea8c69ef9; built") ==
			  " (started 2026-12-25 05:42:25 UTC, build cd6ea8c6)", "which session a log is");
	CHECK(session("the last run's log\n").empty(), "a log that does not say");
	ps5::bootlog::Line("a streamed line");
	CHECK(ps5::bootlog::Flush(5.0) && Read(log).find("a streamed line") != std::string::npos, "a streamed line is in the file after a flush");
	ps5::bootlog::Line("not flushed");
	std::this_thread::sleep_for(std::chrono::milliseconds(300));
	CHECK(Read(log).find("not flushed") != std::string::npos, "and by itself after a tenth of a second");
	{
		int there = 0;
		for (int i = 0; i < 20; ++i)
		{
			const std::string line = "hurried " + std::to_string(i) + "\n";
			ps5::bootlog::Line("hurried %d", i);
			ps5::bootlog::Hurry();
			std::this_thread::sleep_for(std::chrono::milliseconds(20));
			there += Read(log).find(line) != std::string::npos;
		}
		CHECK(there >= 18, "a hurried line is in the file at once, not with the next write");
	}
	{
		const int before = s_syncs;
		for (int i = 0; i < 65; ++i)
		{
			ps5::bootlog::Line("a line every 0.1 s %d", i);
			std::this_thread::sleep_for(std::chrono::milliseconds(100));
		}
		CHECK(s_syncs > before && s_syncs <= before + 2, "forced to the disk about every five seconds, not at each write");
		std::this_thread::sleep_for(std::chrono::milliseconds(6500));
		const int rest = s_syncs;
		std::this_thread::sleep_for(std::chrono::milliseconds(6500));
		CHECK(s_syncs == rest, "and not while nothing is logged");
	}
	{
		s_writeMs = 900;
		s_writes = 0;
		std::atomic<int> longest{0};
		std::vector<std::thread> threads;
		for (int t = 0; t < 4; ++t)
			threads.emplace_back([&longest, t] {
				for (int i = 0; i < 300; ++i)
				{
					const double began = Seconds();
					ps5::bootlog::Line("thread %d line %d", t, i);
					const int us = static_cast<int>((Seconds() - began) * 1e6);
					int was = longest;
					while (us > was && !longest.compare_exchange_weak(was, us)) {}
					std::this_thread::sleep_for(std::chrono::milliseconds(8));
				}
			});
		for (std::thread& thread : threads)
			thread.join();
		CHECK(longest < 200000, "a file that takes 0.9 s a write does not hold back a thread that logs");
		CHECK(s_writes <= 6, "the lines go out together, one write after the other");
		const double began = Seconds();
		CHECK(!ps5::bootlog::Flush(0.1) || Seconds() - began < 0.3, "a flush gives up when its time is over");
		CHECK(ps5::bootlog::Flush(5.0), "and waits for them when it has the time");
		s_writeMs = 0;
		const std::string text = Read(log);
		bool all = true;
		size_t at[4] = {};
		for (int i = 0; i < 300; ++i)
			for (int t = 0; t < 4; ++t)
			{
				const std::string line = "thread " + std::to_string(t) + " line " + std::to_string(i) + "\n";
				const size_t found = text.find(line, at[t]);
				all = all && found != std::string::npos && text.find(line, found + 1) == std::string::npos;
				at[t] = found == std::string::npos ? at[t] : found;
			}
		CHECK(all, "every line in the file, once, in each thread's order");
	}
	ps5::bootlog::StopStreaming("the GPU finished");
	CHECK(!ps5::bootlog::Streaming(), "streaming off");
	ps5::bootlog::Line("back in memory");
	CHECK(Read(log).find("back in memory") == std::string::npos, "after StopStreaming the lines stay in memory");
	CHECK(ps5::bootlog::WriteOut("the exit"), "the exit's write-out");
	const std::string last = Read(log);
	CHECK(last.find("back in memory") != std::string::npos && last.find("a streamed line") != std::string::npos &&
			  last.find("line one") != std::string::npos,
		  "the exit's write-out has everything");
	CHECK(Read(previous) == "the last run's log\n", "still the last run's log as .previous");

	CHECK(ps5::bootlog::Stream("again"), "streaming again");
	ps5::bootlog::Line("just before the crash");
	const int fd = ps5::bootlog::CrashFd();
	CHECK(Read(log).find("just before the crash") != std::string::npos, "what the writer had not written yet is there first");
	CHECK(fd >= 0 && ps5::bootlog::Streaming(), "the crash reporter's descriptor streams");
	ps5::bootlog::Line("after a crash");
	CHECK(Read(log).find("after a crash") != std::string::npos, "lines after a crash go to the file");
	CHECK(Read(previous) == "the last run's log\n", "the crash does not replace .previous either");

	CHECK(Klog().find("after a crash") != std::string::npos, "and to klog, without waiting for a thread that may be gone");

	(void)!std::system(("rm -rf '" + folder + "'").c_str());
	return CheckSummary("boot log");
}
