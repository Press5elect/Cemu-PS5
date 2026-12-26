// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the boot log, kept in RAM (diag/bootlog.h). The memory log is Crux2's
// (ps5/frontend/ps5_logs.h MemoryLog, ps5_platform.cpp LogWrite/ps5px_log_keep): a head that keeps
// the session's start and a ring that keeps its end, in fixed storage so the crash reporter can
// write it from a signal handler. While streaming, the lines reach the file through a thread of the
// log's own, as OGBox's do (its ps5_bootlog.cpp's LogWriterMain): a write can take near a second once
// the console holds the title's writes back, and the thread that logs is often the graphics thread.

#include "diag/bootlog.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <memory>
#include <new>

#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <sys/stat.h>
#include <unistd.h>

// libkernel's klog writer: declared by the platform layer (ps5platform/klog.h).
#include <ps5platform/klog.h>

namespace
{
	constexpr size_t kHead = size_t(512) << 10;
	constexpr size_t kHistory = size_t(4) << 20;

	// Crux2's PS5Logs::MemoryLog (ps5/frontend/ps5_logs.h), reduced to what is used here.
	struct MemoryLog
	{
		char head[kHead];
		char history[kHistory];
		size_t headLength = 0, first = 0, length = 0;
		unsigned long long lost = 0;

		void Put(const char* data, size_t n)
		{
			if (headLength < kHead)
			{
				const size_t k = std::min(n, kHead - headLength);
				std::memcpy(head + headLength, data, k);
				headLength += k;
				data += k;
				n -= k;
			}
			if (n > kHistory)
			{
				lost += n - kHistory;
				data += n - kHistory;
				n = kHistory;
			}
			if (length + n > kHistory)
			{
				const size_t drop = length + n - kHistory;
				first = (first + drop) % kHistory;
				length -= drop;
				lost += drop;
			}
			size_t at = (first + length) % kHistory;
			for (size_t done = 0; done < n;)
			{
				const size_t k = std::min(n - done, kHistory - at);
				std::memcpy(history + at, data + done, k);
				done += k;
				at = (at + k) % kHistory;
			}
			length += n;
		}

		// Everything kept, in order, to fd. Returns the bytes written.
		size_t WriteTo(int fd) const;
	};

	size_t WriteAll(int fd, const char* p, size_t n)
	{
		size_t written = 0;
		while (n > 0)
		{
			const ssize_t w = write(fd, p, n);
			if (w <= 0)
			{
				if (w < 0 && errno == EINTR)
					continue;
				break;
			}
			p += w;
			n -= static_cast<size_t>(w);
			written += static_cast<size_t>(w);
		}
		return written;
	}

	size_t MemoryLog::WriteTo(int fd) const
	{
		size_t written = WriteAll(fd, head, headLength);
		if (lost)
		{
			char note[128];
			const int k = std::snprintf(note, sizeof(note), "[log: %llu bytes from the middle of the session not kept]\n", lost);
			if (k > 0)
				written += WriteAll(fd, note, std::min<size_t>(static_cast<size_t>(k), sizeof(note) - 1));
		}
		const size_t firstPart = std::min(length, kHistory - first);
		written += WriteAll(fd, history + first, firstPart);
		written += WriteAll(fd, history, length - firstPart);
		return written;
	}

	MemoryLog s_memory; // fixed storage (BSS): nothing allocates while a line is logged; it keeps every line
	// s_lock guards what is in memory and is never held over a write; s_fileLock is held by whoever
	// writes the file, and is taken first.
	pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
	pthread_mutex_t s_fileLock = PTHREAD_MUTEX_INITIALIZER;
	// Streaming: each line also goes to the file, about a tenth of a second later at most (Stream), or at once
	// (the crash reporter). Otherwise the lines are only in memory, and WriteOut writes the whole log to
	// the file at that moment.
	std::atomic<bool> s_inMemory{true};
	std::atomic<int> s_fd{-1};			  // the file while streaming
	std::atomic<bool> s_rotated{false};	  // this session's file is made: the previous run's log was kept as .previous
	std::atomic<bool> s_writtenOut{false}; // the file holds this session's log up to a point
	std::atomic<unsigned long long> s_bytesWritten{0};
	// The lines on their way to the file: one buffer takes them while the other is written.
	constexpr size_t kStream = size_t(512) << 10;
	constexpr long kWriteEveryMs = 100; // a GPU fault ends the title from outside: what is not written then is lost
	constexpr double kSyncEverySeconds = 5.0; // a console that goes down loses what is only in its file cache
	char s_stream[2][kStream];
	int s_filling = 0;
	size_t s_filled = 0;
	unsigned long long s_streamLost = 0;
	std::atomic<unsigned long long> s_queued{0}, s_streamed{0}; // bytes given to the writer, and done with
	pthread_cond_t s_wake = PTHREAD_COND_INITIALIZER;
	bool s_hurry = false;
	bool s_writerRuns = false;
	std::atomic<bool> s_direct{false}; // after a crash: each line straight to the file
	char s_titleFolder[160] = "/app0";
	double s_start = 0.0;
	char s_lastEnd[320] = ""; // how the session before this one ended, from the end of its log; said once
	char s_lastWhen[96] = ""; // which session that was: its date and build, from the start of its log
	bool s_lastEndSaid = false;

	// The lines on their way to klog. sceKernelDebugOutText returns when the text is out, 43 microseconds a character (measured
	// over 100,000 lines): 5 ms for a usual line. So a thread of the log's own calls it, and while a game runs nobody does.
	constexpr size_t kKlog = size_t(64) << 10;
	char s_klog[2][kKlog];
	int s_klogFilling = 0;
	size_t s_klogFilled = 0;
	unsigned s_klogLost = 0;
	pthread_mutex_t s_klogLock = PTHREAD_MUTEX_INITIALIZER;
	pthread_cond_t s_klogWake = PTHREAD_COND_INITIALIZER;
	bool s_klogRuns = false;
	std::atomic<bool> s_klogOn{true}, s_klogAlways{false};

	double Now()
	{
		struct timespec ts;
		clock_gettime(CLOCK_MONOTONIC, &ts);
		return static_cast<double>(ts.tv_sec) + static_cast<double>(ts.tv_nsec) / 1e9;
	}

	void* KlogMain(void*)
	{
#if defined(__PROSPERO__)
		int policy = 0;
		sched_param param{};
		if (pthread_getschedparam(pthread_self(), &policy, &param) == 0)
		{
			param.sched_priority = 730; // behind everything that has a deadline (cpu/ThreadLayout.cpp)
			(void)pthread_setschedparam(pthread_self(), policy, &param);
		}
#endif
		for (;;)
		{
			pthread_mutex_lock(&s_klogLock);
			while (s_klogFilled == 0)
				(void)pthread_cond_wait(&s_klogWake, &s_klogLock);
			char* line = s_klog[s_klogFilling];
			char* const end = line + s_klogFilled;
			const unsigned lost = s_klogLost;
			s_klogFilling ^= 1;
			s_klogFilled = 0;
			s_klogLost = 0;
			pthread_mutex_unlock(&s_klogLock);
			while (line < end) // each with its own '\0'
			{
				(void)sceKernelDebugOutText(0, line);
				line += std::strlen(line) + 1;
			}
			if (lost > 0)
			{
				char note[96];
				std::snprintf(note, sizeof(note), "[Cemu] klog: %u lines are only in cemu-boot.log\n", lost);
				(void)sceKernelDebugOutText(0, note);
			}
		}
		return nullptr;
	}

	// One line, with its '\n' and '\0', for klog
	void QueueKlog(const char* line, size_t n)
	{
		pthread_mutex_lock(&s_klogLock);
		if (!s_klogRuns)
		{
			pthread_t thread;
			s_klogRuns = pthread_create(&thread, nullptr, &KlogMain, nullptr) == 0;
			if (s_klogRuns)
				(void)pthread_detach(thread);
		}
		if (s_klogRuns && s_klogFilled + n + 1 <= kKlog)
		{
			std::memcpy(s_klog[s_klogFilling] + s_klogFilled, line, n + 1);
			s_klogFilled += n + 1;
			pthread_cond_signal(&s_klogWake);
		}
		else
			s_klogLost++;
		pthread_mutex_unlock(&s_klogLock);
	}

	void Write(const char* data, size_t n)
	{
		pthread_mutex_lock(&s_lock);
		s_memory.Put(data, n);
		if (!s_inMemory.load(std::memory_order_relaxed))
		{
			if (s_direct.load())
				s_bytesWritten += WriteAll(s_fd.load(), data, n);
			else if (s_filled + n <= kStream)
			{
				std::memcpy(s_stream[s_filling] + s_filled, data, n);
				s_filled += n;
				s_queued += n;
				if (s_filled > kStream / 2)
					pthread_cond_signal(&s_wake);
			}
			else
				s_streamLost += n; // memory still has it; the file says how much is missing
		}
		pthread_mutex_unlock(&s_lock);
	}

	// What was queued, to the file. With s_fileLock held.
	void WriteQueued()
	{
		pthread_mutex_lock(&s_lock);
		const char* text = s_stream[s_filling];
		const size_t n = s_filled;
		const unsigned long long lost = s_streamLost;
		const int fd = s_fd.load();
		s_filling ^= 1;
		s_filled = 0;
		s_streamLost = 0;
		pthread_mutex_unlock(&s_lock);
		if (fd >= 0 && n > 0 && !s_direct.load())
			s_bytesWritten += WriteAll(fd, text, n);
		if (fd >= 0 && lost > 0 && !s_direct.load())
		{
			char note[128];
			const int k = std::snprintf(note, sizeof(note), "[log: %llu bytes not written here, the disk was too slow]\n", lost);
			if (k > 0)
				s_bytesWritten += WriteAll(fd, note, std::min<size_t>(static_cast<size_t>(k), sizeof(note) - 1));
		}
		s_streamed += n;
	}

	void* WriterMain(void*)
	{
		double synced = Now();
		bool dirty = false;
		for (;;)
		{
			pthread_mutex_lock(&s_lock);
			if (!s_hurry && s_filled <= kStream / 2)
			{
				struct timespec until;
				clock_gettime(CLOCK_REALTIME, &until);
				until.tv_nsec += kWriteEveryMs * 1000000;
				if (until.tv_nsec >= 1000000000)
				{
					until.tv_nsec -= 1000000000;
					until.tv_sec++;
				}
				(void)pthread_cond_timedwait(&s_wake, &s_lock, &until);
			}
			s_hurry = false;
			const bool any = s_filled > 0 || s_streamLost > 0;
			pthread_mutex_unlock(&s_lock);
			const bool sync = (dirty || any) && Now() - synced >= kSyncEverySeconds;
			if (!any && !sync)
				continue;
			pthread_mutex_lock(&s_fileLock);
			if (any)
			{
				WriteQueued();
				dirty = true;
			}
			if (sync)
			{
				if (const int fd = s_fd.load(); fd >= 0)
					(void)fsync(fd);
				synced = Now();
				dirty = false;
			}
			pthread_mutex_unlock(&s_fileLock);
		}
		return nullptr;
	}

	// The whole log as it is now, to fd, with s_fileLock held; other threads go on logging meanwhile. With
	// stream, every later line is queued for the file.
	void WriteWhole(int fd, bool stream)
	{
		std::unique_ptr<MemoryLog> copy(new (std::nothrow) MemoryLog);
		pthread_mutex_lock(&s_lock);
		if (copy)
			std::memcpy(static_cast<void*>(copy.get()), &s_memory, sizeof(s_memory));
		else
			s_bytesWritten += s_memory.WriteTo(fd);
		if (stream)
		{
			s_filled = 0;
			s_streamLost = 0;
			s_streamed.store(s_queued.load());
			s_fd.store(fd);
			s_inMemory.store(false);
		}
		pthread_mutex_unlock(&s_lock);
		if (copy)
			s_bytesWritten += copy->WriteTo(fd);
		(void)fsync(fd);
		s_writtenOut.store(true);
	}

	// How the last session ended, from the end of the log it left. A start that goes wrong often follows a
	// session that was cut off, and each log is looked at alone: so it says so itself.
	void ReadLastEnd(const char* path)
	{
		const int fd = open(path, O_RDONLY);
		if (fd < 0)
			return;
		static char tail[4097];
		if (const ssize_t start = read(fd, tail, 1024); start > 0)
		{
			tail[start] = '\0';
			ps5::bootlog::DescribeSession(tail, s_lastWhen, sizeof(s_lastWhen));
		}
		const off_t size = lseek(fd, 0, SEEK_END);
		const off_t from = size > static_cast<off_t>(sizeof(tail) - 1) ? size - static_cast<off_t>(sizeof(tail) - 1) : 0;
		const ssize_t got = lseek(fd, from, SEEK_SET) == from ? read(fd, tail, sizeof(tail) - 1) : -1;
		close(fd);
		if (got <= 0)
			return;
		size_t n = static_cast<size_t>(got);
		for (size_t i = 0; i < n; i++)
			if (tail[i] == '\0')
				tail[i] = ' '; // (a file system's hole after a power cut)
		while (n > 0 && (tail[n - 1] == '\n' || tail[n - 1] == ' '))
			--n;
		tail[n] = '\0';
		ps5::bootlog::DescribeEnd(tail, s_lastEnd, sizeof(s_lastEnd));
	}

	// Opens <folder>/cemu-boot.log for a fresh write (truncated). The first time in a session the last
	// run's log is kept as cemu-boot.previous.log; later write-outs of this session replace this
	// session's file. Folders and files the title makes stay readable over FTP (0666, set explicitly:
	// ps5-homebrew platform contracts, "Files and folders").
	int OpenLogFile()
	{
		char path[224], previous[224];
		std::snprintf(path, sizeof(path), "%s/cemu-boot.log", s_titleFolder);
		std::snprintf(previous, sizeof(previous), "%s/cemu-boot.previous.log", s_titleFolder);
		if (!s_rotated.load())
		{
			ReadLastEnd(path);
			// The previous log goes first: a rename onto a file is not trusted on an exFAT drive (Crux2).
			(void)unlink(previous);
			(void)rename(path, previous);
		}
		const int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_APPEND, 0666);
		if (fd >= 0)
		{
			(void)fchmod(fd, 0666);
			s_rotated.store(true);
		}
		return fd;
	}
}

namespace ps5::bootlog
{
	void DescribeSession(const char* start, char* text, size_t room)
	{
		char when[24] = "", source[13] = "";
		if (const char* at = std::strstr(start, ", starts "))
			(void)std::sscanf(at, ", starts %19[0-9: -]", when);
		if (const char* at = std::strstr(start, "(source "))
			(void)std::sscanf(at, "(source %8[0-9a-f]", source);
		if (when[0] == '\0')
			text[0] = '\0';
		else
			std::snprintf(text, room, " (started %s UTC, build %s)", when, source[0] ? source : "not known");
	}

	void DescribeEnd(const char* tail, char* text, size_t room)
	{
		// (exit() called by mistake writes a report and asks the shell too: the report first)
		if (std::strstr(tail, "==== end of the report ====") || std::strstr(tail, "==== Cemu stopped"))
			std::snprintf(text, room, "it crashed (its report is in cemu-boot.previous.log)");
		else if (std::strstr(tail, "asking the shell to close the title") || std::strstr(tail, "core: shut down"))
			std::snprintf(text, room, "it closed as it should");
		else
		{
			const char* line = std::strrchr(tail, '\n');
			line = line ? line + 1 : tail;
			if (std::strstr(line, "later lines are kept in memory"))
				std::snprintf(text, room, "not known (its log was only written part way)");
			else
				std::snprintf(text, room, "it was cut off: closed from the console's menu, or the console went down. Its last line: %.180s", line);
		}
	}

	void Begin(const char* titleFolder)
	{
		s_start = Now();
		if (titleFolder && *titleFolder)
			std::snprintf(s_titleFolder, sizeof(s_titleFolder), "%s", titleFolder);
	}

	void SetTitleFolder(const char* titleFolder)
	{
		if (titleFolder && *titleFolder)
			std::snprintf(s_titleFolder, sizeof(s_titleFolder), "%s", titleFolder);
	}

	double Uptime()
	{
		return Now() - s_start;
	}

	void Line(const char* format, ...)
	{
		char text[1024];
		va_list args;
		va_start(args, format);
		std::vsnprintf(text, sizeof(text), format, args);
		va_end(args);

		char line[1100];
		int length = std::snprintf(line, sizeof(line), "[Cemu] %s\n", text);
		if (length > 0 && s_direct.load())
			(void)sceKernelDebugOutText(0, line); // after a crash there may be no thread left to do it
		else if (length > 0 && (s_klogOn.load() || s_klogAlways.load()))
			QueueKlog(line, std::min<size_t>(static_cast<size_t>(length), sizeof(line) - 1));
		length = std::snprintf(line, sizeof(line), "[%8.3f] %s\n", Uptime(), text);
		if (length > 0)
			Write(line, std::min<size_t>(static_cast<size_t>(length), sizeof(line) - 1));
	}

	void KlogInGames()
	{
		s_klogAlways.store(true);
	}

	void GameRuns(bool runs)
	{
		if (s_klogAlways.load() || s_klogOn.load() == !runs)
			return;
		s_klogOn.store(!runs);
		if (runs)
		{
			static constexpr char kNote[] = "[Cemu] klog: a game runs, its lines are only in cemu-boot.log\n";
			QueueKlog(kNote, sizeof(kNote) - 1);
		}
	}

	// After the file of this session is made (the last one's end is read as it is put aside)
	static void SayLastEnd()
	{
		if (s_lastEnd[0] == '\0' || s_lastEndSaid)
			return;
		s_lastEndSaid = true;
		Line("boot log: the session before this one%s: %s", s_lastWhen, s_lastEnd);
	}

	bool WriteOut(const char* why)
	{
		// The note goes in first, so the file ends with it.
		Line("boot log: written to %s/cemu-boot.log (%s)%s", s_titleFolder, why ? why : "asked",
			 s_inMemory.load() ? "; later lines are kept in memory until the next write-out or the exit" : "");
		if (!s_inMemory.load())
			return Flush(5.0) && s_fd.load() >= 0; // streaming: only the last moment is missing
		pthread_mutex_lock(&s_fileLock);
		const bool stillInMemory = s_inMemory.load();
		const int fd = stillInMemory ? OpenLogFile() : s_fd.load();
		if (stillInMemory && fd >= 0)
		{
			WriteWhole(fd, false);
			close(fd);
		}
		pthread_mutex_unlock(&s_fileLock);
		return fd >= 0;
	}

	bool Stream(const char* why)
	{
		Line("boot log: written to %s/cemu-boot.log (%s); later lines follow within a tenth of a second", s_titleFolder, why ? why : "asked");
		pthread_mutex_lock(&s_fileLock);
		if (s_inMemory.load())
		{
			if (const int fd = OpenLogFile(); fd >= 0)
				WriteWhole(fd, true);
			if (!s_inMemory.load() && !s_writerRuns)
			{
				pthread_t writer;
				s_writerRuns = pthread_create(&writer, nullptr, &WriterMain, nullptr) == 0;
				if (s_writerRuns)
					(void)pthread_detach(writer);
				else
					s_direct.store(true); // no thread to write them: each line as it is logged
			}
		}
		const bool open = s_fd.load() >= 0;
		pthread_mutex_unlock(&s_fileLock);
		SayLastEnd();
		return open;
	}

	void Hurry()
	{
		if (s_inMemory.load() || s_direct.load())
			return;
		pthread_mutex_lock(&s_lock);
		s_hurry = true;
		pthread_cond_signal(&s_wake);
		pthread_mutex_unlock(&s_lock);
	}

	bool Flush(double seconds)
	{
		if (s_inMemory.load() || s_direct.load())
			return true;
		const unsigned long long wanted = s_queued.load();
		const double until = Now() + seconds;
		pthread_mutex_lock(&s_lock);
		s_hurry = true;
		pthread_cond_signal(&s_wake);
		pthread_mutex_unlock(&s_lock);
		while (s_streamed.load() < wanted)
		{
			if (Now() >= until)
				return false;
			usleep(2000);
		}
		pthread_mutex_lock(&s_fileLock);
		if (const int fd = s_fd.load(); fd >= 0)
			(void)fsync(fd);
		pthread_mutex_unlock(&s_fileLock);
		return true;
	}

	void StopStreaming(const char* why)
	{
		pthread_mutex_lock(&s_fileLock);
		const bool was = !s_inMemory.load() && !s_direct.load();
		if (was)
		{
			WriteQueued();
			pthread_mutex_lock(&s_lock);
			s_inMemory.store(true); // a line since then is in memory, for the next write-out
			s_streamed += s_filled;
			s_filled = 0;
			const int fd = s_fd.exchange(-1);
			pthread_mutex_unlock(&s_lock);
			if (fd >= 0)
				close(fd);
		}
		pthread_mutex_unlock(&s_fileLock);
		if (was)
			Line("boot log: kept in memory again (%s); written at the next write-out or the exit", why ? why : "asked");
	}

	bool Streaming()
	{
		return !s_inMemory.load();
	}

	bool WrittenOut()
	{
		return s_writtenOut.load();
	}

	int CrashFd()
	{
		if (s_direct.load())
			return s_fd.load();
		// A crash handler must not wait on a lock the interrupted thread holds: the log's writer gets a
		// moment to finish its write, then the memory log is written without the locks (a line may be
		// torn or there twice, no more).
		bool file = false;
		for (int i = 0; i < 300 && !(file = pthread_mutex_trylock(&s_fileLock) == 0); ++i)
			usleep(10000);
		const bool locked = pthread_mutex_trylock(&s_lock) == 0;
		if (s_inMemory.load())
		{
			const int fd = OpenLogFile();
			if (fd >= 0)
			{
				static constexpr char kNote[] = "[log: kept in memory until now, written because the title stopped (the crash report follows)]\n";
				s_memory.WriteTo(fd);
				(void)!write(fd, kNote, sizeof(kNote) - 1);
				s_fd.store(fd);
				s_direct.store(true);
				s_inMemory.store(false);
			}
		}
		else
		{
			s_direct.store(true);
			(void)WriteAll(s_fd.load(), s_stream[s_filling], s_filled);
			s_streamed += s_filled;
			s_filled = 0;
		}
		if (locked)
			pthread_mutex_unlock(&s_lock);
		if (file)
			pthread_mutex_unlock(&s_fileLock);
		return s_fd.load();
	}

	unsigned long long BytesWritten()
	{
		return s_bytesWritten.load();
	}
}
