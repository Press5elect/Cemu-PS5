// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - how fast a game runs and what it waits for, for the boot log's "perf:" and "slow:" lines (TESTING.md 6).
// Counted all the time a game runs: the time between the game's pictures, what the GPU thread waits for, the queue
// submissions, how long each of the three Wii U cores has nothing to run, the sound's underruns. A count costs an
// addition and, for a time, two reads of the clock (about 12 ns each on the console, sys/clock.h).
//
// Speed: Cemu's emulated clock is the console's, so a slow game does not fall behind it, it sends fewer pictures. Speed is
// therefore the pictures a second against the pace the game was holding: the display's pace divided by a whole number
// (59.94, 29.97, 19.98...), the fastest one it held for two seconds in the last minute (Pace below).
//
// Header-only and free of Cemu's types, so ps5/tests/perf_stats_test.cpp checks it on the PC.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <mutex>
#include <string>
#include <vector>

namespace ps5::perf
{
	inline uint64_t NowNs()
	{
		return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
	}

	// ---- what the GPU thread waits for

	enum class Wait : uint8_t
	{
		Commands,  // nothing to do: the game's CPU side has sent no commands
		GameFence, // a value the game's CPU side writes (WAIT_REG_MEM)
		Gpu,	   // a command buffer the GPU has not finished
		Display,   // a picture of the swapchain, or an older one to be shown
		Pipeline,  // a pipeline (and its shaders) made on this thread, not in the background
		Count,
	};
	constexpr size_t kWaits = static_cast<size_t>(Wait::Count);
	inline constexpr const char* kWaitNames[kWaits] = {"the game's commands", "the game's fence", "the GPU", "the display", "a pipeline"};

	inline std::atomic<uint64_t> g_waitNs[kWaits];

	// A core's idle time: in its idle loop, whatever that loop does there. Idle() at its start, Busy() before a guest thread.
	inline std::atomic<uint64_t> g_coreIdleNs[3];
	inline std::atomic<uint64_t> g_coreIdleSince[3]; // 0: running a guest thread
	inline void CoreIdle(int core) { g_coreIdleSince[core].store(NowNs(), std::memory_order_relaxed); }
	inline void CoreBusy(int core)
	{
		if (const uint64_t since = g_coreIdleSince[core].exchange(0, std::memory_order_relaxed))
			g_coreIdleNs[core].fetch_add(NowNs() - since, std::memory_order_relaxed);
	}
	inline uint64_t CoreIdleTotal(int core, uint64_t now)
	{
		const uint64_t since = g_coreIdleSince[core].load(std::memory_order_relaxed);
		return g_coreIdleNs[core].load(std::memory_order_relaxed) + (since && now > since ? now - since : 0);
	}

	// ---- the order of things within one picture, now and then: the GPU thread's waits, the submissions and when the GPU ran them

	struct Timeline
	{
		static constexpr uint64_t kShortestNs = 100'000; // a wait shorter than this is work
		struct Entry
		{
			int wait; // -1: a submission
			uint64_t from, to;
			uint64_t coreIdleNs[3]; // of a wait: how long each Wii U core was idle in it
			uint32_t draws;		   // of a submission
			uint64_t id, gpuFrom, gpuTo;
			std::string with; // the results in it that the game may wait for
		};
		std::vector<Entry> entries;
		std::string with; // of the next submission
		uint32_t queries = 0;
		uint64_t from = 0, to = 0;

		void Begin(uint64_t now)
		{
			entries.clear();
			with.clear();
			queries = 0;
			from = now;
			to = 0;
		}
		void Submitted(uint64_t now, uint32_t draws, uint64_t id)
		{
			if (queries)
				with += (with.empty() ? "" : ", ") + std::to_string(queries) + (queries == 1 ? " query" : " queries");
			entries.push_back({-1, now, now, {}, draws, id, 0, 0, std::move(with)});
			with.clear();
			queries = 0;
		}
		// A texture the game's CPU gets back. `drawsAgo`: how many draws were recorded since the last one into it
		void ReadBack(uint32_t width, uint32_t height, uint32_t format, uint32_t drawsAgo)
		{
			char text[80];
			std::snprintf(text, sizeof(text), "%s%ux%u (0x%x) read back, %u draws later", with.empty() ? "" : ", ", width, height, format, drawsAgo);
			with += text;
		}
		void GpuRan(uint64_t id, uint64_t gpuFrom, uint64_t gpuTo)
		{
			for (Entry& e : entries)
				if (e.wait < 0 && e.id == id)
					e.gpuFrom = gpuFrom, e.gpuTo = gpuTo;
		}
		// The GPU's clock is another one. It starts nothing before it was submitted, and some submission of a picture finds it idle: the
		// smallest difference between the two clocks is that one's.
		std::string Text() const
		{
			int64_t clock = INT64_MAX;
			for (const Entry& e : entries)
				if (e.wait < 0 && e.gpuTo)
					clock = std::min(clock, static_cast<int64_t>(e.gpuFrom - e.from));
			const auto ms = [this](uint64_t at) { return static_cast<double>(static_cast<int64_t>(at - from)) / 1e6; };
			char text[200];
			std::snprintf(text, sizeof(text), "one picture's %.1f ms, from its start:", ms(to));
			std::string line = text;
			for (const Entry& e : entries)
			{
				if (e.wait >= 0)
				{
					const double all = static_cast<double>(std::max<uint64_t>(e.to - e.from, 1));
					const auto busy = [&](int core) { return 100 - static_cast<int>(100.0 * std::min(1.0, static_cast<double>(e.coreIdleNs[core]) / all) + 0.5); };
					std::snprintf(text, sizeof(text), " %.1f-%.1f waited for %s (Wii U cores %d/%d/%d%% busy);", ms(e.from), ms(e.to), kWaitNames[e.wait], busy(0), busy(1), busy(2));
				}
				else if (e.gpuTo)
					std::snprintf(text, sizeof(text), " %.1f sent %u draws, run %.1f-%.1f", ms(e.from), e.draws, ms(e.gpuFrom - static_cast<uint64_t>(clock)), ms(e.gpuTo - static_cast<uint64_t>(clock)));
				else
					std::snprintf(text, sizeof(text), " %.1f sent %u draws", ms(e.from), e.draws);
				line += text;
				if (e.wait < 0)
					line += e.with.empty() ? ";" : " [" + e.with + "];";
			}
			return line;
		}
	};
	inline thread_local Timeline* s_timeline = nullptr; // the GPU thread's, while a picture is written down

	// Counts from its construction to its end. One inside another takes its time out of the outer one, so the kinds add up.
	class Waiting
	{
	public:
		explicit Waiting(Wait kind) : m_kind(kind), m_outer(s_current), m_from(NowNs())
		{
			if (m_outer)
				m_outer->Charge(m_from);
			s_current = this;
			if (s_timeline)
			{
				m_begin = m_from;
				for (int core = 0; core < 3; ++core)
					m_idle[core] = CoreIdleTotal(core, m_begin);
			}
		}
		~Waiting()
		{
			const uint64_t now = NowNs();
			Charge(now);
			if (s_timeline && m_begin && now - m_begin >= Timeline::kShortestNs)
				s_timeline->entries.push_back({static_cast<int>(m_kind), m_begin, now, {CoreIdleTotal(0, now) - m_idle[0], CoreIdleTotal(1, now) - m_idle[1], CoreIdleTotal(2, now) - m_idle[2]}, 0, 0, 0, 0, {}});
			if (m_outer)
				m_outer->m_from = now;
			s_current = m_outer;
		}
		// In a waiting loop, each time round: what has passed so far counts now, so a wait that lasts over a report or the
		// In-Game Menu is not booked whole to the time after it.
		void Still()
		{
			const uint64_t now = NowNs();
			Charge(now);
			m_from = now;
		}
		Waiting(const Waiting&) = delete;
		Waiting& operator=(const Waiting&) = delete;

	private:
		void Charge(uint64_t now) { g_waitNs[static_cast<size_t>(m_kind)].fetch_add(now - m_from, std::memory_order_relaxed); }
		static inline thread_local Waiting* s_current = nullptr;
		Wait m_kind;
		Waiting* m_outer;
		uint64_t m_from;
		uint64_t m_begin = 0; // for the timeline
		uint64_t m_idle[3] = {};
	};

	// ---- the GPU thread's own work, where a late picture may have lost its time

	enum class Work
	{
		Memory,		 // graphics memory got from the driver
		Texture,	 // a texture made, with its memory and its first data
		TextureData, // a texture's data read, decoded and sent
		Count,
	};
	constexpr size_t kWorks = static_cast<size_t>(Work::Count);
	inline constexpr const char* kWorkNames[kWorks] = {"memory", "new textures", "texture data"};
	inline std::atomic<uint64_t> g_workNs[kWorks], g_workTimes[kWorks];

	class Working
	{
	public:
		explicit Working(Work kind, uint64_t times = 1) : m_kind(static_cast<size_t>(kind)), m_times(times), m_from(NowNs()) {}
		~Working()
		{
			g_workNs[m_kind].fetch_add(NowNs() - m_from, std::memory_order_relaxed);
			g_workTimes[m_kind].fetch_add(m_times, std::memory_order_relaxed);
		}
		Working(const Working&) = delete;
		Working& operator=(const Working&) = delete;

	private:
		size_t m_kind;
		uint64_t m_times, m_from;
	};

	// ---- the counters

	inline std::atomic<uint64_t> g_submits{0};
	// new vertex and uniform data: written by the CPU, copied ahead of the draws, copied between two (vulkan/BufferUses.h)
	inline std::atomic<uint64_t> g_uploads[3]{};
	// answers to the game's occlusion queries: given to it; dropped, its memory being another query's by then; and not there when
	// the game counted on them in the same picture (LatteQuery.cpp). And how long the game waited for some.
	inline std::atomic<uint64_t> g_answers[3]{};
	inline std::atomic<uint64_t> g_answerWaitNs{0};
	inline std::atomic<uint64_t> g_gpuBusyNs{0}; // the GPU had work, by its own clock (0: it doesn't tell)
	inline std::atomic<uint64_t> g_audioUnderruns{0};

	// ---- the time between pictures

	// Tenths of a millisecond, the last one everything from 250 ms on.
	constexpr size_t kFrameBins = 2501;
	using FrameTimes = std::array<uint32_t, kFrameBins>;

	inline std::atomic<uint32_t> g_frameBins[kFrameBins];
	inline std::atomic<uint64_t> g_longestFrameNs{0};
	inline std::atomic<uint64_t> g_pictures{0};
	inline std::atomic<uint64_t> g_paceNs{16'683'350}; // the time a picture has (the reporter's pace)
	// Pictures later than 1.5 times that, by what took more of their time than it does in the pictures on time:
	// one of the waits, or (the last) the GPU thread's own work.
	inline std::atomic<uint32_t> g_late[kWaits + 1];
	// The late pictures one by one, the first kLatest of a report's time.
	struct LatePicture
	{
		uint64_t at = 0, took = 0, submits = 0;
		std::array<uint64_t, kWaits> waits{};
		std::array<uint64_t, kWorks> works{}, times{};
		std::array<uint64_t, 3> idle{};
	};
	constexpr size_t kLatest = 24;
	inline std::mutex g_latestMutex;
	inline std::vector<LatePicture> g_latest;
	inline std::atomic<bool> g_frameGap{true}; // the next picture starts anew (the start, a pause): its time is none

	// The time from one GX2SwapScanBuffers to the next on the game's side (a game that moves things by the time it measures
	// moves them as evenly as these are), and how late its vsync came. Even pictures on the TV say nothing about either.
	inline std::atomic<uint32_t> g_stepBins[kFrameBins];
	inline std::atomic<uint32_t> g_vsyncBins[kFrameBins];
	inline std::atomic<uint64_t> g_lastStep{0}; // 0: the next one has no time (the start, a pause)

	constexpr size_t kInARow = 32; // the last ones, in tenths of a millisecond, one after the other
	struct InARow
	{
		std::array<std::atomic<uint32_t>, kInARow> tenths{};
		std::atomic<uint32_t> next{0};
		void Add(uint64_t ns)
		{
			tenths[next.load(std::memory_order_relaxed) % kInARow].store(static_cast<uint32_t>(std::min<uint64_t>(ns / 100'000, 9999)), std::memory_order_relaxed);
			next.fetch_add(1, std::memory_order_relaxed);
		}
		std::string Text() const
		{
			std::string text;
			const uint32_t end = next.load(std::memory_order_relaxed);
			for (uint32_t i = end > kInARow ? end - kInARow : 0; i != end; ++i)
			{
				const uint32_t t = tenths[i % kInARow].load(std::memory_order_relaxed);
				text += (text.empty() ? "" : " ") + std::to_string(t / 10) + "." + std::to_string(t % 10);
			}
			return text;
		}
	};
	inline InARow g_stepsInARow, g_picturesInARow;
	// how often the game itself asked to wait: for the vsync, for a flip, for the GPU to be done
	enum class GameWait { Vsync, Flip, DrawDone, Count };
	inline std::atomic<uint64_t> g_gameWaits[static_cast<size_t>(GameWait::Count)]{};
	inline void GameWaits(GameWait what) { g_gameWaits[static_cast<size_t>(what)].fetch_add(1, std::memory_order_relaxed); }

	inline void GameStep(uint64_t now = NowNs())
	{
		const uint64_t last = g_lastStep.exchange(now, std::memory_order_relaxed);
		if (last && now >= last)
			g_stepsInARow.Add(now - last);
		if (last && now >= last)
			g_stepBins[std::min<uint64_t>((now - last) / 100'000, kFrameBins - 1)].fetch_add(1, std::memory_order_relaxed);
	}

	inline void VsyncCame(uint64_t lateNs)
	{
		g_vsyncBins[std::min<uint64_t>(lateNs / 100'000, kFrameBins - 1)].fetch_add(1, std::memory_order_relaxed);
	}

	// The game sent a TV picture (the GPU thread).
	inline void Picture(uint64_t now = NowNs())
	{
		static uint64_t last = 0;
		static std::array<uint64_t, kWaits> waitedTo{};	 // the waits' totals at the last picture
		static std::array<double, kWaits + 1> usual{}; // their time in a picture on time, on average
		static LatePicture before;						// the totals at the last picture
		LatePicture totals;
		totals.submits = g_submits.load(std::memory_order_relaxed);
		for (size_t i = 0; i < kWorks; ++i)
		{
			totals.works[i] = g_workNs[i].load(std::memory_order_relaxed);
			totals.times[i] = g_workTimes[i].load(std::memory_order_relaxed);
		}
		for (int i = 0; i < 3; ++i)
			totals.idle[i] = CoreIdleTotal(i, now);
		g_pictures.fetch_add(1, std::memory_order_relaxed);
		if (!g_frameGap.exchange(false, std::memory_order_relaxed) && now >= last)
		{
			const uint64_t took = now - last;
			g_picturesInARow.Add(took);
			g_frameBins[std::min<uint64_t>(took / 100'000, kFrameBins - 1)].fetch_add(1, std::memory_order_relaxed);
			if (took > g_longestFrameNs.load(std::memory_order_relaxed))
				g_longestFrameNs.store(took, std::memory_order_relaxed);
			std::array<double, kWaits + 1> spent{};
			double waited = 0.0;
			for (size_t i = 0; i < kWaits; ++i)
				waited += spent[i] = static_cast<double>(g_waitNs[i].load(std::memory_order_relaxed) - waitedTo[i]);
			spent[kWaits] = std::max(0.0, static_cast<double>(took) - waited);
			if (static_cast<double>(took) > 1.5 * static_cast<double>(g_paceNs.load(std::memory_order_relaxed)))
			{
				size_t cause = 0;
				for (size_t i = 1; i <= kWaits; ++i)
					if (spent[i] - usual[i] > spent[cause] - usual[cause])
						cause = i;
				g_late[cause].fetch_add(1, std::memory_order_relaxed);
				LatePicture late;
				late.at = now;
				late.took = took;
				late.submits = totals.submits - before.submits;
				for (size_t i = 0; i < kWaits; ++i)
					late.waits[i] = static_cast<uint64_t>(spent[i]);
				for (size_t i = 0; i < kWorks; ++i)
				{
					late.works[i] = totals.works[i] - before.works[i];
					late.times[i] = totals.times[i] - before.times[i];
				}
				for (int i = 0; i < 3; ++i)
					late.idle[i] = totals.idle[i] - before.idle[i];
				std::lock_guard lock(g_latestMutex);
				if (g_latest.size() < kLatest)
					g_latest.push_back(late);
			}
			else
				for (size_t i = 0; i <= kWaits; ++i)
					usual[i] += (spent[i] - usual[i]) / 16.0;
		}
		for (size_t i = 0; i < kWaits; ++i)
			waitedTo[i] = g_waitNs[i].load(std::memory_order_relaxed);
		before = totals;
		last = now;
	}

	// "160.5 ms, 3.2 s before this line: the game's commands 40.1, the display 0.3, own work 120.1 (memory 60.2 in 5, ...); 9 submits; the Wii U's cores busy 40 / 90 / 12%"
	inline std::string LateText(const LatePicture& late, uint64_t now)
	{
		const auto ms = [](uint64_t ns) { return static_cast<double>(ns) / 1e6; };
		char text[160];
		std::snprintf(text, sizeof(text), "%.1f ms, %.1f s before this line:", ms(late.took), ms(now - late.at) / 1000.0);
		std::string line = text;
		uint64_t waited = 0;
		for (size_t i = 0; i < kWaits; ++i)
		{
			waited += late.waits[i];
			if (late.waits[i] < 100'000)
				continue;
			std::snprintf(text, sizeof(text), " %s %.1f,", kWaitNames[i], ms(late.waits[i]));
			line += text;
		}
		std::snprintf(text, sizeof(text), " own work %.1f", ms(late.took > waited ? late.took - waited : 0));
		line += text;
		std::string works;
		for (size_t i = 0; i < kWorks; ++i)
			if (late.times[i])
			{
				std::snprintf(text, sizeof(text), "%s%s %.1f in %llu", works.empty() ? "" : ", ", kWorkNames[i], ms(late.works[i]), static_cast<unsigned long long>(late.times[i]));
				works += text;
			}
		if (!works.empty())
			line += " (" + works + ")";
		const auto busy = [&](int i) { return late.took ? 100.0 - std::min(100.0, 100.0 * static_cast<double>(late.idle[i]) / static_cast<double>(late.took)) : 0.0; };
		std::snprintf(text, sizeof(text), "; %llu submits; the Wii U's cores busy %.0f / %.0f / %.0f%%", static_cast<unsigned long long>(late.submits), busy(0), busy(1), busy(2));
		return line + text;
	}

	// The time (ms) that `share` of the pictures did not exceed.
	inline double FramePercentile(const FrameTimes& bins, double share)
	{
		uint64_t all = 0;
		for (const uint32_t n : bins)
			all += n;
		if (!all)
			return 0.0;
		const uint64_t want = std::max<uint64_t>(1, static_cast<uint64_t>(share * static_cast<double>(all) + 0.999999));
		uint64_t seen = 0;
		for (size_t i = 0; i < bins.size(); ++i)
			if ((seen += bins[i]) >= want)
				return (static_cast<double>(i) + 0.5) / 10.0;
		return 250.0;
	}
	inline uint64_t FramesOver(const FrameTimes& bins, double ms)
	{
		uint64_t n = 0;
		for (size_t i = 0; i < bins.size(); ++i)
			if (static_cast<double>(i) / 10.0 > ms)
				n += bins[i];
		return n;
	}

	// ---- the pace

	class Pace
	{
	public:
		// `rate`: the pictures a second of the last two seconds; `display`: the display's pace the game is timed to;
		// `interval`: the game's own swap interval (GX2SetSwapInterval; 0 as 1). Returns the speed in percent, 100 at most.
		double Update(double rate, double display, uint32_t interval, double seconds)
		{
			const uint32_t first = std::clamp<uint32_t>(interval, 1, kSlowest);
			if (display != m_display)
			{
				m_display = display;
				m_heldAt.fill(-1e9);
			}
			for (uint32_t n = first; n <= kSlowest; ++n)
				if (rate >= 0.97 * display / n && rate <= 1.03 * display / n)
					m_heldAt[n] = seconds;
			uint32_t held = 0;
			for (uint32_t n = first; n <= kSlowest && !held; ++n)
				if (seconds - m_heldAt[n] <= 60.0)
					held = n;
			// nothing held yet: against the game's own swap interval
			m_target = display / (held ? held : first);
			return std::min(100.0, 100.0 * rate / m_target);
		}
		double Target() const { return m_target; }

	private:
		static constexpr uint32_t kSlowest = 4;
		std::array<double, kSlowest + 1> m_heldAt{-1e9, -1e9, -1e9, -1e9, -1e9};
		double m_display = 0.0, m_target = 0.0;
	};

	// ---- the lines

	struct Snapshot
	{
		uint64_t at = 0, pictures = 0, submits = 0, underruns = 0, gpuBusy = 0;
		std::array<uint64_t, kWaits> waits{};
		std::array<uint64_t, 3> idle{}, uploads{};
		std::array<uint64_t, 3> answers{};
		uint64_t answerWait = 0;
	};
	inline Snapshot Take()
	{
		Snapshot s;
		s.at = NowNs();
		s.pictures = g_pictures.load(std::memory_order_relaxed);
		s.submits = g_submits.load(std::memory_order_relaxed);
		s.gpuBusy = g_gpuBusyNs.load(std::memory_order_relaxed);
		s.underruns = g_audioUnderruns.load(std::memory_order_relaxed);
		for (size_t i = 0; i < kWaits; ++i)
			s.waits[i] = g_waitNs[i].load(std::memory_order_relaxed);
		for (int i = 0; i < 3; ++i)
			s.idle[static_cast<size_t>(i)] = CoreIdleTotal(i, s.at);
		for (size_t i = 0; i < 3; ++i)
			s.uploads[i] = g_uploads[i].load(std::memory_order_relaxed);
		s.answerWait = g_answerWaitNs.load(std::memory_order_relaxed);
		for (size_t i = 0; i < 3; ++i)
			s.answers[i] = g_answers[i].load(std::memory_order_relaxed);
		return s;
	}

	// A title whose three cores do next to nothing for a while waits for something that may never come (a
	// black screen that still runs at full speed). Look, once a frame, is true after 15 s of that, and
	// once more after a minute.
	class IdleWatch
	{
	public:
		static constexpr double kBusyPercent = 5.0; // one that waited: 4 / 3 / 2; a light one at full speed: 1 / 9 / 0
		void Restart() { m_from = {}; m_idleNs = 0; }
		bool Look(const Snapshot& now)
		{
			if (!m_from.at)
			{
				m_from = now;
				return false;
			}
			const uint64_t time = now.at - m_from.at;
			if (time < 1'000'000'000)
				return false;
			bool idle = true;
			for (size_t i = 0; i < 3; ++i)
			{
				const uint64_t rested = now.idle[i] > m_from.idle[i] ? now.idle[i] - m_from.idle[i] : 0;
				idle = idle && 100.0 - 100.0 * static_cast<double>(rested) / static_cast<double>(time) < kBusyPercent;
			}
			m_from = now;
			m_idleNs = idle ? m_idleNs + time : 0;
			if (m_told >= 2 || m_idleNs < (m_told ? 60'000'000'000ull : 15'000'000'000ull))
				return false;
			++m_told;
			return true;
		}

	private:
		Snapshot m_from;
		uint64_t m_idleNs = 0;
		int m_told = 0;
	};

	// A title that runs (its cores have, so its shader caches are loaded) and sends no new picture, whether its
	// cores are busy or not, before its first picture too. Look is true after 20 s, and again after a minute and
	// three more; From is how things stood 5 s or so before, for Breakdown.
	class PictureWatch
	{
	public:
		void Restart() { m_from = m_last = {}; m_waited = 0; } // after the menu: that time is not the title's
		bool Look(const Snapshot& now)
		{
			if (!m_from.at)
			{
				m_from = m_last = now;
				return false;
			}
			if (!m_ran)
				m_ran = now.idle != m_from.idle;
			if (!m_ran || now.pictures != m_last.pictures)
			{
				if (now.pictures != m_last.pictures)
					m_told = 0;
				m_waited = 0;
				m_last = now;
				return false;
			}
			if (now.at - m_last.at < 5'000'000'000)
				return false;
			m_waited += now.at - m_last.at;
			m_from = m_last;
			m_last = now;
			constexpr uint64_t kAfter[] = {20'000'000'000, 60'000'000'000, 240'000'000'000};
			if (m_told >= std::size(kAfter) || m_waited < kAfter[m_told])
				return false;
			++m_told;
			return true;
		}
		const Snapshot& From() const { return m_from; }
		double Seconds() const { return static_cast<double>(m_waited) / 1e9; }

	private:
		Snapshot m_from, m_last;
		uint64_t m_waited = 0;
		size_t m_told = 0;
		bool m_ran = false;
	};

	// "the GPU thread is busy 41%, waiting for the game's commands 12%, the GPU 40%...; the GPU is busy 80%; 3.0 submits a
	// picture; the Wii U's cores are busy 22 / 97 / 40%" between two snapshots.
	inline std::string Breakdown(const Snapshot& from, const Snapshot& to)
	{
		const double time = static_cast<double>(std::max<uint64_t>(1, to.at - from.at));
		const auto share = [time](uint64_t a, uint64_t b) { return b > a ? std::min(100.0, 100.0 * static_cast<double>(b - a) / time) : 0.0; };
		char text[128];
		double waited = 0.0;
		std::string waits;
		for (size_t i = 0; i < kWaits; ++i)
		{
			const double s = share(from.waits[i], to.waits[i]);
			waited += s;
			if (s < 0.5)
				continue;
			std::snprintf(text, sizeof(text), "%s%s %.0f%%", waits.empty() ? ", waiting for " : ", ", kWaitNames[i], s);
			waits += text;
		}
		std::snprintf(text, sizeof(text), "the GPU thread is busy %.0f%%", std::max(0.0, 100.0 - waited));
		std::string out = text + waits;
		if (to.gpuBusy)
		{
			std::snprintf(text, sizeof(text), "; the GPU is busy %.0f%%", share(from.gpuBusy, to.gpuBusy));
			out += text;
		}
		const uint64_t pictures = to.pictures - from.pictures;
		std::snprintf(text, sizeof(text), "; %.1f submits a picture", pictures ? static_cast<double>(to.submits - from.submits) / static_cast<double>(pictures) : 0.0);
		out += text;
		if (pictures && to.uploads != from.uploads)
		{
			const auto each = [&](size_t i) { return static_cast<double>(to.uploads[i] - from.uploads[i]) / static_cast<double>(pictures); };
			std::snprintf(text, sizeof(text), "; vertices and uniforms new: %.1f written, %.1f copied ahead, %.1f between draws", each(0), each(1), each(2));
			out += text;
		}
		if (pictures && to.answers != from.answers)
		{
			const auto each = [&](size_t i) { return static_cast<double>(to.answers[i] - from.answers[i]) / static_cast<double>(pictures); };
			std::snprintf(text, sizeof(text), "; occlusion queries: %.1f answered, %.1f too late, %.1f not there when read, %.2f ms waited", each(0), each(1), each(2),
						  static_cast<double>(to.answerWait - from.answerWait) / 1e6 / static_cast<double>(pictures));
			out += text;
		}
		std::snprintf(text, sizeof(text), "; the Wii U's cores are busy %.0f / %.0f / %.0f%%", 100.0 - share(from.idle[0], to.idle[0]),
					  100.0 - share(from.idle[1], to.idle[1]), 100.0 - share(from.idle[2], to.idle[2]));
		return out + text;
	}

	// Looked at by the frontend while a game runs (every 16 ms); `line` takes each line for the boot log.
	template<typename Line>
	class Reporter
	{
	public:
		explicit Reporter(Line line) : m_line(line) {}

		// The game starts, or goes on after a pause: nothing before counts.
		void Restart()
		{
			if (m_slowSince)
				EndSlow(m_look.at);
			m_slowNs = 0;
			g_frameGap.store(true, std::memory_order_relaxed);
			g_lastStep.store(0, std::memory_order_relaxed);
			Clear();
			m_from = m_window = m_look = Take();
			m_lowest = m_highest = 0.0;
			m_windows = 0;
		}

		void Look(double display, uint32_t interval)
		{
			if (!m_from.at || NowNs() - m_look.at < 2'000'000'000ull)
				return;
			m_interval = interval;
			const Snapshot now = Take();
			const double rate = Rate(m_look, now);
			const double speed = m_pace.Update(rate, display, interval, static_cast<double>(now.at) / 1e9);
			g_paceNs.store(static_cast<uint64_t>(1e9 / m_pace.Target()), std::memory_order_relaxed);
			if (speed < 95.0 && now.pictures > 0)
			{
				if (!m_slowSince)
				{
					m_slowSince = m_look.at;
					m_slowest = speed;
					// a line at the start of a slow stretch, at most one every ten seconds
					if (m_told = now.at - m_toldAt >= 10'000'000'000ull; m_told)
					{
						m_toldAt = now.at;
						char text[96];
						std::snprintf(text, sizeof(text), "slow: %.1f pictures a second, %.0f%% of %.2f; ", rate, speed, m_pace.Target());
						m_line(text + Breakdown(m_look, now));
					}
				}
				m_slowest = std::min(m_slowest, speed);
			}
			else if (m_slowSince)
				EndSlow(m_look.at);
			m_look = now;
			if (now.at - m_window.at >= 5'900'000'000ull)
			{
				const double window = Rate(m_window, now);
				m_lowest = m_windows ? std::min(m_lowest, window) : window;
				m_highest = std::max(m_highest, window);
				++m_windows;
				m_window = now;
			}
		}

		// The lines of the time since the last report, and a new one begins.
		void Report()
		{
			const Snapshot now = Take();
			if (!m_from.at || now.pictures == m_from.pictures)
				return;
			FrameTimes bins;
			for (size_t i = 0; i < kFrameBins; ++i)
				bins[i] = g_frameBins[i].exchange(0, std::memory_order_relaxed);
			const double longest = static_cast<double>(g_longestFrameNs.exchange(0, std::memory_order_relaxed)) / 1e6;
			const double pace = m_pace.Target() > 0.0 ? 1000.0 / m_pace.Target() : 0.0;
			if (!m_windows)
				m_lowest = m_highest = Rate(m_from, now);
			char text[320];
			std::snprintf(text, sizeof(text),
						  "perf: %.2f pictures a second over %.0f s (6 s stretches %.1f to %.1f), the pace is %.2f; between pictures p50 %.1f p95 %.1f p99 %.1f longest "
						  "%.1f ms, %llu later than 1.5 times the pace",
						  Rate(m_from, now), static_cast<double>(now.at - m_from.at) / 1e9, m_lowest, m_highest, m_pace.Target(), FramePercentile(bins, 0.50),
						  FramePercentile(bins, 0.95), FramePercentile(bins, 0.99), longest,
						  static_cast<unsigned long long>(pace > 0.0 ? FramesOver(bins, 1.5 * pace) : 0));
			m_line(std::string(text));
			FrameTimes steps, vsyncs;
			for (size_t i = 0; i < kFrameBins; ++i)
			{
				steps[i] = g_stepBins[i].exchange(0, std::memory_order_relaxed);
				vsyncs[i] = g_vsyncBins[i].exchange(0, std::memory_order_relaxed);
			}
			std::snprintf(text, sizeof(text), "perf: the game's own time between its pictures p5 %.1f p50 %.1f p95 %.1f p99 %.1f ms; its vsync came late by p50 %.1f p95 %.1f p99 %.1f ms",
						  FramePercentile(steps, 0.05), FramePercentile(steps, 0.50), FramePercentile(steps, 0.95), FramePercentile(steps, 0.99), FramePercentile(vsyncs, 0.50),
						  FramePercentile(vsyncs, 0.95), FramePercentile(vsyncs, 0.99));
			if (FramesOver(steps, 0.0))
			{
				m_line(std::string(text));
				const double pictures = static_cast<double>(now.pictures - m_from.pictures);
				uint64_t waits[static_cast<size_t>(GameWait::Count)];
				for (size_t i = 0; i < std::size(waits); ++i)
					waits[i] = g_gameWaits[i].exchange(0, std::memory_order_relaxed);
				std::snprintf(text, sizeof(text), "perf: the game's swap interval is %u; in a picture it waits for the vsync %.2f, a flip %.2f, the GPU %.2f times; its last times: ", m_interval,
							  static_cast<double>(waits[0]) / pictures, static_cast<double>(waits[1]) / pictures, static_cast<double>(waits[2]) / pictures);
				m_line(text + g_stepsInARow.Text());
				m_line("perf: the last times between its pictures on the GPU thread: " + g_picturesInARow.Text());
			}
			std::snprintf(text, sizeof(text), "; %llu sound underrun(s); slow for %.0f s", static_cast<unsigned long long>(now.underruns - m_from.underruns),
						  static_cast<double>(m_slowNs + (m_slowSince ? now.at - std::max(m_slowSince, m_from.at) : 0)) / 1e9);
			m_line("perf: " + Breakdown(m_from, now) + text);
			std::string late;
			for (size_t i = 0; i <= kWaits; ++i)
				if (const uint32_t n = g_late[i].exchange(0, std::memory_order_relaxed))
				{
					std::snprintf(text, sizeof(text), "%s%s %u", late.empty() ? "" : ", ", i < kWaits ? kWaitNames[i] : "the GPU thread's own work", n);
					late += text;
				}
			if (!late.empty())
				m_line("perf: what made the late pictures late: " + late);
			std::vector<LatePicture> latest;
			{
				std::lock_guard lock(g_latestMutex);
				latest.swap(g_latest);
			}
			for (const LatePicture& picture : latest)
				m_line("perf: late: " + LateText(picture, NowNs()));
			m_from = m_window = now;
			m_lowest = m_highest = 0.0;
			m_windows = 0;
			m_slowNs = 0;
		}

	private:
		static double Rate(const Snapshot& a, const Snapshot& b)
		{
			return b.at > a.at ? static_cast<double>(b.pictures - a.pictures) * 1e9 / static_cast<double>(b.at - a.at) : 0.0;
		}
		static void Clear()
		{
			for (auto* bins : {g_frameBins, g_stepBins, g_vsyncBins})
				std::for_each_n(bins, kFrameBins, [](auto& bin) { bin.store(0, std::memory_order_relaxed); });
			g_longestFrameNs.store(0, std::memory_order_relaxed);
			for (auto& late : g_late)
				late.store(0, std::memory_order_relaxed);
			std::lock_guard lock(g_latestMutex);
			g_latest.clear();
		}
		void EndSlow(uint64_t at)
		{
			const uint64_t since = m_slowSince;
			m_slowSince = 0;
			m_slowNs += at - std::max(since, std::min(at, m_from.at));
			if (!m_told)
				return;
			char text[96];
			std::snprintf(text, sizeof(text), "slow: over after %.0f s (the lowest %.0f%%)", static_cast<double>(at - since) / 1e9, m_slowest);
			m_line(std::string(text));
		}

		Line m_line;
		Pace m_pace;
		Snapshot m_from, m_window, m_look;
		double m_lowest = 0.0, m_highest = 0.0, m_slowest = 100.0;
		int m_windows = 0;
		uint32_t m_interval = 1; // GX2SetSwapInterval
		uint64_t m_slowSince = 0, m_slowNs = 0, m_toldAt = 0;
		bool m_told = false;
	};
}
