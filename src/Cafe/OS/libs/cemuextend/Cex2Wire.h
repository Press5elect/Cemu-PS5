// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// The messages between a .cemod mod and Cemu ("CEX2", from the CemuExtend project), as its host side needs them: the
// numbers and the byte layouts, written anew for Cemu-PS5. Everything is big-endian, as the guest has it.
#pragma once

#include <array>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace cemuextend::wire
{
	template<typename Word>
	constexpr Word Swap(Word word)
	{
		if constexpr (std::endian::native != std::endian::little)
			return word;
		else if constexpr (sizeof(Word) == 2)
			return __builtin_bswap16(word);
		else
			return __builtin_bswap32(word);
	}

	// A big-endian value aligned to at most 4 bytes, which is all the layouts below need.
	template<typename T, typename Raw, typename Word>
	class Big
	{
	public:
		constexpr Big() = default;
		constexpr Big(T value) { Set(value); }
		constexpr Big& operator=(T value) { Set(value); return *this; }
		[[nodiscard]] constexpr T get() const
		{
			Raw raw{};
			for (std::size_t i = 0; i < m_words.size(); ++i)
			{
				const Word word = Swap(m_words[i]);
				if constexpr (sizeof(Raw) == sizeof(Word))
					raw = static_cast<Raw>(word);
				else
					raw = (raw << (sizeof(Word) * 8)) | word;
			}
			return std::bit_cast<T>(raw);
		}

	private:
		constexpr void Set(T value)
		{
			const Raw raw = std::bit_cast<Raw>(value);
			for (std::size_t i = 0; i < m_words.size(); ++i)
			{
				const Word word = static_cast<Word>(raw >> ((m_words.size() - 1 - i) * sizeof(Word) * 8 % (sizeof(Raw) * 8)));
				m_words[i] = Swap(word);
			}
		}
		std::array<Word, sizeof(Raw) / sizeof(Word)> m_words{};
	};
	using Be16 = Big<std::uint16_t, std::uint16_t, std::uint16_t>;
	using BeI16 = Big<std::int16_t, std::uint16_t, std::uint16_t>;
	using Be32 = Big<std::uint32_t, std::uint32_t, std::uint32_t>;
	using BeI32 = Big<std::int32_t, std::uint32_t, std::uint32_t>;
	using Be64 = Big<std::uint64_t, std::uint64_t, std::uint32_t>;
	using BeI64 = Big<std::int64_t, std::uint64_t, std::uint32_t>;
	using BeFloat = Big<float, std::uint32_t, std::uint32_t>;
	static_assert(sizeof(Be64) == 8 && alignof(Be64) == 4);

	class Encoder
	{
	public:
		void U8(std::uint8_t value) { m_data.push_back(static_cast<std::byte>(value)); }
		void U16(std::uint16_t value) { Put(Be16(value)); }
		void U32(std::uint32_t value) { Put(Be32(value)); }
		void U64(std::uint64_t value) { Put(Be64(value)); }
		void Bytes(std::span<const std::byte> bytes) { m_data.insert(m_data.end(), bytes.begin(), bytes.end()); }
		void String(std::string_view text)
		{
			U32(static_cast<std::uint32_t>(text.size()));
			Bytes(std::as_bytes(std::span(text.data(), text.size())));
		}
		[[nodiscard]] const std::vector<std::byte>& data() const { return m_data; }
		std::vector<std::byte> Take() { return std::move(m_data); }

	private:
		template<typename T>
		void Put(const T& value) { Bytes(std::as_bytes(std::span(&value, 1))); }
		std::vector<std::byte> m_data;
	};

	// Every read says whether the bytes were there; a refused one takes none.
	class Decoder
	{
	public:
		explicit Decoder(std::span<const std::byte> bytes) : m_bytes(bytes) {}
		[[nodiscard]] bool U8(std::uint8_t& out)
		{
			if (m_bytes.empty())
				return false;
			out = std::to_integer<std::uint8_t>(m_bytes[0]);
			m_bytes = m_bytes.subspan(1);
			return true;
		}
		[[nodiscard]] bool U16(std::uint16_t& out) { return Get<Be16>(out); }
		[[nodiscard]] bool U32(std::uint32_t& out) { return Get<Be32>(out); }
		[[nodiscard]] bool U64(std::uint64_t& out) { return Get<Be64>(out); }
		bool Bytes(std::size_t size, std::span<const std::byte>& out)
		{
			if (size > m_bytes.size())
				return false;
			out = m_bytes.first(size);
			m_bytes = m_bytes.subspan(size);
			return true;
		}
		[[nodiscard]] bool String(std::string& out)
		{
			const auto before = m_bytes;
			std::uint32_t size{};
			std::span<const std::byte> bytes;
			if (!U32(size) || !Bytes(size, bytes))
			{
				m_bytes = before;
				return false;
			}
			out.assign(reinterpret_cast<const char*>(bytes.data()), bytes.size());
			return true;
		}
		[[nodiscard]] std::size_t remaining() const { return m_bytes.size(); }

	private:
		template<typename Wire, typename T>
		bool Get(T& out)
		{
			std::span<const std::byte> bytes;
			if (!Bytes(sizeof(Wire), bytes))
				return false;
			Wire value;
			std::memcpy(&value, bytes.data(), sizeof(value));
			out = value.get();
			return true;
		}
		std::span<const std::byte> m_bytes;
	};

	// What a call returns in r3.
	enum class Error : std::int32_t
	{
		Ok = 0,
		InvalidArgument = -1,
		Unavailable = -2,
		AbiMismatch = -3,
		PermissionDenied = -5,
		NotSupported = -6,
		Busy = -7,
		NotFound = -8,
		TooLarge = -9,
		ProtocolError = -10,
		Disconnected = -11,
		IoError = -12,
		TimedOut = -13,
		Cancelled = -14,
	};
	// What an answer has in its header.
	enum class Status : std::uint16_t
	{
		Ok = 0,
		InvalidArgument,
		PermissionDenied,
		NotSupported,
		Busy,
		NotFound,
		TooLarge,
		ProtocolError,
		IoError,
		TimedOut,
		Disconnected,
		Cancelled,
	};
	enum class ServiceId : std::uint16_t
	{
		Core = 1,
		Input,
		Logging,
		Configuration,
		File,
		Clipboard,
		Window,
		Capture,
		Diagnostics,
		Http,
		Ui,
		Timing,
		Media,
		Microphone,
	};
	enum class CoreOperation : std::uint16_t { GetServices = 1, Ping, GetVersion, Subscribe, Unsubscribe, GetStatistics, Cancel };
	enum class InputOperation : std::uint16_t { InjectGuest = 1, InjectMapped, GetObserved, GetHostMouse, SetTextInput, ReadBatchV3, SetTextInputV3 };
	enum class InputEvent : std::uint16_t { Keyboard = 1, Mouse, Controller, MouseV2, Text, TextComposition, TextAction };
	enum class InputOrigin : std::uint8_t { Physical = 1, CemuMapped, ClientInjected, ObservedVpad };
	enum class InputChannel : std::uint8_t { Keyboard = 1, Mouse, Controller, Vpad0, Vpad1 };
	enum class MappedInputFlag : std::uint8_t { ReplacePhysical = 1 };
	enum class InputBatchFlag : std::uint32_t { Baseline = 1, More = 2, JournalOverflow = 4, Routed = 8 };
	enum class LogLevel : std::uint8_t { Trace, Debug, Info, Warning, Error, Critical };
	enum class ConfigurationOperation : std::uint16_t { Get = 1, Set, Delete, List };
	enum class ValueType : std::uint8_t { Boolean = 1, SignedInteger, UnsignedInteger, Float, String, Bytes };
	enum class FileOperation : std::uint16_t { Stat = 1, List, Read, Write, Mkdir, Remove, Rename };
	enum class GraphicsApi : std::uint32_t { Unknown, OpenGL, Vulkan, Metal };
	enum class TimingOperation : std::uint16_t { GetFrameRate = 1, SetFrameRate };
	enum class HttpOperation : std::uint16_t { Start = 1, Poll, Release };
	enum class HttpState : std::uint8_t { Pending, Complete, Failed };

	struct EventIdentity
	{
		Be64 eventId, parentEventId;
		std::uint8_t origin{}, channel{};
		Be16 deviceId;
		Be32 frameNumber;
	};
	static_assert(sizeof(EventIdentity) == 24);

	struct ControllerEventPayload
	{
		EventIdentity identity;
		Be32 buttonsLow, buttonsHigh;
		BeFloat leftX, leftY, rightX, rightY, leftTrigger, rightTrigger;
	};
	static_assert(sizeof(ControllerEventPayload) == 56);

	struct ObservedVpadState
	{
		Be32 frameNumber, sampleError, hold, trigger, release;
		BeFloat leftX, leftY, rightX, rightY, gyroX, gyroY, gyroZ, touchX, touchY;
		std::uint8_t touched{}, flags{};
		std::array<std::byte, 2> reserved{};
	};
	static_assert(sizeof(ObservedVpadState) == 60);

	struct InputReadRequestV3
	{
		Be64 generation, acknowledgedSequence;
		Be32 maximumBytes, flags;
	};
	static_assert(sizeof(InputReadRequestV3) == 24);

	struct InputSurfaceStateV3
	{
		BeI32 x, y;
		Be32 contentWidth, contentHeight;
		BeI64 motionX, motionY, wheelXQ16, wheelYQ16;
		Be32 buttons;
		std::uint8_t surface{}, insideContent{}, focused{}, rawRelative{};
	};
	static_assert(sizeof(InputSurfaceStateV3) == 56);

	struct InputSnapshotV3Header
	{
		Be64 generation, firstSequence, nextSequence, captureTimeNs, oldestCaptureAgeNs;
		Be32 flags, pressedControlCount, recordCount, recordBytes;
		std::array<InputSurfaceStateV3, 2> surfaces;
	};
	static_assert(sizeof(InputSnapshotV3Header) == 168);

	struct FileStatPayload
	{
		Be64 size, modifiedNanoseconds;
		Be32 mode;
		std::uint8_t type{}; // 1: a file, 2: a folder
		std::array<std::byte, 3> reserved{};
	};
	static_assert(sizeof(FileStatPayload) == 24);

	struct DiagnosticsPayload
	{
		Be32 hostHeartbeat, sessionState, queuedResponses, reservedResponses, pendingRequests, activeSubscriptions;
		Be64 droppedEvents, protocolErrors, requests, responses, bytesCopied;
		BeI32 lastError;
		Be32 graphicsApi;
	};
	static_assert(sizeof(DiagnosticsPayload) == 72);

	struct TimingFrameRatePayload
	{
		BeI32 frequency;
	};

	struct HttpStartRequest // the address follows
	{
		Be32 timeoutMs, maximumBodyBytes, urlBytes, reserved;
	};
	static_assert(sizeof(HttpStartRequest) == 16);
	struct HttpStartResponse
	{
		Be32 handle, reserved;
	};
	static_assert(sizeof(HttpStartResponse) == 8);
	struct HttpPollRequest
	{
		Be32 handle, offset, length, reserved;
	};
	static_assert(sizeof(HttpPollRequest) == 16);
	struct HttpPollResponse // the piece of the body follows
	{
		Be32 handle, bodyBytes, chunkBytes;
		BeI32 error;
		Be16 status;
		std::uint8_t state{}, reserved{};
	};
	static_assert(sizeof(HttpPollResponse) == 20);
}

namespace cemuextend::transport
{
	using wire::Be16;
	using wire::Be32;
	using wire::Be64;

	inline constexpr std::uint16_t kAbiMajor = 2, kAbiMinor = 3, kLatestAbiMajor = 3, kLatestAbiMinor = 0, kOperationVersion = 1;
	inline constexpr std::uint32_t kMaximumMessageSize = 64 * 1024, kMaximumResponseQueue = 256, kMaximumPageEntries = 128;

	enum class Query : std::uint32_t { Info = 1, MemoryLayout, InfoV3 };
	enum class Feature : std::uint64_t
	{
		CopyTransport = 1 << 0,
		Cancellation = 1 << 1,
		Pagination = 1 << 2,
		PermissionRevocation = 1 << 3,
		MemoryLayoutQuery = 1 << 4,
		VersionedSessions = 1 << 5,
		InputSnapshotBatch = 1 << 6,
	};
	enum class ResponseFlag : std::uint16_t { Event = 1 };

	struct Info
	{
		Be16 abiMajor, abiMinor;
		Be32 maximumMessageSize, maximumResponseQueue, maximumPageEntries;
		Be64 hostBuildId, features;
		Be16 coreServiceVersion, reserved0;
		Be32 reserved1;
		std::array<std::byte, 24> reserved2{};
	};
	static_assert(sizeof(Info) == 64);

	struct InfoV3
	{
		Be16 abiMajor, abiMinor, minimumAbiMajor, minimumAbiMinor;
		Be32 maximumMessageSize, maximumResponseQueue, maximumPageEntries, maximumInputJournalBytes;
		Be64 hostBuildId, features;
		Be16 coreServiceVersion, inputServiceVersion;
		Be32 reserved0;
		std::array<std::byte, 16> reserved1{};
	};
	static_assert(sizeof(InfoV3) == 64);

	struct MemoryLayout
	{
		Be32 mem2Base, mem2End, mappedMemoryBase, mappedMemoryEnd;
	};
	static_assert(sizeof(MemoryLayout) == 16);

	struct OpenOptions
	{
		Be16 abiMajor, abiMinor;
		Be32 flags, maximumPendingRequests, reserved;
	};
	static_assert(sizeof(OpenOptions) == 16);

	struct OpenOptionsV3
	{
		Be16 abiMajor, abiMinor;
		Be32 flags, maximumPendingRequests;
		Be64 requiredFeatures;
		Be32 reserved;
	};
	static_assert(sizeof(OpenOptionsV3) == 24);

	struct RequestHeader
	{
		Be32 totalSize, correlationId;
		Be16 serviceId, operation, operationVersion, flags;
	};
	static_assert(sizeof(RequestHeader) == 16);

	struct ResponseHeader
	{
		Be32 totalSize, correlationId;
		Be16 serviceId, operation, status, flags;
	};
	static_assert(sizeof(ResponseHeader) == 16);
}
