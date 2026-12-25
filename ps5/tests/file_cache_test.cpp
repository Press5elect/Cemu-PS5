// Cemu-PS5 - Cemu's FileCache on the title's gathered writes (src/platform/ps5/storage/CacheFile.cpp) and the
// write helper (storage/WriteHelper.cpp with the helper's own ps5/broker/server.cpp), on the PC.
// SPDX-FileCopyrightText: 2026 Press5elect
// SPDX-License-Identifier: GPL-3.0-or-later
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// What is checked: random writes and reads against a plain copy; a cache's files from several threads with a
// disk that takes 0.2 s a write (nobody waits, few writes, everything there after the close); a close that ends in
// time with a disk that takes seconds; a process killed at any moment leaves a cache in which every entry
// that is there is whole; the helper writes what the title gives it, and when it dies, refuses, is another
// file's, or is not there, the title writes it itself.
#include "Cemu/FileCache/FileCache.h"
#include "host_check.h"
#include "platform/ps5/storage/CacheFile.h"
#include "platform/ps5/storage/WriteHelper.h"

#include "../broker/server.hpp"

#include <chrono>
#include <cstdarg>
#include <csignal>
#include <fstream>
#include <mutex>
#include <random>
#include <sstream>

#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

static std::atomic<int> s_writeMs{0}, s_writes{0};
extern "C" ssize_t __real_pwrite(int, const void*, size_t, off_t);
extern "C" ssize_t __wrap_pwrite(int fd, const void* data, size_t n, off_t offset)
{
	++s_writes;
	if (s_writeMs)
		std::this_thread::sleep_for(std::chrono::milliseconds(s_writeMs));
	return __real_pwrite(fd, data, n, offset);
}

static std::string s_log;
static std::mutex s_logMutex;
namespace ps5::bootlog
{
	bool Flush(double)
	{
		return true;
	}

	void Line(const char* format, ...)
	{
		char text[512];
		va_list args;
		va_start(args, format);
		std::vsnprintf(text, sizeof(text), format, args);
		va_end(args);
		std::lock_guard lock(s_logMutex);
		s_log += std::string(text) + "\n";
	}
}

namespace
{
	double Seconds()
	{
		return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
	}

	std::vector<uint8> Entry(uint64 i)
	{
		std::mt19937 random(static_cast<uint32>(i) + 1);
		std::vector<uint8> data(100 + random() % 12000);
		for (uint8& b : data)
			b = static_cast<uint8>(random() >> 27); // compresses a little
		return data;
	}

	std::string Bytes(const std::string& path)
	{
		std::ifstream in(path, std::ios::binary);
		std::stringstream text;
		text << in.rdbuf();
		return text.str();
	}

	// The entries 0..count-1 of a cache: how many are there, how many of those are wrong
	std::pair<int, int> Count(FileCache* cache, int count)
	{
		int there = 0, wrong = 0;
		for (int i = 0; i < count; ++i)
		{
			std::vector<uint8> data;
			if (!cache->HasFile({7, static_cast<uint64>(i) + 1}))
				continue;
			++there;
			if (!cache->GetFile({7, static_cast<uint64>(i) + 1}, data) || data != Entry(i))
				++wrong;
		}
		return {there, wrong};
	}

	void Raw(const std::string& folder)
	{
		using ps5::storage::CacheFile;
		const std::string path = folder + "/raw.bin";
		std::mt19937 random(5);
		std::string plain;
		CacheFile* file = CacheFile::Create(path);
		file->SetTable(5000, 3000);
		bool same = true;
		for (int i = 0; i < 20000; ++i)
		{
			const size_t offset = random() % 60000, length = 1 + random() % 900;
			if (random() % 3)
			{
				std::string data(length, '\0');
				for (char& c : data)
					c = static_cast<char>(random());
				// a write lies in the table or outside it, as FileCache's do
				if (offset < 8000 && offset + length > 5000 && !(offset >= 5000 && offset + length <= 8000))
					continue;
				if (offset < 128 && offset + length > 128)
					continue;
				if (plain.size() < offset + length)
					plain.resize(offset + length);
				plain.replace(offset, length, data);
				file->SetPosition(offset);
				file->writeData(data.data(), static_cast<int32_t>(length));
			}
			else
			{
				std::string data(length, 'x');
				file->SetPosition(offset);
				const uint32_t got = file->readData(data.data(), static_cast<uint32_t>(length));
				const std::string expected = offset < plain.size() ? plain.substr(offset, length) : "";
				same = same && got == expected.size() && data.substr(0, got) == expected;
			}
			if (random() % 500 == 0)
				same = same && file->Flush() && Bytes(path) == plain;
		}
		CHECK(same, "random writes and reads as a plain copy's");
		delete file;
		CHECK(Bytes(path) == plain, "the file as the plain copy after the close");
	}

	void Slow(const std::string& folder)
	{
		const std::string path = folder + "/slow.bin";
		constexpr int kEntries = 2400;
		s_writeMs = 200;
		s_writes = 0;
		FileCache* cache = FileCache::Open(path, true, 3);
		std::atomic<int> longest{0}, wrong{0};
		std::vector<std::thread> threads;
		for (int t = 0; t < 4; ++t)
			threads.emplace_back([&, t] {
				for (int i = t; i < kEntries; i += 4)
				{
					const auto data = Entry(i);
					const double began = Seconds();
					if (i % 8 < 4)
						cache->AddFile({7, static_cast<uint64>(i) + 1}, data.data(), static_cast<sint32>(data.size()));
					else
						cache->AddFileAsync({7, static_cast<uint64>(i) + 1}, data.data(), static_cast<sint32>(data.size()));
					const int ms = static_cast<int>((Seconds() - began) * 1000);
					int was = longest;
					while (ms > was && !longest.compare_exchange_weak(was, ms)) {}
					std::vector<uint8> back;
					const int other = t + (i / 8) * 4; // written before, by this thread
					if (cache->HasFile({7, static_cast<uint64>(other) + 1}) && (!cache->GetFile({7, static_cast<uint64>(other) + 1}, back) || back != Entry(other)))
						++wrong;
				}
			});
		for (std::thread& thread : threads)
			thread.join();
		CHECK(longest < 150, "no thread waits for a disk that takes 0.2 s a write");
		CHECK(wrong == 0, "what was added is read back while it is written");
		delete cache;
		CHECK(s_writes < 80, "4800 small writes became a few large ones");
		s_writeMs = 0;
		cache = FileCache::Open(path, false, 3);
		CHECK(cache && Count(cache, kEntries) == std::pair(kEntries, 0) && cache->GetFileCount() == kEntries, "everything there after the close");
		delete cache;
	}

	void SlowClose(const std::string& folder)
	{
		const std::string path = folder + "/close.bin";
		FileCache* cache = FileCache::Open(path, true, 3);
		std::vector<uint8> data(1 << 20);
		std::mt19937 random(9);
		s_writeMs = 1500;
		for (int i = 0; i < 40; ++i)
		{
			for (uint8& b : data)
				b = static_cast<uint8>(random());
			cache->AddFile({8, static_cast<uint64>(i) + 1}, data.data(), static_cast<sint32>(data.size()));
		}
		const double began = Seconds();
		delete cache;
		CHECK(Seconds() - began < 8.5, "a close ends in time with a disk that takes 1.5 s a write");
		s_writeMs = 0;
		cache = FileCache::Open(path, true, 3);
		bool whole = cache != nullptr;
		for (int i = 0; whole && i < 40; ++i)
		{
			std::vector<uint8> back;
			if (cache->HasFile({8, static_cast<uint64>(i) + 1}))
				whole = cache->GetFile({8, static_cast<uint64>(i) + 1}, back) && back.size() == data.size();
		}
		CHECK(whole, "and what it did not write is not named");
		delete cache;
	}

	void Killed(const std::string& folder)
	{
		int wrong = 0, most = 0, unopened = 0;
		for (int round = 0; round < 12; ++round)
		{
			const std::string path = folder + "/killed" + std::to_string(round) + ".bin";
			const pid_t child = fork();
			if (child == 0)
			{
				s_writeMs = 15;
				FileCache* cache = FileCache::Open(path, true, 3);
				for (int i = 0; i < 6000; ++i)
				{
					const auto data = Entry(i);
					cache->AddFile({7, static_cast<uint64>(i) + 1}, data.data(), static_cast<sint32>(data.size()));
				}
				pause();
			}
			std::this_thread::sleep_for(std::chrono::milliseconds(600 + round * 170));
			kill(child, SIGKILL);
			waitpid(child, nullptr, 0);
			FileCache* cache = FileCache::Open(path, false, 3);
			if (!cache)
			{
				++unopened; // before the first write-out
				continue;
			}
			const auto [there, bad] = Count(cache, 6000);
			most = std::max(most, there);
			wrong += bad;
			delete cache;
			unlink(path.c_str());
		}
		std::printf("killed: at most %d entries there, %d wrong, %d not begun\n", most, wrong, unopened);
		CHECK(wrong == 0 && most > 0, "a process killed at any moment leaves only whole entries");
	}

	// A payload loader: takes the ELF (its size known here), then serves the connection as the helper does
	struct Loader
	{
		int listener = -1;
		unsigned port = 0;
		size_t elf = 0;
		std::string root;
		std::atomic<unsigned> dieAfter{0}, started{0};
		std::atomic<bool> stop{false};
		std::thread thread;

		void Start()
		{
			listener = socket(AF_INET, SOCK_STREAM, 0);
			sockaddr_in address{};
			address.sin_family = AF_INET;
			address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
			socklen_t size = sizeof(address);
			(void)bind(listener, reinterpret_cast<sockaddr*>(&address), sizeof(address));
			(void)listen(listener, 4);
			(void)getsockname(listener, reinterpret_cast<sockaddr*>(&address), &size);
			port = ntohs(address.sin_port);
			thread = std::thread([this] {
				while (!stop)
				{
					const int fd = accept(listener, nullptr, nullptr);
					if (fd < 0)
						return;
					++started;
					std::vector<char> image(elf);
					size_t got = 0;
					while (got < elf)
					{
						const ssize_t n = read(fd, image.data() + got, elf - got);
						if (n <= 0)
							break;
						got += static_cast<size_t>(n);
					}
					broker::ServerOptions options;
					options.root = root.c_str();
					options.die_after = dieAfter;
					options.io_cap = 100000; // short writes
					broker::serve(fd, fd, options);
					close(fd);
				}
			});
		}
		void Stop()
		{
			stop = true;
			shutdown(listener, SHUT_RDWR);
			close(listener);
			thread.join();
		}
	};

	void Helper(const std::string& folder)
	{
		const std::string root = folder + "/console", title = folder + "/title";
		fs::create_directories(root + "/data/cache");
		fs::create_directories(title);
		std::ofstream(title + "/write-helper.elf") << std::string(5000, 'e');
		const std::string path = root + "/data/cache/a.bin", elsewhere = folder + "/b.bin";
		std::string plain(3000000, '\0');
		std::mt19937 random(3);
		for (char& c : plain)
			c = static_cast<char>(random());
		const int fd = open(path.c_str(), O_RDWR | O_CREAT, 0666), other = open(elsewhere.c_str(), O_RDWR | O_CREAT, 0666);
		const auto write = [&](size_t offset, size_t size) { return ps5::writehelper::Write(path.c_str(), fd, offset, plain.data() + offset, size); };

		const unsigned own = ps5::writehelper::Counted().ownWrites; // the tests before
		CHECK(write(0, 1000) && ps5::writehelper::Counted().ownWrites == own + 1, "no helper known: the title's own write");
		ps5::writehelper::SetTitleFolder(title.c_str());
		ps5::writehelper::SetTestLoader(1, root.c_str());
		CHECK(write(1000, 1000) && write(2000, 1000) && ps5::writehelper::Counted().ownWrites == own + 3, "no loader: the title's own writes");
		CHECK(s_log.find("not started") != std::string::npos && s_log.find("not started") == s_log.rfind("not started"), "said once, not tried at each write");

		Loader loader;
		loader.elf = 5000;
		loader.root = root;
		loader.Start();
		ps5::writehelper::SetTestLoader(loader.port, root.c_str());
		CHECK(write(3000, 1500000) && write(1503000, 97), "written through the helper");
		CHECK(ps5::writehelper::Counted().helperWrites == 2 && loader.started == 1, "by one helper");
		CHECK(ps5::writehelper::Write(elsewhere.c_str(), other, 0, "abc", 3) && Bytes(elsewhere) == "abc" && ps5::writehelper::Counted().helperWrites == 2,
			  "a file that is not on the console's storage: the title's own");
		// the path renamed under the open file: the helper would write into another one
		fs::rename(path, path + ".old");
		std::ofstream(path) << "another";
		CHECK(write(1503097, 1000) && Bytes(path) == "another", "another file at the path is left alone");
		fs::rename(path + ".old", path);
		// it dies at the write, carried out but not answered; the title writes it again, and a new one is not started at once
		ps5::writehelper::SetTestLoader(loader.port, root.c_str());
		loader.dieAfter = 3; // hello, open, write
		CHECK(write(1504097, 800000), "a helper that dies at a write: written all the same");
		CHECK(write(2304097, plain.size() - 2304097) && loader.started == 2, "and the title goes on alone for a while");
		CHECK(Bytes(path) == plain, "every byte where it belongs");
		ps5::writehelper::SetTestLoader(loader.port, root.c_str()); // (closes the connection)
		loader.dieAfter = 0;

		// a cache through it, from the first write to the close
		const std::string cachePath = root + "/data/cache/c.bin";
		const auto before = ps5::writehelper::Counted();
		s_writeMs = 0;
		FileCache* cache = FileCache::Open(cachePath, true, 3);
		for (int i = 0; i < 1500; ++i)
		{
			const auto data = Entry(i);
			cache->AddFile({7, static_cast<uint64>(i) + 1}, data.data(), static_cast<sint32>(data.size()));
		}
		delete cache;
		const auto after = ps5::writehelper::Counted();
		CHECK(after.helperWrites > before.helperWrites && after.ownWrites == before.ownWrites, "a cache written by the helper alone");
		cache = FileCache::Open(cachePath, false, 3);
		CHECK(cache && Count(cache, 1500) == std::pair(1500, 0), "and whole");
		delete cache;
		ps5::writehelper::SetTestLoader(1, "");
		loader.Stop();
		close(fd);
		close(other);
	}
}

int main(int argc, char** argv)
{
	const std::string folder = std::string(argc > 1 ? argv[1] : "/tmp") + "/file-cache-test";
	fs::remove_all(folder);
	fs::create_directories(folder);
	signal(SIGPIPE, SIG_IGN);
	Killed(folder); // first: it forks
	Raw(folder);
	Slow(folder);
	SlowClose(folder);
	Helper(folder);
	fs::remove_all(folder);
	return CheckSummary("file cache");
}
