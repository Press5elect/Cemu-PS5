// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Settings > Folders' parts that need no screen: a system file copied in (SystemFileCopy.h:
// put in place whole, never empty, not written again when it holds the same bytes, the list of files
// copied in), keys.txt's keys counted without Cemu's example key (KeysText.h), and the background jobs
// (FolderJobs.h: polled once, cancelled while their work still blocks, let go when the runner goes; with
// the address sanitizer, a job's state used after it was freed fails). Run by ps5/tests/run-host-tests.sh.
#include "frontend/FolderJobs.h"
#include "frontend/KeysText.h"
#include "frontend/SystemFileCopy.h"
#include "storage/MiiFiles.h"

#include "ps5_vfs_internal.h"

#include "host_check.h"

#include <chrono>
#include <condition_variable>
#include <fstream>
#include <sys/stat.h>

namespace fs = std::filesystem;
using namespace ps5::frontend;

static std::string ReadText(const fs::path& p)
{
	std::ifstream in(p, std::ios::binary);
	return std::string(std::istreambuf_iterator<char>(in), {});
}

static void WriteText(const fs::path& p, const std::string& text)
{
	std::ofstream(p, std::ios::binary) << text;
}

static std::vector<uint8_t> Bytes(const std::string& s)
{
	return std::vector<uint8_t>(s.begin(), s.end());
}

// The Wii U's Mii files: all four or none, each checked; and the modules whose check is skipped without them
static void MiiFiles(const fs::path& dir)
{
	const fs::path mlc = dir / "mlc", folder = mlc / ps5::mii::kFolder;
	std::string error;
	WriteText(dir / "mii.dat", std::string("FFRA") + "0123456789");
	WriteText(dir / "other.dat", "not a Mii file");
	CHECK(!ps5::mii::HasMiiFiles(mlc), "no Mii files in an empty MLC");
	CHECK(!CopySystemFileIn(dir / "other.dat", folder / ps5::mii::kFiles[0], error, true) && !error.empty(), "another file is refused");
	CHECK(!fs::exists(folder / ps5::mii::kFiles[0]), "nothing copied from the refused file");
	for (const char* name : ps5::mii::kFiles)
	{
		CHECK(!ps5::mii::HasMiiFiles(mlc), "not all four before %s", name);
		CHECK(CopySystemFileIn(dir / "mii.dat", folder / name, error, true), "%s copied in", name);
	}
	CHECK(ps5::mii::HasMiiFiles(mlc), "all four are there");
	WriteText(folder / ps5::mii::kFiles[2], "FF");
	CHECK(!ps5::mii::HasMiiFiles(mlc), "a cut file does not count");
	CHECK(ps5::mii::MiiCheckAddress(0x6CAEA914) == 0x024D71C4 && ps5::mii::MiiCheckAddress(0xA7A5ECF1) == 0x024BDE70, "the two versions seen on the console");
	CHECK(ps5::mii::MiiCheckAddress(0) == 0 && ps5::mii::MiiCheckAddress(0x6CAEA915) == 0, "any other module is left alone");
}

static void SystemFiles(const fs::path& dir)
{
	const fs::path target = dir / "keys.txt";
	std::string error;

	// an empty file is refused, and what was there stays
	WriteText(target, "old\n");
	CHECK(!WriteFileAtomically(target, {}, error) && !error.empty(), "an empty file is refused");
	CHECK(ReadText(target) == "old\n", "the target is as it was after an empty file was refused");

	// put in place whole: the new bytes, nothing left beside it
	error.clear();
	CHECK(WriteFileAtomically(target, Bytes("new\n"), error), "written: %s", error.c_str());
	CHECK(ReadText(target) == "new\n", "the target holds the new bytes");
	CHECK(!fs::exists(dir / "keys.txt.new"), "no .new file left");

	// the same bytes again: not written (same inode and mtime)
	struct stat before{}, after{};
	stat(target.c_str(), &before);
	CHECK(WriteFileAtomically(target, Bytes("new\n"), error), "the same bytes again");
	stat(target.c_str(), &after);
	CHECK(before.st_ino == after.st_ino && before.st_mtim.tv_nsec == after.st_mtim.tv_nsec && before.st_mtim.tv_sec == after.st_mtim.tv_sec,
		"the same bytes are not written again");

	// a folder that is not there yet is made
	CHECK(WriteFileAtomically(dir / "sharedFonts" / "CafeStd.ttf", Bytes("font"), error), "written into a new folder");
	CHECK(ReadText(dir / "sharedFonts" / "CafeStd.ttf") == "font", "the file in the new folder");

	// copied in from a source: a missing source and an empty one leave the target alone
	error.clear();
	CHECK(!CopySystemFileIn(dir / "missing.txt", target, error) && !error.empty(), "a missing source is refused");
	CHECK(ReadText(target) == "new\n", "the target is as it was after a missing source");
	WriteText(dir / "empty.txt", "");
	error.clear();
	CHECK(!CopySystemFileIn(dir / "empty.txt", target, error) && !error.empty(), "an empty source is refused");
	CHECK(ReadText(target) == "new\n", "the target is as it was after an empty source");
	WriteText(dir / "theirs.txt", "0123456789abcdef0123456789abcdef\n");
	CHECK(CopySystemFileIn(dir / "theirs.txt", target, error), "copied in: %s", error.c_str());
	CHECK(ReadText(target) == "0123456789abcdef0123456789abcdef\n", "the copy holds the source's bytes");

	// from a share (the virtual file layer): a file there copied in; one that is not there (the share
	// went, or the file was removed) leaves the target and its keys as they were
	ps5vfs::Mount("/smb/keys", ps5vfs::CreateMemoryBackend({
		{"Cemu/keys.txt", "fedcba9876543210fedcba9876543210\n"},
		{"Cemu/empty.txt", ""},
	}));
	error.clear();
	CHECK(CopySystemFileIn("/smb/keys/Cemu/keys.txt", target, error), "copied in from a share: %s", error.c_str());
	CHECK(ReadText(target) == "fedcba9876543210fedcba9876543210\n", "the copy holds the share's bytes");
	CHECK(CountUserKeys(ReadText(target)) == 1, "one key in the copy");
	error.clear();
	CHECK(!CopySystemFileIn("/smb/keys/Cemu/gone.txt", target, error) && !error.empty(), "a file missing on the share is refused");
	CHECK(!CopySystemFileIn("/smb/keys/Cemu/empty.txt", target, error), "an empty file on the share is refused");
	CHECK(!CopySystemFileIn("/smb/other/keys.txt", target, error), "a share that is not mounted is refused");
	CHECK(ReadText(target) == "fedcba9876543210fedcba9876543210\n", "the target is as it was after a missing virtual source");
	CHECK(!fs::exists(dir / "keys.txt.new"), "no .new file left after a missing virtual source");

	// the list of files copied in
	const fs::path manifest = dir / "system-files.txt";
	CHECK(!WasCopiedIn(manifest, target), "nothing listed before");
	CHECK(RecordCopiedIn(manifest, target, true), "listed");
	CHECK(WasCopiedIn(manifest, target), "listed after it was copied in");
	CHECK(!WasCopiedIn(manifest, dir / "otp.bin"), "another file is not listed");
	CHECK(RecordCopiedIn(manifest, dir / "otp.bin", true) && WasCopiedIn(manifest, dir / "otp.bin"), "a second file listed");
	stat(manifest.c_str(), &before);
	CHECK(RecordCopiedIn(manifest, target, true), "listed again");
	stat(manifest.c_str(), &after);
	CHECK(before.st_ino == after.st_ino && before.st_mtim.tv_nsec == after.st_mtim.tv_nsec, "the list is not written when it does not change");
	CHECK(RecordCopiedIn(manifest, target, false) && !WasCopiedIn(manifest, target) && WasCopiedIn(manifest, dir / "otp.bin"),
		"one taken off the list, the other kept");
	CHECK(ReadText(manifest).find("# ") == 0 && ReadText(manifest).find("\n# ", 1) == std::string::npos, "one comment line");
	CHECK(RecordCopiedIn(manifest, dir / "otp.bin", false) && !fs::exists(manifest), "the list removed when it becomes empty");
}

static void Keys()
{
	CHECK(CountUserKeys("") == 0, "no keys in an empty file");
	CHECK(CountUserKeys("# comment\n541b9889519b27d363cd21604b97c67a # example key\n") == 0, "Cemu's example key is not counted");
	CHECK(CountUserKeys("541B9889519B27D363CD21604B97C67A\n") == 0, "Cemu's example key in capitals is not counted");
	CHECK(CountUserKeys("541b9889519b27d363cd21604b97c67a\n0123-4567-89ab-cdef 0123_4567_89AB_CDEF ; a disc\r\n") == 1,
		"a key written with dashes, spaces and capitals is counted");
	CHECK(CountUserKeys("0123456789abcdef0123456789abcde\n0123456789abcdef0123456789abcdefg\n") == 0, "too short and too long lines are not keys");
	CHECK(CountUserKeys("00000000000000000000000000000000\n11111111111111111111111111111111") == 2, "the last line without a newline");
	CHECK(IsCemuExampleKey(kCemuExampleKey) && !IsCemuExampleKey("541b9889519b27d363cd21604b97c67b"), "the example key itself");
}

static void Jobs()
{
	using ps5::ui::FolderJobResult;

	// a job polled once
	{
		FolderJobRunner runner;
		const int token = runner.Start([](const std::atomic<bool>&) {
			FolderJobResult r;
			r.ok = true;
			r.message = "listed";
			r.list = {"a", "b"};
			return r;
		});
		CHECK(token >= 1, "a job started");
		FolderJobResult r;
		bool got = false;
		for (int i = 0; i < 2000 && !got; i++)
		{
			got = runner.Poll(token, r);
			if (!got)
				std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		CHECK(got && r.ok && r.message == "listed" && r.list.size() == 2, "the job's result");
		CHECK(!runner.Poll(token, r), "a result is given once");
		CHECK(runner.Pending() == 0, "no job left");
	}

	// cancelled while its work still blocks (a share that does not answer): the runner forgets it at once;
	// the work, let go, finishes later and its result is dropped
	std::mutex m;
	std::condition_variable cv;
	bool release = false;
	std::atomic<int> finished{0};
	auto blocking = [&](const std::atomic<bool>& cancelled) {
		std::unique_lock<std::mutex> lock(m);
		cv.wait(lock, [&] { return release; });
		FolderJobResult r;
		r.ok = !cancelled.load();
		r.entries.resize(100); // a result that owns memory
		finished++;
		return r;
	};
	{
		FolderJobRunner runner;
		const int token = runner.Start(blocking);
		const int other = runner.Start(blocking);
		CHECK(token >= 1 && other >= 1 && token != other, "two jobs started");
		CHECK(runner.Pending() == 2, "two jobs pending");
		runner.Cancel(token);
		CHECK(runner.Pending() == 1, "the cancelled job is forgotten at once");
		FolderJobResult r;
		CHECK(!runner.Poll(token, r), "a cancelled job gives no result");
		runner.Cancel(token); // again: nothing
		runner.Cancel(12345); // never started: nothing
		// the runner goes while the other job still blocks (Settings closed)
	}
	{
		std::lock_guard<std::mutex> lock(m);
		release = true;
	}
	cv.notify_all();
	for (int i = 0; i < 2000 && finished.load() < 2; i++)
		std::this_thread::sleep_for(std::chrono::milliseconds(1));
	CHECK(finished.load() == 2, "the jobs let go finished on their own (%d of 2)", finished.load());
	std::this_thread::sleep_for(std::chrono::milliseconds(50)); // their threads end and free the jobs

	// many short jobs, some cancelled, some polled, the rest left to the destructor
	{
		FolderJobRunner runner;
		std::vector<int> tokens;
		for (int i = 0; i < 64; i++)
			tokens.push_back(runner.Start([i](const std::atomic<bool>&) {
				FolderJobResult r;
				r.ok = true;
				r.message = std::to_string(i);
				return r;
			}));
		int polled = 0;
		for (size_t i = 0; i < tokens.size(); i++)
		{
			if (i % 3 == 0)
				runner.Cancel(tokens[i]);
			else if (i % 3 == 1)
			{
				FolderJobResult r;
				for (int t = 0; t < 2000 && !runner.Poll(tokens[i], r); t++)
					std::this_thread::sleep_for(std::chrono::milliseconds(1));
				polled += r.message == std::to_string(i) ? 1 : 0;
			}
		}
		CHECK(polled == 21, "each polled job gave its own result (%d of 21)", polled);
	}
	std::this_thread::sleep_for(std::chrono::milliseconds(50));
}

int main(int argc, char** argv)
{
	const fs::path dir = fs::path(argc > 1 ? argv[1] : "/tmp") / "folders-test";
	std::error_code ec;
	fs::remove_all(dir, ec);
	fs::create_directories(dir);
	SystemFiles(dir);
	MiiFiles(dir);
	Keys();
	Jobs();
	fs::remove_all(dir, ec);
	std::printf("folders: %u checks, %u failed\n", g_checks, g_failed);
	return g_failed ? 1 : 0;
}
