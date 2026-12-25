// Cemu-PS5 - Cemu's types and calls that FileCache.cpp uses, for file_cache_test.cpp (forced in with -include).
// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
namespace fs = std::filesystem;
using uint8 = uint8_t;
using uint32 = uint32_t;
using uint64 = uint64_t;
using sint32 = int32_t;
using sint64 = int64_t;
enum class LogType { Force };
template<typename... T> void cemuLog_log(LogType, const char* text, T&&...) { std::fprintf(stderr, "log: %s\n", text); }
inline std::string _pathToUtf8(const fs::path& path) { return path.string(); }
inline void SetThreadName(const char*) {}
inline uint32 GetTickCount() { return 0; }
#define debug_printf(...) (void)0
#define cemu_assert_debug(x) do { if (!(x)) std::abort(); } while (0)
#define assert_dbg() std::abort()
