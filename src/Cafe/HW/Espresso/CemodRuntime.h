// SPDX-License-Identifier: MPL-2.0
// From CemuExtend (https://github.com/CemuExtend/CemuExtend, commit 4792e9f), Copyright (C) its contributors. Changed for Cemu-PS5: as CemodRuntime.cpp.

#pragma once

#include "Cafe/HW/Espresso/CemodPackage.h"

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

struct ModExecutionContext;
struct ModServicePermissions;
struct PPCInterpreter_t;
namespace cemuextend_hle
{
	class Cex2Owner;
}

enum class CemodLifecycle : std::uint8_t
{
	Init,
	Tick,
	Event,
	Shutdown
};

class CemodRuntime
{
  public:
	static constexpr std::size_t kMaximumModsPerTitle = 16;
	static constexpr std::uint32_t kMaximumTitleTimeMicroseconds = 4000;
	static constexpr std::chrono::microseconds kOnceTime{250000}; // Cemu-PS5: a mod's start and its end

	CemodRuntime();
	~CemodRuntime();

	[[nodiscard]] std::optional<std::uint64_t> Load(CemodPackage package,
													std::uint32_t userPermissions, std::uint32_t titlePermissions, std::string& error,
													const ModServicePermissions* servicePermissions = nullptr);
	[[nodiscard]] bool BeginTrustedTitle(std::uint64_t titleId, std::string& error);
	[[nodiscard]] bool ReadyForNextTitle(std::string& error) const;
	[[nodiscard]] bool Invoke(std::uint64_t handle, CemodLifecycle lifecycle,
							  std::uint32_t argument = 0, std::uint32_t argumentSize = 0);
	[[nodiscard]] bool Unload(std::uint64_t handle);
	void BeginFrame();
	void TickAll();
	void EventAll(std::uint32_t event);
	// Drives WUPS plugin OnApplicationStarts. Must run on an emulated PPC/CPU thread.
	void OnApplicationStarts();
	// Completes sandbox/WUPS teardown and requests trusted release. Trusted code
	// remains mapped until the explicit post-thread late phase.
	void UnloadAll();
	[[nodiscard]] bool PrepareTitleShutdown(std::string& error);
	// Fail-safe title teardown for a stopped scheduler. WUPS guest finalizers
	// are skipped; host resources are revoked before title-wide RPL cleanup.
	void AbandonAllForTitleShutdown();
	[[nodiscard]] bool TitleShutdownPrepared() const;
	[[nodiscard]] bool MarkTrustedTitleThreadsStopped(std::string& error);
	[[nodiscard]] bool ReleaseTrustedAfterTitleThreadsStopped(std::string& error);
	[[nodiscard]] bool ReleaseWupsAfterTitleThreadsStopped(std::string& error);
	// The WUPS runtime is erased before the title-wide RPL map can be released.
	// Keep this phase visible to the next-title gate until unload-all succeeds.
	void MarkTitleRplUnloadPending();
	void MarkTitleRplUnloadComplete();
	[[nodiscard]] bool TitleRplUnloadPending() const;

	[[nodiscard]] ModExecutionContext* Context(std::uint64_t handle);
	[[nodiscard]] PPCInterpreter_t* Cpu(std::uint64_t handle);
	[[nodiscard]] std::size_t Size() const;
	[[nodiscard]] cemuextend_hle::Cex2Owner* TrustedOwner();

  private:
	struct Impl;
	std::unique_ptr<Impl> m_impl;
};
