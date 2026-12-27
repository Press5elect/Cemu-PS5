#include "IMLMemory.h"

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)

static thread_local IMLMemory* s_currentMemory = nullptr;
static std::mutex s_freeMemoriesMutex;
static std::vector<IMLMemory*> s_freeMemories; // one for each function that was in work at the same time

IMLMemory* IMLMemory::GetCurrent()
{
	return s_currentMemory;
}

IMLMemoryScope::IMLMemoryScope() : m_before(s_currentMemory)
{
	IMLMemory* memory = nullptr;
	{
		std::lock_guard lock(s_freeMemoriesMutex);
		if (!s_freeMemories.empty())
		{
			memory = s_freeMemories.back();
			s_freeMemories.pop_back();
		}
	}
	s_currentMemory = memory ? memory : new IMLMemory();
}

IMLMemoryScope::~IMLMemoryScope()
{
	std::lock_guard lock(s_freeMemoriesMutex);
	s_freeMemories.push_back(s_currentMemory);
	s_currentMemory = m_before;
}

void IMLMemory_FreeAll()
{
	std::lock_guard lock(s_freeMemoriesMutex);
	for (IMLMemory* memory : s_freeMemories)
		delete memory;
	s_freeMemories.clear();
}

#endif
