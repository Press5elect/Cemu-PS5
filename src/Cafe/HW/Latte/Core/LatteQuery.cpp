#include "Cafe/HW/Latte/ISA/RegDefines.h"
#include "Cafe/HW/Latte/Core/Latte.h"
#include "Cafe/HW/Latte/Core/LatteDraw.h"

#include "Cafe/HW/Latte/Core/LatteQueryObject.h"
#include "Cafe/HW/Latte/Renderer/Renderer.h"
#include "Cafe/SaveState/StateStream.h"
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
#include "platform/ps5/diag/PerfStats.h" // PS5: the boot log's "perf:" lines
#endif

#define GPU7_QUERY_TYPE_OCCLUSION	(1)

uint64 queryEventCounter = 1;

struct LatteGX2QueryInformation
{
	MPTR queryMPTR;
	uint64 queryEventStart;
	uint64 queryEventEnd;
	uint64 sampleSum;
	bool queryEnded;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	uint32 ps5Asked; // which of the game's GX2QueryBegin on this memory it answers (LatteQuery_ps5Ask); 0: a query the GPU reads
	bool ps5Dropped; // the game began another query on the same memory before this one's answer came: it is never written
#endif
};

std::vector<LatteGX2QueryInformation*> list_activeGX2Queries2;

std::vector<LatteQueryObject*> list_queriesInFlight;

uint64 latestQueryFinishedEventId = 0;

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: a game that leaves out what is hidden asks how much of each object is seen and reads the answers in the same
// picture, and hands the same result memory to other objects in the next one. Here an answer can come a picture later,
// into memory that is another object's by then: a floor got the 0 of something hidden and was not drawn. So every
// GX2QueryBegin numbers the result memory, and an answer goes only to the query it was asked for; a late one is dropped
// ("not there yet" for the game, which then draws the object).
static std::mutex s_ps5AnswerMutex; // the number and the answer in a result memory change together
static uint32 s_ps5LastAsked = 0;
static constexpr size_t PS5_ASKED_AT = 10; // of the 16 words of a GX2Query; GX2 uses the first ten
static constexpr size_t PS5_ENDED_AT = 11, PS5_AFTER_AT = 12; // the same number once the query ends, and (two words) the last timestamp before that

// PS5: on a Wii U a query's answer is in memory once the GPU has passed a timestamp after it. A game that waits for that
// timestamp counts on the answers, and takes "not there yet" for "seen": lights behind walls shone through them. Here the
// timestamp only says that the GPU thread has read the commands, the console's GPU may still draw. So reading such an
// answer waits for it, for a limited time in each picture. A game that did not wait for the GPU is not held up.
static std::condition_variable s_ps5AnswerCame; // with s_ps5AnswerMutex
static std::atomic<uint32> s_ps5AnswerWanted{0};
static uint64 s_ps5WaitedFor = 0; // the newest timestamp the game waited for; with s_ps5AnswerMutex, as is the rest
static uint32 s_ps5Misses = 0, s_ps5InVain = 0;
#if defined(CEMU_GUEST_TEST_HOST)
// a test's: the driver there draws on the CPU, and takes far longer
static const std::chrono::microseconds PS5_WAIT_MOST{std::getenv("CEMU_TEST_ANSWER_WAIT_US") ? std::atoi(std::getenv("CEMU_TEST_ANSWER_WAIT_US")) : 6000};
#else
static constexpr std::chrono::microseconds PS5_WAIT_MOST{6000};
#endif
static constexpr std::chrono::microseconds PS5_WAIT_LITTLE{500};
static std::chrono::steady_clock::duration s_ps5WaitLeft = PS5_WAIT_MOST;

static bool ps5AnswerIsThere(const uint32* queryObjectData)
{
	return stdx::atomic_ref<uint32>(const_cast<uint32&>(queryObjectData[9])).load(std::memory_order_acquire) != _swapEndianU32('OCPU');
}

// on the game's core: the GPU has passed this timestamp, and the game waited for that
void LatteQuery_ps5GameWaited(uint64 timestamp)
{
	std::lock_guard lock(s_ps5AnswerMutex);
	s_ps5WaitedFor = std::max(s_ps5WaitedFor, timestamp);
}

// on the game's core, in GX2SwapScanBuffers
void LatteQuery_ps5NextPicture()
{
	std::lock_guard lock(s_ps5AnswerMutex);
	if (s_ps5InVain != 0) // waiting did not help: for some pictures only a little
		s_ps5InVain--;
	s_ps5WaitLeft = s_ps5InVain != 0 ? PS5_WAIT_LITTLE : PS5_WAIT_MOST;
}

// on the game's core, in GX2QueryEnd; its command is in a buffer that has not gone to the GPU: a later timestamp than this
void LatteQuery_ps5AskedAll(uint32* queryObjectData, uint64 lastSubmitted)
{
	std::lock_guard lock(s_ps5AnswerMutex);
	queryObjectData[PS5_ENDED_AT] = queryObjectData[PS5_ASKED_AT];
	memcpy(queryObjectData + PS5_AFTER_AT, &lastSubmitted, sizeof(lastSubmitted));
}

// on the game's core, in GX2QueryGetOcclusionResult
void LatteQuery_ps5AwaitAnswer(const uint32* queryObjectData)
{
	if (ps5AnswerIsThere(queryObjectData))
		return;
	std::unique_lock lock(s_ps5AnswerMutex);
	const uint32 asked = queryObjectData[PS5_ASKED_AT];
	uint64 after;
	memcpy(&after, queryObjectData + PS5_AFTER_AT, sizeof(after));
	if (asked == 0 || queryObjectData[PS5_ENDED_AT] != asked || s_ps5WaitedFor <= after)
		return; // on a Wii U it need not be there either
	const auto from = std::chrono::steady_clock::now();
	bool came = false;
	if (s_ps5WaitLeft > std::chrono::steady_clock::duration::zero())
	{
		s_ps5AnswerWanted.fetch_add(1, std::memory_order_release);
		came = s_ps5AnswerCame.wait_until(lock, from + s_ps5WaitLeft, [&] { return ps5AnswerIsThere(queryObjectData) || queryObjectData[PS5_ASKED_AT] != asked; });
		s_ps5AnswerWanted.fetch_sub(1, std::memory_order_release);
		const auto took = std::chrono::steady_clock::now() - from;
		s_ps5WaitLeft -= took;
		s_ps5Misses = came ? 0 : s_ps5Misses + 1;
		if (s_ps5Misses >= 3) // three pictures in a row
			s_ps5InVain = 20;
		ps5::perf::g_answerWaitNs.fetch_add(static_cast<uint64>(std::chrono::nanoseconds(took).count()), std::memory_order_relaxed);
	}
	if (!came)
		ps5::perf::g_answers[2].fetch_add(1, std::memory_order_relaxed);
}

// on the GPU thread, between two draws: the game stands still until an answer comes
bool LatteQuery_ps5AnswerWanted()
{
	return s_ps5AnswerWanted.load(std::memory_order_acquire) != 0;
}

// on the game's core, in GX2QueryBegin for a query the CPU reads: clears the memory and returns its number
uint32 LatteQuery_ps5Ask(uint32* queryObjectData)
{
	std::lock_guard lock(s_ps5AnswerMutex);
	if (++s_ps5LastAsked == 0)
		++s_ps5LastAsked;
	memset(queryObjectData, 0, 0x10);
	queryObjectData[8] = 0;
	queryObjectData[9] = _swapEndianU32('OCPU');
	queryObjectData[PS5_ASKED_AT] = s_ps5LastAsked;
	queryObjectData[PS5_ENDED_AT] = 0;
	return s_ps5LastAsked;
}

// save states: the memories of the queries the game waits for have these numbers in them
void LatteQuery_ps5State(PS5StateStream& s)
{
	s.Pod(s_ps5LastAsked);
}

// on the GPU thread, wherever it waits: looks for answers as soon as it has nothing else to do, not at the next vsync
void LatteQuery_ps5Poll()
{
	if (!list_queriesInFlight.empty())
		LatteQuery_UpdateFinishedQueries();
}
#endif

LatteQueryObject* _currentlyActiveRendererQuery = {0};

// PS5: draws counted by the game's occlusion query are not skipped while their pipeline compiles
// (VulkanRenderer::IsAsyncPipelineAllowed). From Cemu-UWP (PrismFox67), MPL-2.0.
bool LatteQuery_IsOcclusionQueryActive()
{
	return _currentlyActiveRendererQuery != nullptr;
}

uint64 LatteQuery_getNextEventId()
{
	uint64 ev = queryEventCounter;
	queryEventCounter++;
	return ev;
}

void LatteQuery_begin(LatteQueryObject* queryObject, uint64 eventId)
{
	queryObject->queryEventStart = eventId;
	queryObject->begin();
}

void LatteQuery_end(LatteQueryObject* queryObject, uint64 eventId)
{
	cemu_assert_debug(!queryObject->queryEnded);
	queryObject->queryEnded = true;
	queryObject->queryEventEnd = eventId;
	queryObject->end();
}

LatteQueryObject* LatteQuery_createSamplePassedQuery()
{
	return g_renderer->occlusionQuery_create();
}

void LatteQuery_finishGX2Query(LatteGX2QueryInformation* gx2Query)
{
	uint32* queryObjectData = (uint32*)memory_getPointerFromVirtualOffset(gx2Query->queryMPTR);
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	if (gx2Query->ps5Dropped)
	{
		ps5::perf::g_answers[1].fetch_add(1, std::memory_order_relaxed);
		return;
	}
	std::unique_lock lock(s_ps5AnswerMutex, std::defer_lock);
	if (gx2Query->ps5Asked != 0)
	{
		lock.lock();
		if (queryObjectData[PS5_ASKED_AT] != gx2Query->ps5Asked)
		{
			ps5::perf::g_answers[1].fetch_add(1, std::memory_order_relaxed);
			return; // the memory is another query's by now
		}
	}
	ps5::perf::g_answers[0].fetch_add(1, std::memory_order_relaxed);
#endif
	*(uint64*)(queryObjectData + 0) = 0;
	*(uint64*)(queryObjectData + 2) = gx2Query->sampleSum;
	*(uint64*)(queryObjectData + 4) = 0;
	*(uint64*)(queryObjectData + 6) = 0;

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	if (gx2Query->ps5Asked != 0)
	{
		queryObjectData[8] = 0;
		stdx::atomic_ref<uint32>(queryObjectData[9]).store(0, std::memory_order_release); // after the count
		lock.unlock();
		s_ps5AnswerCame.notify_all();
		return;
	}
#endif
	*(uint64*)(queryObjectData + 8) = 0; // overwrites the 'OCPU' magic constant letting GX2QueryGetOcclusionResult know that the query is finished (for CPU queries)
}

void LatteQuery_UpdateFinishedQueries()
{
	g_renderer->occlusionQuery_updateState();
	for(uint32 i=0; i<list_queriesInFlight.size(); i++)
	{
		LatteQueryObject* queryObject = list_queriesInFlight[i];
		cemu_assert_debug(queryObject->queryEnded);
		if( queryObject->queryEnded == false )
			continue;
		// check if result is available
		uint64 numSamplesPassed;
		if (!queryObject->getResult(numSamplesPassed))
			break;

		cemu_assert_debug(latestQueryFinishedEventId < queryObject->queryEventEnd);
		latestQueryFinishedEventId = queryObject->queryEventEnd;

		// add number of passed samples to all gx2 queries that were active at the time
		for (auto& it : list_activeGX2Queries2)
		{
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			// PS5: one that has not ended has no end to compare with: Cemu lost what was drawn before another query inside it
			if (queryObject->queryEventStart >= it->queryEventStart && (!it->queryEnded || queryObject->queryEventEnd <= it->queryEventEnd))
#else
			if (queryObject->queryEventStart >= it->queryEventStart && queryObject->queryEventEnd <= it->queryEventEnd)
#endif
				it->sampleSum += numSamplesPassed;
		}

		list_queriesInFlight.erase(list_queriesInFlight.begin() + i);
		i--;
		g_renderer->occlusionQuery_destroy(queryObject);
	}
	// check for finished GX2 queries
	for (sint32 i = 0; i < list_activeGX2Queries2.size(); i++)
	{
		auto gx2Query = list_activeGX2Queries2[i];
		if (gx2Query->queryEnded && latestQueryFinishedEventId >= gx2Query->queryEventEnd)
		{
			LatteQuery_finishGX2Query(gx2Query);
			free(gx2Query);
			list_activeGX2Queries2.erase(list_activeGX2Queries2.begin() + i);
			i--;
		}
	}
}

void LatteQuery_UpdateFinishedQueriesForceFinishAll()
{
	cemu_assert_debug(_currentlyActiveRendererQuery == nullptr);
	g_renderer->occlusionQuery_flush(); // guarantees that all query commands have been submitted and finished processing
	while (true)
	{
		LatteQuery_UpdateFinishedQueries();
		if (list_queriesInFlight.empty())
			break;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		if (Latte_GetStopSignal())
			LatteThread_Exit(); // PS5: a wait here never keeps the player from leaving the game
#endif
	}
}

sint32 checkQueriesCounter = 0;

void LatteQuery_endActiveRendererQuery(uint64 currentEventId)
{
	if (_currentlyActiveRendererQuery != nullptr)
	{
		LatteQuery_end(_currentlyActiveRendererQuery, currentEventId);
		list_queriesInFlight.emplace_back(_currentlyActiveRendererQuery);
		_currentlyActiveRendererQuery = nullptr;
	}
}

void LatteQuery_BeginOcclusionQuery(MPTR queryMPTR, uint32 ps5Asked)
{
	if (checkQueriesCounter < 7)
	{
		checkQueriesCounter++;
	}
	else
	{
		LatteQuery_UpdateFinishedQueries();
		checkQueriesCounter = 0;
	}

	for(auto& it : list_activeGX2Queries2)
	{
		if (it->queryMPTR == queryMPTR)
		{
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			if (it->queryEnded)
			{
				it->ps5Dropped = true; // Cemu took the new query for this one, and counted everything up to its end
				continue;
			}
#endif
			debug_printf("itHLEBeginOcclusionQuery: Query 0x%08x is already active\n", queryMPTR);
			return;
		}
	}
	uint64 currentEventId = LatteQuery_getNextEventId();
	// end any currently active query
	LatteQuery_endActiveRendererQuery(currentEventId);
	// create GX2 query binding
	LatteGX2QueryInformation* queryBinding = (LatteGX2QueryInformation*)malloc(sizeof(LatteGX2QueryInformation));
	memset(queryBinding, 0x00, sizeof(LatteGX2QueryInformation));
	queryBinding->queryEventStart = currentEventId;
	queryBinding->queryMPTR = queryMPTR;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	queryBinding->ps5Asked = ps5Asked;
#endif
	list_activeGX2Queries2.emplace_back(queryBinding);
	// start renderer query
	LatteQueryObject* queryObject = LatteQuery_createSamplePassedQuery();
	LatteQuery_begin(queryObject, currentEventId);
	_currentlyActiveRendererQuery = queryObject;
}

void LatteQuery_EndOcclusionQuery(MPTR queryMPTR)
{
	if (queryMPTR == MPTR_NULL)
		return;
	uint64 currentEventId = LatteQuery_getNextEventId();
	// mark query binding as ended
	for(auto& it : list_activeGX2Queries2)
	{
		if (it->queryMPTR == queryMPTR && !it->queryEnded) // PS5: an earlier one on the same memory keeps its end
		{
			it->queryEventEnd = currentEventId;
			it->queryEnded = true;
			break;
		}
	}
	// end currently active renderer query
	LatteQuery_endActiveRendererQuery(currentEventId);
	// check if there are still active GX2 queries
	bool hasActiveGX2Query = false;
	for (auto& it : list_activeGX2Queries2)
	{
		if (!it->queryEnded)
		{
			hasActiveGX2Query = true;
			break;
		}
	}
	// start a new renderer query if there are still active GX2 queries
	if (hasActiveGX2Query)
	{
		LatteQueryObject* queryObject = LatteQuery_createSamplePassedQuery();
		LatteQuery_begin(queryObject, currentEventId);
#if !defined(__PROSPERO__) && !defined(CEMU_GUEST_TEST_HOST) // PS5: listed when it ends, as every other; twice, it was counted twice and freed twice
		list_queriesInFlight.emplace_back(queryObject);
#endif
		_currentlyActiveRendererQuery = queryObject;
		catchOpenGLError();
	}
}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: save states: the game has begun a query and not ended it
bool LatteQuery_ps5AnyOpen()
{
	return _currentlyActiveRendererQuery || std::ranges::any_of(list_activeGX2Queries2, [](const LatteGX2QueryInformation* query) { return !query->queryEnded; });
}
#endif

void LatteQuery_CancelActiveGPU7Queries()
{
	cemu_assert_debug(_currentlyActiveRendererQuery == nullptr);
}

void LatteQuery_Init()
{
}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: games run one after another in one process, each on a renderer of its own. A query the game left
// unfinished belongs to the renderer about to be deleted: kept in these lists, the next game's
// GX2DrawDone waited for it for ever (or read freed memory). Called on the GPU thread as it ends, before
// the renderer goes. Returns how many were dropped.
size_t LatteQuery_ps5DropAll()
{
	size_t dropped = 0;
	{
		std::lock_guard lock(s_ps5AnswerMutex);
		s_ps5WaitedFor = 0;
		s_ps5Misses = s_ps5InVain = 0;
	}
	// one can be both the current one and in the list (LatteQuery_EndOcclusionQuery)
	if (_currentlyActiveRendererQuery && std::find(list_queriesInFlight.begin(), list_queriesInFlight.end(), _currentlyActiveRendererQuery) == list_queriesInFlight.end())
		list_queriesInFlight.emplace_back(_currentlyActiveRendererQuery);
	_currentlyActiveRendererQuery = nullptr;
	for (LatteQueryObject* queryObject : list_queriesInFlight)
	{
		g_renderer->occlusionQuery_destroy(queryObject);
		++dropped;
	}
	list_queriesInFlight.clear();
	for (LatteGX2QueryInformation* gx2Query : list_activeGX2Queries2)
		free(gx2Query);
	list_activeGX2Queries2.clear();
	checkQueriesCounter = 0;
	return dropped;
}
#endif
