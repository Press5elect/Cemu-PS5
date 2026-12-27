// SPDX-License-Identifier: MPL-2.0
// From CemuExtend (https://github.com/CemuExtend/CemuExtend, commit 4792e9f), Copyright (C) its contributors. Changed for Cemu-PS5: which mods are run, and their start and end, are Cemu-PS5's.

#include "Common/precompiled.h"

#include "Cafe/OS/libs/cemuextend/cemuextend.h"
#include "Cafe/OS/libs/cemuextend/CemodActive.h"
#include "Cafe/OS/libs/cemuextend/Cex2Host.h"
#include "Cafe/OS/libs/cemuextend/Cex2Owner.h"
#include "Cafe/OS/libs/cemuextend/Cex2Wire.h"
#include "Cafe/OS/libs/coreinit/coreinit_Thread.h"
#include "Cafe/HW/Espresso/CemodRuntime.h"
#include "Cafe/HW/Espresso/ModExecutionContext.h"
#include "Cafe/HW/Espresso/PPCState.h"
#include "Cafe/HW/Espresso/WupsDynLoadInterception.h"
#include "Cafe/HW/MMU/GuestMappedMemory.h"
#include "Cafe/HW/MMU/MMU.h"
#include "Cafe/CafeSystem.h"
#include "Cafe/OS/common/OSCommon.h"
#include "Cemu/CemuExtend/CemodAccess.h"

#include <array>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <vector>

bool g_cemodActive = false;

namespace cemuextend_hle
{
	namespace
	{
		constexpr const char* kLibraryName = "cemuextend";

		template<ModMemoryPermission Permission>
		std::byte* ResolveGuest(PPCInterpreter_t* hCPU, uint32 address, uint32 size)
		{
			if (!address || !size)
				return nullptr;
			if (auto* context = ModSandbox_GetContext(hCPU))
				return context->Resolve(address, size, Permission);
			// Trusted ELF and WUPS callers are authenticated by CurrentOwner before
			// any CEX2 entrypoint reaches this helper. Both use the title's normal
			// Cafe address space, so requiring the legacy trusted-ELF owner here
			// incorrectly rejects valid WUPS buffers.
			if (!memory_isAddressRangeAccessible(address, size))
				return nullptr;
			return reinterpret_cast<std::byte*>(memory_getPointerFromVirtualOffset(address));
		}

		Cex2Owner* CurrentOwner(PPCInterpreter_t* hCPU)
		{
			if (auto* context = ModSandbox_GetContext(hCPU))
				return context;
			thread_local std::shared_ptr<Cex2Owner> wupsOwner;
			wupsOwner = cafe::wups::ResolveCurrentCex2Owner();
			if (wupsOwner && wupsOwner->TitleId() == CafeSystem::GetForegroundTitleId() &&
				!wupsOwner->IsStopped())
				return wupsOwner.get();
			auto* owner = GetCemodRuntime().TrustedOwner();
			return owner && owner->TitleId() == CafeSystem::GetForegroundTitleId() && !owner->IsStopped() ? owner : nullptr;
		}

		void Return(PPCInterpreter_t* hCPU, cemuextend::wire::Error result)
		{
			osLib_returnFromFunction(hCPU, static_cast<uint32>(static_cast<sint32>(result)));
		}

		void CEX2Query(PPCInterpreter_t* hCPU)
		{
			using namespace cemuextend;
			auto* owner = CurrentOwner(hCPU);
			if (!owner)
				return Return(hCPU, wire::Error::PermissionDenied);
			std::uint32_t outputSize{};
			switch (static_cast<transport::Query>(hCPU->gpr[3]))
			{
			case transport::Query::Info:
				outputSize = sizeof(transport::Info);
				break;
			case transport::Query::MemoryLayout:
				outputSize = sizeof(transport::MemoryLayout);
				break;
			case transport::Query::InfoV3:
				outputSize = sizeof(transport::InfoV3);
				break;
			default:
				return Return(hCPU, wire::Error::NotSupported);
			}
			if (hCPU->gpr[5] < outputSize)
				return Return(hCPU, wire::Error::InvalidArgument);
			auto* output = ResolveGuest<ModMemoryPermission::Write>(
				hCPU, hCPU->gpr[4], outputSize);
			if (!output)
				return Return(hCPU, wire::Error::InvalidArgument);
			std::array<std::byte, sizeof(transport::InfoV3)> hostOutput{};
			const auto result = static_cast<wire::Error>(Cex2Host::Instance().Query(
				*owner, hCPU->gpr[3], {hostOutput.data(), outputSize}));
			if (result == wire::Error::Ok)
				std::memcpy(output, hostOutput.data(), outputSize);
			Return(hCPU, result);
		}

		void CEX2Open(PPCInterpreter_t* hCPU)
		{
			using namespace cemuextend;
			auto* owner = CurrentOwner(hCPU);
			if (!owner)
				return Return(hCPU, wire::Error::PermissionDenied);
			const auto optionsSize = hCPU->gpr[4];
			if (optionsSize != sizeof(transport::OpenOptions) &&
				optionsSize != sizeof(transport::OpenOptionsV3))
				return Return(hCPU, wire::Error::InvalidArgument);
			auto* options =
				ResolveGuest<ModMemoryPermission::Read>(hCPU, hCPU->gpr[3], optionsSize);
			auto* output = ResolveGuest<ModMemoryPermission::Write>(hCPU, hCPU->gpr[5], sizeof(wire::Be32));
			if (!options || !output)
				return Return(hCPU, wire::Error::InvalidArgument);
			std::array<std::byte, sizeof(transport::OpenOptionsV3)> hostOptions{};
			std::memcpy(hostOptions.data(), options, optionsSize);
			uint32 session{};
			const auto result = static_cast<wire::Error>(Cex2Host::Instance().Open(
				*owner,
				{hostOptions.data(), optionsSize}, session));
			if (result == wire::Error::Ok)
			{
				const wire::Be32 encodedSession{session};
				std::memcpy(output, &encodedSession, sizeof(encodedSession));
			}
			Return(hCPU, result);
		}

		void CEX2Submit(PPCInterpreter_t* hCPU)
		{
			using namespace cemuextend;
			auto* owner = CurrentOwner(hCPU);
			if (!owner)
				return Return(hCPU, wire::Error::PermissionDenied);
			if (hCPU->gpr[5] > transport::kMaximumMessageSize)
				return Return(hCPU, wire::Error::TooLarge);
			auto* request = ResolveGuest<ModMemoryPermission::Read>(hCPU, hCPU->gpr[4], hCPU->gpr[5]);
			if (!request)
				return Return(hCPU, wire::Error::InvalidArgument);
			std::vector<std::byte> hostRequest(hCPU->gpr[5]);
			std::memcpy(hostRequest.data(), request, hostRequest.size());
			Return(hCPU, static_cast<wire::Error>(Cex2Host::Instance().Submit(
							 *owner, hCPU->gpr[3], hostRequest)));
		}

		void CEX2Poll(PPCInterpreter_t* hCPU)
		{
			using namespace cemuextend;
			auto* owner = CurrentOwner(hCPU);
			if (!owner)
				return Return(hCPU, wire::Error::PermissionDenied);
			if (hCPU->gpr[5] > transport::kMaximumMessageSize)
				return Return(hCPU, wire::Error::TooLarge);
			auto* output = ResolveGuest<ModMemoryPermission::Write>(hCPU, hCPU->gpr[4], hCPU->gpr[5]);
			auto* sizeOutput = ResolveGuest<ModMemoryPermission::Write>(hCPU, hCPU->gpr[6], sizeof(wire::Be32));
			if (!output || !sizeOutput)
				return Return(hCPU, wire::Error::InvalidArgument);
			std::vector<std::byte> hostOutput(hCPU->gpr[5]);
			uint32 outputSize{};
			const auto result = static_cast<wire::Error>(Cex2Host::Instance().Poll(
				*owner, hCPU->gpr[3], hostOutput, outputSize));
			if (result == wire::Error::Ok && outputSize <= hostOutput.size())
				std::memcpy(output, hostOutput.data(), outputSize);
			const wire::Be32 encodedSize{outputSize};
			std::memcpy(sizeOutput, &encodedSize, sizeof(encodedSize));
			Return(hCPU, result);
		}

		void CEX2Cancel(PPCInterpreter_t* hCPU)
		{
			using namespace cemuextend;
			auto* owner = CurrentOwner(hCPU);
			if (!owner)
				return Return(hCPU, wire::Error::PermissionDenied);
			Return(hCPU, static_cast<wire::Error>(Cex2Host::Instance().Cancel(
							 *owner, hCPU->gpr[3], hCPU->gpr[4])));
		}

		void CEX2Close(PPCInterpreter_t* hCPU)
		{
			using namespace cemuextend;
			auto* owner = CurrentOwner(hCPU);
			if (!owner)
				return Return(hCPU, wire::Error::PermissionDenied);
			Return(hCPU, static_cast<wire::Error>(Cex2Host::Instance().Close(
							 *owner, hCPU->gpr[3])));
		}

		sint32 CEXQuery(uint32, void*, uint32)
		{
			return static_cast<sint32>(cemuextend::wire::Error::AbiMismatch);
		}

		sint32 CEXRegister(uint32, void*, uint32, uint32be*)
		{
			return static_cast<sint32>(cemuextend::wire::Error::AbiMismatch);
		}

		sint32 CEXNotify(uint32, uint32)
		{
			return static_cast<sint32>(cemuextend::wire::Error::AbiMismatch);
		}

		sint32 CEXUnregister(uint32)
		{
			return static_cast<sint32>(cemuextend::wire::Error::AbiMismatch);
		}
	} // namespace

	class CemuExtendModule final : public COSModule
	{
	  public:
		std::string_view GetName() override
		{
			return "cemuextend";
		}

		void RPLMapped() override
		{
			cafeExportRegister("cemuextend", CEXQuery, LogType::Placeholder);
			cafeExportRegister("cemuextend", CEXRegister, LogType::Placeholder);
			cafeExportRegister("cemuextend", CEXNotify, LogType::Placeholder);
			cafeExportRegister("cemuextend", CEXUnregister, LogType::Placeholder);
			osLib_addFunctionInternal(kLibraryName, "CEX2Query", CEX2Query);
			osLib_addFunctionInternal(kLibraryName, "CEX2Open", CEX2Open);
			osLib_addFunctionInternal(kLibraryName, "CEX2Submit", CEX2Submit);
			osLib_addFunctionInternal(kLibraryName, "CEX2Poll", CEX2Poll);
			osLib_addFunctionInternal(kLibraryName, "CEX2Cancel", CEX2Cancel);
			osLib_addFunctionInternal(kLibraryName, "CEX2Close", CEX2Close);
			// Packages are activated after Graphic Packs so both systems share the
			// codecave allocator deterministically.
		}

		void RPLUnmapped() override
		{
			// This callback may run while title PPC threads are live. UnloadAll only
			// revokes trusted access; CafeSystem owns its post-thread memory release.
			GetCemodRuntime().UnloadAll();
			Cex2Host::Instance().CloseAll();
		}

		void rpl_entry(uint32, coreinit::RplEntryReason reason) override
		{
			if (reason == coreinit::RplEntryReason::Unloaded)
			{
				GetCemodRuntime().UnloadAll();
				Cex2Host::Instance().CloseAll();
			}
		}
	};

	COSModule* GetModule()
	{
		static CemuExtendModule module;
		return &module;
	}

	void ConfigureCex2HleAccess(ModExecutionContext& context)
	{
		constexpr std::array names{"CEX2Query", "CEX2Open", "CEX2Submit", "CEX2Poll", "CEX2Cancel", "CEX2Close"};
		for (const auto* name : names)
		{
			const auto index = osLib_getFunctionIndex("cemuextend", name);
			if (index >= 0)
				context.AllowHle(static_cast<std::uint16_t>(index));
		}
	}

	CemodRuntime& GetCemodRuntime()
	{
		// Construct the session host first so the runtime is destroyed before it.
		(void)Cex2Host::Instance();
		static CemodRuntime runtime;
		return runtime;
	}

	namespace
	{
		std::mutex s_cemodLock; // the three below
		std::uint64_t s_cemodTitle{};
		std::vector<CemodToRun> s_cemods;
		std::vector<CemodResult> s_cemodResults;

		void Report(const CemodToRun& mod, bool runs, std::string message)
		{
			cemuLog_log(LogType::Force, "cemod: {}: {}", _pathToUtf8(mod.path.filename()), message);
			std::lock_guard lock(s_cemodLock);
			s_cemodResults.push_back({mod.path, runs, std::move(message)});
		}
	} // namespace

	void SelectCemods(std::uint64_t titleId, std::vector<CemodToRun> mods)
	{
		std::string error;
		if (!mods.empty() && !GetCemodRuntime().ReadyForNextTitle(error))
		{
			cemuLog_log(LogType::Force, "cemod: none is started, the last game's are not all gone: {}", error);
			mods.clear();
		}
		std::uint32_t extraMemory = 0;
		for (const auto& mod : mods)
			extraMemory = std::max(extraMemory, mod.extraMemory);
		std::lock_guard lock(s_cemodLock);
		s_cemodTitle = titleId;
		s_cemodResults.clear();
		s_cemods = std::move(mods);
		g_cemodActive = !s_cemods.empty();
		memory_requestExtraMem2(g_cemodActive ? extraMemory : 0);
	}

	void LoadCemods()
	{
		if (!g_cemodActive)
			return;
		auto& runtime = GetCemodRuntime();
		struct Ready
		{
			CemodToRun mod;
			CemodPackage package;
		};
		std::vector<Ready> ready;
		std::uint32_t trustedServices{};
		bool trustedElf = false;
		for (const auto& mod : s_cemods)
		{
			std::string error;
			auto package = CemodPackage::Load(mod.path, s_cemodTitle, error);
			if (!package)
			{
				Report(mod, false, "not started: " + error);
				continue;
			}
			// The answer was for these bytes and these wishes; the file could have been replaced since.
			const auto info = cemod::Describe(*package, s_cemodTitle);
			if (info.digest != mod.digest || info.asks != mod.asks)
			{
				Report(mod, false, "not started: the file changed after you allowed it");
				continue;
			}
			if (package->IsTrustedNative())
				trustedServices |= package->manifest.requestedPermissions;
			trustedElf |= package->IsTrustedNative() && package->manifest.payload.format == CemodPayloadFormat::CemodElf;
			ready.push_back({mod, std::move(*package)});
		}
		std::ranges::stable_sort(ready, {}, [](const Ready& item) { return item.package.manifest.modId; });
		if (trustedElf)
		{
			std::string error;
			if (!runtime.BeginTrustedTitle(s_cemodTitle, error))
			{
				for (const auto& item : ready)
					Report(item.mod, false, "not started: " + error);
				return;
			}
		}
		const ModServicePermissions services{};
		for (auto& item : ready)
		{
			if (runtime.Size() >= CemodRuntime::kMaximumModsPerTitle)
			{
				Report(item.mod, false, fmt::format("not started: a game can have {}", CemodRuntime::kMaximumModsPerTitle));
				continue;
			}
			std::string error;
			// Trusted ELFs share the game's memory, so they are one owner with the wishes of all of them.
			const auto granted = item.package.IsTrustedNative() ? trustedServices : item.package.manifest.requestedPermissions;
			if (runtime.Load(std::move(item.package), granted, kCemodServiceMask, error, &services))
				Report(item.mod, true, "started");
			else
				Report(item.mod, false, "not started: " + error);
		}
		runtime.EventAll(1); // title loaded
	}

	void NotifyApplicationStarts()
	{
		GetCemodRuntime().OnApplicationStarts();
	}

	void TickCemods()
	{
		GetCemodRuntime().TickAll();
	}

	static bool s_cemodsEnded = false;

	void StopCemods()
	{
		auto& runtime = GetCemodRuntime();
		if (runtime.Size() == 0)
		{
			std::string error;
			s_cemodsEnded = runtime.PrepareTitleShutdown(error);
			return;
		}
		coreinit::OSPS5SetCoresPaused(false); // the quick menu's pause: the mods' own end runs on the game's threads
		const auto error = std::make_shared<std::string>();
		const bool ran = coreinit::OSPS5RunOnGuestThread([&runtime, error] { (void)runtime.PrepareTitleShutdown(*error); }, 2000, 5000);
		s_cemodsEnded = ran && runtime.TitleShutdownPrepared();
		if (s_cemodsEnded)
			cemuLog_log(LogType::Force, "cemod: ended");
		else
			cemuLog_log(LogType::Force, "cemod: ended without their own clean-up: {}",
						!ran ? "no thread of the game took it, or it did not come back" : *error);
	}

	void ReleaseCemods()
	{
		auto& runtime = GetCemodRuntime();
		if (!s_cemodsEnded)
			runtime.AbandonAllForTitleShutdown();
		std::string error;
		if (!runtime.MarkTrustedTitleThreadsStopped(error) || !runtime.ReleaseTrustedAfterTitleThreadsStopped(error) ||
			!runtime.ReleaseWupsAfterTitleThreadsStopped(error))
			cemuLog_log(LogType::Force, "cemod: not all of their memory could be given back: {}", error);
		runtime.MarkTitleRplUnloadPending();
	}

	void ForgetCemods()
	{
		GetCemodRuntime().MarkTitleRplUnloadComplete();
		Cex2Host::Instance().CloseAll();
		std::lock_guard lock(s_cemodLock);
		s_cemods.clear();
		g_cemodActive = false;
		memory_requestExtraMem2(0);
	}

	void ReportCemod(std::string_view modId, std::string message)
	{
		cemuLog_log(LogType::Force, "cemod: {}: {}", modId, message);
		std::lock_guard lock(s_cemodLock);
		for (std::size_t i = 0; i < s_cemods.size(); i++)
			if (s_cemods[i].modId == modId)
			{
				std::erase_if(s_cemodResults, [&](const CemodResult& r) { return r.path == s_cemods[i].path; });
				s_cemodResults.push_back({s_cemods[i].path, false, std::move(message)});
				return;
			}
	}

	std::vector<CemodResult> CemodResults()
	{
		std::lock_guard lock(s_cemodLock);
		return s_cemodResults;
	}
} // namespace cemuextend_hle
