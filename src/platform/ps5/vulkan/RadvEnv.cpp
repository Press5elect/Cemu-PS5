// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the graphics driver's environment. See RadvEnv.h.
//
// Console functions used: getuid, geteuid, getgid, getegid, setegid, setenv, mkdir (the SDK's libc;
// Crux2 calls the same ones at its start, ps5/frontend/ps5_platform.cpp).

#include "vulkan/RadvEnv.h"

#include "diag/bootlog.h"
#include "storage/WriteHelper.h"

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include <sys/stat.h>
#include <unistd.h>

uint32_t GetPhysicalCoreCount(); // util/helpers/helpers.cpp (its PS5: hunk)
uint32_t PS5_StartCompileThreads();

// Mesa's src/util/mesa_cache_db.h (PS5_Mesa's patch 0029), in the RADV archive: how its disk cache's files are written
extern "C" void mesa_cache_db_set_writer(bool (*writer)(const char* path, int fd, uint64_t offset, const void* data, size_t size));

namespace
{
	char s_cacheFolder[1100] = "";
	std::atomic<int> s_shaderMultiplication{0}; // ps5::ui::ShaderMultiplication: 0 the game profile's

	// Debug > Graphics Driver Test (ps5::ui::GraphicsDriverTest's order): the RADV_DEBUG and ACO_DEBUG words of
	// each choice. No Shader Optimizations also turns RADV's shader cache off (nocache): the cache key does not
	// hold ACO's debug flags, so the cache would hand back the optimized shaders.
	struct DriverTest
	{
		const char* name;
		const char* radvDebug;
		const char* acoDebug;
		bool threadedRecording = true;
		bool drawsOn = true;
	};
	constexpr DriverTest kDriverTests[] = {
		{"None", nullptr, nullptr},
		{"No NGG Culling", "nonggc", nullptr},
		{"No Image Compression", "nodcc,nohiz", nullptr},
		{"No Fast Clears", "nofastclears", nullptr},
		{"Full Synchronization", "fullsync", nullptr},
		{"No Shader Optimizations", "nocache", "noopt"},
		{"No Threaded Recording", nullptr, nullptr, false},
		{"Wait Between Render Passes", nullptr, nullptr, true, false},
	};

	// name=words, appended to what the title's environment already has
	void AddDebugWords(const char* name, const char* words)
	{
		std::string value = words;
		if (const char* had = std::getenv(name); had && had[0])
			value = std::string(had) + "," + words;
		setenv(name, value.c_str(), 1);
	}

	// Mesa's default is 1 GB. A large game's pipelines take hundreds of MB, and a full cache drops the ones
	// used longest ago, which then compile again.
	constexpr const char* kCacheLimit = "4G";

	// What Mesa's database holds: its parts' files (mesa_cache_db_multipart.c, 50 of them)
	unsigned CacheMegabytes(const char* folder)
	{
		uint64_t bytes = 0;
		for (int part = 0; part < 50; ++part)
		{
			char path[1200];
			struct stat st;
			std::snprintf(path, sizeof(path), "%s/mesa_shader_cache_db/part%d/mesa_cache.db", folder, part);
			if (stat(path, &st) == 0)
				bytes += static_cast<uint64_t>(st.st_size);
		}
		return static_cast<unsigned>(bytes >> 20);
	}

	bool MakeFolder(const char* path)
	{
		if (mkdir(path, 0777) == 0)
			return true;
		struct stat st;
		return errno == EEXIST && stat(path, &st) == 0 && S_ISDIR(st.st_mode);
	}
}

namespace ps5::vulkan
{
	void SetDriverCacheFolder(const char* dataFolder)
	{
		char cache[1024];
		std::snprintf(cache, sizeof(cache), "%s/cache", dataFolder);
		std::snprintf(s_cacheFolder, sizeof(s_cacheFolder), "%s/cache/radv", dataFolder);
		const bool cacheThere = MakeFolder(cache) && MakeFolder(s_cacheFolder);
		setenv("MESA_SHADER_CACHE_DIR", s_cacheFolder, 1);
		setenv("MESA_SHADER_CACHE_MAX_SIZE", kCacheLimit, 1);
		const char* form = std::getenv("MESA_DISK_CACHE_DATABASE");
		ps5::bootlog::Line("driver: shader cache %s (%s), %u MB of %s, %s", s_cacheFolder, cacheThere ? "there" : "NOT made",
						   CacheMegabytes(s_cacheFolder), kCacheLimit,
						   form ? "database form (set by the title's environment)" : "database form (the PS5 winsys's choice)");
	}

	void PrepareDriver(const char* homeFolder, const char* dataFolder, int driverTest)
	{
		// Mesa's disk cache is off unless the real and effective ids are the same (disk_cache_os.c,
		// __normal_user).
		const unsigned uid = static_cast<unsigned>(getuid()), euid = static_cast<unsigned>(geteuid());
		const unsigned gid = static_cast<unsigned>(getgid()), egid = static_cast<unsigned>(getegid());
		const bool fixed = egid != gid && setegid(getgid()) == 0;
		const bool on = geteuid() == getuid() && getegid() == getgid();
		ps5::bootlog::Line("driver: ids: uid %u, euid %u, gid %u, egid %u%s; RADV's shader cache is %s", uid, euid, gid, egid,
						   egid == gid ? "" : fixed ? " (effective group set to the real one)" : " (the effective group could not be changed)",
						   on ? "on" : "OFF (the ids differ)");

		mesa_cache_db_set_writer(&ps5::writehelper::Write);
		SetDriverCacheFolder(dataFolder);

		char tmp[160];
		std::snprintf(tmp, sizeof(tmp), "%s/tmp", homeFolder);
		if (MakeFolder(tmp))
		{
			setenv("TMPDIR", tmp, 1);
			ps5::bootlog::Line("driver: TMPDIR %s", tmp);
		}
		else
			ps5::bootlog::Line("driver: TMPDIR not set (%s could not be made: %s)", tmp, std::strerror(errno));

		// Debug > Graphics Driver Test, before the driver reads its options (the instance's creation)
		const int count = static_cast<int>(sizeof(kDriverTests) / sizeof(kDriverTests[0]));
		const DriverTest& test = kDriverTests[driverTest >= 0 && driverTest < count ? driverTest : 0];
		if (test.radvDebug)
			AddDebugWords("RADV_DEBUG", test.radvDebug);
		if (test.acoDebug)
			AddDebugWords("ACO_DEBUG", test.acoDebug);
		// RADV records Cemu's commands on a thread of its own (PS5_Mesa's radv_threaded_layer.c, Crux2's default
		// too): the GPU thread, the first to run out of time in a large game, only queues them.
		setenv("RADV_THREADED_RECORDING", test.threadedRecording ? "1" : "0", 1);
		ps5::bootlog::Line("driver: threaded recording %s", test.threadedRecording ? "on" : "off");
		// An address no buffer has can be read (PS5_Mesa 0033): the console ends the title for such a read by a shader.
		setenv("RADV_PS5_STRAY_READS", "1", 1);
		// Each shader's place in the boot log (PS5_Mesa 0035): the console names a GPU fault by the shader's address alone.
		setenv("RADV_PS5_SHADER_PLACES", "1", 1);
		// New memory is cleared with stores past the caches (PS5_Mesa 0015), the same zeroes in a third of the time (HISTORY).
		setenv("RADV_PS5_STREAM_ZERO", "1", 1);
		// Passes that draw on where earlier ones drew don't wait (PS5_Mesa 0036; VulkanRenderer::PS5_DrawOnBarrier).
		setenv("RADV_PS5_DRAW_ON", test.drawsOn ? "1" : "0", 1);
		const char* radv = std::getenv("RADV_DEBUG");
		const char* aco = std::getenv("ACO_DEBUG");
		ps5::bootlog::Line("driver: Debug > Graphics Driver Test: %s; RADV_DEBUG=%s, ACO_DEBUG=%s", test.name, radv ? radv : "(not set)",
						   aco ? aco : "(not set)");
	}

	void SetShaderMultiplication(int choice)
	{
		s_shaderMultiplication.store(choice);
	}

	const char* DriverCacheFolder()
	{
		return s_cacheFolder;
	}

	void LogCompileThreads()
	{
		// Cemu's own rules (VulkanPipelineCompiler.cpp, VulkanPipelineStableCache.cpp, RendererShaderVk.cpp).
		const uint32_t cores = GetPhysicalCoreCount();
		const uint32_t pipeline = std::min(cores <= 2 ? 1u : 2u + (cores - 3u), 8u);
		ps5::bootlog::Line("driver: compile threads: shaders 2, pipelines %u (cores counted: %u); at a game's start %u for each",
						   pipeline, cores, PS5_StartCompileThreads());
	}
}

bool CemuPS5_DriverPipelineCacheFile()
{
	static std::atomic<bool> logged{false};
	if (!logged.exchange(true))
		ps5::bootlog::Line("driver: Cemu's driver pipeline cache file (shaderCache/driver/vk) is not kept: RADV's shader cache holds "
						   "the same shaders");
	return false;
}

int CemuPS5_ShaderMultiplication()
{
	return s_shaderMultiplication.load();
}
