#pragma once
#include <unordered_map>
#include <unordered_set>
#include <vector>

// The containers that live only while a function is compiled.
// PS5: compiling a function takes thousands of small blocks, and a third of the time went into the heap, which locks for each
// call and which the game's other threads use too. A compile has a memory of its own instead (IMLMemoryScope): a block that is
// given back is kept for the next one of its size. The order of a map's entries doesn't change with it, so the code is the same.

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)

class IMLMemory
{
	static constexpr size_t SMALL_STEP = 16;
	static constexpr size_t SMALL_MAX = 1024; // in steps of 16 bytes up to here, in powers of two after it
	static constexpr size_t LARGE_MAX = 1024 * 1024; // larger blocks are the heap's
	static constexpr size_t CHUNK_SIZE = 1024 * 1024;

	struct FreeBlock
	{
		FreeBlock* next;
	};

  public:
	IMLMemory() = default;
	IMLMemory(const IMLMemory&) = delete;
	~IMLMemory()
	{
		for (void* chunk : m_chunks)
			::operator delete(chunk);
	}

	void* Allocate(size_t size)
	{
		if (size > LARGE_MAX)
			return ::operator new(size);
		const size_t index = GetClass(size);
		if (FreeBlock* block = m_free[index])
		{
			m_free[index] = block->next;
			return block;
		}
		return TakeFromChunk(GetClassSize(index));
	}

	void Free(void* block, size_t size)
	{
		if (size > LARGE_MAX)
			return ::operator delete(block);
		const size_t index = GetClass(size);
		static_cast<FreeBlock*>(block)->next = m_free[index];
		m_free[index] = static_cast<FreeBlock*>(block);
	}

	// that of the function this thread compiles, nullptr outside of a compile
	static IMLMemory* GetCurrent();

  private:
	static size_t GetClass(size_t size)
	{
		if (size <= SMALL_MAX)
			return size == 0 ? 0 : (size - 1) / SMALL_STEP;
		return SMALL_MAX / SMALL_STEP + std::bit_width((size - 1) / SMALL_MAX) - 1;
	}

	static size_t GetClassSize(size_t index)
	{
		if (index < SMALL_MAX / SMALL_STEP)
			return (index + 1) * SMALL_STEP;
		return (SMALL_MAX * 2) << (index - SMALL_MAX / SMALL_STEP);
	}

	void* TakeFromChunk(size_t size)
	{
		if (m_chunkLeft < size)
		{
			m_chunks.push_back(::operator new(CHUNK_SIZE));
			m_chunkNext = static_cast<uint8*>(m_chunks.back());
			m_chunkLeft = CHUNK_SIZE;
		}
		void* block = m_chunkNext;
		m_chunkNext += size;
		m_chunkLeft -= size;
		return block;
	}

	FreeBlock* m_free[SMALL_MAX / SMALL_STEP + 10]{};
	uint8* m_chunkNext{};
	size_t m_chunkLeft{};
	std::vector<void*> m_chunks;
};

// around a compile. Everything that took memory in it must be gone before it ends
class IMLMemoryScope
{
  public:
	IMLMemoryScope();
	~IMLMemoryScope();
	IMLMemoryScope(const IMLMemoryScope&) = delete;

  private:
	IMLMemory* m_before;
};

void IMLMemory_FreeAll(); // at the title's end, with no function in work

template<typename T>
class IMLAllocator
{
  public:
	using value_type = T;
	using propagate_on_container_move_assignment = std::true_type;
	using propagate_on_container_swap = std::true_type;
	using is_always_equal = std::false_type;

	IMLAllocator() : m_memory(IMLMemory::GetCurrent()) {}
	template<typename U>
	IMLAllocator(const IMLAllocator<U>& other) : m_memory(other.GetMemory()) {}

	T* allocate(size_t count)
	{
		static_assert(alignof(T) <= 16);
		const size_t size = count * sizeof(T);
		return static_cast<T*>(m_memory ? m_memory->Allocate(size) : ::operator new(size));
	}

	void deallocate(T* block, size_t count)
	{
		if (m_memory)
			m_memory->Free(block, count * sizeof(T));
		else
			::operator delete(block);
	}

	IMLMemory* GetMemory() const { return m_memory; }

	template<typename U>
	bool operator==(const IMLAllocator<U>& other) const { return m_memory == other.GetMemory(); }

  private:
	IMLMemory* m_memory;
};

#else

class IMLMemoryScope
{
  public:
	IMLMemoryScope() {}
	~IMLMemoryScope() {}
};

inline void IMLMemory_FreeAll() {}

template<typename T>
using IMLAllocator = std::allocator<T>;

#endif

template<typename T>
using IMLVector = std::vector<T, IMLAllocator<T>>;
template<typename K, typename V>
using IMLMap = std::unordered_map<K, V, std::hash<K>, std::equal_to<K>, IMLAllocator<std::pair<const K, V>>>;
