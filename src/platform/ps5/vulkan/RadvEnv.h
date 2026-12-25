// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the graphics driver's environment, set before Vulkan starts (ARCHITECTURE 4.6).
//
// RADV keeps the shaders it compiles in Mesa's disk cache, in the database form the PS5 winsys
// chooses (MESA_DISK_CACHE_DATABASE: a multipart database, mesa_shader_cache_db/part<N>/ with a
// mesa_cache.db and a mesa_cache.idx in each part, up to 50 parts (MESA_DISK_CACHE_DATABASE_NUM_PARTS),
// each opened as it is first needed; written with fwrite, no file mapping, so every byte is counted by
// the write wraps under "driver cache"). The cache goes to <data>/cache/radv, next to
// Cemu's own caches (the winsys's default, /app0/radv-shader-cache, is the title folder, which a
// reinstall replaces). Mesa turns the disk cache off in a process whose real and effective ids
// differ, and a title outside the sandbox runs with its effective group apart from its real one:
// the effective group is set to the real one, as Crux2 does (ps5/frontend/ps5_platform.cpp).
// TMPDIR names a folder that exists (<data>/tmp), as Crux2 sets it.
//
// Cemu's driver pipeline cache (shaderCache/driver/vk/<title id>.bin, written again whenever it
// grows) is not kept: RADV's disk cache already holds the same shaders, and the console's NVMe would
// be written twice for them. CemuPS5_DriverPipelineCacheFile is the policy's one switch (VulkanRenderer
// asks it, PS5: hunks); it says no.
#pragma once

namespace ps5::vulkan
{
	// Before InitializeGlobalVulkan: the ids, the cache folder, TMPDIR and Debug > Graphics Driver Test
	// (ps5::ui::GraphicsDriverTest as an int: RADV_DEBUG / ACO_DEBUG words, threaded recording), each logged.
	// The cache goes in dataFolder/cache/radv, TMPDIR is homeFolder/tmp.
	void PrepareDriver(const char* homeFolder, const char* dataFolder, int driverTest);
	// The shader cache in another data folder: the next renderer's driver reads it (each makes its own).
	void SetDriverCacheFolder(const char* dataFolder);
	// Debug > Shader Multiplication (ps5::ui::ShaderMultiplication as an int), read by LatteShader.cpp's PS5: hunk.
	void SetShaderMultiplication(int choice);
	// The folder MESA_SHADER_CACHE_DIR names ("" before PrepareDriver).
	const char* DriverCacheFolder();
	// The compile threads Cemu starts (GetPhysicalCoreCount's PS5: hunk), for the boot log.
	void LogCompileThreads();
}

// Debug > Shader Multiplication for LatteShader_GetDecompilerOptions: 0 the game profile's, 1 accurate, 2 IEEE.
int CemuPS5_ShaderMultiplication();

// VulkanRenderer's driver pipeline cache file: kept (load and save) or not. Logged once.
bool CemuPS5_DriverPipelineCacheFile();
