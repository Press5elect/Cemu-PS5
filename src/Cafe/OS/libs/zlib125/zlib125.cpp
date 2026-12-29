#include "Cafe/OS/common/OSCommon.h"
#include "zlib125.h"
#include "zlib.h"
#include "Cafe/SaveState/StateStream.h" // PS5

typedef struct {
	/* +0x00 */ MEMPTR<uint8>		next_in;     /* next input byte */
	/* +0x04 */ uint32be			avail_in;  /* number of bytes available at next_in */
	/* +0x08 */ uint32be			total_in;  /* total number of input bytes read so far */

	/* +0x0C */ MEMPTR<uint8>		next_out; /* next output byte should be put there */
	/* +0x10 */ uint32be			avail_out; /* remaining free space at next_out */
	/* +0x14 */ uint32be			total_out; /* total number of bytes output so far */

	/* +0x18 */ MEMPTR<char>		msg;  /* last error message, NULL if no error */
	/* +0x1C */ MEMPTR<void>		state; /* not visible by applications */

	/* +0x20 */ MEMPTR<void>		zalloc;  /* used to allocate the internal state */
	/* +0x24 */ MEMPTR<void>		zfree;   /* used to free the internal state */
	/* +0x28 */ MEMPTR<void>		opaque;  /* private data object passed to zalloc and zfree */

	/* +0x2C */ uint32be			data_type;  /* best guess about the data type: binary or text */
	/* +0x30 */ uint32be			adler;      /* adler32 value of the uncompressed data */
	/* +0x34 */ uint32be			reserved;   /* reserved for future use */
}z_stream_ppc2;

static_assert(sizeof(z_stream_ppc2) == 0x38);

voidpf zcallocWrapper(voidpf opaque, uInt items, uInt size)
{
	z_stream_ppc2* zstream = (z_stream_ppc2*)opaque;
	PPCInterpreter_t* hCPU = PPCInterpreter_getCurrentInstance();
	hCPU->gpr[3] = zstream->opaque.GetMPTR();
	hCPU->gpr[4] = items;
	hCPU->gpr[5] = size;
	PPCCore_executeCallbackInternal(zstream->zalloc.GetMPTR());
	memset(memory_getPointerFromVirtualOffset(hCPU->gpr[3]), 0, items*size);
	return memory_getPointerFromVirtualOffset(hCPU->gpr[3]);
}

void zcfreeWrapper(voidpf opaque, voidpf baseIndex)
{
	z_stream_ppc2* zstream = (z_stream_ppc2*)opaque;
	PPCInterpreter_t* hCPU = PPCInterpreter_getCurrentInstance();
	hCPU->gpr[3] = zstream->opaque.GetMPTR();
	hCPU->gpr[4] = memory_getVirtualOffsetFromPointer(baseIndex);
	PPCCore_executeCallbackInternal(zstream->zfree.GetMPTR());
	return;
}

void zlib125_zcalloc(PPCInterpreter_t* hCPU)
{
	ppcDefineParamU32(opaque, 0);
	ppcDefineParamU32(items, 1);
	ppcDefineParamU32(size, 2);

	hCPU->gpr[3] = items*size;
	hCPU->instructionPointer = gCoreinitData->MEMAllocFromDefaultHeap.GetMPTR();
}

void zlib125_zcfree(PPCInterpreter_t* hCPU)
{
	ppcDefineParamU32(opaque, 0);
	ppcDefineParamMPTR(baseIndex, 1);

	hCPU->gpr[3] = baseIndex;
	hCPU->instructionPointer = gCoreinitData->MEMFreeToDefaultHeap.GetMPTR();
}

void zlib125_setupHostZStream(z_stream_ppc2* input, z_stream* output, bool fixInternalStreamPtr = true)
{
	output->next_in = input->next_in.GetPtr();
	output->avail_in = (uint32)input->avail_in;
	output->total_in = (uint32)input->total_in;

	output->next_out = input->next_out.GetPtr();
	output->avail_out = (uint32)input->avail_out;
	output->total_out = (uint32)input->total_out;

	output->msg = input->msg.GetPtr();
	output->state = (internal_state*)input->state.GetPtr();

	output->zalloc = zcallocWrapper;
	output->zfree = zcfreeWrapper;
	output->opaque = (void*)input;

	output->data_type = input->data_type;
	output->adler = (uint32)input->adler;
	output->reserved = (uint32)input->reserved;

	if (fixInternalStreamPtr && output->state)
	{
		// in newer zLib versions the internal state has a pointer to the stream at the beginning, we have to update it manually
		// todo - find better solution
		(*(void**)(output->state)) = output;
	}
}

void zlib125_setupUpdateZStream(z_stream* input, z_stream_ppc2* output)
{
	output->next_in = input->next_in;
	output->avail_in = (uint32)input->avail_in;
	output->total_in = (uint32)input->total_in;

	output->next_out = input->next_out;
	output->avail_out = (uint32)input->avail_out;
	output->total_out = (uint32)input->total_out;

	output->msg = input->msg;
	output->state = (void*)input->state;

	output->data_type = input->data_type;
	output->adler = input->adler;
	output->reserved = input->reserved;

}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: save states: what an open stream keeps is in the guest's memory, but zlib's pointers in it are the host's. For one
// that unpacks they are written down as guest addresses, and made anew when a state is loaded; many games keep such a stream
// for as long as they run. With one that packs open there is no state: games open those for a moment.
namespace zlib
{
	static std::mutex s_ps5Lock;
	static std::set<MPTR> s_ps5Unpacking, s_ps5Packing; // the streams' internal states

	// zlib's inflate_state (inflate.h, which it does not install)
	struct PS5InflateState
	{
		z_stream* stream;
		int mode, last, wrap, havedict, flags;
		unsigned dmax;
		unsigned long check, total;
		void* head;
		unsigned wbits, wsize, whave, wnext;
		uint8* window;
		unsigned long hold;
		unsigned bits, length, offset, extra;
		const uint32* lencode; // (its entries have four bytes)
		const uint32* distcode;
		unsigned lenbits, distbits, ncode, nlen, ndist, have;
		uint32* next;
		unsigned short lens[320], work[288];
		uint32 codes[852 + 592];
		int sane, back;
		unsigned was;
	};
	static_assert(ZLIB_VERNUM >= 0x12c0 && ZLIB_VERNUM <= 0x132f, "compare PS5InflateState with inflate.h");

	enum : uint32 { kNoTable, kOwnTable, kFixedLengths, kFixedDistances };

	// zlib's own tables for blocks with fixed codes
	static std::pair<const uint32*, const uint32*> PS5FixedTables()
	{
		static const auto s_tables = [] {
			z_stream stream{};
			uint8 start = 0x03, out; // the last block, with fixed codes, and nothing of what is in it
			stream.next_in = &start;
			stream.avail_in = 1;
			stream.next_out = &out;
			stream.avail_out = 1;
			cemu_assert(inflateInit2(&stream, -15) == Z_OK);
			inflate(&stream, Z_NO_FLUSH);
			const PS5InflateState* const state = (const PS5InflateState*)stream.state;
			const std::pair tables{state->lencode, state->distcode};
			cemu_assert(tables.first && tables.first != state->codes && tables.second && tables.second != state->codes);
			inflateEnd(&stream);
			return tables;
		}();
		return s_tables;
	}

	// empty: the game gave the memory away without closing the stream
	static std::optional<std::pair<uint32, uint32>> PS5TableOf(const PS5InflateState* state, const uint32* table)
	{
		if (!table)
			return std::pair{(uint32)kNoTable, 0u};
		if (table >= state->codes && table <= std::end(state->codes))
			return std::pair{(uint32)kOwnTable, (uint32)(table - state->codes)};
		if (table == PS5FixedTables().first)
			return std::pair{(uint32)kFixedLengths, 0u};
		if (table == PS5FixedTables().second)
			return std::pair{(uint32)kFixedDistances, 0u};
		return {};
	}

	static const uint32* PS5Table(const PS5InflateState* state, std::pair<uint32, uint32> table)
	{
		switch (table.first)
		{
		case kOwnTable:
			return state->codes + std::min<uint32>(table.second, (uint32)std::size(state->codes));
		case kFixedLengths:
			return PS5FixedTables().first;
		case kFixedDistances:
			return PS5FixedTables().second;
		default:
			return nullptr;
		}
	}

	static void PS5Opened(std::set<MPTR>& streams, sint32 result, const z_stream_ppc2* stream)
	{
		std::lock_guard lock(s_ps5Lock);
		s_ps5Unpacking.erase(stream->state.GetMPTR()); // (memory a stream had that was never closed)
		s_ps5Packing.erase(stream->state.GetMPTR());
		if (result == Z_OK)
			streams.insert(stream->state.GetMPTR());
	}

	static void PS5Closes(std::set<MPTR>& streams, const z_stream_ppc2* stream)
	{
		std::lock_guard lock(s_ps5Lock);
		streams.erase(stream->state.GetMPTR());
	}

	void PS5State(PS5StateStream& s)
	{
		struct Stream
		{
			MPTR state, window;
			std::pair<uint32, uint32> lengths, distances, next;
		};
		std::vector<Stream> streams;
		std::lock_guard lock(s_ps5Lock);
		for (const MPTR address : s_ps5Unpacking)
		{
			if (s.Loading())
				break;
			const PS5InflateState* const state = (const PS5InflateState*)memory_getPointerFromVirtualOffset(address);
			const auto lengths = PS5TableOf(state, state->lencode), distances = PS5TableOf(state, state->distcode), next = PS5TableOf(state, state->next);
			const uint8* const window = state->window;
			const bool hasWindow = window > memory_base && window < memory_base + 0x100000000ull;
			if (state->mode < 16180 || state->mode > 16211 || !lengths || !distances || !next || next->first != kOwnTable || (window && !hasWindow))
				continue;
			streams.push_back({address, hasWindow ? memory_getVirtualOffsetFromPointer(state->window) : MPTR_NULL, *lengths, *distances, *next});
		}
		uint32 count = (uint32)streams.size();
		s.Pod(count);
		if (s.Loading())
		{
			s_ps5Unpacking.clear();
			s_ps5Packing.clear();
		}
		for (uint32 i = 0; i < count && s.Why().empty(); i++)
		{
			Stream stream = s.Loading() ? Stream{} : streams[i];
			s.Pod(stream.state);
			s.Pod(stream.window);
			s.Pod(stream.lengths);
			s.Pod(stream.distances);
			s.Pod(stream.next);
			if (!s.Loading() || !s.Why().empty())
				continue;
			PS5InflateState* const state = (PS5InflateState*)memory_getPointerFromVirtualOffset(stream.state);
			state->window = stream.window ? memory_getPointerFromVirtualOffset(stream.window) : nullptr;
			state->lencode = PS5Table(state, stream.lengths);
			state->distcode = PS5Table(state, stream.distances);
			state->next = const_cast<uint32*>(PS5Table(state, stream.next));
			s_ps5Unpacking.insert(stream.state);
		}
	}

	bool PS5InUse()
	{
		std::lock_guard lock(s_ps5Lock);
		return std::ranges::any_of(s_ps5Packing, [](const MPTR address) {
			// zlib's deflate_state begins with its stream and what it is doing
			struct Start { void* stream; int status; };
			const int status = ((const Start*)memory_getPointerFromVirtualOffset(address))->status;
			static constexpr int kAll[] = {42, 57, 69, 73, 91, 103, 113, 666};
			return std::ranges::find(kAll, status) != std::end(kAll);
		});
	}
} // namespace zlib
#endif

void zlib125Export_inflateInit_(PPCInterpreter_t* hCPU)
{
	ppcDefineParamStructPtr(zstream, z_stream_ppc2, 0);
	ppcDefineParamStr(version, 1);

	z_stream hzs;
	zlib125_setupHostZStream(zstream, &hzs, false);

	// setup internal memory allocator if requested
	if (zstream->zalloc == nullptr)
		zstream->zalloc = PPCInterpreter_makeCallableExportDepr(zlib125_zcalloc);
	if (zstream->zfree == nullptr)
		zstream->zfree = PPCInterpreter_makeCallableExportDepr(zlib125_zcfree);

	sint32 r = inflateInit_(&hzs, version, sizeof(z_stream));

	zlib125_setupUpdateZStream(&hzs, zstream);
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	zlib::PS5Opened(zlib::s_ps5Unpacking, r, zstream);
#endif

	osLib_returnFromFunction(hCPU, r);
}

void zlib125Export_inflateInit2_(PPCInterpreter_t* hCPU)
{
	ppcDefineParamStructPtr(zstream, z_stream_ppc2, 0);
	ppcDefineParamS32(windowBits, 1);
	ppcDefineParamStr(version, 2);

	z_stream hzs;
	zlib125_setupHostZStream(zstream, &hzs, false);

	// setup internal memory allocator if requested
	if (zstream->zalloc == nullptr)
		zstream->zalloc = PPCInterpreter_makeCallableExportDepr(zlib125_zcalloc);
	if (zstream->zfree == nullptr)
		zstream->zfree = PPCInterpreter_makeCallableExportDepr(zlib125_zcfree);

	sint32 r = inflateInit2_(&hzs, windowBits, version, sizeof(z_stream));

	zlib125_setupUpdateZStream(&hzs, zstream);
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	zlib::PS5Opened(zlib::s_ps5Unpacking, r, zstream);
#endif

	osLib_returnFromFunction(hCPU, r);
}

void zlib125Export_inflate(PPCInterpreter_t* hCPU)
{
	ppcDefineParamStructPtr(zstream, z_stream_ppc2, 0);
	ppcDefineParamS32(flushParam, 1);

	z_stream hzs;
	zlib125_setupHostZStream(zstream, &hzs);

	sint32 r = inflate(&hzs, flushParam);

	zlib125_setupUpdateZStream(&hzs, zstream);
	osLib_returnFromFunction(hCPU, r);
}

void zlib125Export_inflateEnd(PPCInterpreter_t* hCPU)
{
	ppcDefineParamStructPtr(zstream, z_stream_ppc2, 0);

	z_stream hzs;
	zlib125_setupHostZStream(zstream, &hzs);

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	zlib::PS5Closes(zlib::s_ps5Unpacking, zstream);
#endif
	sint32 r = inflateEnd(&hzs);

	zlib125_setupUpdateZStream(&hzs, zstream);
	osLib_returnFromFunction(hCPU, r);
}

void zlib125Export_inflateReset(PPCInterpreter_t* hCPU)
{
	debug_printf("inflateReset(0x%08x)\n", hCPU->gpr[3]);
	ppcDefineParamStructPtr(zstream, z_stream_ppc2, 0);

	z_stream hzs;
	zlib125_setupHostZStream(zstream, &hzs);

	sint32 r = inflateReset(&hzs);

	zlib125_setupUpdateZStream(&hzs, zstream);
	osLib_returnFromFunction(hCPU, r);
}

void zlib125Export_inflateReset2(PPCInterpreter_t* hCPU)
{
	debug_printf("inflateReset2(0x%08x,0x%08x)\n", hCPU->gpr[3], hCPU->gpr[4]);
	ppcDefineParamStructPtr(zstream, z_stream_ppc2, 0);
	ppcDefineParamS32(windowBits, 1);

	z_stream hzs;
	zlib125_setupHostZStream(zstream, &hzs);

	sint32 r = inflateReset2(&hzs, windowBits);

	zlib125_setupUpdateZStream(&hzs, zstream);
	osLib_returnFromFunction(hCPU, r);
}

void zlib125Export_deflateInit_(PPCInterpreter_t* hCPU)
{
	ppcDefineParamStructPtr(zstream, z_stream_ppc2, 0);
	ppcDefineParamS32(level, 1);
	ppcDefineParamStr(version, 2);
	ppcDefineParamS32(streamsize, 3);

	z_stream hzs;
	zlib125_setupHostZStream(zstream, &hzs, false);

	// setup internal memory allocator if requested
	if (zstream->zalloc == nullptr)
		zstream->zalloc = PPCInterpreter_makeCallableExportDepr(zlib125_zcalloc);
	if (zstream->zfree == nullptr)
		zstream->zfree = PPCInterpreter_makeCallableExportDepr(zlib125_zcfree);

	if (streamsize != sizeof(z_stream_ppc2))
		assert_dbg();

	sint32 r = deflateInit_(&hzs, level, version, sizeof(z_stream));

	zlib125_setupUpdateZStream(&hzs, zstream);
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	zlib::PS5Opened(zlib::s_ps5Packing, r, zstream);
#endif

	osLib_returnFromFunction(hCPU, r);
}

void zlib125Export_deflateInit2_(PPCInterpreter_t* hCPU)
{
	ppcDefineParamStructPtr(zstream, z_stream_ppc2, 0);
	ppcDefineParamS32(level, 1);
	ppcDefineParamS32(method, 2);
	ppcDefineParamS32(windowBits, 3);
	ppcDefineParamS32(memLevel, 4);
	ppcDefineParamS32(strategy, 5);
	ppcDefineParamStr(version, 6);
	ppcDefineParamS32(streamsize, 7);

	z_stream hzs;
	zlib125_setupHostZStream(zstream, &hzs, false);

	// setup internal memory allocator if requested
	if (zstream->zalloc == nullptr)
		zstream->zalloc = PPCInterpreter_makeCallableExportDepr(zlib125_zcalloc);
	if (zstream->zfree == nullptr)
		zstream->zfree = PPCInterpreter_makeCallableExportDepr(zlib125_zcfree);

	// workaround for Splatoon (it allocates a too small buffer for our version of zLib and its zalloc returns NULL)
	zstream->zalloc = PPCInterpreter_makeCallableExportDepr(zlib125_zcalloc);
	zstream->zfree = PPCInterpreter_makeCallableExportDepr(zlib125_zcfree);

	if (streamsize != sizeof(z_stream_ppc2))
		assert_dbg();

	sint32 r = deflateInit2_(&hzs, level, method, windowBits, memLevel, strategy, version, sizeof(z_stream));

	zlib125_setupUpdateZStream(&hzs, zstream);
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	zlib::PS5Opened(zlib::s_ps5Packing, r, zstream);
#endif

	osLib_returnFromFunction(hCPU, r);
}

void zlib125Export_deflateBound(PPCInterpreter_t* hCPU)
{
	debug_printf("deflateBound(0x%08x,0x%08x)\n", hCPU->gpr[3], hCPU->gpr[4]);
	ppcDefineParamStructPtr(zstream, z_stream_ppc2, 0);
	ppcDefineParamS32(sourceLen, 1);

	z_stream hzs;
	zlib125_setupHostZStream(zstream, &hzs);

	sint32 r = deflateBound(&hzs, sourceLen);

	zlib125_setupUpdateZStream(&hzs, zstream);
	osLib_returnFromFunction(hCPU, r);
}

void zlib125Export_deflate(PPCInterpreter_t* hCPU)
{
	ppcDefineParamStructPtr(zstream, z_stream_ppc2, 0);
	ppcDefineParamS32(flushParam, 1);

	z_stream hzs;
	zlib125_setupHostZStream(zstream, &hzs);

	sint32 r = deflate(&hzs, flushParam);

	zlib125_setupUpdateZStream(&hzs, zstream);
	osLib_returnFromFunction(hCPU, r);
}

void zlib125Export_deflateEnd(PPCInterpreter_t* hCPU)
{
	ppcDefineParamStructPtr(zstream, z_stream_ppc2, 0);

	z_stream hzs;
	zlib125_setupHostZStream(zstream, &hzs);

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	zlib::PS5Closes(zlib::s_ps5Packing, zstream);
#endif
	sint32 r = deflateEnd(&hzs);

	zlib125_setupUpdateZStream(&hzs, zstream);
	osLib_returnFromFunction(hCPU, r);
}

void zlib125Export_uncompress(PPCInterpreter_t* hCPU)
{
	// Bytef * dest, uLongf * destLen, const Bytef * source, uLong sourceLen
	uint8* memDst = memory_getPointerFromVirtualOffset(hCPU->gpr[3]);
	uint8* memSrc = memory_getPointerFromVirtualOffset(hCPU->gpr[5]);
	uint32* pDestLenBE = (uint32*)memory_getPointerFromVirtualOffset(hCPU->gpr[4]);
	uint32 sourceLen = hCPU->gpr[6];
	uLong destLen = _swapEndianU32(*pDestLenBE);
	sint32 r = uncompress(memDst, &destLen, memSrc, sourceLen);
	*pDestLenBE = _swapEndianU32(destLen);

	osLib_returnFromFunction(hCPU, r);
}

void zlib125Export_compress(PPCInterpreter_t* hCPU)
{
	// Bytef* dest, uLongf* destLen, const Bytef* source, uLong sourceLen
	uint8* memDst = memory_getPointerFromVirtualOffset(hCPU->gpr[3]);
	uint8* memSrc = memory_getPointerFromVirtualOffset(hCPU->gpr[5]);
	uint32* pDestLenBE = (uint32*)memory_getPointerFromVirtualOffset(hCPU->gpr[4]);
	uint32 sourceLen = hCPU->gpr[6];
	uLong destLen = _swapEndianU32(*pDestLenBE);
	sint32 r = compress(memDst, &destLen, memSrc, sourceLen);
	*pDestLenBE = _swapEndianU32(destLen);
	osLib_returnFromFunction(hCPU, r);
}

void zlib125Export_crc32(PPCInterpreter_t* hCPU)
{
	uint32 crc = hCPU->gpr[3];
	uint8* buf = (uint8*)memory_getPointerFromVirtualOffsetAllowNull(hCPU->gpr[4]);
	uint32 len = hCPU->gpr[5];

	uint32 crcResult = crc32(crc, buf, len);

	osLib_returnFromFunction(hCPU, crcResult);
}

void zlib125Export_compressBound(PPCInterpreter_t* hCPU)
{
	uint32 result = compressBound(hCPU->gpr[3]);
	osLib_returnFromFunction(hCPU, result);
}

namespace zlib
{
	void load()
	{

	}

	class : public COSModule
	{
		public:
		std::string_view GetName() override
		{
			return "zlib125";
		}

		void RPLMapped() override
		{
			osLib_addFunction("zlib125", "inflateInit2_", zlib125Export_inflateInit2_);
			osLib_addFunction("zlib125", "inflateInit_", zlib125Export_inflateInit_);
			osLib_addFunction("zlib125", "inflateEnd", zlib125Export_inflateEnd);
			osLib_addFunction("zlib125", "inflate", zlib125Export_inflate);
			osLib_addFunction("zlib125", "inflateReset", zlib125Export_inflateReset);
			osLib_addFunction("zlib125", "inflateReset2", zlib125Export_inflateReset2);

			osLib_addFunction("zlib125", "deflateInit_", zlib125Export_deflateInit_);
			osLib_addFunction("zlib125", "deflateInit2_", zlib125Export_deflateInit2_);
			osLib_addFunction("zlib125", "deflateBound", zlib125Export_deflateBound);
			osLib_addFunction("zlib125", "deflate", zlib125Export_deflate);
			osLib_addFunction("zlib125", "deflateEnd", zlib125Export_deflateEnd);

			osLib_addFunction("zlib125", "uncompress", zlib125Export_uncompress);
			osLib_addFunction("zlib125", "compress", zlib125Export_compress);

			osLib_addFunction("zlib125", "crc32", zlib125Export_crc32);
			osLib_addFunction("zlib125", "compressBound", zlib125Export_compressBound);
		};

	}s_COSZlib125Module;

	COSModule* GetModule()
	{
		return &s_COSZlib125Module;
	}
}