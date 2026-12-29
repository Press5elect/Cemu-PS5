// Cemu-PS5: nn_sl: the quick start menu's lists, records and files. Own code, after the public interface headers of wut.
//
// Copyright (C) 2026 Press5elect
#include "Cafe/OS/common/OSCommon.h"
#include "Cafe/SaveState/StateStream.h" // PS5

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
#include "Cafe/OS/libs/nn_sl/nn_sl_PS5.h"
#include "Cafe/OS/libs/coreinit/coreinit_FS.h"
#include "Cafe/OS/libs/coreinit/coreinit_MEM.h"
#include "Cafe/OS/libs/coreinit/coreinit_Time.h"
#include "Cafe/IOSU/PDM/iosu_pdm.h"
#include "Cafe/Account/Account.h"
#include "Cafe/TitleList/TitleList.h"
#include "Cafe/Filesystem/fsc.h"
#include "Cafe/CafeSystem.h"
#include "config/ActiveSettings.h"
#include "config/CemuConfig.h"
#include "Common/StackAllocator.h"
#include "util/helpers/StringHelpers.h"
#include <openssl/sha.h>
#include <pugixml.hpp>
#include <charconv>

namespace coreinit
{
	sint32 FSCloseFile(FSClient_t* fsClient, FSCmdBlock_t* fsCmdBlock, uint32 fileHandle, uint32 errHandling);
	sint32 FSGetStatFile(FSClient_t* fsClient, FSCmdBlock_t* fsCmdBlock, FSFileHandle2 fileHandle, FSStat_t* statOut, uint32 errorMask);
}

namespace nn::sl::quickstart // (nn_sl.cpp has types of the same names)
{
	using Result = uint32;
	constexpr Result OK = 0;
	constexpr bool Failed(Result r) { return (r & 0x80000000) != 0; }

	/* other libraries' errors as nn_sl's own */

	struct ErrorRun // consecutive errors whose results are consecutive too
	{
		sint32 first;
		sint32 count;
		Result result;
		sint32 step;
	};
	constexpr ErrorRun s_fsErrors[] = {{-0x30400, 1, 0xA1860900, 0}, {-0x30043, 4, 0xA1860880, -0x80}, {-0x3002C, 14, 0xA1860680, -0x80}, {-0x3001D, 14, 0xA185FF80, -0x80}, {-0x30005, 5, 0xA185F880, -0x80}, {-1024, 1, 0xA185E700, 0}, {-19, 19, 0xA185E680, -0x80}, {0, 1, 0x1800080, 0}}; // else 0xA1860D80
	constexpr ErrorRun s_mcpErrors[] = {{-0x40064, 1, 0xE1862F80, 0}, {-0x4005B, 2, 0xE1862F00, -0x80}, {-0x40056, 1, 0xE1863180, 0}, {-0x40055, 1, 0xE1863080, 0}, {-0x40054, 1, 0xE1862E00, 0}, {-0x40053, 4, 0xE1862900, -0x80}, {-0x4004E, 3, 0xE1863300, -0x80}, {-0x4004B, 5, 0xE1862C00, -0x80}, {-0x40046, 1, 0xE1862700, 0}, {-0x40043, 3, 0xE1862D80, -0x80}, {-0x40040, 5, 0xE1862680, -0x80}, {-0x40036, 5, 0xE1862400, -0x80}, {-0x4002A, 3, 0xE1862180, -0x80}, {-0x40027, 1, 0xE1863100, 0}, {-0x40026, 29, 0xE1862000, -0x80}, {-0x40008, 1, 0xE1863000, 0}, {-0x40007, 7, 0xE1861180, -0x80}, {0, 1, 0x1800100, 0}}; // else 0xE1862980
	constexpr ErrorRun s_ucErrors[] = {{-0x20002E, 46, 0xE1865700, -0x80}, {0, 1, 0x1800180, 0}}; // else 0xE1865780
	constexpr ErrorRun s_ccrsysErrors[] = {{-11, 3, 0xA1883780, -0x80}, {-5, 1, 0xA1883580, 0}, {-1, 1, 0xA1883500, 0}, {0, 1, 0x1800480, 0}, {8, 1, 0xA1883600, 0}}; // else 0xA1883480
	constexpr ErrorRun s_sciErrors[] = {{-255, 1, 0xE187D500, 0}, {-8, 8, 0xE187D480, -0x80}, {1, 1, 0x1800380, 0}}; // else 0xE187D080
	constexpr ErrorRun s_idbErrors[] = {{0, 1, 0x1800400, 0}, {2, 1, 0xE1880300, 0}, {3, 1, 0xA1880380, 0}, {4, 3, 0xE1880400, 0x80}}; // else 0xE1880280
	constexpr ErrorRun s_acpErrors[] = {{-4096, 3, 0xA1877500, -0x80}, {-2201, 2, 0xA1877380, -0x80}, {-2108, 9, 0xA1877280, -0x80}, {-2004, 5, 0xA1876E00, -0x80}, {-1800, 1, 0xA1876B80, 0}, {-1700, 1, 0xA1876B00, 0}, {-1600, 1, 0xA1876A80, 0}, {-1505, 6, 0xA1876A00, -0x80}, {-1400, 1, 0xA1876700, 0}, {-1301, 1, 0xA1877580, 0}, {-1300, 1, 0xA1876680, 0}, {-1102, 3, 0xA1876600, -0x80}, {-1014, 15, 0xA1876480, -0x80}, {-700, 1, 0xA1875D00, 0}, {-602, 3, 0xA1875C80, -0x80}, {-507, 8, 0xA1875B00, -0x80}, {-205, 6, 0xA1875700, -0x80}, {-1, 1, 0xA1875400, 0}, {0, 1, 0x1800300, 0}}; // else 0xA1875380
	static Result LookUp(std::span<const ErrorRun> runs, sint32 value, Result otherwise)
	{
		for (const ErrorRun& run : runs)
		{
			if (value >= run.first && value < run.first + run.count)
				return run.result + (Result)((value - run.first) * run.step);
		}
		return otherwise;
	}

	static Result MakeFsResult(sint32 e) { return LookUp(s_fsErrors, e, 0xA1860D80); }
	static Result MakeMcpResult(sint32 e) { return LookUp(s_mcpErrors, e, 0xE1862980); }
	static Result MakeUcResult(sint32 e) { return LookUp(s_ucErrors, e, 0xE1865780); }
	static Result MakeCcrSysResult(sint32 e) { return LookUp(s_ccrsysErrors, e, 0xA1883480); }
	static Result MakeSciResult(sint32 e) { return LookUp(s_sciErrors, e, 0xE187D080); }
	static Result MakeIdbResult(sint32 e) { return LookUp(s_idbErrors, e, 0xE1880280); }
	static Result MakeAcpResult(sint32 e) { return LookUp(s_acpErrors, e, 0xA1875380); }
	static Result MakeBossFsResult(sint32 e) { return e >= 1 && e <= 0x24 ? 0xE186D680 + 0x80 * (e - 1) : 0xE186E880; }
	static Result MakeBossResult(sint32 e) { return e >= 0 && e <= 0x2C ? 0xE186EA80 + 0x80 * e : 0xE1870180; }

	// a result has the module's number and what went wrong, in one of two arrangements
	static uint32 ModuleOf(Result r) { return ((r >> 27) & 3) == 3 ? (r & 0x07F00000) >> 20 : (r & 0x1FF00000) >> 20; }
	static uint32 DescriptionOf(Result r) { return ((r >> 27) & 3) == 3 ? r & 0x3FF : r & 0xFFFFF; }

	static bool IsFsNotFound(Result r) { return Failed(r) && ModuleOf(r) == 24 && DescriptionOf(r) >= 0x5E000 && DescriptionOf(r) < 0x5E080; }
	static bool IsTitleNotFound(Result r) { return Failed(r) && ModuleOf(r) == 24 && DescriptionOf(r) >= 0x22780 && DescriptionOf(r) < 0x22800; }

	struct DescriptionRange
	{
		uint32 first;
		uint32 last;
		Result result;
	};

	static Result Translate(const uint32be* source, uint32 module, std::span<const DescriptionRange> ranges, Result otherwise)
	{
		const Result r = *source;
		if (!Failed(r))
			return r;
		if (ModuleOf(r) == module)
		{
			for (const DescriptionRange& range : ranges)
			{
				if (DescriptionOf(r) >= range.first && DescriptionOf(r) <= range.last)
					return range.result;
			}
		}
		return otherwise;
	}

	static Result MakeActResult(const uint32be* r)
	{
		static constexpr DescriptionRange ranges[] = {{0xFA80, 0xFAFF, 0xA1878600}, {0x12C80, 0x12CFF, 0xA1878680}, {0x12D80, 0x12DFF, 0xA1878700}, {0x1F480, 0x1F4FF, 0xA1878780}};
		return Translate(r, 7, ranges, 0xA1878580);
	}

	static Result MakeBossApiResult(const uint32be* r)
	{
		static constexpr DescriptionRange ranges[] = {
			{0x3200, 0x36FF, 0xE1870380}, {0x3700, 0x40FF, 0xE1870480}, {0x4100, 0x45FF, 0xE1870A00}, {0x1F400, 0x1F8FF, 0xE1870600},
			{0x1F900, 0x202FF, 0xE1870680}, {0x20300, 0x207FF, 0xE1870780}, {0x20800, 0x20CFF, 0xE1870900}, {0x20D00, 0x211FF, 0xE1870800},
			{0x21200, 0x216FF, 0xE1870880}, {0x21700, 0x21BFF, 0xE1870B00}, {0x21C00, 0x220FF, 0xE1870B80}, {0x22100, 0x225FF, 0xE1872400},
			{0x22600, 0x22AFF, 0xE1872280}, {0x22B00, 0x22FFF, 0xE1872380}, {0x3E800, 0x419FF, 0xE1870A80}, {0x4E200, 0x513FF, 0xE1870D00},
			{0x5AA00, 0x5DBFF, 0xE1870980}, {0x5DC00, 0x5E0FF, 0xE1872000}, {0x5E100, 0x5EAFF, 0xE1872080}, {0x7FF80, 0x7FFFF, 0xE1872480}};
		return Translate(r, 2, ranges, 0xE1870C80);
	}

	static Result MakeIosResult(const uint32be* source)
	{
		const Result r = *source;
		if (!Failed(r))
			return r;
		const uint32 description = DescriptionOf(r);
		if (ModuleOf(r) == 4 && description >= 0x100 && description <= 0x11FF)
			return 0xE186A480 + 0x80 * (description / 0x80 - 2);
		return 0xE186B580;
	}

	static Result MakeNimResult(const uint32be* r)
	{
		static constexpr DescriptionRange ranges[] = {{0x8080, 0x83FF, 0xA1886700}};
		return Translate(r, 5, ranges, 0xA1886680);
	}

	constexpr Result ERROR_NO_MEMORY = 0xA183E880;
	constexpr Result ERROR_TRANSFER_UNAVAILABLE = 0xA183ED80;
	constexpr Result ERROR_NOTHING_TO_INVALIDATE = 0xA183E800;
	constexpr Result ERROR_TITLE_NOT_FOUND = 0xA1822780;

	/* the guest's side: classes with virtual functions that a title may replace with its own */

	struct VTableEntry
	{
		uint16be thisOffset;
		uint16be unused;
		MEMPTR<void> function;
	};
	static_assert(sizeof(VTableEntry) == 8);

	constexpr uint32 VTABLE_POOL = 512;
	constexpr uint32 NUM_TYPE_IDS = 42;

	struct Object
	{
		MEMPTR<VTableEntry> vtable;
	};

	// function 0 is the first one after the destructor
	template<typename... TArgs>
	static uint32 CallVirtual(MEMPTR<VTableEntry> vtable, void* object, uint32 function, TArgs... args)
	{
		return PPCCoreCallback(vtable[2 + function].function.GetMPTR(), object, args...);
	}

	template<typename... TArgs>
	static uint32 Call(MEMPTR<Object> object, uint32 function, TArgs... args)
	{
		return CallVirtual(object->vtable, object.GetPtr(), function, args...);
	}

	static void* New(uint32 size) { return coreinit::_weak_MEMAllocFromDefaultHeapEx(size, 8); }

	static void Delete(void* object)
	{
		if (object)
			coreinit::_weak_MEMFreeToDefaultHeap(object);
	}

	static void DeletingDestructor(void* object, uint32 flags)
	{
		if (object && (flags & 1))
			Delete(object);
	}

	/* the memory functions a title gives to Initialize */

	static MPTR s_allocate = MPTR_NULL;
	static MPTR s_free = MPTR_NULL;

	static void* Allocate(uint32 size, uint32 alignment)
	{
		if (s_allocate == MPTR_NULL)
			return nullptr;
		return MEMPTR<void>(PPCCoreCallback(s_allocate, size, alignment)).GetPtr();
	}

	static void Free(void* memory)
	{
		if (memory && s_free != MPTR_NULL)
			PPCCoreCallback(s_free, memory);
	}

	template<typename T>
	static Result AllocateArray(MEMPTR<T>& array, uint32 count, uint32 alignment = 64)
	{
		array = nullptr;
		if (count == 0)
			return OK;
		array = (T*)Allocate(sizeof(T) * count, alignment);
		return array ? OK : ERROR_NO_MEMORY;
	}

	template<typename T>
	struct TempArray
	{
		MEMPTR<T> array;

		TempArray() = default;
		TempArray(const TempArray&) = delete;
		~TempArray() { Free(array.GetPtr()); }

		Result Create(uint32 count)
		{
			Result r = AllocateArray(array, count);
			if (!Failed(r) && count)
				memset(array.GetPtr(), 0, sizeof(T) * count);
			return r;
		}
		T* get() { return array.GetPtr(); }
		T* operator->() { return array.GetPtr(); }
		T& operator[](size_t i) { return array.GetPtr()[i]; }
	};

#define RETURN_IF_FAILED(__call) if (const Result _r = (__call); Failed(_r)) return _r

	/* what the lists hold */

	constexpr uint32 MEDIA_MLC = 0, MEDIA_ODD = 2, MEDIA_USB = 3, MEDIA_HFIODISC = 7, MEDIA_UNKNOWN = 64, MEDIA_DISC = 63;
	constexpr uint32 KIND_INSTALLED = 1, KIND_LAUNCHED = 2, KIND_DEFAULT = 3, KIND_PREORDERED = 5;
	constexpr uint32 APP_TYPE_GAME = 0x80000000;

	struct TitleInfo
	{
		uint64be titleId;
		uint32be appType;
		uint32be mediaType;
		uint32be kind;
		uint32be padding;
		sint64be time;
	};
	static_assert(sizeof(TitleInfo) == 0x20);

	struct LaunchInfo
	{
		uint64be titleId;
		uint32be appType;
		uint32be mediaType;
		uint8 parameter[0x800];
	};
	static_assert(sizeof(LaunchInfo) == 0x810);

	struct LaunchEntry
	{
		uint64be id;
		LaunchInfo info;
	};
	static_assert(sizeof(LaunchEntry) == 0x818);

	constexpr uint32 ICON_TGA_SIZE = 65580; // header, 128x128 with 4 bytes each, footer

	struct IconInfo
	{
		uint8 tga[ICON_TGA_SIZE];
		uint16be name[64];
	};
	static_assert(sizeof(IconInfo) == 0x100AC);

	struct MiiIcon
	{
		uint8 tga[ICON_TGA_SIZE];
	};

	struct WhiteList
	{
		uint32be appTypes[50];
		sint32be numAppTypes;
		uint32be padding;
		uint64be titleIds[50];
		sint32be numTitleIds;
		uint32be padding2;
	};
	static_assert(sizeof(WhiteList) == 0x268);

	struct Setting
	{
		uint8 enabled;
		uint8 push;
		uint8 advertisement;
		uint8 light;
		uint16be pushInterval; // minutes
		uint16be padding;
		uint32be pushTimeSlot; // weekdays in the first byte, hours in the others
		uint8 autoDelivery;
		uint8 padding2[7];
		uint32be language;
		uint32be productArea;
	};
	static_assert(sizeof(Setting) == 0x1C);

	struct AccountEntry
	{
		uint8 uuid[16];
		uint32be isNetworkAccount;
		uint8 unknown20;
		uint8 age;
		uint8 padding[2];
		uint32be gender;
		uint32be simpleAddressId; // country and state in the first two bytes
		uint8 isMailValidated;
		uint8 padding2;
		uint16be birthYear;
		uint8 birthMonth;
		uint8 birthDay;
		uint8 padding3[2];
	};
	static_assert(sizeof(AccountEntry) == 0x28);

	struct AccountInfo
	{
		uint8 defaultIndex;
		uint8 slots[12];
		uint8 padding[3];
		uint32be count;
		AccountEntry accounts[12];
	};
	static_assert(sizeof(AccountInfo) == 500);

	struct OwnershipEntry
	{
		uint64be titleId;
		uint32be hasNot;
		uint32be padding;
	};

	// the older arrangement's conditions on titles, over the newer one's age and birth fields
	struct OldTitleCondition
	{
		uint64be titleId;
		uint8 checkLaunched;
		uint8 padding[3];
		uint32be launchedType;
		uint8 checkOwned;
		uint8 padding2[3];
		uint32be ownedType;
	};
	static_assert(sizeof(OldTitleCondition) == 24);

	struct NotificationConditions
	{
		/* +0x00 */ uint8 hasPeriod;
		/* +0x01 */ uint8 padding01[7];
		/* +0x08 */ sint64be periodStart;
		/* +0x10 */ sint64be periodEnd;
		/* +0x18 */ uint8 hasLifeTime;
		/* +0x19 */ uint8 padding19[3];
		/* +0x1C */ uint32be lifeTimeHours;
		/* +0x20 */ uint8 hasAge;
		/* +0x21 */ uint8 padding21[3];
		/* +0x24 */ uint32be ageFrom;
		/* +0x28 */ uint32be ageTo;
		/* +0x2C */ uint32be gender; // 0: any
		/* +0x30 */ uint32be oldCount;
		/* +0x34 */ uint32be padding34;
		/* +0x38 */ OldTitleCondition old[2];
		/* +0x68 */ uint8 hasAllAccountsOlder;
		/* +0x69 */ uint8 allowsLocalAccounts;
		/* +0x6A */ uint8 padding6A[2];
		/* +0x6C */ uint32be allAccountsOlderThan;
		/* +0x70 */ uint8 hasMailNotValidated;
		/* +0x71 */ uint8 padding71[7];
		/* +0x78 */ uint8 hasBirthMonth;
		/* +0x79 */ uint8 padding79[3];
		/* +0x7C */ uint32be birthMonth;
		/* +0x80 */ uint32be padding80;
		/* +0x84 */ uint8 hasPreordered;
		/* +0x85 */ uint8 padding85[11];
		/* +0x90 */ uint8 hasOwnership;
		/* +0x91 */ uint8 padding91[3];
		/* +0x94 */ uint32be ownershipCount;
		/* +0x98 */ uint32be ownershipAny; // 0: all of them
		/* +0x9C */ uint32be padding9C;
		/* +0xA0 */ OwnershipEntry ownership[2];
		/* +0xC0 */ uint8 hasLaunched;
		/* +0xC1 */ uint8 paddingC1[3];
		/* +0xC4 */ uint32be launchedCount;
		/* +0xC8 */ uint32be launchedAny;
		/* +0xCC */ uint32be paddingCC;
		/* +0xD0 */ sint64be launchedSince;
		/* +0xD8 */ OwnershipEntry launched[2];
		/* +0xF8 */ uint32be version;
		/* +0xFC */ uint32be tags;
	};
	static_assert(offsetof(NotificationConditions, version) == 0xF8);

	constexpr uint32 NOTIFICATION_SIZE = 0xAE768;
	constexpr uint32 NOTIFICATION_IMAGES = 2100;

	struct KillerNotification
	{
		/* +0x000 */ uint32be id;
		/* +0x004 */ uint32be version;
		/* +0x008 */ uint32be unknown08[2];
		/* +0x010 */ sint64be time;
		/* +0x018 */ uint8 isDeleted;
		/* +0x019 */ uint8 language[4];
		/* +0x01D */ uint8 padding1D[3];
		/* +0x020 */ uint32be type; // 0: advertisement, 1: something downloaded by itself
		/* +0x024 */ uint32be isSilent;
		/* +0x028 */ uint64be titleId;
		/* +0x030 */ uint8 parameter[0x800];
		/* +0x830 */ uint32be priority;
		/* +0x834 */ uint8 mainImage[342624];
		uint8 buttonImage[78944];
		uint8 banner[NOTIFICATION_SIZE - 0x200 - NOTIFICATION_IMAGES - 342624 - 78944];
		NotificationConditions conditions;
		uint8 rest[0x200 - sizeof(NotificationConditions)];
	};
	static_assert(sizeof(KillerNotification) == NOTIFICATION_SIZE);
	static_assert(offsetof(KillerNotification, conditions) == 0xAE568);
	static_assert(offsetof(KillerNotification, banner) == 423668);

	struct TransferRecord
	{
		uint32be id;
		uint32be padding;
		sint64be time;
		uint32be unknown[2];
	};
	static_assert(sizeof(TransferRecord) == 0x18);

	/* streams */

	enum StreamFunction { STREAM_READ, STREAM_WRITE, STREAM_GET_SIZE, STREAM_SEEK };

	struct FileStream
	{
		MEMPTR<VTableEntry> vtable;
		MEMPTR<coreinit::FSClient_t> client;
		MEMPTR<coreinit::FSCmdBlock_t> block;
		uint32be handle;
	};
	static_assert(sizeof(FileStream) == 0x10);

	struct MemoryStream
	{
		MEMPTR<VTableEntry> vtable;
		MEMPTR<uint8> memory;
		uint32be size;
		uint32be position;
	};
	static_assert(sizeof(MemoryStream) == 0x10);

	struct RecordStream // opens its file for each call
	{
		MEMPTR<VTableEntry> vtable;
		FileStream file;
		uint8 isInitialized;
		char path[128];
		uint8 padding[3];
		uint32be position;
	};
	static_assert(sizeof(RecordStream) == 0x9C);

	struct FileSystemAccessor
	{
		MEMPTR<coreinit::FSCmdBlock_t> block;
		coreinit::FSClient_t client;
		uint8 isInitialized;
		uint8 padding[3];
		MEMPTR<VTableEntry> vtable;
	};
	static_assert(sizeof(FileSystemAccessor) == 5900);

	struct SerializerBase
	{
		uint32be version;
		uint32be elementSize;
		uint32be maxCount;
		MEMPTR<char> path;
		MEMPTR<coreinit::FSClient_t> client;
		MEMPTR<coreinit::FSCmdBlock_t> block;
		MEMPTR<void> convert;
	};
	static_assert(sizeof(SerializerBase) == 0x1C);

	enum SerializerFunction { SERIALIZE, DESERIALIZE, GET_COUNT };

	struct Serializer
	{
		MEMPTR<VTableEntry> vtable;
		SerializerBase base;
	};

	struct CacheManager
	{
		MEMPTR<Object> titles;
		MEMPTR<Object> notification;
		MEMPTR<Object> jumpTitle;
	};
	static_assert(sizeof(CacheManager) == 0xC);

	struct Condition
	{
		MEMPTR<Object> setting;
		MEMPTR<Object> updatePackage;
		MEMPTR<Object> previousTime;
		MEMPTR<Object> time;
		MEMPTR<VTableEntry> vtable;
	};
	static_assert(sizeof(Condition) == 0x14);

	struct DataCreator
	{
		MEMPTR<Object> iconInfo;
		MEMPTR<Object> account;
		MEMPTR<Object> setting;
		MEMPTR<Object> iconCache;
		MEMPTR<VTableEntry> vtable;
	};
	static_assert(sizeof(DataCreator) == 0x14);

	struct DrcManager
	{
		MEMPTR<Object> transferrer;
		MEMPTR<Object> setting;
		MEMPTR<Object> time;
		MEMPTR<VTableEntry> vtable;
	};
	static_assert(sizeof(DrcManager) == 0x10);

	struct TitleListCache
	{
		MEMPTR<Object> titleList;
		MEMPTR<Object> launched;
		MEMPTR<Object> installed;
		MEMPTR<Object> discCached;
		MEMPTR<Object> serializer;
		MEMPTR<Object> time;
		MEMPTR<Object> metaInfo;
		MEMPTR<TitleInfo> titles;
		sint32be maxTitles;
		sint32be numTitles;
		sint32be maxLaunchedPerUser;
		sint32be maxDiscs;
		sint32be capacity;
		MEMPTR<VTableEntry> vtable;
	};
	static_assert(sizeof(TitleListCache) == 0x38);

	struct TitleIconCache
	{
		MEMPTR<VTableEntry> vtable;
		sint32be count;
		MEMPTR<IconInfo> icons;
		MEMPTR<Object> iconInfo;
		MEMPTR<Object> serializer;
		MEMPTR<Object> setting;
	};
	static_assert(sizeof(TitleIconCache) == 0x18);

	struct NotificationSelector
	{
		MEMPTR<Object> launched;
		MEMPTR<Object> notifications;
		MEMPTR<TitleListCache> titleListCache;
		MEMPTR<Object> cached;
		MEMPTR<Object> setting;
		MEMPTR<Object> account;
		MEMPTR<Object> time;
		MEMPTR<Object> records;
		MEMPTR<VTableEntry> vtable;
	};
	static_assert(sizeof(NotificationSelector) == 0x24);

	struct QuickStartSelector
	{
		MEMPTR<Object> preferential;
		MEMPTR<Object> defaults;
		MEMPTR<Object> whiteList;
		MEMPTR<TitleListCache> titleListCache;
		MEMPTR<Object> setting;
		MEMPTR<Object> blackList;
		MEMPTR<VTableEntry> vtable;
	};
	static_assert(sizeof(QuickStartSelector) == 0x1C);

	struct LaunchDatabaseHeader
	{
		uint32be version;
		char magic[4];
		uint32be maxEntries;
		uint32be index;
		uint64be currentId;
	};

	struct LaunchDatabase
	{
		MEMPTR<uint64be> currentId;
		MEMPTR<uint32be> index;
		MEMPTR<uint32be> maxEntries;
		MEMPTR<uint8> data;
		MEMPTR<LaunchEntry> entries;
		MEMPTR<LaunchEntry> systemEntries;
		uint32be numSystemEntries;
	};
	static_assert(sizeof(LaunchDatabase) == 0x1C);

	struct RecordsHeader
	{
		char magic[4];
		uint32be version;
		uint32be start;
		uint32be max;
		uint32be count;
	};
	static_assert(sizeof(RecordsHeader) == 20);

	struct RecordsData
	{
		RecordsHeader header;
		MEMPTR<TransferRecord> records;
		MEMPTR<Object> time;
		MEMPTR<VTableEntry> vtable;
	};
	static_assert(sizeof(RecordsData) == 0x20);

	struct RecordManager
	{
		MEMPTR<RecordsData> data;
		MEMPTR<VTableEntry> vtable;
	};

	struct RecordManagerInternal
	{
		MEMPTR<VTableEntry> vtable;
		MEMPTR<RecordsData> data;
	};

	/* everything of the library that a title can see */

	struct GuestData
	{
		VTableEntry vtables[VTABLE_POOL];
		uint32be typeIds[NUM_TYPE_IDS];

		Object account, blackList, defaults, discCached, iconInfo, installed, notifications, launchedByLog, launchedByStatistics;
		Object metaInfo, preferential, setting, time, titleList, updatePackage, transferrer;
		MEMPTR<Object> currentTransferrer;
		uint32be padding;

		Serializer quickStartSerializer, notificationSerializer, jumpTitleSerializer, titleListSerializer, previousTimeSerializer, iconSerializer;
		CacheManager cacheManager;
		LaunchDatabase launchDatabase;
		TitleListCache titleListCache;
		TitleIconCache titleIconCache;
		RecordStream recordStream;
		MEMPTR<RecordManagerInternal> recordManager;
		RecordManagerInternal recordManagerObject;
		RecordsData recordsData;
		char paths[6][64];
		FileSystemAccessor fileSystem;
		LaunchEntry systemEntries[3][2];
	};

	static constinit COSStaticData s_staticData;
	static CafeStaticVar<GuestData, 1, 64> s_guest{s_staticData};
	static bool s_isInitialized = false;
	static bool s_isInitializedForEcoProcess = false;

	enum class VT
	{
		FileStream, MemoryStream, RecordStream, FileSystemAccessor, Serializer, Condition, DataCreator, DrcManager, TitleListCache, TitleIconCache,
		NotificationSelector, QuickStartSelector, RecordManager, RecordManagerInternal, RecordsData,
		Account, BlackList, Defaults, DiscCached, IconInfo, Installed, Notifications, LaunchedByLog, LaunchedByStatistics,
		MetaInfo, Preferential, Setting, Time, TitleList, UpdatePackage, Transferrer, Count
	};
	static uint32 s_vtableOffsets[(size_t)VT::Count];

	static VTableEntry* VTableOf(VT type) { return &s_guest->vtables[s_vtableOffsets[(size_t)type]]; }

	/* files */

	static FileSystemAccessor* GetFileSystemAccessor() { return &s_guest->fileSystem; }

	static Result FileSystem_Initialize(FileSystemAccessor* self)
	{
		if (self->isInitialized)
			return OK;
		RETURN_IF_FAILED(AllocateArray(self->block, 1, 512));
		coreinit::FSInitCmdBlock(self->block);
		if (const sint32 e = (sint32)coreinit::FSAddClient(&self->client, 0xFFFFFFFF); e != 0)
		{
			Free(self->block.GetPtr());
			self->block = nullptr;
			return MakeFsResult(e);
		}
		self->isInitialized = 1;
		return OK;
	}

	static void FileSystem_Finalize(FileSystemAccessor* self)
	{
		if (!self->isInitialized)
			return;
		Free(self->block.GetPtr());
		self->block = nullptr;
		coreinit::FSDelClient(&self->client, 0xFFFFFFFF);
		self->isInitialized = 0;
	}

	static Result FileSystem_MountSd(FileSystemAccessor* self)
	{
		StackAllocator<uint8, 0x300> source;
		StackAllocator<char, 128> target;
		sint32 e = (sint32)PPCCoreCallback(osLib_getPointer("coreinit", "FSGetMountSource"), &self->client, self->block, 0, source.GetPointer(), -1);
		if (e == 0)
			e = (sint32)PPCCoreCallback(osLib_getPointer("coreinit", "FSMount"), &self->client, self->block, source.GetPointer(), target.GetPointer(), 128, -1);
		return MakeFsResult(e);
	}

	static FileStream* FileStream_ctor(FileStream* self)
	{
		if (!self && !(self = (FileStream*)New(sizeof(FileStream))))
			return nullptr;
		self->vtable = VTableOf(VT::FileStream);
		self->client = nullptr;
		self->block = nullptr;
		self->handle = 0;
		return self;
	}

	static void FileStream_Finalize(FileStream* self)
	{
		coreinit::FSCloseFile(self->client, self->block, self->handle, 0xFFFFFFFF);
		self->client = nullptr;
		self->block = nullptr;
		self->handle = 0;
	}

	static void FileStream_dtor(FileStream* self, uint32 flags)
	{
		if (!self)
			return;
		self->vtable = VTableOf(VT::FileStream);
		if (self->client)
			FileStream_Finalize(self);
		DeletingDestructor(self, flags);
	}

	static Result FileStream_Initialize(FileStream* self, coreinit::FSClient_t* client, coreinit::FSCmdBlock_t* block, const char* path, const char* mode)
	{
		if (const sint32 e = coreinit::FSOpenFile(client, block, (char*)path, (char*)mode, (betype<FSFileHandle2>*)&self->handle, 0xFFFFFFFF); e != 0)
			return MakeFsResult(e);
		self->block = block;
		self->client = client;
		return OK;
	}

	static Result FileStream_Read(FileStream* self, sint32be* done, void* data, uint32 size)
	{
		// all or nothing: what is left of a file, when less than asked for, counts as nothing read
		const sint32 e = coreinit::FSReadFile(self->client, self->block, data, size, 1, self->handle, 0, 0xFFFFFFFF);
		if (e < 0)
			return MakeFsResult(e);
		*done = e * size;
		return MakeFsResult(0);
	}

	static Result FileStream_Write(FileStream* self, sint32be* done, const void* data, uint32 size)
	{
		const sint32 e = coreinit::FSWriteFile(self->client, self->block, (void*)data, size, 1, self->handle, 0, 0xFFFFFFFF);
		if (e < 0)
			return MakeFsResult(e);
		*done = e * size;
		return MakeFsResult(0);
	}

	static Result FileStream_GetSize(FileStream* self, uint32be* size)
	{
		StackAllocator<FSStat_t> stat;
		if (const sint32 e = coreinit::FSGetStatFile(self->client, self->block, self->handle, stat.GetPointer(), 0xFFFFFFFF); e != 0)
			return MakeFsResult(e);
		*size = stat->size;
		return MakeFsResult(0);
	}

	static Result FileStream_Seek(FileStream* self, sint32 offset, uint32 origin)
	{
		return MakeFsResult(coreinit::FSSetPosFile(self->client, self->block, self->handle, offset, 0xFFFFFFFF));
	}

	static MemoryStream* MemoryStream_ctor(MemoryStream* self)
	{
		if (!self && !(self = (MemoryStream*)New(sizeof(MemoryStream))))
			return nullptr;
		self->vtable = VTableOf(VT::MemoryStream);
		self->memory = nullptr;
		self->size = 0;
		self->position = 0;
		return self;
	}

	static void MemoryStream_Initialize(MemoryStream* self, uint8* memory, uint32 size)
	{
		self->memory = memory;
		self->size = size;
		self->position = 0;
	}

	static void MemoryStream_Finalize(MemoryStream* self)
	{
		self->memory = nullptr;
		self->size = 0;
	}

	static void MemoryStream_dtor(MemoryStream* self, uint32 flags)
	{
		if (!self)
			return;
		self->vtable = VTableOf(VT::MemoryStream);
		MemoryStream_Finalize(self);
		DeletingDestructor(self, flags);
	}

	static uint32 MemoryStream_Take(MemoryStream* self, sint32be* done, uint32 size)
	{
		const uint32 n = self->position > self->size ? 0 : std::min<uint32>(size, self->size - self->position);
		*done = n;
		return n;
	}

	static Result MemoryStream_Read(MemoryStream* self, sint32be* done, void* data, uint32 size)
	{
		const uint32 n = MemoryStream_Take(self, done, size);
		if (n)
			memcpy(data, self->memory.GetPtr() + self->position, n);
		self->position = self->position + n;
		return OK;
	}

	static Result MemoryStream_Write(MemoryStream* self, sint32be* done, const void* data, uint32 size)
	{
		const uint32 n = MemoryStream_Take(self, done, size);
		if (n)
			memcpy(self->memory.GetPtr() + self->position, data, n);
		self->position = self->position + n;
		return OK;
	}

	static Result MemoryStream_GetSize(MemoryStream* self, uint32be* size)
	{
		*size = self->size;
		return OK;
	}

	static Result MemoryStream_Seek(MemoryStream* self, sint32 offset, uint32 origin)
	{
		self->position = 0; // whatever the offset is
		return OK;
	}

	static Result RecordStream_Open(RecordStream* self, const char* mode)
	{
		FileSystemAccessor* fs = GetFileSystemAccessor();
		return FileStream_Initialize(&self->file, &fs->client, fs->block, self->path, mode);
	}

	static Result RecordStream_Read(RecordStream* self, sint32be* done, void* data, uint32 size)
	{
		*done = 0;
		RETURN_IF_FAILED(RecordStream_Open(self, "r"));
		Result r = FileStream_Seek(&self->file, self->position, 0);
		if (!Failed(r))
			r = FileStream_Read(&self->file, done, data, size);
		FileStream_Finalize(&self->file);
		if (!Failed(r))
			self->position = self->position + (uint32)*done;
		return r;
	}

	static Result RecordStream_Write(RecordStream* self, sint32be* done, const void* data, uint32 size)
	{
		*done = 0;
		RETURN_IF_FAILED(RecordStream_Open(self, "w"));
		Result r = FileStream_Seek(&self->file, self->position, 0);
		if (!Failed(r))
			r = FileStream_Write(&self->file, done, data, size);
		FileStream_Finalize(&self->file);
		if (!Failed(r))
			self->position = self->position + (uint32)*done;
		return r;
	}

	static Result RecordStream_GetSize(RecordStream* self, uint32be* size)
	{
		RETURN_IF_FAILED(RecordStream_Open(self, "r"));
		const Result r = FileStream_GetSize(&self->file, size);
		FileStream_Finalize(&self->file);
		return r;
	}

	static Result RecordStream_Seek(RecordStream* self, sint32 offset, uint32 origin)
	{
		self->position = offset;
		return OK;
	}

	static void RecordStream_dtor(RecordStream* self, uint32 flags) { DeletingDestructor(self, flags); }

	/* a list's file: a header, room for the most elements there can be, and a hash of all that */

	struct ListFileHeader
	{
		char magic[4];
		uint32be formatVersion;
		uint32be version;
		uint32be elementSize;
		uint32be count;
		uint32be maxCount;
	};
	static_assert(sizeof(ListFileHeader) == 24);

	constexpr Result ERROR_LIST_MAGIC = 0xA1828A00, ERROR_LIST_FORMAT = 0xA1828A80, ERROR_LIST_VERSION = 0xA1828B00;
	constexpr Result ERROR_LIST_HASH = 0xA1828B80, ERROR_LIST_COUNT = 0xA1828C00, ERROR_LIST_SHORT_WRITE = 0xA1828C80;

	static void SerializerBase_Initialize(SerializerBase* self, sint32 version, uint32 elementSize, sint32 maxCount, void* convert, coreinit::FSClient_t* client, coreinit::FSCmdBlock_t* block, char* path)
	{
		self->convert = convert;
		self->version = version;
		self->elementSize = elementSize;
		self->maxCount = maxCount;
		self->client = client;
		self->block = block;
		self->path = path;
	}

	// this one's conversion function lacks an argument; the library no longer takes it
	static void SerializerBase_InitializeOld(SerializerBase* self) {}

	static Result SerializerBase_Serialize(const SerializerBase* self, const void* elements, uint32 count)
	{
		const uint32 room = self->elementSize * self->maxCount;
		const uint32 hashedSize = sizeof(ListFileHeader) + room;
		TempArray<uint8> file;
		RETURN_IF_FAILED(file.Create(hashedSize + SHA256_DIGEST_LENGTH));
		ListFileHeader* header = (ListFileHeader*)file.get();
		memcpy(header->magic, "SLSZ", 4);
		header->formatVersion = 1;
		header->version = self->version;
		header->elementSize = self->elementSize;
		header->count = count;
		header->maxCount = self->maxCount;
		memcpy(header + 1, elements, std::min<uint32>(room, self->elementSize * count));
		SHA256(file.get(), hashedSize, file.get() + hashedSize);

		StackAllocator<FileStream> stream;
		FileStream_ctor(stream.GetPointer());
		RETURN_IF_FAILED(FileStream_Initialize(stream.GetPointer(), self->client, self->block, self->path, "w"));
		StackAllocator<sint32be> written;
		const Result r = FileStream_Write(stream.GetPointer(), written.GetPointer(), file.get(), hashedSize + SHA256_DIGEST_LENGTH);
		FileStream_Finalize(stream.GetPointer());
		if (Failed(r))
			return r;
		return (uint32)*written.GetPointer() == hashedSize + SHA256_DIGEST_LENGTH ? OK : ERROR_LIST_SHORT_WRITE;
	}

	static Result SerializerBase_ReadFile(const SerializerBase* self, uint8* data, uint32 size)
	{
		StackAllocator<FileStream> stream;
		FileStream_ctor(stream.GetPointer());
		RETURN_IF_FAILED(FileStream_Initialize(stream.GetPointer(), self->client, self->block, self->path, "r"));
		StackAllocator<sint32be> read;
		const Result r = FileStream_Read(stream.GetPointer(), read.GetPointer(), data, size);
		FileStream_Finalize(stream.GetPointer());
		return r;
	}

	static Result SerializerBase_Deserialize(const SerializerBase* self, void* elements, uint32 count)
	{
		if (count == 0)
			return OK;
		const uint32 size = sizeof(ListFileHeader) + self->elementSize * self->maxCount + SHA256_DIGEST_LENGTH;
		TempArray<uint8> file;
		RETURN_IF_FAILED(file.Create(size));
		RETURN_IF_FAILED(SerializerBase_ReadFile(self, file.get(), size));
		const ListFileHeader* header = (const ListFileHeader*)file.get();
		if (header->formatVersion != 1)
			return ERROR_LIST_FORMAT;
		if (header->version != self->version)
		{
			if (!self->convert)
				return ERROR_LIST_VERSION;
			return PPCCoreCallback(self->convert.GetMPTR(), elements, count, (uint32)header->formatVersion, (uint32)header->version, (uint32)header->elementSize, (uint32)header->count, (uint32)header->maxCount, (void*)(header + 1));
		}
		if (memcmp(header->magic, "SLSZ", 4) != 0)
			return ERROR_LIST_MAGIC;
		const uint64 hashedSize = sizeof(ListFileHeader) + (uint64)header->elementSize * header->maxCount;
		uint8 hash[SHA256_DIGEST_LENGTH];
		if (hashedSize + SHA256_DIGEST_LENGTH > size)
			return ERROR_LIST_HASH;
		SHA256(file.get(), hashedSize, hash);
		if (memcmp(hash, file.get() + hashedSize, sizeof(hash)) != 0)
			return ERROR_LIST_HASH;
		if (header->count != count)
			return ERROR_LIST_COUNT;
		memcpy(elements, header + 1, std::min<uint32>(self->elementSize * count, size - sizeof(ListFileHeader)));
		return OK;
	}

	static Result SerializerBase_GetCount(const SerializerBase* self, uint32be* count)
	{
		StackAllocator<uint8, sizeof(ListFileHeader) + 63> memory;
		ListFileHeader* header = MEMPTR<ListFileHeader>((memory_getVirtualOffsetFromPointer(memory.GetPointer()) + 63) & ~63).GetPtr(); // (the file system wants 64)
		memset(header, 0, sizeof(ListFileHeader));
		const Result r = SerializerBase_ReadFile(self, (uint8*)header, sizeof(ListFileHeader));
		if (IsFsNotFound(r))
		{
			*count = 0;
			return OK;
		}
		*count = header->count;
		return OK;
	}

	static Result Serializer_Serialize(Serializer* self, const void* elements, uint32 count) { return SerializerBase_Serialize(&self->base, elements, count); }
	static Result Serializer_Deserialize(Serializer* self, void* elements, uint32 count) { return SerializerBase_Deserialize(&self->base, elements, count); }
	static Result Serializer_GetCount(Serializer* self, uint32be* count) { return SerializerBase_GetCount(&self->base, count); }

	/* titles */

	static void TitleInfo_GetEmptyValue(TitleInfo* out) { memset(out, 0, sizeof(TitleInfo)); }
	static uint32 TitleInfo_GetPublishType(const TitleInfo* self) { return self->mediaType == MEDIA_ODD || self->mediaType == MEDIA_DISC ? 0 : 1; }
	static uint32 TitleTypeIdToMcpAppType(uint32 type) { return type; }
	static uint32 McpAppTypeToTitleTypeId(uint32 type) { return type; }

	static bool IsSameTitle(const TitleInfo& a, const TitleInfo& b)
	{
		return a.titleId == b.titleId && TitleInfo_GetPublishType(&a) == TitleInfo_GetPublishType(&b);
	}

	static const TitleInfo* FindTitle(std::span<const TitleInfo> titles, uint64 titleId)
	{
		for (const TitleInfo& title : titles)
		{
			if (title.titleId == titleId)
				return &title;
		}
		return nullptr;
	}

	static void SortByTime(std::span<TitleInfo> titles)
	{
		std::stable_sort(titles.begin(), titles.end(), [](const TitleInfo& a, const TitleInfo& b) { return a.time > b.time; });
	}

	constexpr sint32 NUM_USERS = 12;

	static Result GetMergedLaunchedTitleList(TitleInfo* out, sint32be* count, sint32 max, sint32 maxPerUser, Object* launched)
	{
		TempArray<TitleInfo> titles;
		RETURN_IF_FAILED(titles.Create(NUM_USERS * maxPerUser));
		StackAllocator<sint32be> num;
		std::vector<TitleInfo> merged;
		for (sint32 user = 1; user <= NUM_USERS; user++)
		{
			*num.GetPointer() = 0;
			RETURN_IF_FAILED(Call(MEMPTR<Object>(launched), 0, titles.get(), num.GetPointer(), maxPerUser, user));
			// (what two users launched is in it twice)
			merged.insert(merged.end(), titles.get(), titles.get() + std::clamp<sint32>(*num.GetPointer(), 0, maxPerUser));
		}
		SortByTime(merged);
		const sint32 n = std::min<sint32>(max, merged.size());
		if (n > 0)
			memcpy(out, merged.data(), n * sizeof(TitleInfo));
		*count = std::max(n, 0);
		return OK;
	}

	static void TitleListCache_Finalize(TitleListCache* self)
	{
		Free(self->titles.GetPtr());
		self->titles = nullptr;
	}

	static void TitleListCache_dtor(TitleListCache* self, uint32 flags)
	{
		if (!self)
			return;
		self->vtable = VTableOf(VT::TitleListCache);
		TitleListCache_Finalize(self);
		DeletingDestructor(self, flags);
	}

	static TitleListCache* TitleListCache_ctor(TitleListCache* self)
	{
		if (!self && !(self = (TitleListCache*)New(sizeof(TitleListCache))))
			return nullptr;
		self->vtable = VTableOf(VT::TitleListCache);
		self->titleList = &s_guest->titleList;
		self->launched = &s_guest->launchedByLog;
		self->installed = &s_guest->installed;
		self->discCached = &s_guest->discCached;
		self->serializer = (Object*)&s_guest->titleListSerializer;
		self->time = &s_guest->time;
		self->metaInfo = &s_guest->metaInfo;
		self->maxTitles = 0;
		self->capacity = 0;
		self->maxLaunchedPerUser = 0;
		self->maxDiscs = 0;
		self->titles = nullptr;
		self->numTitles = 0;
		return self;
	}

	static Result TitleListCache_Initialize(TitleListCache* self, sint32 maxTitles, sint32 maxLaunchedPerUser, sint32 maxDiscs)
	{
		self->maxTitles = maxTitles;
		self->maxLaunchedPerUser = maxLaunchedPerUser;
		self->maxDiscs = maxDiscs;
		self->capacity = maxTitles + maxDiscs;
		RETURN_IF_FAILED(AllocateArray(self->titles, maxTitles + maxDiscs));
		if (self->titles)
			memset(self->titles.GetPtr(), 0, self->capacity * sizeof(TitleInfo));
		return OK;
	}

	static Result TitleListCache_Initialize2(TitleListCache* self, sint32 maxTitles, sint32 maxLaunchedPerUser)
	{
		return TitleListCache_Initialize(self, maxTitles, maxLaunchedPerUser, 256);
	}

	static Result TitleListCache_InitializeAll(TitleListCache* self, sint32 maxTitles, sint32 maxLaunchedPerUser, sint32 maxDiscs, Object* titleList, Object* launched, Object* installed, Object* discCached, Object* serializer, Object* time, Object* metaInfo)
	{
		self->titleList = titleList;
		self->launched = launched;
		self->installed = installed;
		self->discCached = discCached;
		self->serializer = serializer;
		self->time = time;
		self->metaInfo = metaInfo;
		return TitleListCache_Initialize(self, maxTitles, maxLaunchedPerUser, maxDiscs);
	}

	// a title's own meta information counts as "no pre-order" where it gives none
	static Result NoPreorder_Get(Object* self, uint8* info, const TitleInfo* title)
	{
		*info = 0;
		return OK;
	}

	static Result TitleListCache_InitializeNoMeta(TitleListCache* self, sint32 maxTitles, sint32 maxLaunchedPerUser, sint32 maxDiscs, Object* titleList, Object* launched, Object* installed, Object* discCached, Object* serializer)
	{
		return TitleListCache_InitializeAll(self, maxTitles, maxLaunchedPerUser, maxDiscs, titleList, launched, installed, discCached, serializer, &s_guest->time, &s_guest->metaInfo);
	}

	static Result TitleListCache_InitializeNoMeta2(TitleListCache* self, sint32 maxTitles, sint32 maxLaunchedPerUser, Object* titleList, Object* launched, Object* installed, Object* discCached, Object* serializer)
	{
		return TitleListCache_InitializeNoMeta(self, maxTitles, maxLaunchedPerUser, 256, titleList, launched, installed, discCached, serializer);
	}

	static void TitleListCache_Get(TitleListCache* self, TitleInfo* out, sint32be* count, sint32 offset, sint32 max)
	{
		if (offset > self->numTitles)
		{
			*count = 0;
			return;
		}
		const sint32 n = std::min<sint32>(max, self->numTitles - offset);
		if (n > 0)
			memcpy(out, self->titles.GetPtr() + offset, n * sizeof(TitleInfo));
		*count = n;
	}

	static Result TitleListCache_Load(TitleListCache* self)
	{
		StackAllocator<uint32be> count;
		*count.GetPointer() = 0;
		RETURN_IF_FAILED(Call(self->serializer, GET_COUNT, count.GetPointer()));
		const uint32 n = *count.GetPointer();
		if (n > (uint32)self->capacity)
			return 0xC1803280;
		RETURN_IF_FAILED(Call(self->serializer, DESERIALIZE, self->titles, n));
		self->numTitles = n;
		return OK;
	}

	static Result TitleListCache_Store(TitleListCache* self)
	{
		return Call(self->serializer, SERIALIZE, self->titles, (uint32)self->numTitles);
	}

	// times and kinds of titles that the list has
	static void ApplyTimes(std::vector<TitleInfo>& titles, std::span<const TitleInfo> source, uint32 kind, bool onlyOnce)
	{
		for (const TitleInfo& update : source)
		{
			for (TitleInfo& title : titles)
			{
				if (!IsSameTitle(title, update) || update.time < title.time)
					continue;
				if (title.kind == KIND_PREORDERED && kind == KIND_INSTALLED)
					continue;
				if (onlyOnce && title.time != 0 && title.kind == kind)
					continue;
				title.time = update.time;
				title.kind = kind;
			}
		}
	}

	static Result TitleListCache_UpdateImpl(TitleListCache* self, uint32 always)
	{
		constexpr sint32 MAX_LAUNCHED_PER_USER = 256, MAX_LAUNCHED = MAX_LAUNCHED_PER_USER * NUM_USERS;
		const sint32 maxTitles = self->maxTitles;
		TempArray<TitleInfo> allArray, launchedArray, installedArray, discArray;
		RETURN_IF_FAILED(allArray.Create(maxTitles));
		RETURN_IF_FAILED(launchedArray.Create(MAX_LAUNCHED));
		RETURN_IF_FAILED(installedArray.Create(maxTitles));
		RETURN_IF_FAILED(discArray.Create(1));
		StackAllocator<sint32be> count;
		auto take = [&](TempArray<TitleInfo>& array, sint32 max) { return std::span<TitleInfo>(array.get(), std::clamp<sint32>(*count.GetPointer(), 0, max)); };
		*count.GetPointer() = 0;
		RETURN_IF_FAILED(Call(self->titleList, 0, allArray.get(), count.GetPointer(), maxTitles));
		const std::span<TitleInfo> all = take(allArray, maxTitles);
		*count.GetPointer() = 0;
		RETURN_IF_FAILED(GetMergedLaunchedTitleList(launchedArray.get(), count.GetPointer(), MAX_LAUNCHED, MAX_LAUNCHED_PER_USER, self->launched));
		const std::span<TitleInfo> launched = take(launchedArray, MAX_LAUNCHED);
		*count.GetPointer() = 0;
		RETURN_IF_FAILED(Call(self->installed, 0, installedArray.get(), count.GetPointer(), maxTitles));
		const std::span<TitleInfo> installed = take(installedArray, maxTitles);
		*count.GetPointer() = 0;
		RETURN_IF_FAILED(Call(self->discCached, 0, discArray.get(), count.GetPointer(), 1));
		const std::span<TitleInfo> discCached = take(discArray, 1);

		const std::span<TitleInfo> own(self->titles.GetPtr(), std::max<sint32>(self->numTitles, 0));
		StackAllocator<sint64be> now;
		for (std::span<TitleInfo> list : {launched, installed, own}) // no title was used in the future
		{
			RETURN_IF_FAILED(Call(self->time, 1, now.GetPointer()));
			for (TitleInfo& title : list)
			{
				if (title.time > *now.GetPointer())
					title.time = 0;
			}
		}

		if (!always)
		{
			const bool isMissing = std::any_of(installed.begin(), installed.end(), [&](const TitleInfo& title) {
				return std::none_of(own.begin(), own.end(), [&](const TitleInfo& known) {
					return IsSameTitle(known, title) && (known.kind == KIND_INSTALLED || known.kind == KIND_LAUNCHED || known.kind == KIND_PREORDERED);
				});
			});
			if (!isMissing)
				return OK;
		}

		const std::vector<TitleInfo> before(own.begin(), own.end());
		std::vector<TitleInfo> titles, discs;
		for (const TitleInfo& title : before)
			(title.mediaType == MEDIA_DISC ? discs : titles).push_back(title);

		auto isSameCopy = [](const TitleInfo& a, const TitleInfo& b) { return a.titleId == b.titleId && a.mediaType == b.mediaType; };
		std::erase_if(titles, [&](const TitleInfo& title) { return std::none_of(all.begin(), all.end(), [&](const TitleInfo& other) { return isSameCopy(title, other); }); });
		for (const TitleInfo& title : all)
		{
			if (std::none_of(titles.begin(), titles.end(), [&](const TitleInfo& other) { return isSameCopy(title, other); }))
				titles.push_back(title);
		}
		ApplyTimes(titles, installed, KIND_INSTALLED, true);
		ApplyTimes(titles, launched, KIND_LAUNCHED, false);

		for (const TitleInfo& title : launched)
		{
			if (title.mediaType != MEDIA_ODD && title.mediaType != MEDIA_HFIODISC && title.mediaType != MEDIA_DISC)
				continue;
			if ((sint32)discs.size() >= self->maxDiscs * 2)
				break;
			auto known = std::find_if(discs.begin(), discs.end(), [&](const TitleInfo& disc) { return disc.titleId == title.titleId; });
			if (known != discs.end() && known->time > title.time)
				continue;
			if (known == discs.end())
				known = discs.insert(discs.end(), title);
			*known = title;
			known->kind = KIND_LAUNCHED;
			known->mediaType = MEDIA_DISC;
		}
		for (size_t i = 0; i < discs.size();) // the last one takes a removed one's place, which decides who stays below
		{
			if (!FindTitle(discCached, discs[i].titleId))
			{
				i++;
				continue;
			}
			discs[i] = discs.back();
			discs.pop_back();
		}
		if ((sint32)discs.size() > self->maxDiscs)
			discs.resize(std::max<sint32>(self->maxDiscs, 0));
		titles.insert(titles.end(), discs.begin(), discs.end());

		StackAllocator<TitleInfo> asked;
		StackAllocator<uint32be> metaInfo;
		for (TitleInfo& title : titles)
		{
			if (title.appType != APP_TYPE_GAME || TitleInfo_GetPublishType(&title) != 1)
				continue;
			if (std::any_of(before.begin(), before.end(), [&](const TitleInfo& known) { return IsSameTitle(known, title) && known.kind != KIND_PREORDERED; }))
				continue;
			*asked.GetPointer() = title;
			*metaInfo.GetPointer() = 0;
			const Result r = Call(self->metaInfo, 0, metaInfo.GetPointer(), asked.GetPointer());
			if (IsTitleNotFound(r))
				continue;
			if (Failed(r))
				return r;
			if (*(uint8*)metaInfo.GetPointer())
				title.kind = KIND_PREORDERED;
		}

		std::stable_sort(titles.begin(), titles.end(), [](const TitleInfo& a, const TitleInfo& b) { return a.titleId < b.titleId; });
		SortByTime(titles);
		const sint32 n = std::min<sint32>(titles.size(), self->capacity);
		if (n > 0)
			memcpy(self->titles.GetPtr(), titles.data(), n * sizeof(TitleInfo));
		self->numTitles = n;
		return OK;
	}

	static Result TitleListCache_Update(TitleListCache* self) { return TitleListCache_UpdateImpl(self, 1); }
	static Result TitleListCache_UpdateIfNeeded(TitleListCache* self) { return TitleListCache_UpdateImpl(self, 0); }

	/* titles' icons and names */

	static TitleIconCache* TitleIconCache_ctor(TitleIconCache* self)
	{
		if (!self && !(self = (TitleIconCache*)New(sizeof(TitleIconCache))))
			return nullptr;
		self->vtable = VTableOf(VT::TitleIconCache);
		self->count = 0;
		self->icons = nullptr;
		self->iconInfo = nullptr;
		self->serializer = nullptr;
		self->setting = nullptr;
		return self;
	}

	static void TitleIconCache_Finalize(TitleIconCache* self)
	{
		Free(self->icons.GetPtr());
		self->icons = nullptr;
	}

	static void TitleIconCache_dtor(TitleIconCache* self, uint32 flags)
	{
		if (!self)
			return;
		self->vtable = VTableOf(VT::TitleIconCache);
		TitleIconCache_Finalize(self);
		DeletingDestructor(self, flags);
	}

	static void TitleIconCache_InitializeAll(TitleIconCache* self, sint32 count, Object* iconInfo, Object* serializer, Object* setting)
	{
		self->serializer = serializer;
		self->iconInfo = iconInfo;
		self->setting = setting;
		self->count = count;
	}

	static void TitleIconCache_Initialize(TitleIconCache* self, sint32 count)
	{
		TitleIconCache_InitializeAll(self, count, &s_guest->iconInfo, (Object*)&s_guest->iconSerializer, &s_guest->setting);
	}

	static Result TitleIconCache_Load(TitleIconCache* self)
	{
		if (!self->icons)
			RETURN_IF_FAILED(AllocateArray(self->icons, self->count));
		StackAllocator<uint32be> count;
		*count.GetPointer() = 0;
		RETURN_IF_FAILED(Call(self->serializer, GET_COUNT, count.GetPointer()));
		if (*count.GetPointer() != (uint32)self->count)
		{
			memset(self->icons.GetPtr(), 0, self->count * sizeof(IconInfo));
			return OK;
		}
		return Call(self->serializer, DESERIALIZE, self->icons, (uint32)self->count);
	}

	static Result TitleIconCache_Update(TitleIconCache* self, TitleInfo* titles, sint32 count)
	{
		TempArray<IconInfo> icons;
		RETURN_IF_FAILED(icons.Create(count));
		StackAllocator<Setting> setting;
		RETURN_IF_FAILED(Call(self->setting, 0, setting.GetPointer()));
		for (sint32 i = 0; i < count; i++)
			RETURN_IF_FAILED(Call(self->iconInfo, 0, &icons[i], titles + i, (uint32)setting->language));
		if (self->icons && count > 0)
			memcpy(self->icons.GetPtr(), icons.get(), std::min<sint32>(count, self->count) * sizeof(IconInfo));
		return OK;
	}

	static Result TitleIconCache_Store(TitleIconCache* self)
	{
		return Call(self->serializer, SERIALIZE, self->icons, (uint32)self->count);
	}

	static Result TitleIconCache_Get(TitleIconCache* self, IconInfo* out, sint32 count)
	{
		const sint32 n = std::min<sint32>(count, self->count);
		if (self->icons && n > 0)
			memcpy(out, self->icons.GetPtr(), n * sizeof(IconInfo));
		return OK;
	}

	/* notifications */

	static void KillerNotification_GetEmptyValue(KillerNotification* out) { memset(out, 0, sizeof(KillerNotification)); }

	static Result KillerNotification_CheckEmptyValue(uint8* isEmpty, const KillerNotification* notification)
	{
		TempArray<KillerNotification> empty;
		RETURN_IF_FAILED(empty.Create(1));
		*isEmpty = memcmp(empty.get(), notification, sizeof(KillerNotification)) == 0;
		return OK;
	}

	static void ConvertOldKillerNotification(KillerNotification* out, const KillerNotification* in)
	{
		memcpy(out, in, sizeof(KillerNotification));
		NotificationConditions& c = out->conditions;
		c.version = 1;
		const uint32 count = std::min<uint32>(c.oldCount, 2);
		for (uint32 i = 0; i < count; i++)
		{
			const OldTitleCondition old = c.old[i];
			if (old.checkOwned && c.ownershipCount < 2)
			{
				OwnershipEntry& entry = c.ownership[c.ownershipCount];
				entry.hasNot = old.ownedType;
				entry.titleId = old.titleId;
				c.ownershipAny = 0;
				c.hasOwnership = 1;
				c.ownershipCount = c.ownershipCount + 1;
			}
			if (old.checkLaunched && c.launchedCount < 2)
			{
				OwnershipEntry& entry = c.launched[c.launchedCount];
				entry.hasNot = old.launchedType;
				entry.titleId = old.titleId;
				c.launchedSince = 0;
				c.launchedAny = 0;
				c.launchedCount = c.launchedCount + 1;
				c.hasLaunched = 1;
			}
		}
	}

	static Result ConvertKillerNotificationStructure(KillerNotification* out, const KillerNotification* in)
	{
		if (in->conditions.version > 2)
			return ERROR_LIST_VERSION;
		if (in->conditions.version == 2)
			memcpy(out, in, sizeof(KillerNotification));
		else
			ConvertOldKillerNotification(out, in);
		return OK;
	}

	static Result ConvertSerializedKillerNotification(KillerNotification* out, uint32 count, uint32 formatVersion, uint32 version, uint32 elementSize, uint32 fileCount, uint32 maxCount, const uint8* data)
	{
		if (version != 1)
			return ERROR_LIST_VERSION;
		TempArray<KillerNotification> temp;
		RETURN_IF_FAILED(temp.Create(1));
		for (uint32 i = 0; i < fileCount && i < count; i++)
		{
			memset(temp.get(), 0, sizeof(KillerNotification));
			memcpy(temp.get(), data + i * elementSize, std::min<uint32>(elementSize, sizeof(KillerNotification)));
			StackAllocator<uint8be> isEmpty;
			RETURN_IF_FAILED(KillerNotification_CheckEmptyValue((uint8*)isEmpty.GetPointer(), temp.get()));
			if (*(uint8*)isEmpty.GetPointer())
				memcpy(out + i, temp.get(), sizeof(KillerNotification));
			else
				ConvertOldKillerNotification(out + i, temp.get());
		}
		return OK;
	}

	constexpr sint64 SECOND = 1000000000;
	constexpr uint32 COUNTRY_US = 0x12, STATE_CALIFORNIA = 0x0A;

	struct SelectionInput
	{
		std::span<const TitleInfo> titles;
		std::span<const TitleInfo> launched;
		const Setting* setting;
		const AccountInfo* accounts;
		sint64 now;
		std::span<const TransferRecord> records;

		std::span<const AccountEntry> Accounts() const { return {accounts->accounts, std::min<uint32>(accounts->count, 12)}; }

		template<typename T>
		bool AnyNetworkAccount(T&& condition) const
		{
			return std::ranges::any_of(Accounts(), [&](const AccountEntry& account) { return account.isNetworkAccount == 1 && condition(account); });
		}
	};

	static sint64 GetSentTime(const KillerNotification& kn, const SelectionInput& in)
	{
		if (kn.conditions.version <= 1)
			return kn.time;
		for (const TransferRecord& record : in.records)
		{
			if (record.id == kn.id)
				return record.time * 1000000;
		}
		return in.now;
	}

	// system titles have one number for each region, in the last byte
	static uint64 WithoutRegion(uint64 titleId)
	{
		if ((titleId >> 46) == (0x0005000000000000ull >> 46) && ((titleId >> 32) & 0xFFFF) == 0x30)
			return titleId & ~0xFFull;
		return titleId;
	}

	static bool WasLaunched(const SelectionInput& in, uint64 titleId, sint64 since)
	{
		titleId = WithoutRegion(titleId);
		return std::ranges::any_of(in.launched, [&](const TitleInfo& title) { return title.titleId == titleId && title.time >= since; });
	}

	template<typename T>
	static bool CheckEntries(uint32 count, uint32 any, const OwnershipEntry (&entries)[2], T&& has)
	{
		if (any > 1)
			return false;
		for (uint32 i = 0; i < std::min<uint32>(count, 2); i++)
		{
			const OwnershipEntry& entry = entries[i];
			const bool isMet = entry.hasNot <= 1 && has(entry.titleId) == (entry.hasNot == 0);
			if (isMet == (any == 1))
				return isMet;
		}
		return any == 0;
	}

	static bool CanBeShown(const KillerNotification& kn, const SelectionInput& in)
	{
		const NotificationConditions& c = kn.conditions;
		if (kn.isDeleted == 1)
			return false;
		if (c.hasPeriod && (in.now < c.periodStart || in.now > c.periodEnd))
			return false;
		if (c.hasLifeTime)
		{
			const sint64 sent = GetSentTime(kn, in);
			if (sent > in.now || in.now > sent + (sint64)c.lifeTimeHours * 3600 * SECOND)
				return false;
		}
		if ((kn.type == 0 && !in.setting->advertisement) || (kn.type == 1 && !in.setting->autoDelivery))
			return false;
		// no advertisements for children there
		if (in.AnyNetworkAccount([](const AccountEntry& a) { return a.age < 13 && (a.simpleAddressId >> 24) == COUNTRY_US && ((a.simpleAddressId >> 16) & 0xFF) == STATE_CALIFORNIA; }))
			return false;
		if (c.hasAge && !in.AnyNetworkAccount([&](const AccountEntry& a) {
				return a.age >= c.ageFrom && a.age <= c.ageTo && (c.gender == 0 || (c.gender == 1 && a.gender == 0) || (c.gender == 2 && a.gender == 1));
			}))
			return false;
		if (c.hasOwnership && !CheckEntries(c.ownershipCount, c.ownershipAny, c.ownership, [&](uint64 id) { return FindTitle(in.titles, id) != nullptr; }))
			return false;
		if (c.hasLaunched && !CheckEntries(c.launchedCount, c.launchedAny, c.launched, [&](uint64 id) { return WasLaunched(in, id, c.launchedSince); }))
			return false;
		if (c.hasAllAccountsOlder)
		{
			if (in.AnyNetworkAccount([&](const AccountEntry& a) { return a.age <= c.allAccountsOlderThan; }))
				return false;
			if (!c.allowsLocalAccounts && std::ranges::any_of(in.Accounts(), [](const AccountEntry& a) { return a.isNetworkAccount == 0; }))
				return false;
		}
		if (c.hasBirthMonth && !in.AnyNetworkAccount([&](const AccountEntry& a) { return a.birthMonth == c.birthMonth; }))
			return false;
		if (c.hasMailNotValidated && !in.AnyNetworkAccount([](const AccountEntry& a) { return a.isMailValidated == 0; }))
			return false;
		if (c.hasPreordered && std::ranges::none_of(in.titles, [&](const TitleInfo& title) { return title.titleId == kn.titleId && TitleInfo_GetPublishType(&title) == 1 && title.kind == KIND_PREORDERED; }))
			return false;
		return true;
	}

	static Result SelectNotification(TitleInfo* outTitle, KillerNotification* out, std::span<const KillerNotification> notifications, const SelectionInput& in)
	{
		std::vector<const KillerNotification*> order;
		for (const KillerNotification& kn : notifications)
			order.push_back(&kn);
		std::stable_sort(order.begin(), order.end(), [](const auto* a, const auto* b) { return a->time > b->time; });
		std::stable_sort(order.begin(), order.end(), [](const auto* a, const auto* b) { return a->priority > b->priority; });
		for (const KillerNotification* kn : order)
		{
			const TitleInfo* title = FindTitle(in.titles, kn->titleId);
			if (!title || !CanBeShown(*kn, in))
				continue;
			memcpy(out, kn, sizeof(KillerNotification));
			*outTitle = *title;
			return OK;
		}
		KillerNotification_GetEmptyValue(out);
		TitleInfo_GetEmptyValue(outTitle);
		return OK;
	}

	static Result SelectKillerNotificationWithRecords(TitleInfo* outTitle, KillerNotification* out, TitleInfo* titles, sint32 numTitles, KillerNotification* notifications, sint32 numNotifications,
		KillerNotification* current, Setting* setting, AccountInfo* accounts, TitleInfo* launched, sint32 numLaunched, uint32 padding, sint64 now, TransferRecord* records, sint32 numRecords)
	{
		SelectionInput in{{titles, (size_t)numTitles}, {launched, (size_t)numLaunched}, setting, accounts, now, {records, (size_t)numRecords}};
		return SelectNotification(outTitle, out, {notifications, (size_t)numNotifications}, in);
	}

	static Result SelectKillerNotification(TitleInfo* outTitle, KillerNotification* out, TitleInfo* titles, sint32 numTitles, KillerNotification* notifications, sint32 numNotifications,
		KillerNotification* current, Setting* setting, AccountInfo* accounts, TitleInfo* launched, sint32 numLaunched, uint32 padding, sint64 now)
	{
		return SelectKillerNotificationWithRecords(outTitle, out, titles, numTitles, notifications, numNotifications, current, setting, accounts, launched, numLaunched, padding, now, nullptr, 0);
	}

	static NotificationSelector* NotificationSelector_ctor(NotificationSelector* self)
	{
		if (!self && !(self = (NotificationSelector*)New(sizeof(NotificationSelector))))
			return nullptr;
		self->vtable = VTableOf(VT::NotificationSelector);
		self->launched = &s_guest->launchedByLog;
		self->notifications = &s_guest->notifications;
		self->titleListCache = &s_guest->titleListCache;
		self->cached = (Object*)&s_guest->notificationSerializer;
		self->setting = &s_guest->setting;
		self->account = &s_guest->account;
		self->time = &s_guest->time;
		self->records = (Object*)s_guest->recordManager.GetPtr();
		return self;
	}

	static void NotificationSelector_Initialize(NotificationSelector* self, Object* launched, Object* notifications, TitleListCache* titleListCache, Object* cached, Object* setting, Object* account, Object* time, Object* records)
	{
		self->launched = launched;
		self->notifications = notifications;
		self->titleListCache = titleListCache;
		self->cached = cached;
		self->setting = setting;
		self->account = account;
		self->time = time;
		self->records = records;
	}

	static void NotificationSelector_InitializeNoRecords(NotificationSelector* self, Object* launched, Object* notifications, TitleListCache* titleListCache, Object* cached, Object* setting, Object* account, Object* time)
	{
		NotificationSelector_Initialize(self, launched, notifications, titleListCache, cached, setting, account, time, (Object*)s_guest->recordManager.GetPtr());
	}

	static Result NotificationSelector_Select(NotificationSelector* self, KillerNotification* out, TitleInfo* outTitle, uint8* hasChanged)
	{
		constexpr sint32 MAX_NOTIFICATIONS = 30, MAX_TITLES = 8000, MAX_LAUNCHED = 3072, MAX_LAUNCHED_PER_USER = 256, MAX_RECORDS = 100;
		TempArray<KillerNotification> notifications, current;
		TempArray<TitleInfo> titles, launched;
		TempArray<Setting> setting;
		TempArray<AccountInfo> accounts;
		TempArray<TransferRecord> records;
		RETURN_IF_FAILED(notifications.Create(MAX_NOTIFICATIONS));
		RETURN_IF_FAILED(current.Create(1));
		RETURN_IF_FAILED(titles.Create(MAX_TITLES));
		RETURN_IF_FAILED(launched.Create(MAX_LAUNCHED));
		RETURN_IF_FAILED(setting.Create(1));
		RETURN_IF_FAILED(accounts.Create(1));
		RETURN_IF_FAILED(records.Create(MAX_RECORDS));
		Call(self->cached, DESERIALIZE, current.get(), 1); // none: it stays empty
		StackAllocator<sint32be> count;
		*count.GetPointer() = 0;
		RETURN_IF_FAILED(Call(self->notifications, 0, notifications.get(), count.GetPointer(), MAX_NOTIFICATIONS));
		const sint32 numNotifications = std::clamp<sint32>(*count.GetPointer(), 0, MAX_NOTIFICATIONS);
		RETURN_IF_FAILED(Call(self->setting, 0, setting.get()));
		RETURN_IF_FAILED(Call(self->account, 0, accounts.get()));
		TitleListCache_Get(self->titleListCache, titles.get(), count.GetPointer(), 0, MAX_TITLES);
		const sint32 numTitles = std::clamp<sint32>(*count.GetPointer(), 0, MAX_TITLES);
		RETURN_IF_FAILED(GetMergedLaunchedTitleList(launched.get(), count.GetPointer(), MAX_LAUNCHED, MAX_LAUNCHED_PER_USER, self->launched));
		const sint32 numLaunched = std::clamp<sint32>(*count.GetPointer(), 0, MAX_LAUNCHED);
		const sint32 numRecords = std::clamp<sint32>(Call(self->records, 4), 0, MAX_RECORDS);
		Call(self->records, 5, records.get(), numRecords);
		StackAllocator<sint64be> now;
		StackAllocator<uint32be> isNetworkTime;
		RETURN_IF_FAILED(Call(self->time, 0, now.GetPointer(), isNetworkTime.GetPointer()));
		SelectionInput in{{titles.get(), (size_t)numTitles}, {launched.get(), (size_t)numLaunched}, setting.get(), accounts.get(), *now.GetPointer(), {records.get(), (size_t)numRecords}};
		RETURN_IF_FAILED(SelectNotification(outTitle, out, {notifications.get(), (size_t)numNotifications}, in));
		*hasChanged = out->id != current->id;
		return OK;
	}

	/* the ten titles of the quick start menu */

	static bool IsInWhiteList(const WhiteList& list, const TitleInfo& title)
	{
		for (sint32 i = 0; i < std::min<sint32>(list.numAppTypes, 50); i++)
		{
			if (list.appTypes[i] == title.appType)
				return true;
		}
		for (sint32 i = 0; i < std::min<sint32>(list.numTitleIds, 50); i++)
		{
			if (list.titleIds[i] == title.titleId)
				return true;
		}
		return false;
	}

	static Result SelectQuickStartTitlesWithout(TitleInfo* out, sint32be* outCount, sint32 max, TitleInfo* titles, sint32 numTitles, TitleInfo* defaults, sint32 numDefaults, TitleInfo* preferential, sint32 numPreferential, WhiteList* whiteList, TitleInfo* blackList, sint32 numBlackList)
	{
		std::vector<TitleInfo> candidates;
		for (const TitleInfo& title : std::span(titles, numTitles))
		{
			if (!FindTitle({blackList, (size_t)numBlackList}, title.titleId))
				candidates.push_back(title);
		}
		for (const TitleInfo& title : std::span(defaults, numDefaults))
			candidates.emplace_back(title).kind = KIND_DEFAULT;

		sint32 count = 0;
		for (const TitleInfo& title : candidates)
		{
			if (count == max)
				break;
			if (title.kind < KIND_INSTALLED || title.kind > KIND_DEFAULT || FindTitle({out, (size_t)count}, title.titleId) || !IsInWhiteList(*whiteList, title))
				continue;
			out[count++] = title;
		}
		sint32 place = 9; // these get the last places, whatever is there
		for (sint32 i = numPreferential - 1; i >= 0 && place >= 0; i--)
		{
			if (!FindTitle({out, (size_t)count}, preferential[i].titleId))
				out[place--] = preferential[i];
		}
		*outCount = count;
		return OK;
	}

	static Result SelectQuickStartTitles(TitleInfo* out, sint32be* outCount, sint32 max, TitleInfo* titles, sint32 numTitles, TitleInfo* defaults, sint32 numDefaults, TitleInfo* preferential, sint32 numPreferential, WhiteList* whiteList)
	{
		return SelectQuickStartTitlesWithout(out, outCount, max, titles, numTitles, defaults, numDefaults, preferential, numPreferential, whiteList, nullptr, 0);
	}


	static QuickStartSelector* QuickStartSelector_ctor(QuickStartSelector* self)
	{
		if (!self && !(self = (QuickStartSelector*)New(sizeof(QuickStartSelector))))
			return nullptr;
		self->vtable = VTableOf(VT::QuickStartSelector);
		self->preferential = &s_guest->preferential;
		self->defaults = &s_guest->defaults;
		self->whiteList = MEMPTR<Object>(GetDefaultWhiteListAccessorPS5());
		self->titleListCache = &s_guest->titleListCache;
		self->setting = &s_guest->setting;
		self->blackList = &s_guest->blackList;
		return self;
	}

	static void QuickStartSelector_InitializeAll(QuickStartSelector* self, Object* preferential, Object* defaults, Object* whiteList, TitleListCache* titleListCache, Object* setting, Object* blackList)
	{
		self->preferential = preferential;
		self->defaults = defaults;
		self->whiteList = whiteList;
		self->titleListCache = titleListCache;
		self->setting = setting;
		self->blackList = blackList;
	}

	static void QuickStartSelector_Initialize(QuickStartSelector* self, Object* preferential, Object* defaults, Object* whiteList, TitleListCache* titleListCache, Object* setting)
	{
		QuickStartSelector_InitializeAll(self, preferential, defaults, whiteList, titleListCache, setting, &s_guest->blackList);
	}

	static Result QuickStartSelector_Select(QuickStartSelector* self, TitleInfo* out, sint32 max)
	{
		constexpr sint32 NUM_DEFAULTS = 10, MAX_PREFERENTIAL = 10, MAX_TITLES = 8000, MAX_BLACK_LIST = 100;
		TempArray<TitleInfo> preferential, titles, defaults, blackList;
		TempArray<WhiteList> whiteList;
		RETURN_IF_FAILED(preferential.Create(MAX_PREFERENTIAL));
		RETURN_IF_FAILED(titles.Create(MAX_TITLES));
		RETURN_IF_FAILED(defaults.Create(NUM_DEFAULTS));
		RETURN_IF_FAILED(whiteList.Create(1));
		RETURN_IF_FAILED(blackList.Create(MAX_BLACK_LIST));
		StackAllocator<sint32be> count;
		TitleListCache_Get(self->titleListCache, titles.get(), count.GetPointer(), 0, MAX_TITLES);
		const sint32 numTitles = std::clamp<sint32>(*count.GetPointer(), 0, MAX_TITLES);
		StackAllocator<Setting> setting;
		RETURN_IF_FAILED(Call(self->setting, 0, setting.GetPointer()));
		RETURN_IF_FAILED(Call(self->defaults, 0, defaults.get(), NUM_DEFAULTS, (uint32)setting->productArea));
		RETURN_IF_FAILED(Call(self->whiteList, 0, whiteList.get()));
		*count.GetPointer() = 0;
		RETURN_IF_FAILED(Call(self->preferential, 0, preferential.get(), count.GetPointer(), MAX_PREFERENTIAL, (uint32)setting->productArea));
		const sint32 numPreferential = std::clamp<sint32>(*count.GetPointer(), 0, MAX_PREFERENTIAL);
		*count.GetPointer() = 0;
		RETURN_IF_FAILED(Call(self->blackList, 0, blackList.get(), count.GetPointer(), MAX_BLACK_LIST));
		const sint32 numBlackList = std::clamp<sint32>(*count.GetPointer(), 0, MAX_BLACK_LIST);
		return SelectQuickStartTitlesWithout(out, count.GetPointer(), max, titles.get(), numTitles, defaults.get(), NUM_DEFAULTS, preferential.get(), numPreferential, whiteList.get(), blackList.get(), numBlackList);
	}

	/* the three files that the menu starts from */

	static CacheManager* CacheManager_ctor(CacheManager* self)
	{
		if (!self && !(self = (CacheManager*)New(sizeof(CacheManager))))
			return nullptr;
		self->titles = (Object*)&s_guest->quickStartSerializer;
		self->notification = (Object*)&s_guest->notificationSerializer;
		self->jumpTitle = (Object*)&s_guest->jumpTitleSerializer;
		return self;
	}

	static void CacheManager_Initialize(CacheManager* self, Object* titles, Object* notification, Object* jumpTitle)
	{
		self->titles = titles;
		self->notification = notification;
		self->jumpTitle = jumpTitle;
	}

	static Result CacheManager_GetQuickStart(CacheManager* self, TitleInfo* out, sint32 count)
	{
		StackAllocator<uint32be> stored;
		*stored.GetPointer() = 0;
		Call(self->titles, GET_COUNT, stored.GetPointer());
		if (*stored.GetPointer() < (uint32)count)
		{
			for (sint32 i = 0; i < count; i++)
				TitleInfo_GetEmptyValue(out + i);
			return OK;
		}
		return Call(self->titles, DESERIALIZE, out, count);
	}

	static Result CacheManager_GetNotification(CacheManager* self, KillerNotification* notification, TitleInfo* title)
	{
		StackAllocator<uint32be> numNotifications, numTitles;
		*numNotifications.GetPointer() = 0;
		*numTitles.GetPointer() = 0;
		Call(self->notification, GET_COUNT, numNotifications.GetPointer());
		Call(self->jumpTitle, GET_COUNT, numTitles.GetPointer());
		if (*numNotifications.GetPointer() == 0 || *numTitles.GetPointer() == 0)
		{
			KillerNotification_GetEmptyValue(notification);
			TitleInfo_GetEmptyValue(title);
			return OK;
		}
		RETURN_IF_FAILED(Call(self->notification, DESERIALIZE, notification, 1));
		return Call(self->jumpTitle, DESERIALIZE, title, 1);
	}

	static Result CacheManager_Get(CacheManager* self, TitleInfo* titles, sint32 count, KillerNotification* notification, TitleInfo* jumpTitle)
	{
		RETURN_IF_FAILED(CacheManager_GetNotification(self, notification, jumpTitle));
		return CacheManager_GetQuickStart(self, titles, count);
	}

	static Result CacheManager_Store(CacheManager* self, const TitleInfo* titles, sint32 count, const KillerNotification* notification, const TitleInfo* jumpTitle)
	{
		RETURN_IF_FAILED(Call(self->titles, SERIALIZE, titles, count));
		RETURN_IF_FAILED(Call(self->notification, SERIALIZE, notification, 1));
		return Call(self->jumpTitle, SERIALIZE, jumpTitle, 1);
	}

	static Result CacheManager_SetupInitialCache(CacheManager* self)
	{
		constexpr uint32 NUM_TITLES = 10;
		StackAllocator<uint32be> count;
		*count.GetPointer() = 0;
		StackAllocator<TitleInfo, NUM_TITLES> empty;
		memset(empty.GetPointer(), 0, NUM_TITLES * sizeof(TitleInfo));
		RETURN_IF_FAILED(Call(self->titles, GET_COUNT, count.GetPointer()));
		if (*count.GetPointer() == 0)
			RETURN_IF_FAILED(Call(self->titles, SERIALIZE, empty.GetPointer(), NUM_TITLES));
		*count.GetPointer() = 0;
		RETURN_IF_FAILED(Call(self->notification, GET_COUNT, count.GetPointer()));
		if (*count.GetPointer() == 0)
		{
			TempArray<KillerNotification> notification;
			RETURN_IF_FAILED(notification.Create(1));
			RETURN_IF_FAILED(Call(self->notification, SERIALIZE, notification.get(), 1));
			RETURN_IF_FAILED(Call(self->jumpTitle, SERIALIZE, empty.GetPointer(), 1));
		}
		return OK;
	}

	/* launch information: what the GamePad's menu may start, by number */

	constexpr uint64 FIRST_LAUNCH_ID = 0x1000000000000000;
	constexpr uint32 LAUNCH_HASHED = sizeof(LaunchDatabaseHeader); // then the entries, then SHA-1

	static uint32 LaunchDatabaseSize(uint32 maxEntries) { return LAUNCH_HASHED + maxEntries * sizeof(LaunchEntry) + SHA_DIGEST_LENGTH; }

	static LaunchDatabase* LaunchDatabase_ctor(LaunchDatabase* self)
	{
		if (!self && !(self = (LaunchDatabase*)New(sizeof(LaunchDatabase))))
			return nullptr;
		self->currentId = nullptr;
		self->index = nullptr;
		self->maxEntries = nullptr;
		self->data = nullptr;
		self->entries = nullptr;
		self->systemEntries = nullptr;
		return self;
	}

	static void LaunchDatabase_Finalize(LaunchDatabase* self)
	{
		Free(self->data.GetPtr());
		self->data = nullptr;
	}

	static void LaunchDatabase_Attach(LaunchDatabase* self, uint8* data, LaunchEntry* systemEntries, uint32 numSystemEntries)
	{
		LaunchDatabaseHeader* header = (LaunchDatabaseHeader*)data;
		self->data = data;
		self->currentId = &header->currentId;
		self->index = &header->index;
		self->maxEntries = &header->maxEntries;
		self->entries = (LaunchEntry*)(header + 1);
		self->systemEntries = systemEntries;
		self->numSystemEntries = numSystemEntries;
	}

	static Result LaunchDatabase_LoadInitial(LaunchDatabase* self, uint32 maxEntries, LaunchEntry* systemEntries, uint32 numSystemEntries)
	{
		MEMPTR<uint8> data;
		RETURN_IF_FAILED(AllocateArray(data, LaunchDatabaseSize(maxEntries)));
		memset(data.GetPtr(), 0xFF, LaunchDatabaseSize(maxEntries));
		LaunchDatabaseHeader* header = (LaunchDatabaseHeader*)data.GetPtr();
		memcpy(header->magic, "LIDB", 4);
		header->version = 1;
		header->maxEntries = maxEntries;
		header->index = 0;
		header->currentId = FIRST_LAUNCH_ID;
		LaunchDatabase_Attach(self, data, systemEntries, numSystemEntries);
		return OK;
	}

	static LaunchEntry* GetSystemEntries(uint32 region) { return region < 3 ? s_guest->systemEntries[region] : nullptr; }

	static Result LaunchDatabase_LoadInitialForRegion(LaunchDatabase* self, uint32 maxEntries, uint32 region)
	{
		return LaunchDatabase_LoadInitial(self, maxEntries, GetSystemEntries(region), 2);
	}

	static Result LaunchDatabase_Load(LaunchDatabase* self, Object* stream, LaunchEntry* systemEntries, uint32 numSystemEntries)
	{
		StackAllocator<uint32be> sizeOut;
		*sizeOut.GetPointer() = 0;
		RETURN_IF_FAILED(Call(MEMPTR<Object>(stream), STREAM_GET_SIZE, sizeOut.GetPointer()));
		const uint32 size = *sizeOut.GetPointer();
		MEMPTR<uint8> data;
		RETURN_IF_FAILED(AllocateArray(data, size));
		auto fail = [&](Result r) { Free(data.GetPtr()); return r; };
		StackAllocator<sint32be> read;
		if (const Result r = Call(MEMPTR<Object>(stream), STREAM_READ, read.GetPointer(), data, size); Failed(r))
			return fail(r);
		const LaunchDatabaseHeader* header = (const LaunchDatabaseHeader*)data.GetPtr();
		if (size < LaunchDatabaseSize(0) || memcmp(header->magic, "LIDB", 4) != 0)
			return fail(0xA181F480);
		if (header->version != 1)
			return fail(0xA181F580);
		uint8 hash[SHA_DIGEST_LENGTH];
		SHA1(data.GetPtr(), size - SHA_DIGEST_LENGTH, hash);
		if (memcmp(hash, data.GetPtr() + size - SHA_DIGEST_LENGTH, sizeof(hash)) != 0 || LAUNCH_HASHED + (uint64)header->maxEntries * sizeof(LaunchEntry) + SHA_DIGEST_LENGTH > size)
			return fail(0xA181F500);
		LaunchDatabase_Attach(self, data, systemEntries, numSystemEntries);
		return OK;
	}

	static Result LaunchDatabase_LoadForRegion(LaunchDatabase* self, Object* stream, uint32 region)
	{
		return LaunchDatabase_Load(self, stream, GetSystemEntries(region), 2);
	}

	static Result LaunchDatabase_Store(LaunchDatabase* self, Object* stream)
	{
		const uint32 size = LaunchDatabaseSize(*self->maxEntries);
		SHA1(self->data.GetPtr(), size - SHA_DIGEST_LENGTH, self->data.GetPtr() + size - SHA_DIGEST_LENGTH);
		StackAllocator<sint32be> written;
		return Call(MEMPTR<Object>(stream), STREAM_WRITE, written.GetPointer(), self->data, size);
	}

	static uint64 LaunchDatabase_Register(LaunchDatabase* self, const LaunchInfo* info)
	{
		const uint64 id = *self->currentId;
		LaunchEntry& entry = self->entries[*self->index];
		entry.id = id;
		memcpy(&entry.info, info, sizeof(LaunchInfo));
		*self->currentId = FIRST_LAUNCH_ID | ((id + 1) & (FIRST_LAUNCH_ID - 1));
		*self->index = (*self->index + 1) % *self->maxEntries;
		return id;
	}

	static LaunchEntry* LaunchDatabase_Find(LaunchDatabase* self, uint64 id)
	{
		for (uint32 i = 0; i < *self->maxEntries; i++)
		{
			if (self->entries[i].id == id)
				return &self->entries[i];
		}
		return nullptr;
	}

	static Result LaunchDatabase_Unregister(LaunchDatabase* self, uint64 id)
	{
		LaunchEntry* entry = LaunchDatabase_Find(self, id);
		if (!entry)
			return 0xA1822680;
		entry->id = ~0ull;
		return OK;
	}

	static Result LaunchDatabase_GetById(LaunchDatabase* self, LaunchInfo* out, uint64 id)
	{
		const LaunchEntry* entry = LaunchDatabase_Find(self, id);
		for (uint32 i = 0; !entry && self->systemEntries && i < self->numSystemEntries; i++)
		{
			if (self->systemEntries[i].id == id)
				entry = &self->systemEntries[i];
		}
		if (!entry)
			return 0xA1822680;
		memcpy(out, &entry->info, sizeof(LaunchInfo));
		return OK;
	}

	static void LaunchDatabase_Clear(LaunchDatabase* self)
	{
		memset(self->entries.GetPtr(), 0xFF, *self->maxEntries * sizeof(LaunchEntry));
		*self->index = 0;
	}

	static uint32 LaunchDatabase_GetEntryCount(LaunchDatabase* self) { return *self->index; }
	static uint64 LaunchDatabase_GetCurrentId(LaunchDatabase* self) { return *self->currentId; }

	static uint32 LaunchDatabase_List(LaunchDatabase* self, LaunchEntry* out, uint32 count)
	{
		if (count > *self->maxEntries)
			count = *self->index;
		memcpy(out, self->entries.GetPtr(), count * sizeof(LaunchEntry));
		return count;
	}

	/* which notification went to the GamePad, and when */

	constexpr uint32 MAX_TRANSFER_RECORDS = 100;

	static Result Records_Allocate(RecordsData* self)
	{
		RETURN_IF_FAILED(AllocateArray(self->records, self->header.max));
		if (self->records)
			memset(self->records.GetPtr(), 0, self->header.max * sizeof(TransferRecord));
		return OK;
	}

	static Result Records_LoadInitial(RecordsData* self)
	{
		memcpy(self->header.magic, "SLKR", 4);
		self->header.version = 0;
		self->header.start = 0;
		self->header.max = MAX_TRANSFER_RECORDS;
		self->header.count = 0;
		return Records_Allocate(self);
	}

	static Result Records_Load(RecordsData* self, Object* stream)
	{
		StackAllocator<uint32be> sizeOut;
		*sizeOut.GetPointer() = 0;
		RETURN_IF_FAILED(Call(MEMPTR<Object>(stream), STREAM_GET_SIZE, sizeOut.GetPointer()));
		RETURN_IF_FAILED(Call(MEMPTR<Object>(stream), STREAM_SEEK, 0, 0));
		const uint32 size = *sizeOut.GetPointer();
		TempArray<uint8> file;
		RETURN_IF_FAILED(file.Create(size));
		StackAllocator<sint32be> read;
		RETURN_IF_FAILED(Call(MEMPTR<Object>(stream), STREAM_READ, read.GetPointer(), file.get(), size));
		if (size < sizeof(RecordsHeader))
			return 0xA1812C80;
		const RecordsHeader* header = (const RecordsHeader*)file.get();
		if (header->version != 0)
			return 0xA1812D80;
		const uint64 hashedSize = sizeof(RecordsHeader) + (uint64)header->max * sizeof(TransferRecord);
		if (size < hashedSize + SHA256_DIGEST_LENGTH || header->max == 0 || header->count > header->max || header->start >= header->max)
			return 0xA1812C80;
		uint8 hash[SHA256_DIGEST_LENGTH];
		SHA256(file.get(), hashedSize, hash);
		if (memcmp(hash, file.get() + hashedSize, sizeof(hash)) != 0)
			return 0xA1812D00;
		self->header = *header;
		RETURN_IF_FAILED(Records_Allocate(self));
		memcpy(self->records.GetPtr(), header + 1, self->header.max * sizeof(TransferRecord));
		return OK;
	}

	static Result Records_Store(const RecordsData* self, Object* stream)
	{
		const uint32 recordsSize = self->header.max * sizeof(TransferRecord);
		const uint32 hashedSize = sizeof(RecordsHeader) + recordsSize;
		TempArray<uint8> file;
		RETURN_IF_FAILED(file.Create(hashedSize + SHA256_DIGEST_LENGTH));
		memcpy(file.get(), &self->header, sizeof(RecordsHeader));
		if (self->records)
			memcpy(file.get() + sizeof(RecordsHeader), self->records.GetPtr(), recordsSize);
		SHA256(file.get(), hashedSize, file.get() + hashedSize);
		RETURN_IF_FAILED(Call(MEMPTR<Object>(stream), STREAM_SEEK, 0, 0));
		StackAllocator<sint32be> written;
		return Call(MEMPTR<Object>(stream), STREAM_WRITE, written.GetPointer(), file.get(), hashedSize + SHA256_DIGEST_LENGTH);
	}

	static void Records_Finalize(RecordsData* self)
	{
		Free(self->records.GetPtr());
		self->records = nullptr;
	}

	static uint32 Records_GetCount(const RecordsData* self) { return self->header.count; }

	static uint32 Records_Get(const RecordsData* self, TransferRecord* out, uint32 count)
	{
		const uint32 n = std::min<uint32>(count, self->header.count);
		for (uint32 i = 0; i < n; i++)
		{
			const TransferRecord& record = self->records[i]; // as they are stored, not from the oldest on
			out[i].id = record.id;
			out[i].time = (uint64)record.time / 1000000;
		}
		return n;
	}

	static void Records_Add(RecordsData* self, uint32 id, sint64 time)
	{
		RecordsHeader& header = self->header;
		TransferRecord& record = self->records[(header.start + header.count) % header.max];
		record.id = id;
		record.time = time;
		if (header.count < header.max)
			header.count = header.count + 1;
		else
			header.start = (header.start + 1) % header.max;
	}

	static Result Records_Register(RecordsData* self, const TransferRecord* records, uint32 count)
	{
		for (uint32 i = 0; i < count; i++)
			Records_Add(self, records[i].id, records[i].time * 1000000);
		return OK;
	}

	static Result Records_RegisterIds(RecordsData* self, const uint32be* ids, uint32 count)
	{
		StackAllocator<sint64be> now;
		StackAllocator<uint32be> isNetworkTime;
		RETURN_IF_FAILED(Call(self->time, 0, now.GetPointer(), isNetworkTime.GetPointer()));
		for (uint32 i = 0; i < count; i++)
			Records_Add(self, ids[i], *now.GetPointer());
		return OK;
	}

	static void RecordsData_dtor(RecordsData* self, uint32 flags)
	{
		if (!self)
			return;
		Records_Finalize(self);
		DeletingDestructor(self, flags);
	}

	static RecordsData* RecordsData_ctor(RecordsData* self)
	{
		memset(self, 0, sizeof(RecordsData));
		self->time = &s_guest->time;
		self->vtable = VTableOf(VT::RecordsData);
		return self;
	}

	static RecordsData* NewRecordsData()
	{
		void* memory = New(sizeof(RecordsData));
		return memory ? RecordsData_ctor((RecordsData*)memory) : nullptr;
	}

	static void DestroyRecordsData(MEMPTR<RecordsData>& data)
	{
		if (data)
			PPCCoreCallback(data->vtable[1].function.GetMPTR(), data, 3);
		data = nullptr;
	}

	static RecordManager* RecordManager_ctor(RecordManager* self)
	{
		if (!self && !(self = (RecordManager*)New(sizeof(RecordManager))))
			return nullptr;
		self->vtable = VTableOf(VT::RecordManager);
		self->data = NewRecordsData();
		return self;
	}

	static void RecordManager_dtor(RecordManager* self, uint32 flags)
	{
		if (!self)
			return;
		self->vtable = VTableOf(VT::RecordManager);
		DestroyRecordsData(self->data);
		DeletingDestructor(self, flags);
	}

	static void* RecordManagerInternal_new(uint32 size) { return Allocate(size, 64); }
	static void RecordManagerInternal_delete(void* memory) { Free(memory); }

	static RecordManagerInternal* RecordManagerInternal_ctor(RecordManagerInternal* self)
	{
		if (!self && !(self = (RecordManagerInternal*)RecordManagerInternal_new(sizeof(RecordManagerInternal))))
			return nullptr;
		self->vtable = VTableOf(VT::RecordManagerInternal);
		void* memory = Allocate(sizeof(RecordsData), 64);
		self->data = memory ? RecordsData_ctor((RecordsData*)memory) : nullptr;
		return self;
	}

	static void RecordManagerInternal_dtor(RecordManagerInternal* self, uint32 flags)
	{
		if (!self)
			return;
		self->vtable = VTableOf(VT::RecordManagerInternal);
		if (self->data)
		{
			PPCCoreCallback(self->data->vtable[1].function.GetMPTR(), self->data, 2);
			Free(self->data.GetPtr());
			self->data = nullptr;
		}
		if (flags & 1)
			RecordManagerInternal_delete(self);
	}

	static void RecordManagerInternal_Initialize(RecordManagerInternal* self, Object* time) { self->data->time = time; }

	template<typename T> static Result Manager_Load(T* self, Object* stream) { return Records_Load(self->data, stream); }
	template<typename T> static Result Manager_LoadInitial(T* self) { return Records_LoadInitial(self->data); }
	template<typename T> static Result Manager_Store(T* self, Object* stream) { return Records_Store(self->data, stream); }
	template<typename T> static void Manager_Finalize(T* self) { Records_Finalize(self->data); }
	template<typename T> static uint32 Manager_GetRecordCount(T* self) { return Records_GetCount(self->data); }
	template<typename T> static uint32 Manager_GetRecords(T* self, TransferRecord* out, uint32 count) { return Records_Get(self->data, out, count); }
	template<typename T> static Result Manager_RegisterRecords(T* self, const TransferRecord* records, uint32 count) { return Records_Register(self->data, records, count); }
	template<typename T> static Result Manager_RegisterIds(T* self, const uint32be* ids, uint32 count) { return Records_RegisterIds(self->data, ids, count); }

	/* conditions and the GamePad */

	static Condition* Condition_ctor(Condition* self)
	{
		if (!self && !(self = (Condition*)New(sizeof(Condition))))
			return nullptr;
		self->vtable = VTableOf(VT::Condition);
		self->setting = &s_guest->setting;
		self->updatePackage = &s_guest->updatePackage;
		self->previousTime = (Object*)&s_guest->previousTimeSerializer;
		self->time = &s_guest->time;
		return self;
	}

	static void Condition_Initialize(Condition* self, Object* setting, Object* updatePackage, Object* previousTime, Object* time)
	{
		self->setting = setting;
		self->updatePackage = updatePackage;
		self->previousTime = previousTime;
		self->time = time;
	}

	static uint32 Condition_GetEnability(const Condition* self)
	{
		StackAllocator<Setting> setting;
		return Failed(Call(self->setting, 0, setting.GetPointer())) ? 0 : setting->enabled;
	}

	static uint32 Condition_NeedsUpdate(const Condition* self) { return Call(self->updatePackage, 1); }

	static Result Condition_GetPreviousSendingTime(const Condition* self, sint64be* time)
	{
		StackAllocator<uint32be> count;
		*count.GetPointer() = 0;
		RETURN_IF_FAILED(Call(self->previousTime, GET_COUNT, count.GetPointer()));
		if (*count.GetPointer() == 0)
		{
			*time = 0;
			return OK;
		}
		return Call(self->previousTime, DESERIALIZE, time, 1);
	}

	static Result Condition_StoreCurrentTime(const Condition* self)
	{
		StackAllocator<sint64be> now;
		RETURN_IF_FAILED(Call(self->time, 1, now.GetPointer()));
		return Call(self->previousTime, SERIALIZE, now.GetPointer(), 1);
	}

	enum TransferrerFunction { TRANSFER_DEPRECATED, TRANSFER, CANCEL_TRANSFER, INVALIDATE_NOTIFICATION, DISPLAY_NOTIFICATION };
	constexpr uint32 TRANSFERABLE_INFO_SIZE = 0xC1934;

	static DrcManager* DrcManager_ctor(DrcManager* self)
	{
		if (!self && !(self = (DrcManager*)New(sizeof(DrcManager))))
			return nullptr;
		self->vtable = VTableOf(VT::DrcManager);
		self->transferrer = s_guest->currentTransferrer;
		self->setting = &s_guest->setting;
		self->time = &s_guest->time;
		return self;
	}

	static void DrcManager_Initialize(DrcManager* self, Object* transferrer, Object* setting, Object* time)
	{
		self->transferrer = transferrer;
		self->setting = setting;
		self->time = time;
	}

	static Result DrcManager_CancelTransfer(DrcManager* self) { return Call(self->transferrer, CANCEL_TRANSFER); }
	static Result DrcManager_TransferDeprecated(DrcManager* self, const void* info, uint32 a, uint32 b) { return Call(self->transferrer, TRANSFER_DEPRECATED, info, TRANSFERABLE_INFO_SIZE, a & 0xFF, b & 0xFF); }
	static Result DrcManager_Transfer(DrcManager* self, const void* info, uint32 a, uint32 mode) { return Call(self->transferrer, TRANSFER, info, TRANSFERABLE_INFO_SIZE, a & 0xFF, mode); }

	static Result DrcManager_PushNotification(DrcManager* self, uint8* wasSent, const KillerNotification* kn, uint32 ignoresInterval, uint32 isQuiet, sint64 previousTime)
	{
		TempArray<Setting> setting;
		RETURN_IF_FAILED(setting.Create(1));
		RETURN_IF_FAILED(Call(self->setting, 0, setting.get()));
		StackAllocator<sint64be> nowOut;
		RETURN_IF_FAILED(Call(self->time, 1, nowOut.GetPointer()));
		StackAllocator<uint32be> isEmpty;
		RETURN_IF_FAILED(KillerNotification_CheckEmptyValue((uint8*)isEmpty.GetPointer(), kn));
		const sint64 now = *nowOut.GetPointer();

		const sint64 hours = now / (3600 * SECOND);
		const uint32 weekday = (hours / 24 + 6) % 7; // the clock starts at a Saturday
		const bool isInSlot = ((setting->pushTimeSlot >> (24 + weekday)) & 1) && ((setting->pushTimeSlot >> (hours % 24)) & 1);
		const bool pushes = setting->push && !(isQuiet & 0xFF) && isInSlot;
		const bool lights = setting->light != 0;
		*wasSent = 0;
		if (!setting->advertisement || *(uint8*)isEmpty.GetPointer() || kn->isSilent)
			return OK;
		if (!(ignoresInterval & 0xFF) && now < previousTime + setting->pushInterval * 60 * SECOND)
			return OK;
		if (!pushes && !lights)
			return OK;
		RETURN_IF_FAILED(Call(self->transferrer, DISPLAY_NOTIFICATION, (uint32)kn->id, (uint32)pushes, (uint32)lights));
		*wasSent = 1;
		return OK;
	}

	/* the pictures a GamePad shows while the console is off: 8 bits a pixel after a palette of 256 colours, top row first */

	constexpr uint32 PALETTE_SIZE = 256 * 4;
	constexpr Result ERROR_BAD_ICON = 0xC1803280;

	struct Color
	{
		uint8 b, g, r, a;
	};
	static_assert(sizeof(Color) == 4);

	struct Canvas
	{
		sint32 width;
		sint32 height;
		std::vector<Color> pixels; // a: 0 where nothing was drawn

		Canvas(sint32 width, sint32 height) : width(width), height(height), pixels(width * height, Color{}) {}

		// a 128x128 icon, whose first row is the lowest one, made smaller and laid over a grey
		void DrawIcon(const uint8* tga, sint32 left, sint32 top, sint32 size, uint8 background)
		{
			constexpr sint32 SOURCE = 128;
			const Color* source = (const Color*)(tga + 18);
			for (sint32 y = 0; y < size; y++)
			{
				const sint32 fromY = y * SOURCE / size, toY = std::max(fromY + 1, ((y + 1) * SOURCE + size - 1) / size);
				for (sint32 x = 0; x < size; x++)
				{
					const sint32 fromX = x * SOURCE / size, toX = std::max(fromX + 1, ((x + 1) * SOURCE + size - 1) / size);
					uint32 sum[3]{}, count = 0;
					for (sint32 v = fromY; v < toY; v++)
					{
						for (sint32 u = fromX; u < toX; u++, count++)
						{
							const Color& c = source[(SOURCE - 1 - v) * SOURCE + u];
							const uint32 rest = background * (255 - c.a);
							sum[0] += (c.b * c.a + rest) / 255;
							sum[1] += (c.g * c.a + rest) / 255;
							sum[2] += (c.r * c.a + rest) / 255;
						}
					}
					pixels[(top + y) * width + left + x] = {(uint8)(sum[0] / count), (uint8)(sum[1] / count), (uint8)(sum[2] / count), 255};
				}
			}
		}
	};

	// Chooses up to maxColors colours for what was drawn (median cut) and gives each pixel's; "empty" where nothing was
	static std::vector<uint8> Quantize(const Canvas& canvas, Color* palette, uint32 maxColors, uint8 empty)
	{
		struct Bin
		{
			uint32 count = 0;
			uint32 sum[3]{};
		};
		const auto binOf = [](const Color& c) { return (uint32)(c.b >> 3) << 10 | (uint32)(c.g >> 3) << 5 | c.r >> 3; };
		std::vector<Bin> bins(1 << 15);
		for (const Color& c : canvas.pixels)
		{
			if (!c.a)
				continue;
			Bin& bin = bins[binOf(c)];
			bin.count++;
			bin.sum[0] += c.b;
			bin.sum[1] += c.g;
			bin.sum[2] += c.r;
		}
		std::vector<uint16> used;
		for (uint32 i = 0; i < bins.size(); i++)
		{
			if (bins[i].count)
				used.emplace_back(i);
		}
		const auto channel = [](uint16 bin, uint32 c) { return (bin >> (10 - 5 * c)) & 31; };
		struct Box
		{
			size_t begin, end;
			uint32 axis = 0, range = 0;
			uint64 count = 0;
		};
		const auto measure = [&](size_t begin, size_t end) {
			Box box{begin, end};
			for (size_t i = begin; i < end; i++)
				box.count += bins[used[i]].count;
			for (uint32 c = 0; c < 3; c++)
			{
				uint32 low = 31, high = 0;
				for (size_t i = begin; i < end; i++)
				{
					low = std::min<uint32>(low, channel(used[i], c));
					high = std::max<uint32>(high, channel(used[i], c));
				}
				if (high - low > box.range || (c == 0 && high > low))
				{
					box.range = high - low;
					box.axis = c;
				}
			}
			return box;
		};
		std::vector<Box> boxes;
		if (!used.empty())
			boxes.emplace_back(measure(0, used.size()));
		while (!boxes.empty() && boxes.size() < maxColors)
		{
			auto widest = std::max_element(boxes.begin(), boxes.end(), [](const Box& a, const Box& b) { return a.range * a.count < b.range * b.count; });
			if (widest->range == 0)
				break;
			const Box box = *widest;
			std::sort(used.begin() + box.begin, used.begin() + box.end, [&](uint16 a, uint16 b) { return std::pair(channel(a, box.axis), a) < std::pair(channel(b, box.axis), b); });
			size_t middle = box.begin;
			for (uint64 count = 0; middle < box.end - 1; middle++)
			{
				count += bins[used[middle]].count;
				if (count * 2 >= box.count)
					break;
			}
			middle = std::min(middle + 1, box.end - 1);
			*widest = measure(box.begin, middle);
			boxes.emplace_back(measure(middle, box.end));
		}
		for (size_t n = 0; n < boxes.size(); n++)
		{
			uint64 sum[3]{};
			for (size_t i = boxes[n].begin; i < boxes[n].end; i++)
			{
				for (uint32 c = 0; c < 3; c++)
					sum[c] += bins[used[i]].sum[c];
			}
			const uint64 count = boxes[n].count;
			palette[n] = {(uint8)(sum[0] / count), (uint8)(sum[1] / count), (uint8)(sum[2] / count), 255};
		}
		std::vector<uint8> out(canvas.pixels.size(), empty);
		if (boxes.empty())
			return out;
		// what a pixel's colour is off by goes to its neighbours (Floyd and Steinberg)
		std::vector<sint16> nearest(1 << 15, -1);
		const auto findNearest = [&](const Color& c) {
			sint16& found = nearest[binOf(c)];
			if (found >= 0)
				return found;
			uint32 best = UINT32_MAX;
			for (size_t n = 0; n < boxes.size(); n++)
			{
				const sint32 b = palette[n].b - c.b, g = palette[n].g - c.g, r = palette[n].r - c.r;
				if (const uint32 distance = b * b + g * g + r * r; distance < best)
				{
					best = distance;
					found = (sint16)n;
				}
			}
			return found;
		};
		std::vector<std::array<sint32, 3>> errors((canvas.width + 2) * 2);
		for (sint32 y = 0; y < canvas.height; y++)
		{
			std::array<sint32, 3>* row = &errors[(y & 1) * (canvas.width + 2) + 1];
			std::array<sint32, 3>* below = &errors[(~y & 1) * (canvas.width + 2) + 1];
			std::fill(below - 1, below + canvas.width + 1, std::array<sint32, 3>{});
			for (sint32 x = 0; x < canvas.width; x++)
			{
				const Color& c = canvas.pixels[y * canvas.width + x];
				if (!c.a)
					continue;
				const sint32 wanted[3] = {c.b + row[x][0] / 16, c.g + row[x][1] / 16, c.r + row[x][2] / 16};
				const sint16 index = findNearest({(uint8)std::clamp(wanted[0], 0, 255), (uint8)std::clamp(wanted[1], 0, 255), (uint8)std::clamp(wanted[2], 0, 255), 255});
				out[y * canvas.width + x] = (uint8)index;
				const sint32 got[3] = {palette[index].b, palette[index].g, palette[index].r};
				for (uint32 i = 0; i < 3; i++)
				{
					const sint32 error = std::clamp(wanted[i], 0, 255) - got[i];
					row[x + 1][i] += error * 7;
					below[x - 1][i] += error * 3;
					below[x][i] += error * 5;
					below[x + 1][i] += error;
				}
			}
		}
		return out;
	}

	static bool IsUsableIcon(const uint8* tga) // true colour, not compressed, 128x128
	{
		return (tga[2] & 3) == 2 && !(tga[2] & 8) && tga[12] == 128 && tga[13] == 0 && tga[14] == 128 && tga[15] == 0;
	}

	static Result CreateAccountSelectSceneImage(uint8* out, MEMPTR<uint8>* icons, sint32 count)
	{
		constexpr sint32 WIDTH = 412, HEIGHT = 206, COLUMNS = 4;
		constexpr uint8 BACKGROUND = 230, NUM_COLORS = 191;
		count = std::clamp(count, 0, 12);
		for (sint32 i = 0; i < count; i++)
		{
			if (!IsUsableIcon(icons[i].GetPtr()))
				return ERROR_BAD_ICON;
		}
		const sint32 size = count > 8 ? 64 : 103;
		Canvas canvas(WIDTH, HEIGHT);
		for (sint32 i = 0; i < count; i++)
			canvas.DrawIcon(icons[i].GetPtr(), i % COLUMNS * size, i / COLUMNS * size, size, BACKGROUND);
		memset(out, 0, PALETTE_SIZE);
		Color* palette = (Color*)out;
		const std::vector<uint8> pixels = Quantize(canvas, palette, NUM_COLORS, NUM_COLORS);
		palette[NUM_COLORS] = {BACKGROUND, BACKGROUND, BACKGROUND, 255};
		memcpy(out + PALETTE_SIZE, pixels.data(), pixels.size());
		return OK;
	}

	// The titles' and accounts' icons in one picture, a notification's banner in the other, with the same palette. The
	// strips at the top have the titles' names on a console; here they stay empty
	static Result CreateQuickStartSceneImages(uint8* outIcons, uint8* outBanner, MEMPTR<uint8>* titleIcons, MEMPTR<uint16be>* names, sint32 numTitles, MEMPTR<uint8>* accountIcons, sint32 numAccounts, const uint8* banner)
	{
		constexpr sint32 WIDTH = 1630, HEIGHT = 129, NAMES_HEIGHT = 52, TITLE_SIZE = 77, ACCOUNT_SIZE = 64, MAX_TITLES = 10, MAX_ACCOUNTS = 12;
		constexpr sint32 BANNER_WIDTH = 854, BANNER_HEIGHT = 85, BANNER_HEADER = 54;
		constexpr sint32 ACCOUNTS_LEFT = MAX_TITLES * TITLE_SIZE, ACCOUNTS_RIGHT = ACCOUNTS_LEFT + MAX_ACCOUNTS * ACCOUNT_SIZE;
		constexpr uint8 BACKGROUND = 247, NUM_COLORS = 217, NAME_COLOR = 222, NAME_BACKGROUND = 223;
		numTitles = std::clamp(numTitles, 0, MAX_TITLES);
		numAccounts = std::clamp(numAccounts, 0, MAX_ACCOUNTS);
		for (sint32 i = 0; i < numAccounts; i++)
		{
			if (!IsUsableIcon(accountIcons[i].GetPtr()))
				return ERROR_BAD_ICON;
		}
		// both in one, so that they share the colours
		Canvas canvas(WIDTH, HEIGHT + BANNER_HEIGHT);
		for (sint32 i = 0; i < numTitles; i++)
			canvas.DrawIcon(titleIcons[i].GetPtr(), i * TITLE_SIZE, NAMES_HEIGHT, TITLE_SIZE, BACKGROUND);
		for (sint32 i = 0; i < numAccounts; i++)
			canvas.DrawIcon(accountIcons[i].GetPtr(), ACCOUNTS_LEFT + i * ACCOUNT_SIZE, NAMES_HEIGHT, ACCOUNT_SIZE, BACKGROUND);
		for (sint32 y = 0; banner && y < BANNER_HEIGHT; y++)
		{
			const Color* row = (const Color*)(banner + BANNER_HEADER) + (BANNER_HEIGHT - 1 - y) * BANNER_WIDTH;
			for (sint32 x = 0; x < BANNER_WIDTH; x++)
				canvas.pixels[(HEIGHT + y) * WIDTH + x] = {row[x].b, row[x].g, row[x].r, 255};
		}
		Color palette[256]{};
		std::vector<uint8> pixels = Quantize(canvas, palette, NUM_COLORS, NUM_COLORS);
		palette[NUM_COLORS] = {BACKGROUND, BACKGROUND, BACKGROUND, 255};
		palette[NAME_COLOR] = {255, 255, 255, 255};
		palette[NAME_BACKGROUND] = {64, 64, 64, 255};
		memset(pixels.data(), NAME_BACKGROUND, NAMES_HEIGHT * WIDTH);
		// around the accounts: the first one's first pixel
		const uint8 edge = pixels[NAMES_HEIGHT * WIDTH + ACCOUNTS_LEFT];
		for (sint32 y = NAMES_HEIGHT; y < HEIGHT; y++)
		{
			const sint32 left = y < NAMES_HEIGHT + ACCOUNT_SIZE ? ACCOUNTS_RIGHT : ACCOUNTS_LEFT;
			memset(&pixels[y * WIDTH + left], edge, WIDTH - left);
		}
		memcpy(outIcons, palette, PALETTE_SIZE);
		memcpy(outIcons + PALETTE_SIZE, pixels.data(), WIDTH * HEIGHT);
		memcpy(outBanner, palette, PALETTE_SIZE);
		for (sint32 y = 0; y < BANNER_HEIGHT; y++)
			memcpy(outBanner + PALETTE_SIZE + y * BANNER_WIDTH, &pixels[(HEIGHT + y) * WIDTH], BANNER_WIDTH);
		return OK;
	}

	static DataCreator* DataCreator_ctor(DataCreator* self)
	{
		if (!self)
			self = (DataCreator*)New(sizeof(DataCreator));
		if (self)
		{
			memset(self, 0, sizeof(DataCreator));
			self->vtable = VTableOf(VT::DataCreator);
		}
		return self;
	}

	static void DataCreator_Initialize(DataCreator* self, Object* iconInfo, Object* account, Object* setting, Object* iconCache)
	{
		self->iconInfo = iconInfo;
		self->account = account;
		self->setting = setting;
		self->iconCache = iconCache;
	}

	// what is sent to the GamePad
	struct TransferableInfo
	{
		static constexpr uint32 NUM_TITLES = 10;
		/* +0x000 */ uint8 numAccounts;
		/* +0x001 */ uint8 defaultAccount;
		/* +0x002 */ uint8 uuids[12][16];
		/* +0x0C2 */ uint8 isNetworkAccount[12];
		/* +0x0CE */ uint8 accountUnknown20[12];
		/* +0x0DA */ uint8 titleLaunchIds[NUM_TITLES][8];
		/* +0x12A */ uint8 isTitleOnDisc[NUM_TITLES];
		/* +0x134 */ uint8 notificationLaunchId[8];
		/* +0x13C */ uint8 notificationId[4];
		/* +0x140 */ uint8 padding[0xC0];
		/* +0x200 */ uint8 accountScene[85896];
		uint8 titlesScene[211294];
		uint8 bannerScene[73614];
		uint8 mainImage[342624];
		uint8 buttonImage[78944];
	};
	static_assert(sizeof(TransferableInfo) == TRANSFERABLE_INFO_SIZE);
	static_assert(offsetof(TransferableInfo, notificationLaunchId) == 308);

	static Result DataCreator_Create(DataCreator* self, TransferableInfo* out, TitleInfo* titles, sint32 count, KillerNotification* notification, TitleInfo* jumpTitle, LaunchDatabase* database)
	{
		constexpr sint32 NUM_TITLES = TransferableInfo::NUM_TITLES;
		TempArray<Setting> setting;
		RETURN_IF_FAILED(setting.Create(1));
		RETURN_IF_FAILED(Call(self->setting, 0, setting.get()));
		TempArray<AccountInfo> account;
		RETURN_IF_FAILED(account.Create(1));
		RETURN_IF_FAILED(Call(self->account, 0, account.get()));
		TempArray<IconInfo> icons;
		RETURN_IF_FAILED(icons.Create(NUM_TITLES));
		RETURN_IF_FAILED(Call(self->iconCache, 3, icons.get(), (sint32)NUM_TITLES));

		memset(out, 0, sizeof(TransferableInfo));
		const uint32 numAccounts = std::min<uint32>(account->count, 12);
		out->numAccounts = (uint8)numAccounts;
		out->defaultAccount = account->defaultIndex;
		for (uint32 i = 0; i < numAccounts; i++)
		{
			const AccountEntry& entry = account->accounts[i];
			memcpy(out->uuids[i], entry.uuid, 16);
			out->isNetworkAccount[i] = entry.isNetworkAccount == 1;
			out->accountUnknown20[i] = entry.unknown20 == 1;
		}
		const auto registerTitle = [&](uint8* outId, const TitleInfo& title, const uint8* parameter) {
			LaunchInfo info;
			memset(&info, 0, sizeof(info));
			info.titleId = title.titleId;
			info.appType = title.appType;
			info.mediaType = title.mediaType == MEDIA_DISC ? MEDIA_ODD : (uint32)title.mediaType;
			if (parameter)
				memcpy(info.parameter, parameter, sizeof(info.parameter));
			const uint64be id = LaunchDatabase_Register(database, &info);
			memcpy(outId, &id, sizeof(id));
			return info.mediaType == MEDIA_ODD;
		};
		for (sint32 i = 0; i < std::min(count, NUM_TITLES); i++)
			out->isTitleOnDisc[i] = registerTitle(out->titleLaunchIds[i], titles[i], nullptr);
		registerTitle(out->notificationLaunchId, *jumpTitle, notification->parameter);
		memcpy(out->notificationId, &notification->id, 4);

		TempArray<MiiIcon> accountIcons;
		RETURN_IF_FAILED(accountIcons.Create(numAccounts));
		TempArray<MEMPTR<uint8>> pointers;
		RETURN_IF_FAILED(pointers.Create(12 + NUM_TITLES * 2));
		MEMPTR<uint8>* accountPointers = pointers.get();
		MEMPTR<uint8>* titlePointers = accountPointers + 12;
		MEMPTR<uint16be>* namePointers = (MEMPTR<uint16be>*)(titlePointers + NUM_TITLES);
		for (uint32 i = 0; i < numAccounts; i++)
		{
			accountPointers[i] = accountIcons[i].tga;
			RETURN_IF_FAILED(Call(self->iconInfo, 1, accountIcons[i].tga, (uint32)sizeof(MiiIcon), i + 1));
		}
		for (sint32 i = 0; i < NUM_TITLES; i++)
		{
			titlePointers[i] = icons[i].tga;
			namePointers[i] = icons[i].name;
		}
		RETURN_IF_FAILED(CreateAccountSelectSceneImage(out->accountScene, accountPointers, numAccounts));
		RETURN_IF_FAILED(CreateQuickStartSceneImages(out->titlesScene, out->bannerScene, titlePointers, namePointers, NUM_TITLES, accountPointers, numAccounts, notification->banner));
		memcpy(out->mainImage, notification->mainImage, sizeof(out->mainImage));
		memcpy(out->buttonImage, notification->buttonImage, sizeof(out->buttonImage));
		return OK;
	}

	/* a notification as it was sent: XML */

	constexpr Result ERROR_XML = 0xA1825880;
	constexpr Result ERROR_XML_VERSION = 0xA1825D80;
	constexpr Result ERROR_XML_BASE64 = 0xF822A002;
	constexpr Result ERROR_XML_TOO_LONG = 0xF8228C01;

	struct InputStream // of nlib
	{
		uint32be basePosition;
		uint32be position;
		uint32be filled;
		MEMPTR<uint8> buffer;
		uint32be bufferSize;
		sint32be error;
		MEMPTR<VTableEntry> vtable; // 0: reads
	};
	static_assert(sizeof(InputStream) == 0x1C);

	struct XmlField
	{
		std::string_view name;
		bool isRequired;
		std::function<Result(pugi::xml_node)> read;
	};

	// elements this doesn't know are left out; of two with one name the last one counts
	static Result ReadElements(pugi::xml_node node, const std::vector<XmlField>& fields)
	{
		uint32 seen = 0;
		for (pugi::xml_node child : node.children())
		{
			if (child.type() != pugi::node_element)
				return ERROR_XML;
			std::string_view name = child.name();
			if (const size_t colon = name.find(':'); colon != name.npos)
				name.remove_prefix(colon + 1);
			uint32 bit = 1;
			for (const XmlField& field : fields)
			{
				if (field.name == name)
				{
					RETURN_IF_FAILED(field.read(child));
					seen |= bit;
				}
				bit <<= 1;
			}
		}
		uint32 bit = 1;
		for (const XmlField& field : fields)
		{
			if (field.isRequired && !(seen & bit))
				return ERROR_XML;
			bit <<= 1;
		}
		return OK;
	}

	static auto XmlElements(std::vector<XmlField> fields)
	{
		return [fields = std::move(fields)](pugi::xml_node node) { return ReadElements(node, fields); };
	}

	template<typename T>
	static auto XmlFlagged(uint8& flag, T read) // sets the flag when the element is there
	{
		return [&flag, read = std::move(read)](pugi::xml_node node) -> Result {
			flag = 1;
			return read(node);
		};
	}

	static bool GetXmlText(pugi::xml_node node, std::string& text)
	{
		text.clear();
		for (pugi::xml_node child : node.children())
		{
			if (child.type() != pugi::node_pcdata && child.type() != pugi::node_cdata)
				return false;
			text += child.value();
		}
		return true;
	}

	template<typename T>
	static auto XmlNumber(T& out)
	{
		return [&out](pugi::xml_node node) -> Result {
			std::string text;
			if (!GetXmlText(node, text) || text.empty())
				return ERROR_XML;
			char* end;
			errno = 0;
			if constexpr (sizeof(T) == 8)
				out = strtoll(text.c_str(), &end, 10);
			else
			{
				const bool isNegative = text.find('-') != text.npos;
				const uint64 value = strtoull(text.c_str(), &end, 10);
				out = (uint32)(isNegative ? value : std::min<uint64>(value, 0xFFFFFFFF));
			}
			return *end || end == text.c_str() ? ERROR_XML : OK;
		};
	}

	static auto XmlTitleId(uint64be& out)
	{
		return [&out](pugi::xml_node node) -> Result {
			std::string text;
			if (!GetXmlText(node, text) || text.size() != 16)
				return ERROR_XML;
			char* end;
			out = strtoull(text.c_str(), &end, 16);
			return *end ? ERROR_XML : OK;
		};
	}

	// one of some words; its place among them
	template<typename T>
	static auto XmlWord(T& out, std::initializer_list<const char*> words)
	{
		return [&out, words = std::vector<std::string>(words.begin(), words.end())](pugi::xml_node node) -> Result {
			std::string text;
			if (!GetXmlText(node, text))
				return ERROR_XML;
			const auto it = std::find(words.begin(), words.end(), text);
			if (it == words.end())
				return ERROR_XML;
			out = (uint32)(it - words.begin());
			return OK;
		};
	}

	static auto XmlString(uint8* out, size_t size)
	{
		return [out, size](pugi::xml_node node) -> Result {
			std::string text;
			if (!GetXmlText(node, text) || text.size() >= size)
				return ERROR_XML;
			memset(out, 0, size);
			memcpy(out, text.data(), text.size());
			return OK;
		};
	}

	static auto XmlBase64(uint8* out, size_t size)
	{
		return [out, size](pugi::xml_node node) -> Result {
			std::string text;
			if (!GetXmlText(node, text))
				return ERROR_XML;
			uint32 bits = 0, numBits = 0;
			size_t numDigits = 0, written = 0;
			for (char c : text)
			{
				uint32 digit;
				if (c >= 'A' && c <= 'Z')
					digit = c - 'A';
				else if (c >= 'a' && c <= 'z')
					digit = c - 'a' + 26;
				else if (c >= '0' && c <= '9')
					digit = c - '0' + 52;
				else if (c == '+' || c == '/')
					digit = c == '+' ? 62 : 63;
				else if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
					continue;
				else if (c == '=' && numDigits % 4 >= 2)
				{
					numDigits = 0;
					break;
				}
				else
					return ERROR_XML_BASE64;
				numDigits++;
				bits = bits << 6 | digit;
				numBits += 6;
				if (numBits >= 8)
				{
					numBits -= 8;
					if (written == size)
						return ERROR_XML_TOO_LONG;
					out[written++] = (uint8)(bits >> numBits);
				}
			}
			return numDigits % 4 ? ERROR_XML_BASE64 : OK;
		};
	}

	// titles in one element, two at most
	template<typename T>
	static auto XmlTitles(T (&entries)[2], uint32be& count, std::function<Result(pugi::xml_node, T&)> read)
	{
		return [&entries, &count, read](pugi::xml_node node) -> Result {
			count = 0;
			return ReadElements(node, {{"Title", false, [&](pugi::xml_node title) -> Result {
				if (count >= 2)
					return ERROR_XML;
				RETURN_IF_FAILED(read(title, entries[count]));
				count += 1;
				return OK;
			}}});
		};
	}

	static Result ReadXmlNotification(pugi::xml_node node, uint32 version, KillerNotification& kn)
	{
		NotificationConditions& c = kn.conditions;
		c.version = version;
		c.hasPeriod = 1;
		c.ageTo = 0xFFFFFFFF;
		const auto readOwnership = [](pugi::xml_node title, OwnershipEntry& entry) -> Result {
			entry.hasNot = 1;
			return ReadElements(title, {{"TitleId", true, XmlTitleId(entry.titleId)}, {"Condition", false, XmlWord(entry.hasNot, {"true", "false"})}});
		};
		const auto readOldTitle = [](pugi::xml_node title, OldTitleCondition& entry) -> Result {
			entry.launchedType = 1;
			entry.ownedType = 1;
			return ReadElements(title, {{"TitleId", true, XmlTitleId(entry.titleId)},
				{"Conditions", true, XmlElements({{"Installed", false, XmlFlagged(entry.checkOwned, XmlWord(entry.ownedType, {"true", "false"}))},
					{"Played", false, XmlFlagged(entry.checkLaunched, XmlWord(entry.launchedType, {"true", "false"}))}})}});
		};

		std::vector<XmlField> conditions = {
			{"Duration", true, XmlElements({{"StartUnixTime", true, XmlNumber(c.periodStart)}, {"EndUnixTime", true, XmlNumber(c.periodEnd)}})},
			{"LifeTime", false, XmlFlagged(c.hasLifeTime, XmlNumber(c.lifeTimeHours))},
			{"Account", false, XmlFlagged(c.hasAge, XmlElements({
				{"Age", false, XmlElements({{"LowerBound", false, XmlNumber(c.ageFrom)}, {"UpperBound", false, XmlNumber(c.ageTo)}})},
				{"Gender", false, XmlWord(c.gender, {"ALL", "MALE", "FEMALE"})}}))},
			{"Titles", false, XmlTitles<OldTitleCondition>(c.old, c.oldCount, readOldTitle)}};
		if (version >= 2)
		{
			conditions.insert(conditions.end(), {
				{"AgeRestriction", false, XmlFlagged(c.hasAllAccountsOlder, XmlElements({
					{"AllowLocalAccount", true, XmlWord(c.allowsLocalAccounts, {"NOT_ALLOW", "ALLOW"})}, {"LowerBound", false, XmlNumber(c.allAccountsOlderThan)}}))},
				{"AccountBirthMonth", false, XmlFlagged(c.hasBirthMonth, XmlNumber(c.birthMonth))},
				{"AccountMailActivation", false, XmlWord(c.hasMailNotValidated, {"ANYBODY", "NOT_ACTIVATED"})},
				{"AnticipatoryDownload", false, XmlWord(c.hasPreordered, {"false", "true"})},
				{"Installed", false, XmlFlagged(c.hasOwnership, XmlElements({
					{"Conjunction", false, XmlWord(c.ownershipAny, {"and", "or"})}, {"Titles", false, XmlTitles<OwnershipEntry>(c.ownership, c.ownershipCount, readOwnership)}}))},
				{"Played", false, XmlFlagged(c.hasLaunched, XmlElements({
					{"Conjunction", false, XmlWord(c.launchedAny, {"and", "or"})}, {"Duration", false, XmlElements({{"SinceUnixTime", false, XmlNumber(c.launchedSince)}})},
					{"Titles", false, XmlTitles<OwnershipEntry>(c.launched, c.launchedCount, readOwnership)}}))}});
		}

		std::vector<XmlField> fields = {
			{"SerialId", true, XmlNumber(kn.id)},
			{"Version", true, XmlNumber(kn.version)},
			{"DeleteFlag", true, XmlWord(kn.isDeleted, {"false", "true"})},
			{"Language", true, XmlString(kn.language, sizeof(kn.language))},
			{"Type", true, XmlWord(kn.type, {"PROMOTION", "PUSH_APP", "NON_COMMERCIAL"})},
			{"NotificationPattern", true, XmlWord(kn.isSilent, {"NORMAL", "SILENT"})},
			{"Priority", true, XmlNumber(kn.priority)},
			{"LaunchApplication", true, XmlElements({{"TitleId", true, XmlTitleId(kn.titleId)}, {"Parameter", false, XmlString(kn.parameter, sizeof(kn.parameter))}})},
			{"Images", true, XmlElements({{"Main", true, XmlBase64(kn.mainImage, sizeof(kn.mainImage))}, {"Button", true, XmlBase64(kn.buttonImage, sizeof(kn.buttonImage))},
				{"Banner", true, XmlBase64(kn.banner, sizeof(kn.banner))}})},
			{"DisplayConditions", true, XmlElements(std::move(conditions))}};
		if (version >= 2)
			fields.emplace_back(XmlField{"Tags", false, XmlNumber(c.tags)});
		return ReadElements(node, fields);
	}

	static Result ReadStream(InputStream* stream, std::string& out)
	{
		TempArray<uint8> block;
		constexpr uint32 BLOCK_SIZE = 0x10000, MAX_SIZE = 16 << 20;
		RETURN_IF_FAILED(block.Create(BLOCK_SIZE));
		if (stream->buffer && stream->filled > stream->position)
			out.assign((const char*)stream->buffer.GetPtr() + stream->position, stream->filled - stream->position);
		stream->position = stream->filled;
		while (stream->error == 0)
		{
			const uint32 size = CallVirtual(stream->vtable, stream, 0, block.get(), BLOCK_SIZE);
			if (size == 0 || size > BLOCK_SIZE)
				break;
			out.append((const char*)block.get(), size);
			if (out.size() > MAX_SIZE)
				return ERROR_XML;
		}
		return stream->error == 0 ? OK : ERROR_XML;
	}

	static Result ReadKillerNotificationXml(KillerNotification* out, InputStream* stream)
	{
		std::string text;
		RETURN_IF_FAILED(ReadStream(stream, text));
		// (the reader takes what follows the last element for nothing)
		if (const size_t last = text.find_last_not_of(" \t\r\n"); last == text.npos || text[last] != '>')
			return ERROR_XML;
		pugi::xml_document document;
		constexpr uint32 options = pugi::parse_default | pugi::parse_ws_pcdata_single | pugi::parse_comments | pugi::parse_pi;
		if (!document.load_buffer(text.data(), text.size(), options, pugi::encoding_utf8))
			return ERROR_XML;
		pugi::xml_node root;
		for (pugi::xml_node node : document.children())
		{
			if (node.type() != pugi::node_element || root)
				return ERROR_XML;
			root = node;
		}
		std::string_view name = root.name();
		if (const size_t colon = name.find(':'); colon != name.npos)
			name.remove_prefix(colon + 1);
		if (name != "Root")
			return ERROR_XML;
		const std::string_view versionText = root.attribute("FormatVersion").value();
		uint32 version = 0;
		const auto [end, error] = std::from_chars(versionText.data(), versionText.data() + versionText.size(), version);
		if (error != std::errc() || end != versionText.data() + versionText.size() || version < 1 || version > 2)
			return ERROR_XML_VERSION;
		TempArray<KillerNotification> kn;
		RETURN_IF_FAILED(kn.Create(1));
		RETURN_IF_FAILED(ReadElements(root, {{"Notification", true, [&](pugi::xml_node node) { return ReadXmlNotification(node, version, *kn.get()); }}}));
		if (version == 1)
			return ConvertKillerNotificationStructure(out, kn.get());
		memcpy(out, kn.get(), sizeof(KillerNotification));
		return OK;
	}

	/* where the lists come from here: the emulator's titles, play diary, account and settings. Notifications and suggested
	   titles came from a service that no longer answers: there are none */

	static void AccessorDtor(Object* self, uint32 flags) { DeletingDestructor(self, flags); }

	static sint64 GetTime() { return (sint64)(coreinit::OSGetTime() / ESPRESSO_TIMER_CLOCK) * SECOND; }

	static Result Time_GetNetworkTime(Object* self, sint64be* time, uint8* isNetworkTime)
	{
		*time = GetTime();
		*isNetworkTime = 1;
		return OK;
	}

	static Result Time_GetLocalTime(Object* self, sint64be* time)
	{
		*time = GetTime();
		return OK;
	}

	static Result Setting_Get(Object* self, Setting* out)
	{
		memset(out, 0, sizeof(Setting));
		out->enabled = 1;
		out->push = 1;
		out->advertisement = 1;
		out->light = 1;
		out->pushInterval = 420;
		out->pushTimeSlot = 0x7F1FFE00;
		out->language = (uint32)GetConfig().console_language.GetValue();
		out->productArea = (uint32)CafeSystem::GetPlatformRegion();
		return OK;
	}

	static Result Account_Get(Object* self, AccountInfo* out)
	{
		memset(out, 0, sizeof(AccountInfo));
		const Account& account = Account::GetCurrentAccount();
		out->count = 1;
		out->slots[0] = 1;
		AccountEntry& entry = out->accounts[0];
		memcpy(entry.uuid, account.GetUuid().data(), sizeof(entry.uuid));
		entry.isNetworkAccount = account.IsValidOnlineAccount() ? 1 : 0;
		entry.unknown20 = account.IsPasswordCacheEnabled() ? 1 : 0;
		entry.gender = account.GetGender();
		entry.simpleAddressId = account.GetSimpleAddressId();
		entry.isMailValidated = 1;
		entry.birthYear = account.GetBirthYear();
		entry.birthMonth = account.GetBirthMonth();
		entry.birthDay = account.GetBirthDay();
		const std::time_t now = std::time(nullptr);
		const std::tm date = *std::localtime(&now);
		sint32 age = date.tm_year + 1900 - account.GetBirthYear();
		if (std::pair(date.tm_mon + 1, date.tm_mday) < std::pair<int, int>(account.GetBirthMonth(), account.GetBirthDay()))
			age--;
		entry.age = std::clamp(age, 0, 255);
		return OK;
	}

	static Result NoTitles_Get(Object* self, TitleInfo* out, sint32be* count, sint32 max)
	{
		*count = 0;
		return OK;
	}

	static Result Defaults_Get(Object* self, TitleInfo* out, sint32 max, uint32 productArea)
	{
		if (max > 0)
			memset(out, 0, max * sizeof(TitleInfo));
		return OK;
	}

	// titles that can be started, once each
	static Result TitleList_Get(Object* self, TitleInfo* out, sint32be* count, sint32 max)
	{
		sint32 n = 0;
		std::set<uint64> known;
		for (const auto* title : CafeTitleList::AcquireInternalList())
		{
			if (n >= max)
				break;
			const uint64 titleId = title->GetAppTitleId();
			const TitleIdParser::TITLE_TYPE type = TitleIdParser(titleId).GetType();
			if (!title->IsValid() || (type != TitleIdParser::TITLE_TYPE::BASE_TITLE && type != TitleIdParser::TITLE_TYPE::SYSTEM_TITLE && type != TitleIdParser::TITLE_TYPE::BASE_TITLE_DEMO) || !known.insert(titleId).second)
				continue;
			TitleInfo& entry = out[n++];
			memset(&entry, 0, sizeof(TitleInfo));
			entry.titleId = titleId;
			entry.appType = title->GetAppType();
			entry.mediaType = MEDIA_MLC;
			entry.kind = KIND_INSTALLED;
		}
		CafeTitleList::ReleaseInternalList();
		*count = n;
		return OK;
	}

	static Result Launched_Get(Object* self, TitleInfo* out, sint32be* count, sint32 max, sint32 user)
	{
		*count = 0;
		if (user != 1 || max <= 0)
			return OK;
		std::vector<iosu::pdm::PlayDiaryEntry> diary(iosu::pdm::NUM_PLAY_DIARY_ENTRIES_MAX);
		diary.resize(iosu::pdm::GetDiaryEntries(user, diary.data(), diary.size()));
		std::map<uint64, uint32> lastDays;
		for (const auto& entry : diary)
		{
			uint32& day = lastDays[entry.titleId];
			day = std::max<uint32>(day, entry.dayIndex);
		}
		std::vector<TitleInfo> titles;
		for (const auto& [titleId, day] : lastDays)
		{
			TitleInfo& title = titles.emplace_back();
			memset(&title, 0, sizeof(TitleInfo));
			title.titleId = titleId;
			title.appType = APP_TYPE_GAME;
			title.mediaType = MEDIA_UNKNOWN;
			title.time = (sint64)day * 24 * 3600 * SECOND;
		}
		SortByTime(titles);
		const sint32 n = std::min<sint32>(max, titles.size());
		memcpy(out, titles.data(), n * sizeof(TitleInfo));
		*count = n;
		return OK;
	}

	static Result Notifications_Get(Object* self, KillerNotification* out, sint32be* count, sint32 max)
	{
		*count = 0;
		return OK;
	}

	static Result Preferential_Get(Object* self, TitleInfo* out, sint32be* count, sint32 max, uint32 productArea)
	{
		*count = 0;
		return OK;
	}

	static void MakeBlankIcon(uint8* tga)
	{
		memset(tga, 0, ICON_TGA_SIZE);
		tga[2] = 2;
		tga[12] = 128;
		tga[14] = 128;
		tga[16] = 32;
		tga[17] = 8;
		memset(tga + 18, 0xFF, 128 * 128 * 4);
	}

	static Result IconInfo_GetTitleIcon(Object* self, IconInfo* out, const TitleInfo* title, uint32 language)
	{
		::TitleInfo info;
		if (!CafeTitleList::GetFirstByTitleId(title->titleId, info))
			return ERROR_TITLE_NOT_FOUND;
		memset(out, 0, sizeof(IconInfo));
		MakeBlankIcon(out->tga);
		const std::string folder = ::TitleInfo::GetUniqueTempMountingPath();
		if (info.Mount(folder, "", FSC_PRIORITY_BASE))
		{
			if (auto icon = fsc_extractFile((folder + "/meta/iconTex.tga").c_str()))
				memcpy(out->tga, icon->data(), std::min<size_t>(icon->size(), ICON_TGA_SIZE));
			info.Unmount(folder);
		}
		std::string name = info.GetMetaTitleName();
		if (ParsedMetaXml* meta = info.GetMetaInfo())
			name = meta->GetShortName((CafeConsoleLanguage)language);
		size_t length = 0;
		for (uint16be c : StringHelpers::FromUtf8(name))
		{
			if (length == std::size(out->name) - 1)
				break;
			out->name[length++] = c;
		}
		return OK;
	}

	static Result IconInfo_GetMiiIcon(Object* self, void* out, uint32 size, uint32 slot)
	{
		std::vector<uint8> icon(ICON_TGA_SIZE);
		MakeBlankIcon(icon.data());
		memcpy(out, icon.data(), std::min<uint32>(size, ICON_TGA_SIZE));
		return OK;
	}

	static uint32 UpdatePackage_No(Object* self) { return 0; }

	// a console sends the menu to a GamePad that is off; the emulator's has no such state
	static Result Transferrer_Unavailable(Object* self) { return ERROR_TRANSFER_UNAVAILABLE; }
	static Result Transferrer_TransferDeprecated(Object* self, const void* data, uint32 size, uint32 a, uint32 b) { return Call(MEMPTR<Object>(self), TRANSFER, data, size, a, b ? 3 : 1); }
	static Result Transferrer_Invalidate(Object* self) { return ERROR_NOTHING_TO_INVALIDATE; }

	/* the library's own objects */

	static uint32 GetDefaultDatabasePath(char* path, uint32 size) { return snprintf(path, size, "/vol/save/%s", "common/caffeine/launch_info.bin"); }
	static uint32 GetDefaultDatabasePathForTitle(char* path, uint32 size, uint64 titleId) { return snprintf(path, size, "/vol/storage_mlc01/usr/save/%08x/%08x/user/%s", (uint32)(titleId >> 32), (uint32)titleId, "common/caffeine/launch_info.bin"); }
	static uint32 GetDefaultRecordPath(char* path, uint32 size) { return snprintf(path, size, "/vol/save/%s", "common/caffeine/transferred_record.bin"); }
	static uint32 GetDefaultRecordPathForTitle(char* path, uint32 size, uint64 titleId) { return snprintf(path, size, "/vol/storage_mlc01/usr/save/%08x/%08x/user/%s", (uint32)(titleId >> 32), (uint32)titleId, "common/caffeine/transferred_record.bin"); }

	static Object* GetDefaultLaunchedOfType(uint32 type) { return type == 0 ? &s_guest->launchedByLog : type == 1 ? &s_guest->launchedByStatistics : nullptr; }

	static Result InitializeCore(MPTR allocate, MPTR free, Object* transferrer)
	{
		if (s_isInitialized)
			return OK;
		s_allocate = allocate;
		s_free = free;
		s_guest->currentTransferrer = transferrer;
		const Result r = FileSystem_Initialize(&s_guest->fileSystem);
		s_isInitialized = true;
		return r;
	}

	static void FinalizeCore()
	{
		if (!s_isInitialized)
			return;
		FileSystem_Finalize(&s_guest->fileSystem);
		s_guest->currentTransferrer = &s_guest->transferrer;
		s_allocate = MPTR_NULL;
		s_free = MPTR_NULL;
		s_isInitialized = false;
	}

	static Result Initialize(MPTR allocate, MPTR free) { return InitializeCore(allocate, free, s_guest->currentTransferrer.GetPtr()); }

	static void SetUpSerializer(Serializer& serializer, uint32 version, uint32 elementSize, uint32 maxCount, uint32 path, MPTR convert = MPTR_NULL)
	{
		SerializerBase_Initialize(&serializer.base, version, elementSize, maxCount, MEMPTR<void>(convert).GetPtr(), &s_guest->fileSystem.client, s_guest->fileSystem.block, s_guest->paths[path]);
	}

	static Result InitializeForEcoProcess(MPTR allocate, MPTR free)
	{
		if (s_isInitialized)
			return OK;
		RETURN_IF_FAILED(Initialize(allocate, free));
		constexpr uint32 NUM_QUICK_START = 10, MAX_TITLES = 8000, NUM_DISCS = 256;
		GuestData* g = s_guest;
		SetUpSerializer(g->quickStartSerializer, 1, sizeof(TitleInfo), NUM_QUICK_START, 0);
		SetUpSerializer(g->notificationSerializer, 2, sizeof(KillerNotification), 1, 1, makeCallableExport<ConvertSerializedKillerNotification>());
		SetUpSerializer(g->jumpTitleSerializer, 1, sizeof(TitleInfo), 1, 2);
		SetUpSerializer(g->titleListSerializer, 1, sizeof(TitleInfo), MAX_TITLES + NUM_DISCS + NUM_QUICK_START, 3);
		SetUpSerializer(g->previousTimeSerializer, 1, sizeof(sint64be), 1, 4);
		SetUpSerializer(g->iconSerializer, 1, sizeof(IconInfo), NUM_QUICK_START, 5);
		RETURN_IF_FAILED(TitleListCache_Initialize2(&g->titleListCache, MAX_TITLES, NUM_QUICK_START));
		TitleIconCache_Initialize(&g->titleIconCache, NUM_QUICK_START);
		GetDefaultRecordPath(g->recordStream.path, sizeof(g->recordStream.path));
		g->recordStream.position = 0;
		g->recordStream.isInitialized = 1;
		const Result r = Records_Load(g->recordManager->data, (Object*)&g->recordStream);
		if (IsFsNotFound(r))
			Records_LoadInitial(g->recordManager->data);
		s_isInitializedForEcoProcess = true;
		return OK;
	}

	static void FinalizeForEcoProcess()
	{
		if (s_isInitializedForEcoProcess)
		{
			Records_Finalize(s_guest->recordManager->data);
			s_guest->recordStream.isInitialized = 0;
			TitleIconCache_Finalize(&s_guest->titleIconCache);
			TitleListCache_Finalize(&s_guest->titleListCache);
			s_isInitializedForEcoProcess = false;
		}
		FinalizeCore();
	}

	template<auto object>
	static auto GetDefault() { return &(s_guest->*object); }

	static RecordManagerInternal* GetDefaultRecordManager() { return s_guest->recordManager; }
	static Object* GetDrcTransferrer() { return s_guest->currentTransferrer; }

	template<auto fn>
	static MPTR Callable() { return makeCallableExport<fn>(); }

	static uint32 s_vtablesUsed = 0;

	static void AddVTable(VT type, std::initializer_list<MPTR> functions) // the destructor first
	{
		s_vtableOffsets[(size_t)type] = s_vtablesUsed;
		VTableEntry* entry = &s_guest->vtables[s_vtablesUsed];
		entry[0].function = &s_guest->typeIds[(size_t)type];
		for (MPTR function : functions)
			(++entry)->function = MEMPTR<void>(function);
		s_vtablesUsed += functions.size() + 2; // and an empty one
		cemu_assert(s_vtablesUsed <= VTABLE_POOL);
	}

	static void AddVTables()
	{
		s_vtablesUsed = 0;
		constexpr auto accessorDtor = Callable<AccessorDtor>;
		AddVTable(VT::FileStream, {Callable<FileStream_dtor>(), Callable<FileStream_Read>(), Callable<FileStream_Write>(), Callable<FileStream_GetSize>(), Callable<FileStream_Seek>()});
		AddVTable(VT::MemoryStream, {Callable<MemoryStream_dtor>(), Callable<MemoryStream_Read>(), Callable<MemoryStream_Write>(), Callable<MemoryStream_GetSize>(), Callable<MemoryStream_Seek>()});
		AddVTable(VT::RecordStream, {Callable<RecordStream_dtor>(), Callable<RecordStream_Read>(), Callable<RecordStream_Write>(), Callable<RecordStream_GetSize>(), Callable<RecordStream_Seek>()});
		AddVTable(VT::FileSystemAccessor, {accessorDtor()});
		AddVTable(VT::Serializer, {accessorDtor(), Callable<Serializer_Serialize>(), Callable<Serializer_Deserialize>(), Callable<Serializer_GetCount>()});
		AddVTable(VT::Condition, {accessorDtor()});
		AddVTable(VT::DataCreator, {accessorDtor()});
		AddVTable(VT::DrcManager, {accessorDtor()});
		AddVTable(VT::TitleListCache, {Callable<TitleListCache_dtor>()});
		AddVTable(VT::TitleIconCache, {Callable<TitleIconCache_dtor>(), Callable<TitleIconCache_Load>(), Callable<TitleIconCache_Update>(), Callable<TitleIconCache_Store>(), Callable<TitleIconCache_Get>()});
		AddVTable(VT::NotificationSelector, {accessorDtor()});
		AddVTable(VT::QuickStartSelector, {accessorDtor()});
		auto addManager = [&]<typename T>(VT type, MPTR dtor, T*) {
			AddVTable(type, {dtor, Callable<Manager_Load<T>>(), Callable<Manager_LoadInitial<T>>(), Callable<Manager_Store<T>>(), Callable<Manager_Finalize<T>>(),
				Callable<Manager_GetRecordCount<T>>(), Callable<Manager_GetRecords<T>>(), Callable<Manager_RegisterRecords<T>>(), Callable<Manager_RegisterIds<T>>()});
		};
		addManager(VT::RecordManager, Callable<RecordManager_dtor>(), (RecordManager*)nullptr);
		addManager(VT::RecordManagerInternal, Callable<RecordManagerInternal_dtor>(), (RecordManagerInternal*)nullptr);
		AddVTable(VT::RecordsData, {Callable<RecordsData_dtor>()});
		AddVTable(VT::Account, {accessorDtor(), Callable<Account_Get>()});
		AddVTable(VT::BlackList, {accessorDtor(), Callable<NoTitles_Get>()});
		AddVTable(VT::Defaults, {accessorDtor(), Callable<Defaults_Get>()});
		AddVTable(VT::DiscCached, {accessorDtor(), Callable<NoTitles_Get>()});
		AddVTable(VT::IconInfo, {accessorDtor(), Callable<IconInfo_GetTitleIcon>(), Callable<IconInfo_GetMiiIcon>()});
		AddVTable(VT::Installed, {accessorDtor(), Callable<TitleList_Get>()});
		AddVTable(VT::Notifications, {accessorDtor(), Callable<Notifications_Get>()});
		AddVTable(VT::LaunchedByLog, {accessorDtor(), Callable<Launched_Get>()});
		AddVTable(VT::LaunchedByStatistics, {accessorDtor(), Callable<Launched_Get>()});
		AddVTable(VT::MetaInfo, {accessorDtor(), Callable<NoPreorder_Get>()});
		AddVTable(VT::Preferential, {accessorDtor(), Callable<Preferential_Get>()});
		AddVTable(VT::Setting, {accessorDtor(), Callable<Setting_Get>()});
		AddVTable(VT::Time, {accessorDtor(), Callable<Time_GetNetworkTime>(), Callable<Time_GetLocalTime>()});
		AddVTable(VT::TitleList, {accessorDtor(), Callable<TitleList_Get>()});
		AddVTable(VT::UpdatePackage, {accessorDtor(), Callable<UpdatePackage_No>(), Callable<UpdatePackage_No>()});
		AddVTable(VT::Transferrer, {accessorDtor(), Callable<Transferrer_TransferDeprecated>(), Callable<Transferrer_Unavailable>(), Callable<Transferrer_Unavailable>(), Callable<Transferrer_Invalidate>(), Callable<Transferrer_Unavailable>()});
	}

	static void Load()
	{
		GuestData* g = s_guest;
		memset(g, 0, sizeof(GuestData));
		s_allocate = s_free = MPTR_NULL;
		s_isInitialized = s_isInitializedForEcoProcess = false;
		AddVTables();
		const std::pair<Object*, VT> objects[] = {
			{&g->account, VT::Account}, {&g->blackList, VT::BlackList}, {&g->defaults, VT::Defaults}, {&g->discCached, VT::DiscCached}, {&g->iconInfo, VT::IconInfo},
			{&g->installed, VT::Installed}, {&g->notifications, VT::Notifications}, {&g->launchedByLog, VT::LaunchedByLog}, {&g->launchedByStatistics, VT::LaunchedByStatistics},
			{&g->metaInfo, VT::MetaInfo}, {&g->preferential, VT::Preferential}, {&g->setting, VT::Setting}, {&g->time, VT::Time}, {&g->titleList, VT::TitleList},
			{&g->updatePackage, VT::UpdatePackage}, {&g->transferrer, VT::Transferrer}};
		for (const auto& [object, type] : objects)
			object->vtable = VTableOf(type);
		g->currentTransferrer = &g->transferrer;
		for (Serializer* serializer : {&g->quickStartSerializer, &g->notificationSerializer, &g->jumpTitleSerializer, &g->titleListSerializer, &g->previousTimeSerializer, &g->iconSerializer})
			serializer->vtable = VTableOf(VT::Serializer);
		constexpr const char* names[] = {"quick_start_cache", "killer_notification_cache", "jump_title_cache", "title_list_cache", "previous_sending_time", "icon_info_cache"};
		for (size_t i = 0; i < std::size(names); i++)
			snprintf(g->paths[i], sizeof(g->paths[i]), "/vol/save/common/caffeine/%s.bin", names[i]);
		CacheManager_ctor(&g->cacheManager);
		LaunchDatabase_ctor(&g->launchDatabase);
		TitleListCache_ctor(&g->titleListCache);
		TitleIconCache_ctor(&g->titleIconCache);
		g->recordStream.vtable = VTableOf(VT::RecordStream);
		FileStream_ctor(&g->recordStream.file);
		g->recordManagerObject.vtable = VTableOf(VT::RecordManagerInternal);
		g->recordManagerObject.data = RecordsData_ctor(&g->recordsData);
		g->recordManager = &g->recordManagerObject;
		g->fileSystem.vtable = VTableOf(VT::FileSystemAccessor);
		// what a menu can always start: the console's own menu, and the settings, of each region
		for (uint32 region = 0; region < 3; region++)
		{
			LaunchEntry (&entries)[2] = g->systemEntries[region];
			entries[0].id = 0;
			entries[0].info.titleId = 0x0005001010040000 + region * 0x100;
			entries[0].info.appType = 0x90000001;
			entries[1].id = 1;
			entries[1].info.titleId = 0x0005001010047000 + region * 0x100;
			entries[1].info.appType = 0x90000022;
		}
	}

	static constexpr const char* s_typeNames[] = {
		"__TID_Q3_2nn2sl10DrcManager",
		"__TID_Q3_2nn2sl10FileStream",
		"__TID_Q3_2nn2sl11DataCreator",
		"__TID_Q3_2nn2sl12ITransferrer",
		"__TID_Q3_2nn2sl12MemoryStream",
		"__TID_Q3_2nn2sl13ITimeAccessor",
		"__TID_Q3_2nn2sl14TitleIconCache",
		"__TID_Q3_2nn2sl14TitleListCache",
		"__TID_Q3_2nn2sl15ITitleIconCache",
		"__TID_Q3_2nn2sl16ISettingAccessor",
		"__TID_Q3_2nn2sl17IIconInfoAccessor",
		"__TID_Q3_2nn2sl17IMetaInfoAccessor",
		"__TID_Q3_2nn2sl18FileSystemAccessor",
		"__TID_Q3_2nn2sl18IBlackListAccessor",
		"__TID_Q3_2nn2sl18ITitleListAccessor",
		"__TID_Q3_2nn2sl18IWhiteListAccessor",
		"__TID_Q3_2nn2sl20IAccountInfoAccessor",
		"__TID_Q3_2nn2sl20ISerializer__tm__2_L",
		"__TID_Q3_2nn2sl21IDefaultTitleAccessor",
		"__TID_Q3_2nn2sl22IUpdatePackageAccessor",
		"__TID_Q3_2nn2sl24IDiscCachedTitleAccessor",
		"__TID_Q3_2nn2sl26ILaunchedTitleListAccessor",
		"__TID_Q3_2nn2sl26IPreferentialTitleAccessor",
		"__TID_Q3_2nn2sl26KillerNotificationSelector",
		"__TID_Q3_2nn2sl27IInstalledTitleListAccessor",
		"__TID_Q3_2nn2sl27IKillerNotificationAccessor",
		"__TID_Q3_2nn2sl28Serializer__tm__10_LXCiL_1_1",
		"__TID_Q3_2nn2sl29QuickStartApplicationSelector",
		"__TID_Q3_2nn2sl38ISerializer__tm__19_Q3_2nn2sl8IconInfo",
		"__TID_Q3_2nn2sl39ISerializer__tm__20_Q3_2nn2sl9TitleInfo",
		"__TID_Q3_2nn2sl39KillerNotificationTransferRecordManager",
		"__TID_Q3_2nn2sl40IKillerNotificationTransferRecordManager",
		"__TID_Q3_2nn2sl45Serializer__tm__27_Q3_2nn2sl8IconInfoXCiL_1_1",
		"__TID_Q3_2nn2sl46Serializer__tm__28_Q3_2nn2sl9TitleInfoXCiL_1_1",
		"__TID_Q3_2nn2sl47KillerNotificationTransferRecordManagerInternal",
		"__TID_Q3_2nn2sl49ISerializer__tm__30_Q3_2nn2sl18KillerNotification",
		"__TID_Q3_2nn2sl56Serializer__tm__38_Q3_2nn2sl18KillerNotificationXCiL_1_1",
		"__TID_Q3_2nn2sl7IStream",
		"__TID_Q3_2nn2sl9Condition",
		"__TID_Q3_2nn6crypto15HashContextBase",
		"__TID_Q4_2nn4util11ADLFireWall70NonCopyable__tm__51_Q3_2nn2sl39KillerNotificationTransferRecordManager",
	};
	static_assert(std::size(s_typeNames) <= NUM_TYPE_IDS);

	static void Map()
	{
		s_staticData.Allocate();
		// (the original's type numbers; what has them is not looked at)
		for (uint32 i = 0; i < std::size(s_typeNames); i++)
			osLib_addVirtualPointer("nn_sl", s_typeNames[i], MEMPTR<void>(&s_guest->typeIds[i]).GetMPTR());
	}

	static void Unmap()
	{
		s_staticData.Deallocate();
	}

	static void Register()
	{
#define EXPORT(__function, __name) cafeExportRegisterFunc(__function, "nn_sl", __name, LogType::NN_SL)
		EXPORT(DrcManager_CancelTransfer, "CancelTransfer__Q3_2nn2sl10DrcManagerFv");
		EXPORT(LaunchDatabase_Clear, "Clear__Q3_2nn2sl18LaunchInfoDatabaseFv");
		EXPORT(ConvertSerializedKillerNotification, "ConvertSerializedKillerNotification__Q2_2nn2slFPvUiiT3T2N23PCv");
		EXPORT(CreateAccountSelectSceneImage, "CreateAccountSelectSceneImage__Q3_2nn2sl4coreFPvPPCvi");
		EXPORT(CreateQuickStartSceneImages, "CreateQuickStartSceneImages__Q3_2nn2sl4coreFPvT1PPCvPPCwiT3T5PCv");
		EXPORT(DataCreator_Create, "Create__Q3_2nn2sl11DataCreatorFPQ3_2nn2sl16TransferableInfoPCQ3_2nn2sl9TitleInfoiRCQ3_2nn2sl18KillerNotificationRCQ3_2nn2sl9TitleInfoRQ3_2nn2sl18LaunchInfoDatabase");
		EXPORT(SerializerBase_Deserialize, "Deserialize__Q3_2nn2sl14SerializerBaseCFPvUi");
		EXPORT(FinalizeForEcoProcess, "FinalizeForEcoProcess__Q2_2nn2slFv");
		EXPORT(FinalizeCore, "Finalize__Q2_2nn2slFv");
		EXPORT(FileStream_Finalize, "Finalize__Q3_2nn2sl10FileStreamFv");
		EXPORT(MemoryStream_Finalize, "Finalize__Q3_2nn2sl12MemoryStreamFv");
		EXPORT(TitleIconCache_Finalize, "Finalize__Q3_2nn2sl14TitleIconCacheFv");
		EXPORT(TitleListCache_Finalize, "Finalize__Q3_2nn2sl14TitleListCacheFv");
		EXPORT(FileSystem_Finalize, "Finalize__Q3_2nn2sl18FileSystemAccessorFv");
		EXPORT(LaunchDatabase_Finalize, "Finalize__Q3_2nn2sl18LaunchInfoDatabaseFv");
		EXPORT(Manager_Finalize<RecordManager>, "Finalize__Q3_2nn2sl39KillerNotificationTransferRecordManagerFv");
		EXPORT(Manager_Finalize<RecordManagerInternal>, "Finalize__Q3_2nn2sl47KillerNotificationTransferRecordManagerInternalFv");
		EXPORT(FinalizeCore, "Finalize__Q3_2nn2sl4coreFv");
		EXPORT(SerializerBase_GetCount, "GetCount__Q3_2nn2sl14SerializerBaseCFPUi");
		EXPORT(LaunchDatabase_GetCurrentId, "GetCurrentId__Q3_2nn2sl18LaunchInfoDatabaseCFv");
		EXPORT(GetDefault<&GuestData::account>, "GetDefaultAccountInfoAccessor__Q2_2nn2slFv");
		EXPORT(GetDefault<&GuestData::blackList>, "GetDefaultBlackListAccessor__Q2_2nn2slFv");
		EXPORT(GetDefault<&GuestData::cacheManager>, "GetDefaultCacheManager__Q2_2nn2slFv");
		EXPORT(GetDefaultDatabasePath, "GetDefaultDatabasePath__Q2_2nn2slFPcUi");
		EXPORT(GetDefaultDatabasePathForTitle, "GetDefaultDatabasePath__Q2_2nn2slFPcUiUL");
		EXPORT(GetDefault<&GuestData::defaults>, "GetDefaultDefaultTitleAccessor__Q2_2nn2slFv");
		EXPORT(GetDefault<&GuestData::discCached>, "GetDefaultDiscCachedTitleAccessor__Q2_2nn2slFv");
		EXPORT(GetDefault<&GuestData::iconInfo>, "GetDefaultIconInfoAccessor__Q2_2nn2slFv");
		EXPORT(GetDefault<&GuestData::iconSerializer>, "GetDefaultIconInfoSerializer__Q2_2nn2slFv");
		EXPORT(GetDefault<&GuestData::installed>, "GetDefaultInstalledTitleListAccessor__Q2_2nn2slFv");
		EXPORT(GetDefault<&GuestData::jumpTitleSerializer>, "GetDefaultJumpTitleInfoSerializer__Q2_2nn2slFv");
		EXPORT(GetDefault<&GuestData::notifications>, "GetDefaultKillerNotificationAccessor__Q2_2nn2slFv");
		EXPORT(GetDefault<&GuestData::notificationSerializer>, "GetDefaultKillerNotificationSerializer__Q2_2nn2slFv");
		EXPORT(GetDefaultRecordManager, "GetDefaultKillerNotificationTransferRecordManager__Q2_2nn2slFv");
		EXPORT(GetDefaultRecordPath, "GetDefaultKillerNotificationTransferRecordPath__Q2_2nn2slFPcUi");
		EXPORT(GetDefaultRecordPathForTitle, "GetDefaultKillerNotificationTransferRecordPath__Q2_2nn2slFPcUiUL");
		EXPORT(GetDefault<&GuestData::recordStream>, "GetDefaultKillerNotificationTransferRecordStream__Q2_2nn2slFv");
		EXPORT(GetDefault<&GuestData::launchDatabase>, "GetDefaultLaunchInfoDatabase__Q2_2nn2slFv");
		EXPORT(GetDefaultLaunchedOfType, "GetDefaultLaunchedTitleListAccessor__Q2_2nn2slFQ3_2nn2sl29LaunchedTitleListAccessorType");
		EXPORT(GetDefault<&GuestData::launchedByLog>, "GetDefaultLaunchedTitleListAccessor__Q2_2nn2slFv");
		EXPORT(GetDefault<&GuestData::metaInfo>, "GetDefaultMetaInfoAccessor__Q2_2nn2slFv");
		EXPORT(GetDefault<&GuestData::preferential>, "GetDefaultPreferentialTitleAccessor__Q2_2nn2slFv");
		EXPORT(GetDefault<&GuestData::previousTimeSerializer>, "GetDefaultPreviousSendingTimeSerializer__Q2_2nn2slFv");
		EXPORT(GetDefault<&GuestData::quickStartSerializer>, "GetDefaultQuickStartTitleInfoSerializer__Q2_2nn2slFv");
		EXPORT(GetDefault<&GuestData::setting>, "GetDefaultSettingAccessor__Q2_2nn2slFv");
		EXPORT(GetDefault<&GuestData::time>, "GetDefaultTimeAccessor__Q2_2nn2slFv");
		EXPORT(GetDefault<&GuestData::titleIconCache>, "GetDefaultTitleIconCache__Q2_2nn2slFv");
		EXPORT(GetDefault<&GuestData::titleListSerializer>, "GetDefaultTitleInfoSerializer__Q2_2nn2slFv");
		EXPORT(GetDefault<&GuestData::titleList>, "GetDefaultTitleListAccessor__Q2_2nn2slFv");
		EXPORT(GetDefault<&GuestData::titleListCache>, "GetDefaultTitleListCache__Q2_2nn2slFv");
		EXPORT(GetDefault<&GuestData::updatePackage>, "GetDefaultUpdatePackageAccessor__Q2_2nn2slFv");
		EXPORT(GetDrcTransferrer, "GetDrcTransferrer__Q2_2nn2slFv");
		EXPORT(TitleInfo_GetEmptyValue, "GetEmptyValue__Q3_2nn2sl9TitleInfoSFPQ3_2nn2sl9TitleInfo");
		EXPORT(Condition_GetEnability, "GetEnability__Q3_2nn2sl9ConditionCFv");
		EXPORT(LaunchDatabase_GetEntryCount, "GetEntryCount__Q3_2nn2sl18LaunchInfoDatabaseCFv");
		EXPORT(GetFileSystemAccessor, "GetFileSystemAccessor__Q2_2nn2slFv");
		EXPORT(CacheManager_GetNotification, "GetKillerNotificationCache__Q3_2nn2sl12CacheManagerFPQ3_2nn2sl18KillerNotificationPQ3_2nn2sl9TitleInfo");
		EXPORT(LaunchDatabase_GetById, "GetLaunchInfoById__Q3_2nn2sl18LaunchInfoDatabaseCFPQ3_2nn2sl10LaunchInfoUL");
		EXPORT(GetMergedLaunchedTitleList, "GetMergedLaunchedTitleList__Q2_2nn2slFPQ3_2nn2sl9TitleInfoPiiT3RCQ3_2nn2sl26ILaunchedTitleListAccessor");
		EXPORT(Condition_GetPreviousSendingTime, "GetPreviousSendingTime__Q3_2nn2sl9ConditionCFPL");
		EXPORT(TitleInfo_GetPublishType, "GetPublishType__Q3_2nn2sl9TitleInfoCFv");
		EXPORT(CacheManager_GetQuickStart, "GetQuickStartCache__Q3_2nn2sl12CacheManagerFPQ3_2nn2sl9TitleInfoi");
		EXPORT(Manager_GetRecordCount<RecordManager>, "GetRecordCount__Q3_2nn2sl39KillerNotificationTransferRecordManagerCFv");
		EXPORT(Manager_GetRecordCount<RecordManagerInternal>, "GetRecordCount__Q3_2nn2sl47KillerNotificationTransferRecordManagerInternalCFv");
		EXPORT(Manager_GetRecords<RecordManager>, "GetRecords__Q3_2nn2sl39KillerNotificationTransferRecordManagerCFPQ3_2nn2sl32KillerNotificationTransferRecordUi");
		EXPORT(Manager_GetRecords<RecordManagerInternal>, "GetRecords__Q3_2nn2sl47KillerNotificationTransferRecordManagerInternalCFPQ3_2nn2sl32KillerNotificationTransferRecordUi");
		EXPORT(FileStream_GetSize, "GetSize__Q3_2nn2sl10FileStreamFPUi");
		EXPORT(MemoryStream_GetSize, "GetSize__Q3_2nn2sl12MemoryStreamFPUi");
		EXPORT(CacheManager_Get, "Get__Q3_2nn2sl12CacheManagerFPQ3_2nn2sl9TitleInfoiPQ3_2nn2sl18KillerNotificationT1");
		EXPORT(TitleIconCache_Get, "Get__Q3_2nn2sl14TitleIconCacheCFPQ3_2nn2sl8IconInfoi");
		EXPORT(TitleListCache_Get, "Get__Q3_2nn2sl14TitleListCacheFPQ3_2nn2sl9TitleInfoPiiT3");
		EXPORT(InitializeForEcoProcess, "InitializeForEcoProcess__Q2_2nn2slFPFUiT1_PvPFPv_v");
		EXPORT(Initialize, "Initialize__Q2_2nn2slFPFUiT1_PvPFPv_v");
		EXPORT(DrcManager_Initialize, "Initialize__Q3_2nn2sl10DrcManagerFRQ3_2nn2sl12ITransferrerRQ3_2nn2sl16ISettingAccessorRQ3_2nn2sl13ITimeAccessor");
		EXPORT(FileStream_Initialize, "Initialize__Q3_2nn2sl10FileStreamFP8FSClientP10FSCmdBlockPCcT3");
		EXPORT(DataCreator_Initialize, "Initialize__Q3_2nn2sl11DataCreatorFRQ3_2nn2sl17IIconInfoAccessorRQ3_2nn2sl20IAccountInfoAccessorRQ3_2nn2sl16ISettingAccessorRQ3_2nn2sl15ITitleIconCache");
		EXPORT(CacheManager_Initialize, "Initialize__Q3_2nn2sl12CacheManagerFRQ3_2nn2sl39ISerializer__tm__20_Q3_2nn2sl9TitleInfoRQ3_2nn2sl49ISerializer__tm__30_Q3_2nn2sl18KillerNotificationT1");
		EXPORT(MemoryStream_Initialize, "Initialize__Q3_2nn2sl12MemoryStreamFPvUi");
		EXPORT(SerializerBase_InitializeOld, "Initialize__Q3_2nn2sl14SerializerBaseFiUiT1PFPvUiiN33PCv_Q2_2nn6ResultP8FSClientP10FSCmdBlockPCc");
		EXPORT(SerializerBase_Initialize, "Initialize__Q3_2nn2sl14SerializerBaseFiUiT1PFPvUiiT3T2N23PCv_Q2_2nn6ResultP8FSClientP10FSCmdBlockPCc");
		EXPORT(TitleIconCache_Initialize, "Initialize__Q3_2nn2sl14TitleIconCacheFi");
		EXPORT(TitleIconCache_InitializeAll, "Initialize__Q3_2nn2sl14TitleIconCacheFiRQ3_2nn2sl17IIconInfoAccessorRQ3_2nn2sl38ISerializer__tm__19_Q3_2nn2sl8IconInfoRQ3_2nn2sl16ISettingAccessor");
		EXPORT(TitleListCache_Initialize, "Initialize__Q3_2nn2sl14TitleListCacheFiN21");
		EXPORT(TitleListCache_InitializeNoMeta, "Initialize__Q3_2nn2sl14TitleListCacheFiN21RQ3_2nn2sl18ITitleListAccessorRQ3_2nn2sl26ILaunchedTitleListAccessorRQ3_2nn2sl27IInstalledTitleListAccessorRQ3_2nn2sl24IDiscCachedTitleAccessorRQ3_2nn2sl39ISerializer__tm__20_Q3_2nn2sl9TitleInfo");
		EXPORT(TitleListCache_InitializeAll, "Initialize__Q3_2nn2sl14TitleListCacheFiN21RQ3_2nn2sl18ITitleListAccessorRQ3_2nn2sl26ILaunchedTitleListAccessorRQ3_2nn2sl27IInstalledTitleListAccessorRQ3_2nn2sl24IDiscCachedTitleAccessorRQ3_2nn2sl39ISerializer__tm__20_Q3_2nn2sl9TitleInfoRQ3_2nn2sl13ITimeAccessorRQ3_2nn2sl17IMetaInfoAccessor");
		EXPORT(TitleListCache_Initialize2, "Initialize__Q3_2nn2sl14TitleListCacheFiT1");
		EXPORT(TitleListCache_InitializeNoMeta2, "Initialize__Q3_2nn2sl14TitleListCacheFiT1RQ3_2nn2sl18ITitleListAccessorRQ3_2nn2sl26ILaunchedTitleListAccessorRQ3_2nn2sl27IInstalledTitleListAccessorRQ3_2nn2sl24IDiscCachedTitleAccessorRQ3_2nn2sl39ISerializer__tm__20_Q3_2nn2sl9TitleInfo");
		EXPORT(FileSystem_Initialize, "Initialize__Q3_2nn2sl18FileSystemAccessorFv");
		EXPORT(NotificationSelector_InitializeNoRecords, "Initialize__Q3_2nn2sl26KillerNotificationSelectorFRQ3_2nn2sl26ILaunchedTitleListAccessorRQ3_2nn2sl27IKillerNotificationAccessorRQ3_2nn2sl14TitleListCacheRQ3_2nn2sl49ISerializer__tm__30_Q3_2nn2sl18KillerNotificationRQ3_2nn2sl16ISettingAccessorRQ3_2nn2sl20IAccountInfoAccessorRQ3_2nn2sl13ITimeAccessor");
		EXPORT(NotificationSelector_Initialize, "Initialize__Q3_2nn2sl26KillerNotificationSelectorFRQ3_2nn2sl26ILaunchedTitleListAccessorRQ3_2nn2sl27IKillerNotificationAccessorRQ3_2nn2sl14TitleListCacheRQ3_2nn2sl49ISerializer__tm__30_Q3_2nn2sl18KillerNotificationRQ3_2nn2sl16ISettingAccessorRQ3_2nn2sl20IAccountInfoAccessorRQ3_2nn2sl13ITimeAccessorRQ3_2nn2sl40IKillerNotificationTransferRecordManager");
		EXPORT(QuickStartSelector_Initialize, "Initialize__Q3_2nn2sl29QuickStartApplicationSelectorFRQ3_2nn2sl26IPreferentialTitleAccessorRQ3_2nn2sl21IDefaultTitleAccessorRQ3_2nn2sl18IWhiteListAccessorRQ3_2nn2sl14TitleListCacheRQ3_2nn2sl16ISettingAccessor");
		EXPORT(QuickStartSelector_InitializeAll, "Initialize__Q3_2nn2sl29QuickStartApplicationSelectorFRQ3_2nn2sl26IPreferentialTitleAccessorRQ3_2nn2sl21IDefaultTitleAccessorRQ3_2nn2sl18IWhiteListAccessorRQ3_2nn2sl14TitleListCacheRQ3_2nn2sl16ISettingAccessorRQ3_2nn2sl18IBlackListAccessor");
		EXPORT(RecordManagerInternal_Initialize, "Initialize__Q3_2nn2sl47KillerNotificationTransferRecordManagerInternalFRQ3_2nn2sl13ITimeAccessor");
		EXPORT(InitializeCore, "Initialize__Q3_2nn2sl4coreFPFUiT1_PvPFPv_vRQ3_2nn2sl12ITransferrer");
		EXPORT(Condition_Initialize, "Initialize__Q3_2nn2sl9ConditionFRQ3_2nn2sl16ISettingAccessorRQ3_2nn2sl22IUpdatePackageAccessorRQ3_2nn2sl20ISerializer__tm__2_LRQ3_2nn2sl13ITimeAccessor");
		EXPORT(LaunchDatabase_LoadInitialForRegion, "LoadInitial__Q3_2nn2sl18LaunchInfoDatabaseFUiQ3_2nn2sl6Region");
		EXPORT(Manager_LoadInitial<RecordManager>, "LoadInitial__Q3_2nn2sl39KillerNotificationTransferRecordManagerFv");
		EXPORT(Manager_LoadInitial<RecordManagerInternal>, "LoadInitial__Q3_2nn2sl47KillerNotificationTransferRecordManagerInternalFv");
		EXPORT(TitleIconCache_Load, "Load__Q3_2nn2sl14TitleIconCacheFv");
		EXPORT(TitleListCache_Load, "Load__Q3_2nn2sl14TitleListCacheFv");
		EXPORT(LaunchDatabase_LoadForRegion, "Load__Q3_2nn2sl18LaunchInfoDatabaseFRQ3_2nn2sl7IStreamQ3_2nn2sl6Region");
		EXPORT(Manager_Load<RecordManager>, "Load__Q3_2nn2sl39KillerNotificationTransferRecordManagerFRQ3_2nn2sl7IStream");
		EXPORT(Manager_Load<RecordManagerInternal>, "Load__Q3_2nn2sl47KillerNotificationTransferRecordManagerInternalFRQ3_2nn2sl7IStream");
		EXPORT(MakeAcpResult, "MakeAcpResult__Q2_2nn2slFi");
		EXPORT(MakeActResult, "MakeActResult__Q2_2nn2slFQ2_2nn6Result");
		EXPORT(MakeBossApiResult, "MakeBossApiResult__Q2_2nn2slFQ2_2nn6Result");
		EXPORT(MakeBossFsResult, "MakeBossFsResult__Q2_2nn2slFQ3_2nn4boss23SubTaskResultDefinition");
		EXPORT(MakeBossResult, "MakeBossResult__Q2_2nn2slFQ3_2nn4boss20TaskResultDefinition");
		EXPORT(MakeCcrSysResult, "MakeCcrSysResult__Q2_2nn2slFi");
		EXPORT(MakeFsResult, "MakeFsResult__Q2_2nn2slFi");
		EXPORT(MakeIdbResult, "MakeIdbResult__Q2_2nn2slFQ3_2nn3idb6Result");
		EXPORT(MakeIosResult, "MakeIosResult__Q2_2nn2slFQ2_2nn6Result");
		EXPORT(MakeMcpResult, "MakeMcpResult__Q2_2nn2slFi");
		EXPORT(MakeNimResult, "MakeNimResult__Q2_2nn2slFQ2_2nn6Result");
		EXPORT(MakeSciResult, "MakeSciResult__Q2_2nn2slF10_SCIStatus");
		EXPORT(MakeUcResult, "MakeUcResult__Q2_2nn2slFi");
		EXPORT(McpAppTypeToTitleTypeId, "McpAppTypeToTitleTypeId__Q2_2nn2slF11MCP_AppType");
		EXPORT(FileSystem_MountSd, "MountSd__Q3_2nn2sl18FileSystemAccessorFv");
		EXPORT(Condition_NeedsUpdate, "NeedsUpdate__Q3_2nn2sl9ConditionCFv");
		EXPORT(DrcManager_PushNotification, "PushNotification__Q3_2nn2sl10DrcManagerFPbPCQ3_2nn2sl18KillerNotificationbT3L");
		EXPORT(ReadKillerNotificationXml, "ReadKillerNotificationXml__Q2_2nn2slFPQ3_2nn2sl18KillerNotificationPQ3_2nn4nlib11InputStream");
		EXPORT(FileStream_Read, "Read__Q3_2nn2sl10FileStreamFPiPvUi");
		EXPORT(MemoryStream_Read, "Read__Q3_2nn2sl12MemoryStreamFPiPvUi");
		EXPORT(Manager_RegisterRecords<RecordManager>, "RegisterRecords__Q3_2nn2sl39KillerNotificationTransferRecordManagerFPCQ3_2nn2sl32KillerNotificationTransferRecordUi");
		EXPORT(Manager_RegisterRecords<RecordManagerInternal>, "RegisterRecords__Q3_2nn2sl47KillerNotificationTransferRecordManagerInternalFPCQ3_2nn2sl32KillerNotificationTransferRecordUi");
		EXPORT(Manager_RegisterIds<RecordManagerInternal>, "RegisterRecords__Q3_2nn2sl47KillerNotificationTransferRecordManagerInternalFPCUiUi");
		EXPORT(LaunchDatabase_Register, "Register__Q3_2nn2sl18LaunchInfoDatabaseFRCQ3_2nn2sl10LaunchInfo");
		EXPORT(FileStream_Seek, "Seek__Q3_2nn2sl10FileStreamFiQ4_2nn2sl7IStream10SeekOrigin");
		EXPORT(MemoryStream_Seek, "Seek__Q3_2nn2sl12MemoryStreamFiQ4_2nn2sl7IStream10SeekOrigin");
		EXPORT(SelectQuickStartTitles, "SelectQuickStartAppications__Q3_2nn2sl4coreFPQ3_2nn2sl9TitleInfoPiiPCQ3_2nn2sl9TitleInfoT3T4T3T4T3PCQ3_2nn2sl9WhiteList");
		EXPORT(SelectQuickStartTitlesWithout, "SelectQuickStartAppications__Q3_2nn2sl4coreFPQ3_2nn2sl9TitleInfoPiiPCQ3_2nn2sl9TitleInfoT3T4T3T4T3PCQ3_2nn2sl9WhiteListT4T3");
		EXPORT(NotificationSelector_Select, "Select__Q3_2nn2sl26KillerNotificationSelectorFPQ3_2nn2sl18KillerNotificationPQ3_2nn2sl9TitleInfoPb");
		EXPORT(QuickStartSelector_Select, "Select__Q3_2nn2sl29QuickStartApplicationSelectorFPQ3_2nn2sl9TitleInfoi");
		EXPORT(SerializerBase_Serialize, "Serialize__Q3_2nn2sl14SerializerBaseCFPCvUi");
		EXPORT(CacheManager_SetupInitialCache, "SetupInitialCache__Q3_2nn2sl12CacheManagerFv");
		EXPORT(Condition_StoreCurrentTime, "StoreCurrentTimeAsPreviousSendingTime__Q3_2nn2sl9ConditionCFv");
		EXPORT(CacheManager_Store, "Store__Q3_2nn2sl12CacheManagerFPCQ3_2nn2sl9TitleInfoiRCQ3_2nn2sl18KillerNotificationRCQ3_2nn2sl9TitleInfo");
		EXPORT(TitleIconCache_Store, "Store__Q3_2nn2sl14TitleIconCacheCFv");
		EXPORT(TitleListCache_Store, "Store__Q3_2nn2sl14TitleListCacheFv");
		EXPORT(LaunchDatabase_Store, "Store__Q3_2nn2sl18LaunchInfoDatabaseCFRQ3_2nn2sl7IStream");
		EXPORT(Manager_Store<RecordManager>, "Store__Q3_2nn2sl39KillerNotificationTransferRecordManagerCFRQ3_2nn2sl7IStream");
		EXPORT(Manager_Store<RecordManagerInternal>, "Store__Q3_2nn2sl47KillerNotificationTransferRecordManagerInternalCFRQ3_2nn2sl7IStream");
		EXPORT(TitleTypeIdToMcpAppType, "TitleTypeIdToMcpAppType__Q2_2nn2slFUi");
		EXPORT(DrcManager_Transfer, "Transfer__Q3_2nn2sl10DrcManagerFRCQ3_2nn2sl16TransferableInfobQ4_2nn2sl12ITransferrer12TransferMode");
		EXPORT(DrcManager_TransferDeprecated, "Transfer__Q3_2nn2sl10DrcManagerFRCQ3_2nn2sl16TransferableInfobT2");
		EXPORT(LaunchDatabase_Unregister, "Unregister__Q3_2nn2sl18LaunchInfoDatabaseFUL");
		EXPORT(TitleListCache_UpdateIfNeeded, "UpdateIfNeeded__Q3_2nn2sl14TitleListCacheFv");
		EXPORT(TitleListCache_UpdateImpl, "UpdateImpl__Q3_2nn2sl14TitleListCacheFb");
		EXPORT(TitleIconCache_Update, "Update__Q3_2nn2sl14TitleIconCacheFPCQ3_2nn2sl9TitleInfoi");
		EXPORT(TitleListCache_Update, "Update__Q3_2nn2sl14TitleListCacheFv");
		EXPORT(FileStream_Write, "Write__Q3_2nn2sl10FileStreamFPiPCvUi");
		EXPORT(MemoryStream_Write, "Write__Q3_2nn2sl12MemoryStreamFPiPCvUi");
		EXPORT(ConvertKillerNotificationStructure, "__CPR107__ConvertKillerNotificationStructure__Q2_2nn2slFPQ3_2nn2sl18KillerNotificationRCQ3_2nn2slJ56J");
		EXPORT(SelectKillerNotification, "__CPR196__SelectKillerNotification__Q3_2nn2sl4coreFPQ3_2nn2sl9TitleInfoPQ3_2nn2sl18KillerNotificationPCQ3_2nn2slJ51JiPCQ3_2nn2slJ71JT4T5RCQ3_2nn2sl7SettingRCQ3_2nn2sl11AccountInfoT3T4L");
		EXPORT(SelectKillerNotificationWithRecords, "__CPR243__SelectKillerNotification__Q3_2nn2sl4coreFPQ3_2nn2sl9TitleInfoPQ3_2nn2sl18KillerNotificationPCQ3_2nn2slJ51JiPCQ3_2nn2slJ71JT4T5RCQ3_2nn2sl7SettingRCQ3_2nn2sl11AccountInfoT3T4LPCQ3_2nn2sl32KillerNotificationTransferRecordT4");
		EXPORT(KillerNotification_GetEmptyValue, "__CPR76__GetEmptyValue__Q3_2nn2sl18KillerNotificationSFPQ3_2nn2slJ24J");
		EXPORT(KillerNotification_CheckEmptyValue, "__CPR81__CheckEmptyValue__Q3_2nn2sl18KillerNotificationSFPbPCQ3_2nn2slJ26J");
		EXPORT(LaunchDatabase_LoadInitial, "__CPR84__LoadInitial__Q3_2nn2sl18LaunchInfoDatabaseFUiPCQ4_2nn2slJ22J5EntryT1");
		EXPORT(LaunchDatabase_List, "__CPR86__ListLaunchInfos__Q3_2nn2sl18LaunchInfoDatabaseCFPQ4_2nn2slJ26J5EntryUi");
		EXPORT(LaunchDatabase_Load, "__CPR93__Load__Q3_2nn2sl18LaunchInfoDatabaseFRQ3_2nn2sl7IStreamPCQ4_2nn2slJ15J5EntryUi");
		EXPORT(DrcManager_ctor, "__ct__Q3_2nn2sl10DrcManagerFv");
		EXPORT(FileStream_ctor, "__ct__Q3_2nn2sl10FileStreamFv");
		EXPORT(DataCreator_ctor, "__ct__Q3_2nn2sl11DataCreatorFv");
		EXPORT(CacheManager_ctor, "__ct__Q3_2nn2sl12CacheManagerFv");
		EXPORT(MemoryStream_ctor, "__ct__Q3_2nn2sl12MemoryStreamFv");
		EXPORT(TitleIconCache_ctor, "__ct__Q3_2nn2sl14TitleIconCacheFv");
		EXPORT(TitleListCache_ctor, "__ct__Q3_2nn2sl14TitleListCacheFv");
		EXPORT(LaunchDatabase_ctor, "__ct__Q3_2nn2sl18LaunchInfoDatabaseFv");
		EXPORT(NotificationSelector_ctor, "__ct__Q3_2nn2sl26KillerNotificationSelectorFv");
		EXPORT(QuickStartSelector_ctor, "__ct__Q3_2nn2sl29QuickStartApplicationSelectorFv");
		EXPORT(RecordManager_ctor, "__ct__Q3_2nn2sl39KillerNotificationTransferRecordManagerFv");
		EXPORT(RecordManagerInternal_ctor, "__ct__Q3_2nn2sl47KillerNotificationTransferRecordManagerInternalFv");
		EXPORT(Condition_ctor, "__ct__Q3_2nn2sl9ConditionFv");
		EXPORT(RecordManagerInternal_delete, "__dl__Q3_2nn2sl47KillerNotificationTransferRecordManagerInternalSFPv");
		EXPORT(FileStream_dtor, "__dt__Q3_2nn2sl10FileStreamFv");
		EXPORT(MemoryStream_dtor, "__dt__Q3_2nn2sl12MemoryStreamFv");
		EXPORT(TitleIconCache_dtor, "__dt__Q3_2nn2sl14TitleIconCacheFv");
		EXPORT(DeletingDestructor, "__dt__Q3_2nn2sl26KillerNotificationSelectorFv");
		EXPORT(RecordManager_dtor, "__dt__Q3_2nn2sl39KillerNotificationTransferRecordManagerFv");
		EXPORT(RecordManagerInternal_dtor, "__dt__Q3_2nn2sl47KillerNotificationTransferRecordManagerInternalFv");
		EXPORT(RecordManagerInternal_new, "__nw__Q3_2nn2sl47KillerNotificationTransferRecordManagerInternalSFUi");
#undef EXPORT
	}
} // namespace nn::sl::quickstart

void nn::sl::PS5_Map() { quickstart::Map(); }
void nn::sl::PS5_Load() { quickstart::Load(); }
void nn::sl::PS5_Unmap() { quickstart::Unmap(); }

void PS5QuickStart_Register()
{
	nn::sl::quickstart::Register();
}

#else

void PS5QuickStart_Register()
{
}

#endif

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
namespace nn::sl::quickstart // PS5: save states
{
	void PS5State(PS5StateStream& s)
	{
		s.Pod(s_allocate);
		s.Pod(s_free);
		s.Pod(s_isInitialized);
		s.Pod(s_isInitializedForEcoProcess);
	}
} // namespace nn::sl::quickstart
#endif
