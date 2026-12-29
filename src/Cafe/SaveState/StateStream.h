// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - one part of a save state, written and read by the same function: each library hands its own
// variables to the stream (PS5StateStream& s), which copies them out or in.
#pragma once

#include "Common/MemPtr.h"

class PS5StateStream
{
  public:
	PS5StateStream() = default;
	explicit PS5StateStream(std::span<const uint8> data) : m_in(data), m_loading(true) {}

	bool Loading() const { return m_loading; }
	std::vector<uint8>& Data() { return m_out; }

	void Raw(void* data, size_t size)
	{
		if (!m_loading)
			m_out.insert(m_out.end(), static_cast<uint8*>(data), static_cast<uint8*>(data) + size);
		else if (m_in.size() - m_pos >= size)
		{
			memcpy(data, m_in.data() + m_pos, size);
			m_pos += size;
		}
		else
		{
			memset(data, 0, size);
			Fail("a part of it is too short");
		}
	}

	template<typename T>
	void Pod(T& value)
	{
		static_assert(std::is_trivially_copyable_v<T> && !std::is_pointer_v<T>);
		Raw(&value, sizeof(T));
	}

	template<typename A, typename B>
	void Pod(std::pair<A, B>& value)
	{
		Pod(value.first);
		Pod(value.second);
	}

	// a host pointer into the guest's memory
	template<typename T>
	void Pointer(T*& pointer)
	{
		uint32 address = m_loading ? 0 : MEMPTR<void>((void*)pointer).GetMPTR();
		Pod(address);
		if (m_loading)
			pointer = (T*)MEMPTR<void>(address).GetPtr();
	}

	template<typename T>
	void Vector(std::vector<T>& values)
	{
		uint32 count = static_cast<uint32>(values.size());
		Pod(count);
		if (m_loading)
		{
			if (count > m_in.size() - m_pos) // (each takes a byte at least)
			{
				Fail("a list in it is too long");
				count = 0;
			}
			values.resize(count);
		}
		for (T& value : values)
			Pod(value);
	}

	void String(std::string& text)
	{
		std::vector<char> data(text.begin(), text.end());
		Vector(data);
		if (m_loading)
			text.assign(data.begin(), data.end());
	}

	// the next bytes of a state that is read, where they are
	std::span<const uint8> Take(size_t size)
	{
		if (m_in.size() - m_pos < size)
		{
			Fail("a part of it is too short");
			return {};
		}
		m_pos += size;
		return m_in.subspan(m_pos - size, size);
	}

	// Refuses the state. Only a check (it changes nothing) may find a state that does not fit.
	void Fail(std::string why)
	{
		if (m_why.empty())
			m_why = std::move(why);
	}
	const std::string& Why() const { return m_why; }

	// a state that was read whole ends here
	void End()
	{
		if (m_loading && m_pos != m_in.size())
			Fail("a part of it is too long");
	}

  private:
	std::vector<uint8> m_out;
	std::span<const uint8> m_in;
	size_t m_pos = 0;
	bool m_loading = false;
	std::string m_why;
};

// work(0) to work(count - 1), on four threads. The emulated cores stand still while a state is made or loaded, so theirs are free.
inline void PS5StateOnAllCores(size_t count, const std::function<void(size_t)>& work)
{
	std::atomic_size_t next{0};
	const auto run = [&] {
		for (size_t i; (i = next.fetch_add(1)) < count;)
			work(i);
	};
	std::vector<std::thread> threads;
	for (int i = 0; i < 3; i++)
		threads.emplace_back(run);
	run();
	for (std::thread& thread : threads)
		thread.join();
}
