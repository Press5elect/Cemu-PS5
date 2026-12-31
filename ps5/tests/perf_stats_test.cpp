// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - diag/PerfStats.h on the PC: the waits' times add up when one is inside another, the frame times'
// percentiles, the pace a game holds and its speed against it, and the lines.
#include "diag/PerfStats.h"

#include <cmath>
#include <thread>
#include <vector>

using namespace ps5::perf;

namespace
{
	int g_failed = 0;
	void Check(bool ok, const char* what)
	{
		std::printf("perf: %s: %s\n", what, ok ? "ok" : "FAILED");
		if (!ok)
			g_failed = 1;
	}
	bool Near(double a, double b, double by) { return std::abs(a - b) <= by; }
	void Sleep(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }
	double Ms(Wait w) { return static_cast<double>(g_waitNs[static_cast<size_t>(w)].load()) / 1e6; }
}

int main()
{
	{
		const uint64_t from = NowNs();
		{
			Waiting outer(Wait::Commands);
			Sleep(20);
			{
				Waiting inner(Wait::Gpu);
				Sleep(30);
			}
			Sleep(10);
		}
		const double all = static_cast<double>(NowNs() - from) / 1e6;
		Check(Ms(Wait::Gpu) >= 30.0 && Ms(Wait::Commands) >= 30.0, "a wait inside another is its own kind's");
		Check(Near(Ms(Wait::Gpu) + Ms(Wait::Commands), all, 0.5), "and is not counted twice");
	}
	{
		const double before = Ms(Wait::GameFence);
		Waiting wait(Wait::GameFence);
		Sleep(20);
		wait.Still();
		Check(Ms(Wait::GameFence) - before >= 20.0, "a wait that goes on counts so far");
	}
	{
		CoreIdle(1);
		Sleep(20);
		const uint64_t open = CoreIdleTotal(1, NowNs());
		CoreBusy(1);
		Sleep(20);
		const uint64_t closed = CoreIdleTotal(1, NowNs());
		CoreBusy(1); // busy already
		Check(open >= 20'000'000 && closed >= open && closed - open < 5'000'000 && CoreIdleTotal(1, NowNs()) == closed, "a core's idle time, while it lasts and after");
	}
	{
		FrameTimes bins{};
		bins[167] = 98; // 16.7 ms
		bins[333] = 1;
		bins[kFrameBins - 1] = 1;
		Check(Near(FramePercentile(bins, 0.50), 16.75, 0.01) && Near(FramePercentile(bins, 0.99), 33.35, 0.01) && FramePercentile(bins, 1.0) >= 250.0, "percentiles");
		Check(FramesOver(bins, 25.0) == 2 && FramesOver(bins, 40.0) == 1, "late pictures");
		Check(FramePercentile(FrameTimes{}, 0.5) == 0.0, "none of no pictures");
	}
	{
		uint64_t t = 1'000'000'000ull;
		g_frameGap = true;
		Picture(t);
		for (int i = 0; i < 10; ++i)
			Picture(t += 16'683'000);
		g_frameGap = true; // a pause of three seconds
		Picture(t += 3'000'000'000ull);
		Picture(t += 50'000'000);
		Check(g_frameBins[166] == 10 && g_frameBins[500] == 1 && g_longestFrameNs == 50'000'000 && g_pictures == 13, "the time over a pause is not a picture's");
	}
	{
		Pace pace;
		Check(Near(pace.Update(59.9, 59.94, 1, 0), 99.9, 0.1) && Near(pace.Target(), 59.94, 0.01), "a game at 60");
		Check(Near(pace.Update(45.0, 59.94, 1, 2), 75.1, 0.1), "falling to 45 is 75%");
		Check(Near(pace.Update(29.97, 59.94, 1, 4), 50.0, 0.1), "so is falling to a steady 30, at first");
		Check(Near(pace.Update(29.97, 59.94, 1, 63), 100.0, 0.1) && Near(pace.Target(), 29.97, 0.01), "a minute later 30 is the pace");
		Pace film;
		Check(Near(film.Update(30.0, 59.94, 1, 0), 100.0, 0.1), "a game that runs at 30 by itself is at full speed");
		Check(Near(film.Update(24.0, 59.94, 1, 2), 80.1, 0.1), "and slow at 24");
		Pace interval;
		Check(Near(interval.Update(25.0, 59.94, 2, 0), 83.4, 0.1), "nothing held yet: against the game's swap interval");
		Check(Near(interval.Update(59.94, 119.88, 1, 2), 100.0, 0.1) && Near(interval.Update(110.0, 119.88, 0, 4), 100.0, 0.1), "another display pace starts anew");
	}
	{
		Snapshot from, to;
		from.at = 1'000'000'000;
		to.at = 2'000'000'000;
		Check(Breakdown(from, to).find("the GPU is busy") == std::string::npos, "a GPU that doesn't tell isn't mentioned");
		from.gpuBusy = 5'000'000'000;
		to.gpuBusy = 5'870'000'000;
		Check(Breakdown(from, to).find("; the GPU is busy 87%; ") != std::string::npos, "the GPU's own time");
		Check(Breakdown(from, to).find("occlusion queries") == std::string::npos, "a game without occlusion queries: nothing about them");
		to.pictures = 60;
		to.answers = {180, 30, 12};
		to.answerWait = 30'000'000;
		Check(Breakdown(from, to).find("; occlusion queries: 3.0 answered, 0.5 too late, 0.2 not there when read, 0.50 ms waited; ") != std::string::npos, "the answers to occlusion queries");
	}
	{
		std::vector<std::string> lines;
		Reporter report([&](const std::string& line) { lines.push_back(line); });
		report.Report();
		report.Look(59.94, 1);
		Check(lines.empty(), "nothing before the start");
		report.Restart();
		report.Report();
		Check(lines.empty(), "nothing without a picture");
		const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(4300);
		size_t late = 0;
		while (std::chrono::steady_clock::now() < end)
		{
			// about 60 a second, then about 20
			Picture();
			g_submits += 3;
			late += std::chrono::steady_clock::now() + std::chrono::milliseconds(2200) >= end ? 1 : 0;
			Sleep(std::chrono::steady_clock::now() + std::chrono::milliseconds(2200) < end ? 16 : 70);
			report.Look(59.94, 1);
		}
		report.Report();
		for (const std::string& line : lines)
			std::printf("    %s\n", line.c_str());
		Check(lines.size() == 4 + std::min(late, kLatest) && lines[4].find("perf: late: 7") == 0 && lines[4].find(" own work 7") != std::string::npos && lines[4].find("; 3 submits; ") != std::string::npos && lines[3].find("the late pictures late: the GPU thread's own work ") != std::string::npos && lines[0].rfind("slow: ", 0) == 0 && lines[1].rfind("perf: ", 0) == 0 && lines[2].find("3.0 submits a picture") != std::string::npos,
			  "a slow stretch says so once, then the perf lines");
		lines.clear();
		report.Restart();
		Check(lines.size() == 1 && lines[0].rfind("slow: over", 0) == 0, "a pause ends it");
		// a game on time, with every tenth picture late for its pipeline
		lines.clear();
		report.Restart();
		for (int i = 0; i < 60; ++i)
		{
			Sleep(12);
			if (i % 10 == 9)
			{
				Waiting pipeline(Wait::Pipeline);
				Sleep(40);
			}
			if (i == 25)
			{
				Working texture(Work::Texture);
				Working memory(Work::Memory);
				Sleep(30);
			}
			Picture();
			GameStep();
			VsyncCame(3'000'000);
		}
		report.Report();
		const auto has = [&](const char* what) { return std::ranges::count_if(lines, [&](const std::string& line) { return line.find(what) != std::string::npos; }); };
		Check(has("perf: late: ") == 7 && has(": a pipeline 4") == 6 && has("(memory 3") == 1 && has(" in 1, new textures 3") == 1, "each late picture is said, with the work that was in it");
		Check(has("the game's own time between its pictures p5 1") == 1 && has("its vsync came late by p50 3.") == 1, "the game's own time between its pictures, and its vsync's delay");
		Check(has("the late pictures late: a pipeline ") == 1, "a late picture's cause is what took longer than usual");
	}
	{
		// a title that waits: its cores at 4%, then at work, then waiting for good
		IdleWatch watch;
		Snapshot at;
		at.at = 1;
		int told = 0;
		auto run = [&](int seconds, double busy) {
			for (int i = 0; i < seconds * 50; ++i)
			{
				at.at += 20'000'000;
				at.idle[0] += static_cast<uint64_t>(20'000'000 * (1.0 - busy));
				at.idle[1] += 20'000'000;
				at.idle[2] += 20'000'000;
				told += watch.Look(at);
			}
		};
		run(14, 0.04);
		run(3, 0.5);
		run(14, 0.04);
		Check(told == 0, "a title that waits for less than 15 s is none that hangs");
		run(3, 0.04);
		Check(told == 1, "after 15 s of next to nothing it is told once");
		run(300, 0.04);
		Check(told == 2, "and once more after a minute, not again");
		run(5, 0.5);
		run(100, 0.04);
		Check(told == 2, "twice a title at most");
	}
	{
		// a title that never sends a picture, or stops: told whether its cores are busy or not
		PictureWatch watch;
		Snapshot at;
		at.at = 1;
		at.idle = {5, 5, 5}; // an earlier title's
		int told = 0;
		auto run = [&](int seconds, uint64_t idle, int pictures) {
			for (int i = 0; i < seconds * 50; ++i)
			{
				at.at += 20'000'000;
				at.idle[1] += idle;
				at.pictures += static_cast<uint64_t>(pictures);
				told += watch.Look(at);
			}
		};
		run(120, 0, 0);
		Check(told == 0, "loading its shader caches is no hang");
		run(1, 1000, 0);
		run(18, 0, 0);
		Check(told == 0, "nor is a load of less than 20 s");
		run(8, 0, 0);
		Check(told == 1 && watch.Seconds() >= 20.0, "with its cores at full load and no first picture it is told");
		run(300, 1000, 0);
		Check(told == 3, "three times at most");
		run(10, 1000, 1);
		run(26, 0, 0);
		Check(told == 4, "a title that ran and then stops is told too");
		watch.Restart();
		run(18, 0, 0);
		Check(told == 4, "the time in the menu does not count");
	}
	{
		// the order of one picture: the GPU's clock is far off, and its second run waited for the first
		constexpr uint64_t kMs = 1'000'000, kGpu = 900'000 * kMs;
		Timeline line;
		line.Begin(5 * kMs);
		line.Submitted(6 * kMs, 10, 1);
		line.entries.push_back({static_cast<int>(Wait::Commands), 7 * kMs, 11 * kMs, {0, 4 * kMs, 1 * kMs}, 0, 0, 0, 0, {}});
		line.Submitted(12 * kMs, 3, 2);
		line.Submitted(13 * kMs, 0, 3); // not finished: no time of the GPU's
		line.GpuRan(1, kGpu + 6 * kMs, kGpu + 14 * kMs);
		line.GpuRan(2, kGpu + 14 * kMs, kGpu + 15 * kMs);
		line.to = 21 * kMs;
		const std::string expected = std::string("one picture's 16.0 ms, from its start: 1.0 sent 10 draws, run 1.0-9.0; 2.0-6.0 waited for ") +
									 kWaitNames[static_cast<size_t>(Wait::Commands)] + " (Wii U cores 100/0/75% busy); 7.0 sent 3 draws, run 9.0-10.0; 8.0 sent 0 draws;";
		Check(line.Text() == expected, "one picture's order, the GPU's clock brought to the GPU thread's");
		Timeline results;
		results.Begin(0);
		results.ReadBack(64, 1, 0x823, 6);
		results.queries = 2;
		results.Submitted(1'000'000, 17, 1);
		results.Submitted(2'000'000, 5, 2);
		results.to = 3'000'000;
		Check(results.Text() == "one picture's 3.0 ms, from its start: 1.0 sent 17 draws [64x1 (0x823) read back, 6 draws later, 2 queries]; 2.0 sent 5 draws;", "what the game may wait for is named at its submission, once");
		line.Begin(100 * kMs);
		s_timeline = &line;
		{
			Waiting shortOne(Wait::Commands);
		}
		{
			Waiting longOne(Wait::Commands);
			std::this_thread::sleep_for(std::chrono::milliseconds(2));
		}
		s_timeline = nullptr;
		{
			Waiting after(Wait::Commands);
			std::this_thread::sleep_for(std::chrono::milliseconds(1));
		}
		Check(line.entries.size() == 1 && line.entries[0].to - line.entries[0].from >= 2 * kMs, "waits of 0.1 ms and more are written down, while a picture is");
	}
	std::printf("perf: %s\n", g_failed ? "FAILED" : "all passed");
	return g_failed;
}
