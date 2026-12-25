// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - what the shader caches gave, counted for the boot log ("[cache]" lines): at a title's start the
// stored shaders and pipelines, and while it runs each new shader and pipeline with where it came from.
#pragma once

#include <atomic>
#include <chrono>

namespace ps5::cachestats
{
	struct Timed // events with the time they took
	{
		std::atomic<uint32> count{0};
		std::atomic<uint64> microseconds{0};
		std::atomic<uint64> longest{0};

		void Add(uint64 us)
		{
			count.fetch_add(1);
			microseconds.fetch_add(us);
			uint64 seen = longest.load();
			while (us > seen && !longest.compare_exchange_weak(seen, us)) {}
		}
		void Reset()
		{
			count = 0;
			microseconds = 0;
			longest = 0;
		}
	};

	inline Timed g_shadersRead;         // SPIR-V from Cemu's cache
	inline Timed g_shadersCompiled;     // GLSL to SPIR-V
	inline Timed g_pipelinesReady;      // in the driver's memory already
	inline Timed g_pipelinesRead;       // from the driver's disk cache
	inline Timed g_pipelinesCompiled;   // compiled by the driver
	// compiled on the GPU thread while the game waits: the rule that asked for it (VulkanRenderer::IsAsyncPipelineAllowed)
	enum class Must : uint8 { AsyncOff, OcclusionQuery, StreamOut, SmallTarget, LayeredTarget, Quad, Other, Count };
	inline constexpr const char* kMustNames[(size_t)Must::Count] = {"asynchronous compile is off", "an occlusion query", "stream-out", "a small target",
		"a layered or cube target", "a full-screen quad", "another rule"};
	inline Timed g_waitedFor[(size_t)Must::Count];
	inline void WaitedFor(Must why, uint64 us)
	{
		if (us >= 1000) // the rest were ready
			g_waitedFor[(size_t)why].Add(us);
	}
	// What a pipeline is made of beside its shaders (PipelineCompiler::PS5Made). A stored pipeline made at the title's
	// start serves the game only if it is the same one.
	struct Made
	{
		uint64 vertexLayout = 0; // the vertex attributes with their offsets
		uint64 rectangle = 0;	 // the geometry shader that draws rectangles
		uint64 state = 0;		 // depth, stencil, blending, culling, formats
	};
	inline std::atomic<uint32> g_askedNew{0}, g_askedStored{0}, g_askedLayout{0}, g_askedRectangle{0}, g_askedState{0};
	inline void Asked(bool stored, const Made& as, const Made& now)
	{
		if (!stored)
			g_askedNew++;
		else if (as.rectangle != now.rectangle)
			g_askedRectangle++;
		else if (as.state != now.state)
			g_askedState++;
		else if (as.vertexLayout != now.vertexLayout)
			g_askedLayout++;
		else
			g_askedStored++;
	}
	inline std::atomic<uint32> g_pipelinesWithoutShader{0}; // stored, but a shader of theirs is not

	inline uint64 Since(std::chrono::steady_clock::time_point start)
	{
		return (uint64)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - start).count();
	}

	inline void Reset()
	{
		for (Timed* t : {&g_shadersRead, &g_shadersCompiled, &g_pipelinesReady, &g_pipelinesRead, &g_pipelinesCompiled})
			t->Reset();
		for (Timed& t : g_waitedFor)
			t.Reset();
		g_pipelinesWithoutShader = 0;
		for (std::atomic<uint32>* n : {&g_askedNew, &g_askedStored, &g_askedLayout, &g_askedRectangle, &g_askedState})
			*n = 0;
	}

	// what was counted since the last line, for one line of the log; then counts from zero
	inline void Log(const std::string& what)
	{
		if (g_shadersRead.count + g_shadersCompiled.count + g_pipelinesReady.count + g_pipelinesRead.count + g_pipelinesCompiled.count + g_pipelinesWithoutShader == 0)
			return;
		const auto text = [](const Timed& t) { return t.count == 0 ? std::string("0") : fmt::format("{} ({:.1f} ms, longest {:.1f})", t.count.load(), t.microseconds.load() / 1000.0, t.longest.load() / 1000.0); };
		cemuLog_log(LogType::Force, "[cache] {}; shaders: {} from the cache, {} compiled; pipelines: {} ready, {} from the driver's cache, {} compiled{}", what,
			text(g_shadersRead), text(g_shadersCompiled), text(g_pipelinesReady), text(g_pipelinesRead), text(g_pipelinesCompiled),
			g_pipelinesWithoutShader ? fmt::format("; {} stored without their shader", g_pipelinesWithoutShader.load()) : "");
		if (g_askedNew + g_askedStored + g_askedLayout + g_askedRectangle + g_askedState != 0)
			cemuLog_log(LogType::Force, "[cache] the pipelines the game asked for: {} as stored, {} not in the stored ones; stored but made differently: {} by the vertex offsets, {} by the rectangle shader, {} by other state",
				g_askedStored.load(), g_askedNew.load(), g_askedLayout.load(), g_askedRectangle.load(), g_askedState.load());
		std::string waited;
		for (size_t i = 0; i < (size_t)Must::Count; ++i)
			if (g_waitedFor[i].count)
				waited += fmt::format("{}{} {}", waited.empty() ? "" : "; ", kMustNames[i], text(g_waitedFor[i]));
		if (!waited.empty())
			cemuLog_log(LogType::Force, "[cache] of these the game waited for (a draw that may not be skipped): {}", waited);
		Reset();
	}
}
