// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - save states: the file, the memory, and the order in which everything else is written and read.
#include "Cafe/SaveState/SaveState.h"
#include "Cafe/SaveState/StateMemory.h"
#include "Cafe/SaveState/StateStream.h"

#include "Cafe/CafeSystem.h"
#include "Cafe/GraphicPack/GraphicPack2.h"
#include "Cafe/HW/Espresso/PPCState.h"
#include "Cafe/HW/Espresso/Recompiler/PPCRecompiler.h"
#include "Cafe/HW/Latte/Core/Latte.h"
#include "Cafe/HW/Latte/Core/LatteSaveState.h"
#include "Cafe/HW/MMU/MMU.h"
#include "Cafe/OS/libs/cemuextend/CemodActive.h"
#include "Cafe/OS/libs/coreinit/coreinit_Alarm.h"
#include "Cafe/OS/libs/coreinit/coreinit_Thread.h"
#include "Cafe/OS/libs/snd_user/snd_user.h"
#include "Common/CafeStaticVar.h"
#include "Common/FileStream.h"
#include "util/crypto/crc32.h"

#include <fcntl.h>
#include <unistd.h>
#include <zstd.h>

// each library's own part (declared here: nobody else calls them)
std::vector<std::pair<uint32, uint64>> osLib_ps5FunctionLayout();
void osLib_ps5RenumberFunctions(const std::vector<HLEIDX>& newNumbers);
std::vector<uint64> PPCInterpreter_ps5GetHleTable();
std::vector<HLEIDX> PPCInterpreter_ps5SetHleTable(const std::vector<uint64>& saved);
void PPCTimer_ps5State(PS5StateStream& s);
void RPLLoader_ps5Fit(PS5StateStream& s);
void RPLLoader_ps5TakeLibraries();
void RPLLoader_ps5State(PS5StateStream& s);
void OSPS5InitState(PS5StateStream& s);
void OSPS5SharedDataState(PS5StateStream& s);
namespace coreinit
{
	std::vector<std::thread::native_handle_type>& OSGetSchedulerThreads();
	void OSPS5AlarmState(PS5StateStream& s);
	void OSPS5DimState(PS5StateStream& s);
	void OSPS5DynLoadState(PS5StateStream& s);
	void OSPS5ForegroundState(PS5StateStream& s);
	void OSPS5FSMountsState(PS5StateStream& s);
	void OSPS5FSMountsUse(bool use);
	void OSPS5FSState(PS5StateStream& s);
	void OSPS5GHSState(PS5StateStream& s);
	void OSPS5IPCState(PS5StateStream& s);
	std::string OSPS5DescribeIPC();
	bool OSPS5IPCPending();
	void OSPS5LockedCacheState(PS5StateStream& s);
	void OSPS5MemState(PS5StateStream& s);
	void OSPS5MiscState(PS5StateStream& s);
	bool OSPS5ScreenInUse();
	void OSPS5ScreenState(PS5StateStream& s);
	void OSPS5SysHeapState(PS5StateStream& s);
	void OSPS5OverlayArenaState(PS5StateStream& s);
	bool OSPS5VirtMemoryInUse();
} // namespace coreinit
namespace GX2
{
	void GX2PS5State(PS5StateStream& s);
	bool GX2TilingAperturePS5InUse();
} // namespace GX2
namespace snd_core
{
	void PS5State(PS5StateStream& s);
} // namespace snd_core
#define PS5_STATE(space)                  \
	namespace space                       \
	{                                     \
		void PS5State(PS5StateStream& s); \
	}
#define PS5_IN_USE(space) \
	namespace space       \
	{                     \
		bool PS5InUse();  \
	}
PS5_STATE(dmae)
PS5_STATE(iosu::fpd)
PS5_STATE(iosu::mcp)
PS5_STATE(mic)
PS5_STATE(nfc)
PS5_STATE(nlibcurl)
PS5_STATE(nn::act)
PS5_STATE(nn::boss)
PS5_STATE(nn::erreula)
PS5_STATE(nn::fp)
PS5_STATE(nn::ndm)
PS5_STATE(nn::nfp)
PS5_STATE(nn::olv)
PS5_STATE(nn::sl::quickstart)
PS5_STATE(nn::temp)
PS5_STATE(nn::uds)
PS5_STATE(nsyshid)
PS5_STATE(nsyskbd)
PS5_STATE(nsysnet)
PS5_STATE(ntag)
PS5_STATE(padscore)
PS5_STATE(proc_ui)
PS5_STATE(swkbd)
PS5_STATE(sysapp)
PS5_STATE(vpad)
PS5_STATE(zlib)
PS5_IN_USE(camera)
PS5_IN_USE(H264)
PS5_IN_USE(nfc)
PS5_IN_USE(nlibcurl)
PS5_IN_USE(nn::nfp)
PS5_IN_USE(nsyshid)
PS5_IN_USE(nsysnet)
PS5_IN_USE(zlib)
#undef PS5_STATE
#undef PS5_IN_USE
namespace iosu::fpd
{
	bool PS5IsOnline();
} // namespace iosu::fpd
namespace nn::idbe
{
	bool PS5Works();
} // namespace nn::idbe
namespace TCL
{
	void PS5State(PS5StateStream& s);
	bool PS5RingIsEmpty();
} // namespace TCL
namespace iosu
{
	namespace fsa
	{
		void PS5State(PS5StateStream& s);
		void PS5StateUse(bool use);
	} // namespace fsa
	namespace kernel
	{
		void PS5HandlesState(PS5StateStream& s);
		void PS5HandlesUse(bool use);
	} // namespace kernel
} // namespace iosu

namespace SaveState
{
	void KeyboardsPS5State(PS5StateStream& s);
	void LibraryCallsPS5State(PS5StateStream& s);

	namespace
	{
		constexpr char kMagic[8] = {'C', 'P', 'S', '5', 'S', 'T', 'A', 'T'};
		constexpr uint32 kVersion = 2; // any change of what a part holds

		enum class Part : uint32
		{
			Fit = 1,	  // what must be the same in the run that loads it
			Hle = 2,	  // the numbers of the library functions
			Memory = 3,	  // the guest's memory
			Libraries = 4, // the libraries' variables
			Threads = 5,  // clock, alarms, threads
			Pictures = 7, // what the GPU has drawn
			Loaded = 6,	  // where the memory of the loaded libraries is
			Info = 8,	  // what a list of states shows: the first in the file
		};
		constexpr Part kParts[] = {Part::Info, Part::Fit, Part::Loaded, Part::Hle, Part::Memory, Part::Libraries, Part::Pictures, Part::Threads};

		struct FileHeader
		{
			char magic[8];
			uint32 version;
			uint32 parts;
		};

		struct PartHeader
		{
			Part part;
			uint32 crc;
			uint64 size;
		};

		constexpr char kOtherPatches[] = "other Community Patches were on";

		std::mutex s_lock; // one at a time
		std::atomic_bool s_holdNext{false};
		std::atomic_bool s_titleWaits{false};
		bool s_overlayMapped = false; // by FitPart, for the state it looks at

		// ---- the other parts ----

		void FitPart(PS5StateStream& s)
		{
			uint64 titleId = CafeSystem::GetForegroundTitleId();
			uint32 title[] = {CafeSystem::GetForegroundTitleVersion(), CafeSystem::GetRPXHashBase(), CafeSystem::GetRPXHashUpdated()};
			const auto titleIdHere = titleId;
			const auto titleHere = std::to_array(title);
			s.Pod(titleId);
			s.Pod(title);
			if (titleId != titleIdHere || std::to_array(title) != titleHere)
				return s.Fail("it is from another game or another update of it");

			auto layout = osLib_ps5FunctionLayout();
			const std::map<uint32, uint64> layoutHere(layout.begin(), layout.end());
			s.Vector(layout);
			for (const auto& [name, offset] : layout)
				if (const auto it = layoutHere.find(name); it != layoutHere.end() && it->second != offset)
					return s.Fail("it is from another version of Cemu PS5");

			uint32 cores = coreinit::OSGetSchedulerThreads().size();
			const uint32 coresHere = cores;
			s.Pod(cores);
			if (cores != coresHere)
				return s.Fail("it was made with another CPU mode");

			// The overlay arena is memory a game asks for while it runs (OSEnableOverlayArena). One that starts from a state has
			// not done so yet: it gets it below, when everything else fits. One that has it already keeps it, empty.
			auto ranges = MemoryRanges();
			auto rangesHere = ranges;
			s.Vector(ranges);
			const std::pair<uint32, uint32> overlay{mmuRange_OVERLAY_AREA.getBase(), mmuRange_OVERLAY_AREA.getSize()};
			const bool overlayInState = std::ranges::find(ranges, overlay) != ranges.end();
			std::erase(ranges, overlay);
			std::erase(rangesHere, overlay);
			if (ranges != rangesHere)
				return s.Fail("the game has another amount of memory in it");

			auto packs = GraphicPack2::ps5DescribeActive(); // they change the game's code and the size of what it draws
			const auto packsHere = packs;
			uint32 packCount = packs.size();
			s.Pod(packCount);
			if (packCount != packsHere.size())
				return s.Fail(kOtherPatches);
			for (std::string& pack : packs)
				s.String(pack);
			if (packs != packsHere)
				return s.Fail(kOtherPatches);

			RPLLoader_ps5Fit(s);
			if (!s.Why().empty())
				return;
			iosu::kernel::PS5HandlesState(s);
			coreinit::OSPS5FSMountsState(s);
			iosu::fsa::PS5State(s);
			if (s.Loading() && s.Why().empty() && overlayInState && !mmuRange_OVERLAY_AREA.isMapped())
			{
				memory_enableOverlayArena();
				s_overlayMapped = mmuRange_OVERLAY_AREA.isMapped();
				if (!s_overlayMapped)
					s.Fail("there is not enough memory for what the game had in it");
			}
		}

		// What FitPart has opened and mounted for a state: it is the title's from now on, or it is given back.
		void FitUse(bool use)
		{
			if (std::exchange(s_overlayMapped, false) && !use)
				mmuRange_OVERLAY_AREA.unmapMem();
			iosu::fsa::PS5StateUse(use);
			coreinit::OSPS5FSMountsUse(use);
			iosu::kernel::PS5HandlesUse(use);
		}

		// The same libraries as in the state, with their memory where it was. They hold pointers into it.
		void LoadedPart(PS5StateStream& s)
		{
			auto blocks = CafeStaticData::PS5GetBlocks();
			s.Vector(blocks);
			if (!s.Loading())
				return;
			coreinit::g_ps5AlarmsFromState = true;
			RPLLoader_ps5TakeLibraries();
			coreinit::g_ps5AlarmsFromState = false;
			CafeStaticData::PS5SetBlocks(blocks);
		}

		void HlePart(PS5StateStream& s)
		{
			std::vector<uint64> table = PPCInterpreter_ps5GetHleTable();
			s.Vector(table);
			if (!s.Loading())
				return;
			const std::vector<HLEIDX> newNumbers = PPCInterpreter_ps5SetHleTable(table);
			if (newNumbers.empty())
				return;
			osLib_ps5RenumberFunctions(newNumbers);
			PPCRecompiler_invalidateRange(0, MEMORY_CODEAREA_ADDR + MEMORY_CODEAREA_SIZE); // translated calls have the functions in them
		}

		void LibrariesPart(PS5StateStream& s)
		{
			RPLLoader_ps5State(s);
			OSPS5InitState(s);
			OSPS5SharedDataState(s);
			coreinit::OSPS5MemState(s);
			coreinit::OSPS5SysHeapState(s);
			coreinit::OSPS5DynLoadState(s);
			coreinit::OSPS5GHSState(s);
			coreinit::OSPS5LockedCacheState(s);
			coreinit::OSPS5ForegroundState(s);
			coreinit::OSPS5DimState(s);
			coreinit::OSPS5MiscState(s);
			coreinit::OSPS5OverlayArenaState(s);
			coreinit::OSPS5FSState(s);
			coreinit::OSPS5IPCState(s);
			snd_core::PS5State(s);
			snd_user::PS5State(s);
			for (const auto library : {vpad::PS5State, padscore::PS5State, proc_ui::PS5State, sysapp::PS5State, dmae::PS5State, zlib::PS5State,
									   mic::PS5State, nsyskbd::PS5State, swkbd::PS5State, nn::erreula::PS5State, KeyboardsPS5State, LibraryCallsPS5State,
									   nsyshid::PS5State, nfc::PS5State, ntag::PS5State, nn::nfp::PS5State,
									   nsysnet::PS5State, nlibcurl::PS5State, iosu::mcp::PS5State, iosu::fpd::PS5State, nn::fp::PS5State,
									   nn::act::PS5State, nn::boss::PS5State, nn::ndm::PS5State, nn::olv::PS5State, nn::sl::quickstart::PS5State,
									   nn::temp::PS5State, nn::uds::PS5State})
				library(s);
			coreinit::OSPS5ScreenState(s);
			TCL::PS5State(s);
			GX2::GX2PS5State(s);
			LatteSaveState::State(s); // last: the GPU goes on with it
		}

		// On the GPU thread, which has done everything it was given
		void PicturesPart(PS5StateStream& s)
		{
			if (LatteGPUState.gx2InitCalled != 0)
				cemu_assert(LatteThread_ps5Run([&s] { LatteSaveState::Pictures(s); }, std::chrono::seconds(60), false)); // (it rests: at once)
		}

		bool ShowsPicture()
		{
			return LatteGPUState.gx2InitCalled != 0 || coreinit::OSPS5ScreenInUse();
		}

		void ThreadsPart(PS5StateStream& s)
		{
			PPCTimer_ps5State(s);
			coreinit::OSPS5AlarmState(s);
			coreinit::OSPS5ThreadState(s);
		}

		// what no waiting helps against
		std::string Unsupported()
		{
			if (g_cemodActive)
				return "a .cemod mod is in use";
			if (coreinit::OSPS5VirtMemoryInUse())
				return "the game maps memory itself";
			if (H264::PS5InUse())
				return "the game plays a video";
			if (nsysnet::PS5InUse() || nlibcurl::PS5InUse() || iosu::fpd::PS5IsOnline())
				return "the game is connected to the network";
			if (camera::PS5InUse())
				return "the game uses the camera";
			if (nsyshid::PS5InUse())
				return "a figure portal is connected";
			return {};
		}

		// Stops the title where each of its threads can be described, and holds it there: the scheduler lock is held then.
		// Empty: it is. While one cannot be, the title goes on for a moment.
		class Stopped
		{
		  public:
			explicit Stopped(uint32 patienceMs)
			{
				m_wasPaused = CafeSystem::IsTitlePaused();
				m_why = Stop(std::chrono::steady_clock::now() + std::chrono::milliseconds(patienceMs));
				m_held = m_why.empty();
				if (!m_held && !m_wasPaused)
					CafeSystem::ResumeTitle();
			}
			~Stopped()
			{
				if (!m_held)
					return;
				__OSUnlockScheduler();
				if (!m_wasPaused)
					CafeSystem::ResumeTitle();
			}
			const std::string& Why() const { return m_why; }
			uint32 Tries() const { return m_tries; }

		  private:
			// with the lock: what a moment more helps against
			static std::string NotYet()
			{
				if (coreinit::OSPS5IPCPending())
					return "a request to the system is not answered yet";
				if (GX2::GX2TilingAperturePS5InUse())
					return "the game has a texture open";
				if (zlib::PS5InUse())
					return "the game is packing something";
				if (nn::nfp::PS5InUse() || nfc::PS5InUse())
					return "a figure or a tag is on the GamePad";
				if (nn::idbe::PS5Works())
					return "a request to the system is not answered yet";
				return coreinit::OSPS5UndescribedWait();
			}

			// without the lock, for the GPU wakes threads: the cores stand still, so these only become ready to run
			static std::string RestGPU()
			{
				std::string why = "the GPU waits for the game";
				LatteThread_ps5Run([&why] { why = LatteSaveState::Rest(); }, std::chrono::milliseconds(100), true);
				return why;
			}

			// with the lock when it returns true; the cores stop where a thread's time slice ends, after about a millisecond
			static bool Hold(std::chrono::steady_clock::time_point end)
			{
				while (!coreinit::OSPS5HoldStopped())
				{
					if (std::chrono::steady_clock::now() >= end || !CafeSystem::IsTitlePaused())
						return false;
					std::this_thread::sleep_for(std::chrono::microseconds(200));
				}
				return true;
			}

			// empty, with the lock; or why not, without it
			std::string Stop(std::chrono::steady_clock::time_point end)
			{
				if (!CafeSystem::IsTitleRunning())
					return "no game is running";
				if (!m_wasPaused)
					CafeSystem::PauseTitle();
				std::string why;
				while (true)
				{
					if (!Hold(end))
						return why.empty() ? "the game's threads do not stop" : why;
					why = Unsupported();
					const bool never = !why.empty();
					if (!never)
						why = NotYet();
					if (why.empty() && ShowsPicture())
					{
						__OSUnlockScheduler();
						why = RestGPU();
						if (!Hold(end))
							return why.empty() ? "the game's threads do not stop" : why;
						if (why.empty())
							why = NotYet();
					}
					if (why.empty())
						return {};
					__OSUnlockScheduler();
					if (never || std::chrono::steady_clock::now() >= end)
						return why;
					CafeSystem::ResumeTitle();
					std::this_thread::sleep_for(std::chrono::milliseconds(1));
					if (!CafeSystem::PauseTitle())
						return "the game has ended";
					m_tries++;
				}
			}

			std::string m_why;
			bool m_wasPaused = false;
			bool m_held = false;
			uint32 m_tries = 1;
		};

		uint32 s_buildMark = 0; // SetBuild

		void InfoPart(PS5StateStream& s, Info& info)
		{
			uint32 build = s_buildMark;
			s.Pod(build);
			info.thisBuild = build == s_buildMark;
			s.Pod(info.time);
			s.Pod(info.width);
			s.Pod(info.height);
			s.Vector(info.picture);
			if (info.width < 0 || info.height < 0 || info.width > 4096 || info.height > 4096 || info.picture.size() != static_cast<size_t>(info.width) * info.height * 3)
				s.Fail("its picture is damaged");
			s.Vector(info.packs);
			const auto list = [&s](auto& values, const auto& one) {
				uint32 count = values.size();
				s.Pod(count);
				for (uint32 i = 0; i < count && s.Why().empty(); i++)
				{
					if (s.Loading())
						values.emplace_back();
					one(values[i]);
				}
			};
			list(info.patchesFit, [&s](std::string& text) { s.String(text); });
			list(info.patches, [&](GraphicPack2::ps5Choice& patch) {
				s.String(patch.path);
				list(patch.presets, [&s](std::pair<std::string, std::string>& preset) {
					s.String(preset.first);
					s.String(preset.second);
				});
			});
		}

		// every state in a folder; false: one of them cannot be read, so what it needs is not known
		bool ForEachState(const fs::path& folder, const std::function<void(const fs::path&, const Info&)>& with)
		{
			std::error_code ec;
			bool all = true;
			for (const auto& entry : fs::directory_iterator(folder, ec))
			{
				const std::string extension = _pathToUtf8(entry.path().extension());
				if (!entry.is_regular_file(ec) || extension == ".pack" || extension == ".new")
					continue;
				const auto info = Describe(entry.path());
				if (!info)
					continue; // no state
				if (!info->known)
					all = false;
				else
					with(entry.path(), *info);
			}
			return all && !ec;
		}

		// The packs that no state names any more
		void Tidy(const fs::path& folder)
		{
			std::set<uint32> named;
			if (!ForEachState(folder, [&](const fs::path&, const Info& info) {
					for (const PackName& pack : info.packs)
						named.insert(pack.number);
				}))
				return;
			std::vector<fs::path> gone;
			std::error_code ec;
			for (const auto& entry : fs::directory_iterator(folder, ec))
			{
				const std::string name = _pathToUtf8(entry.path().filename());
				uint32 number = 0;
				if (std::sscanf(name.c_str(), "shared%u.pack", &number) == 1 && (name.ends_with(".new") || !named.contains(number)))
					gone.push_back(entry.path());
			}
			for (const fs::path& path : gone)
				fs::remove(path, ec);
		}

		uint64 MsSince(std::chrono::steady_clock::time_point start)
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
		}
	} // namespace

	void SetBuild(std::string_view identity)
	{
		s_buildMark = crc32_calc(identity.data(), identity.size());
	}

	std::string Save(const fs::path& path, uint32 patienceMs, Info info, const Storage& storage)
	{
		std::lock_guard lock(s_lock);
		const auto start = std::chrono::steady_clock::now();
		std::map<Part, std::vector<uint8>> parts;
		uint64 stoppedAfter, heldFor;
		uint32 tries;
		std::string waits, why;
		std::vector<PackName> othersPacks, ownPacks;
		const fs::path folder = path.parent_path();
		ForEachState(folder, [&](const fs::path& state, const Info& there) {
			auto& packs = state.filename() == path.filename() ? ownPacks : othersPacks;
			packs.insert(packs.end(), there.packs.begin(), there.packs.end());
		});
		MemorySaver memory(folder, othersPacks, ownPacks);
		{
			Stopped stopped(patienceMs);
			if (!stopped.Why().empty())
			{
				cemuLog_log(LogType::Force, "Save state: none made: {} (after {} ms, {} tries; requests: {})", stopped.Why(), MsSince(start), stopped.Tries(), coreinit::OSPS5DescribeIPC());
				return stopped.Why();
			}
			stoppedAfter = MsSince(start);
			tries = stopped.Tries();
			waits = coreinit::OSPS5DescribeWaits();
			const auto collect = [&](Part part, void (*write)(PS5StateStream&)) {
				PS5StateStream s;
				write(s);
				parts[part] = std::move(s.Data());
				if (why.empty())
					why = s.Why();
			};
			collect(Part::Fit, FitPart);
			collect(Part::Loaded, LoadedPart);
			collect(Part::Hle, HlePart);
			PS5StateStream pieces;
			memory.Collect(pieces);
			parts[Part::Memory] = std::move(pieces.Data());
			info.patchesFit = GraphicPack2::ps5DescribeActive();
			info.patches = GraphicPack2::ps5ActiveChoices();
			collect(Part::Libraries, LibrariesPart);
			collect(Part::Pictures, PicturesPart);
			collect(Part::Threads, ThreadsPart);
			heldFor = MsSince(start) - stoppedAfter;
		} // the title goes on
		if (!why.empty())
		{
			cemuLog_log(LogType::Force, "Save state: none made: {}", why);
			return why;
		}

		if (!info.time)
			info.time = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::system_clock::now().time_since_epoch()).count();
		info.packs = memory.Packs();
		{
			PS5StateStream s;
			InfoPart(s, info);
			parts[Part::Info] = std::move(s.Data());
		}
		uint64 total = sizeof(FileHeader); // the state's own file
		for (const Part part : kParts)
			total += sizeof(PartHeader) + parts[part].size();

		const auto fail = [](std::string words) {
			cemuLog_log(LogType::Force, "Save state: none made: {}", words);
			return words;
		};
		std::error_code ec;
		fs::create_directories(folder, ec);
		// the old state stays until the new one is complete, so there must be room for both
		constexpr uint64 kLeaveFree = 64 * 1024 * 1024;
		if (uint64 free = 0; storage.free && storage.free(folder, free) && free < total + memory.NewBytes() + kLeaveFree)
			return fail(fmt::format("there is not enough free space: it needs {} MB, and {} MB are free", (total + memory.NewBytes() + kLeaveFree) / 1000000 + 1, free / 1000000));
		fs::path temporary = path;
		temporary += ".new";
		const std::string temporaryPath = _pathToUtf8(temporary);
		const auto writeStart = std::chrono::steady_clock::now();
		if (!memory.Write(storage)) // the pack first: a state never names one that is not there
			return fail("the file could not be written");
		uint64 offset = 0;
		bool written = false;
		if (const int file = open(temporaryPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666); file >= 0)
		{
			FileHeader header{};
			memcpy(header.magic, kMagic, sizeof(kMagic));
			header.version = kVersion;
			header.parts = std::size(kParts);
			written = WriteAll(storage, temporaryPath, file, offset, &header, sizeof(header));
			for (const Part part : kParts)
			{
				const std::vector<uint8>& data = parts[part];
				const PartHeader partHeader{part, crc32_calc(data.data(), data.size()), data.size()};
				written = written && WriteAll(storage, temporaryPath, file, offset, &partHeader, sizeof(partHeader)) && WriteAll(storage, temporaryPath, file, offset, data.data(), data.size());
			}
			written = (close(file) == 0) && written;
		}
		written = written && fs::file_size(temporary, ec) == total && !ec;
		written = written && PutInPlace(storage, temporary, path);
		if (!written)
		{
			fs::remove(temporary, ec);
			Tidy(folder);
			return fail("the file could not be written");
		}
		const uint64 newBytes = total + memory.NewBytes();
		cemuLog_log(LogType::Force, "Save state: {:.1f} MiB written in {} ms", newBytes / 1048576.0, MsSince(writeStart));
		Tidy(folder);
		cemuLog_log(LogType::Force, "Save state: made, {:.1f} MiB new ({:.1f} of them pictures; {:.1f} MiB of the memory were there already), the game stood still for {} ms (stopped after {} ms, try {}), {} ms in all",
					newBytes / 1048576.0, parts[Part::Pictures].size() / 1048576.0, memory.SharedBytes() / 1048576.0, heldFor, stoppedAfter, tries, MsSince(start));
		cemuLog_log(LogType::Force, "Save state: threads: {}", waits);
		return {};
	}

	std::string Load(const fs::path& path, uint32 patienceMs)
	{
		std::lock_guard lock(s_lock);
		const auto start = std::chrono::steady_clock::now();
		const auto refuse = [&](std::string why) {
			cemuLog_log(LogType::Force, "Save state: not loaded: {}", why);
			return why;
		};
		std::vector<uint8> data;
		{
			std::unique_ptr<FileStream> file(FileStream::openFile2(path));
			if (!file)
				return refuse("the file cannot be opened");
			data.resize(file->GetSize());
			for (size_t pos = 0; pos < data.size();)
			{
				const sint32 step = static_cast<sint32>(std::min<size_t>(data.size() - pos, 16 * 1024 * 1024));
				if (file->readData(data.data() + pos, step) != static_cast<uint32>(step))
					return refuse("the file cannot be read");
				pos += step;
			}
		}
		// all of the file is checked before anything of the title is touched
		std::map<Part, std::span<const uint8>> parts;
		{
			std::span<const uint8> rest(data);
			FileHeader header;
			if (rest.size() < sizeof(header))
				return refuse("the file is damaged");
			memcpy(&header, rest.data(), sizeof(header));
			rest = rest.subspan(sizeof(header));
			if (memcmp(header.magic, kMagic, sizeof(kMagic)) != 0)
				return refuse("the file is not a save state");
			if (header.version != kVersion)
				return refuse("it is from another version of Cemu PS5");
			for (uint32 i = 0; i < header.parts; i++)
			{
				PartHeader part;
				if (rest.size() < sizeof(part))
					return refuse("the file is damaged");
				memcpy(&part, rest.data(), sizeof(part));
				rest = rest.subspan(sizeof(part));
				if (part.size > rest.size() || crc32_calc(rest.data(), part.size) != part.crc)
					return refuse("the file is damaged");
				parts[part.part] = rest.first(part.size);
				rest = rest.subspan(part.size);
			}
			for (const Part part : kParts)
				if (!parts.contains(part))
					return refuse("the file is damaged");
		}
		Info info;
		{
			PS5StateStream s(parts[Part::Info]);
			InfoPart(s, info);
			if (!s.Why().empty())
				return refuse("the file is damaged");
		}
		MemoryLoader memory;
		if (std::string why = memory.Read(path.parent_path(), info.packs, parts[Part::Memory]); !why.empty())
			return refuse(std::move(why));
		const uint64 readAfter = MsSince(start);

		Stopped stopped(patienceMs);
		if (!stopped.Why().empty())
			return refuse(stopped.Why());
		PS5StateStream fit(parts[Part::Fit]);
		FitPart(fit);
		if (fit.Why().empty())
			fit.End();
		if (fit.Why().empty() && !memory.Fits())
			fit.Fail("the file is damaged");
		FitUse(fit.Why().empty());
		if (!fit.Why().empty())
			return refuse(fit.Why());

		// from here on the title is the state's
		if (LatteGPUState.gx2InitCalled != 0)
			cemu_assert(LatteThread_ps5Run([] { LatteSaveState::Forget(); }, std::chrono::seconds(60), false)); // (it rests: at once)
		const auto apply = [&](Part part, void (*read)(PS5StateStream&)) {
			PS5StateStream s(parts[part]);
			read(s);
			s.End();
			if (!s.Why().empty())
			{
				cemuLog_log(LogType::Force, "Save state: part {}: {}", static_cast<uint32>(part), s.Why());
				cemu_assert(false); // its checksum was right: this build wrote what it cannot read
			}
		};
		apply(Part::Loaded, LoadedPart);
		apply(Part::Hle, HlePart);
		memory.Write();
		apply(Part::Libraries, LibrariesPart);
		apply(Part::Pictures, PicturesPart);
		apply(Part::Threads, ThreadsPart);
		s_titleWaits = false;
		cemuLog_log(LogType::Force, "Save state: loaded in {} ms ({} ms to read it)", MsSince(start), readAfter);
		return {};
	}

	std::optional<Info> Describe(const fs::path& path)
	{
		std::unique_ptr<FileStream> file(FileStream::openFile2(path));
		FileHeader header;
		PartHeader part;
		if (!file || file->readData(&header, sizeof(header)) != sizeof(header) || memcmp(header.magic, kMagic, sizeof(kMagic)) != 0)
			return std::nullopt;
		Info info;
		info.size = file->GetSize();
		if (header.version == 1) // it has all of its memory in it
			info.known = true;
		if (header.version != kVersion || file->readData(&part, sizeof(part)) != sizeof(part) || part.part != Part::Info || part.size > 64 * 1024 * 1024)
			return info; // from another version: it is there, and cannot be loaded
		std::vector<uint8> data(part.size);
		if (file->readData(data.data(), static_cast<sint32>(data.size())) != data.size() || crc32_calc(data.data(), data.size()) != part.crc)
			return info;
		PS5StateStream s(data);
		InfoPart(s, info);
		if (!s.Why().empty())
			return Info{.size = info.size};
		info.known = true;
		return info;
	}

	std::string Delete(const fs::path& path)
	{
		std::lock_guard lock(s_lock);
		std::error_code ec;
		if (!fs::remove(path, ec) || ec)
			return "the file could not be deleted";
		Tidy(path.parent_path());
		return {};
	}

	uint64 SpaceOf(const fs::path& folder)
	{
		uint64 space = 0;
		std::error_code ec;
		for (const auto& entry : fs::directory_iterator(folder, ec))
			if (const uint64 size = entry.file_size(ec); !ec)
				space += size;
		return space;
	}

	bool OtherPatches(const Info& info)
	{
		return CafeSystem::IsTitleRunning() && info.patchesFit != GraphicPack2::ps5DescribeActive();
	}

	void HoldNextTitle(bool hold)
	{
		s_titleWaits = false;
		s_holdNext = hold;
	}

	bool TitleWaits()
	{
		return s_titleWaits;
	}

	void TitleStarted()
	{
		if (!s_holdNext.exchange(false))
			return;
		CafeSystem::PauseTitle();
		s_titleWaits = true;
		PPCInterpreter_relinquishTimeslice();
	}
} // namespace SaveState
