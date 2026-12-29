// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - save states: the file, the memory, and the order in which everything else is written and read.
#include "Cafe/SaveState/SaveState.h"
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
		constexpr uint32 kVersion = 1; // any change of what a part holds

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

		std::mutex s_lock; // one at a time
		std::atomic_bool s_holdNext{false};
		std::atomic_bool s_titleWaits{false};

		// ---- memory ----

		// The memory goes in pieces of 64 blocks of 64 KiB. A piece says which of its blocks are not empty, and has those.
		constexpr uint32 kBlock = 64 * 1024;
		constexpr uint32 kPiece = 64 * kBlock;

		struct PieceHeader
		{
			uint32 address;
			uint32 size; // compressed; 0: all empty
			uint64 blocks;
		};

		bool IsInState(const MMURange* range)
		{
			switch (range->areaId)
			{
			case MMU_MEM_AREA_ID::IOSU_PRIVATE: // the system services' own
			case MMU_MEM_AREA_ID::RPLLOADER:	// the loader's workspace
			case MMU_MEM_AREA_ID::SHAREDDATA:	// fonts, the same in every run
				return false;
			default:
				return range->isMapped();
			}
		}

		std::vector<std::pair<uint32, uint32>> MemoryRanges()
		{
			std::vector<std::pair<uint32, uint32>> ranges;
			for (const MMURange* range : memory_getMMURanges())
				if (IsInState(range))
					ranges.emplace_back(range->getBase(), range->getSize());
			std::ranges::sort(ranges);
			return ranges;
		}

		uint32 PieceBytes(const std::pair<uint32, uint32>& range, uint32 offset)
		{
			return std::min(kPiece, range.second - offset);
		}

		std::vector<uint8> CollectMemory()
		{
			struct Piece
			{
				PieceHeader header;
				uint32 bytes;
				std::vector<uint8> data;
			};
			std::vector<Piece> pieces;
			for (const auto& range : MemoryRanges())
				for (uint32 offset = 0; offset < range.second; offset += kPiece)
					pieces.push_back({{range.first + offset, 0, 0}, PieceBytes(range, offset), {}});
			PS5StateOnAllCores(pieces.size(), [&](size_t i) {
				Piece& piece = pieces[i];
				const uint8* const memory = memory_base + piece.header.address;
				static thread_local std::vector<uint8> full;
				full.clear();
				for (uint32 offset = 0; offset < piece.bytes; offset += kBlock)
				{
					const uint32 size = std::min(kBlock, piece.bytes - offset);
					const uint8* const block = memory + offset;
					if (block[0] == 0 && memcmp(block, block + 1, size - 1) == 0)
						continue;
					piece.header.blocks |= 1ull << (offset / kBlock);
					full.insert(full.end(), block, block + size);
				}
				if (full.empty())
					return;
				piece.data.resize(ZSTD_compressBound(full.size()));
				const size_t size = ZSTD_compress(piece.data.data(), piece.data.size(), full.data(), full.size(), 1);
				cemu_assert(!ZSTD_isError(size));
				piece.data.resize(size);
				piece.data.shrink_to_fit();
				piece.header.size = static_cast<uint32>(size);
			});
			size_t total = 0;
			for (const Piece& piece : pieces)
				total += piece.data.empty() ? 0 : sizeof(PieceHeader) + piece.data.size();
			std::vector<uint8> out;
			out.reserve(total);
			for (Piece& piece : pieces)
			{
				if (piece.data.empty())
					continue;
				const uint8* const header = reinterpret_cast<const uint8*>(&piece.header);
				out.insert(out.end(), header, header + sizeof(PieceHeader));
				out.insert(out.end(), piece.data.begin(), piece.data.end());
				std::vector<uint8>().swap(piece.data);
			}
			return out;
		}

		struct MemoryPieces
		{
			struct Piece
			{
				uint32 bytes; // of guest memory
				uint64 blocks = 0;
				std::span<const uint8> data;
			};
			std::map<uint32, Piece> pieces; // every piece of the memory, also those that are empty in the state
		};

		// the state's memory, checked against this run's: nothing is written yet
		bool ReadMemory(std::span<const uint8> data, MemoryPieces& memory)
		{
			for (const auto& range : MemoryRanges())
				for (uint32 offset = 0; offset < range.second; offset += kPiece)
					memory.pieces[range.first + offset].bytes = PieceBytes(range, offset);
			while (!data.empty())
			{
				PieceHeader header;
				if (data.size() < sizeof(header))
					return false;
				memcpy(&header, data.data(), sizeof(header));
				data = data.subspan(sizeof(header));
				const auto it = memory.pieces.find(header.address);
				if (it == memory.pieces.end() || header.size > data.size())
					return false;
				MemoryPieces::Piece& piece = it->second;
				size_t full = 0;
				for (uint32 offset = 0; offset < piece.bytes; offset += kBlock)
					if (header.blocks >> (offset / kBlock) & 1)
						full += std::min(kBlock, piece.bytes - offset);
				if (ZSTD_getFrameContentSize(data.data(), header.size) != full)
					return false;
				piece.blocks = header.blocks;
				piece.data = data.first(header.size);
				data = data.subspan(header.size);
			}
			return true;
		}

		// Only what is different is written, and code that is different is translated again.
		void WriteMemory(const MemoryPieces& memory)
		{
			std::vector<std::pair<uint32, const MemoryPieces::Piece*>> pieces;
			for (const auto& [address, piece] : memory.pieces)
				pieces.emplace_back(address, &piece);
			std::mutex codeLock;
			std::vector<uint32> changedCode;
			PS5StateOnAllCores(pieces.size(), [&](size_t i) {
				const auto& [address, piece] = pieces[i];
				static thread_local std::vector<uint8> full(kPiece);
				if (!piece->data.empty())
				{
					const size_t size = ZSTD_decompress(full.data(), full.size(), piece->data.data(), piece->data.size());
					cemu_assert(!ZSTD_isError(size));
				}
				const uint8* source = full.data();
				for (uint32 offset = 0; offset < piece->bytes; offset += kBlock)
				{
					const uint32 size = std::min(kBlock, piece->bytes - offset);
					uint8* const block = memory_base + address + offset;
					if (piece->blocks >> (offset / kBlock) & 1)
					{
						const bool same = memcmp(block, source, size) == 0;
						if (!same)
							memcpy(block, source, size);
						source += size;
						if (same)
							continue;
					}
					else
					{
						if (block[0] == 0 && memcmp(block, block + 1, size - 1) == 0)
							continue;
						memset(block, 0, size);
					}
					if (address + offset < MEMORY_CODEAREA_ADDR + MEMORY_CODEAREA_SIZE)
					{
						std::lock_guard lock(codeLock);
						changedCode.push_back(address + offset);
					}
				}
			});
			for (const uint32 address : changedCode)
				PPCRecompiler_invalidateRange(address, address + kBlock);
		}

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

			auto ranges = MemoryRanges();
			const auto rangesHere = ranges;
			s.Vector(ranges);
			if (ranges != rangesHere)
				return s.Fail("the game has another amount of memory in it");

			auto packs = GraphicPack2::ps5DescribeActive(); // they change the game's code and the size of what it draws
			const auto packsHere = packs;
			uint32 packCount = packs.size();
			s.Pod(packCount);
			if (packCount != packsHere.size())
				return s.Fail("other Community Patches were on");
			for (std::string& pack : packs)
				s.String(pack);
			if (packs != packsHere)
				return s.Fail("other Community Patches were on");

			RPLLoader_ps5Fit(s);
			if (!s.Why().empty())
				return;
			iosu::kernel::PS5HandlesState(s);
			coreinit::OSPS5FSMountsState(s);
			iosu::fsa::PS5State(s);
		}

		// What FitPart has opened and mounted for a state: it is the title's from now on, or it is given back.
		void FitUse(bool use)
		{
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

		// The version of Cemu PS5 as far as a state sees it: where its library functions are (FitPart compares them one by one).
		uint32 BuildMark()
		{
			static const uint32 mark = [] {
				const auto layout = osLib_ps5FunctionLayout();
				uint32 crc = 0;
				for (const auto& [name, offset] : layout)
				{
					crc = crc32_calc(crc, &name, sizeof(name));
					crc = crc32_calc(crc, &offset, sizeof(offset));
				}
				return crc;
			}();
			return mark;
		}

		void InfoPart(PS5StateStream& s, Info& info)
		{
			uint32 build = BuildMark();
			s.Pod(build);
			info.thisBuild = build == BuildMark();
			s.Pod(info.time);
			s.Pod(info.width);
			s.Pod(info.height);
			s.Vector(info.picture);
			if (info.width < 0 || info.height < 0 || info.width > 4096 || info.height > 4096 || info.picture.size() != static_cast<size_t>(info.width) * info.height * 3)
				s.Fail("its picture is damaged");
		}

		bool WriteAll(const Storage& storage, const std::string& path, int file, uint64& offset, const void* data, uint64 size)
		{
			for (const uint8* bytes = static_cast<const uint8*>(data); size != 0;)
			{
				const size_t step = std::min<uint64>(size, 16 * 1024 * 1024);
				if (!(storage.write ? storage.write(path.c_str(), file, offset, bytes, step) : pwrite(file, bytes, step, static_cast<off_t>(offset)) == static_cast<ssize_t>(step)))
					return false;
				offset += step;
				bytes += step;
				size -= step;
			}
			return true;
		}

		uint64 MsSince(std::chrono::steady_clock::time_point start)
		{
			return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - start).count();
		}
	} // namespace

	std::string Save(const fs::path& path, uint32 patienceMs, Info info, const Storage& storage)
	{
		std::lock_guard lock(s_lock);
		const auto start = std::chrono::steady_clock::now();
		std::map<Part, std::vector<uint8>> parts;
		uint64 stoppedAfter, heldFor;
		uint32 tries;
		std::string waits, why;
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
			parts[Part::Memory] = CollectMemory();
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
		{
			PS5StateStream s;
			InfoPart(s, info);
			parts[Part::Info] = std::move(s.Data());
		}
		uint64 total = sizeof(FileHeader);
		for (const Part part : kParts)
			total += sizeof(PartHeader) + parts[part].size();

		const auto fail = [](std::string words) {
			cemuLog_log(LogType::Force, "Save state: none made: {}", words);
			return words;
		};
		std::error_code ec;
		fs::create_directories(path.parent_path(), ec);
		// the old state stays until the new one is complete, so there must be room for both
		constexpr uint64 kLeaveFree = 64 * 1024 * 1024;
		if (uint64 free = 0; storage.free && storage.free(path.parent_path(), free) && free < total + kLeaveFree)
			return fail(fmt::format("there is not enough free space: it needs {} MB, and {} MB are free", (total + kLeaveFree) / 1000000 + 1, free / 1000000));
		fs::path temporary = path;
		temporary += ".new";
		const std::string temporaryPath = _pathToUtf8(temporary);
		const auto writeStart = std::chrono::steady_clock::now();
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
		if (written)
		{
			if (storage.replace)
				written = storage.replace(temporary, path);
			else
			{
				fs::rename(temporary, path, ec);
				written = !ec;
			}
		}
		if (!written)
		{
			fs::remove(temporary, ec);
			return fail("the file could not be written");
		}
		cemuLog_log(LogType::Force, "Save state: {:.1f} MiB written in {} ms", total / 1048576.0, MsSince(writeStart));
		cemuLog_log(LogType::Force, "Save state: made, {:.1f} MiB ({:.1f} of them pictures), the game stood still for {} ms (stopped after {} ms, try {}), {} ms in all",
					total / 1048576.0, parts[Part::Pictures].size() / 1048576.0, heldFor, stoppedAfter, tries, MsSince(start));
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
		const uint64 readAfter = MsSince(start);

		Stopped stopped(patienceMs);
		if (!stopped.Why().empty())
			return refuse(stopped.Why());
		PS5StateStream fit(parts[Part::Fit]);
		FitPart(fit);
		if (fit.Why().empty())
			fit.End();
		MemoryPieces memory;
		if (fit.Why().empty() && !ReadMemory(parts[Part::Memory], memory))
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
		WriteMemory(memory);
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
		if (header.version != kVersion || file->readData(&part, sizeof(part)) != sizeof(part) || part.part != Part::Info || part.size > 64 * 1024 * 1024)
			return info; // from another version: it is there, and cannot be loaded
		std::vector<uint8> data(part.size);
		if (file->readData(data.data(), static_cast<sint32>(data.size())) != data.size() || crc32_calc(data.data(), data.size()) != part.crc)
			return info;
		PS5StateStream s(data);
		InfoPart(s, info);
		if (!s.Why().empty())
			return Info{.size = info.size};
		return info;
	}

	void HoldNextTitle()
	{
		s_titleWaits = false;
		s_holdNext = true;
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
