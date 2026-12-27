// SPDX-License-Identifier: MPL-2.0
// From CemuExtend (https://github.com/CemuExtend/CemuExtend, commit 4792e9f), Copyright (C) its contributors. Changed for Cemu-PS5: the services a console has not are gone, the wire definitions are Cex2Wire.h.

#include "Common/precompiled.h"

#include "Cafe/OS/libs/cemuextend/Cex2Host.h"
#include "Cafe/OS/libs/cemuextend/Cex2Http.h"
#include "Cafe/OS/libs/cemuextend/Cex2Owner.h"
#include "Cafe/OS/libs/cemuextend/Cex2Storage.h"

#include "Cafe/OS/libs/vpad/vpad.h"
#ifndef CEMU_CEX2_TESTING
#include "Cafe/HW/Latte/Core/Latte.h"
#include "Cafe/HW/Latte/Core/LatteTiming.h"
#include "Cafe/HW/MMU/GuestMappedMemory.h"
#include "Cafe/HW/MMU/MMU.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <functional>
#include <limits>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cemuextend_hle
{
	namespace
	{
		// What Info gives as the host's build: "PS5" and a number, so a mod can tell this host from CemuExtend's.
		constexpr std::uint32_t kCemodNetworkPermission = 1U << 5U;
		constexpr std::uint64_t kHostBuildId = 0x5053350000000001ULL;

		std::uint64_t CurrentFrameNumber()
		{
#ifdef CEMU_CEX2_TESTING
			return 0;
#else
			return LatteGPUState.frameCounter;
#endif
		}

		sint32 EffectiveFrameRate()
		{
			sint32 frequency = 60;
#ifndef CEMU_CEX2_TESTING
			if (!LatteTiming_getCustomVsyncFrequency(frequency) || frequency <= 0)
				frequency = 60;
#endif
			return frequency;
		}

		void LogGuestRecord(std::string_view principal, std::uint8_t level, std::string_view message)
		{
#ifndef CEMU_CEX2_TESTING
			cemuLog_log(LogType::Force, "cemod: [{}] ({}) {}", principal, level, message);
#endif
		}

		void AuditSensitiveUse(std::string_view principal, std::string_view action)
		{
#ifndef CEMU_CEX2_TESTING
			cemuLog_log(LogType::Force, "cemod: [{}] uses {}", principal, action);
#endif
		}

		using cemuextend::transport::RequestHeader;
		using cemuextend::transport::ResponseHeader;
		using cemuextend::wire::Error;
		using cemuextend::wire::ServiceId;
		using cemuextend::wire::Status;

		struct ServiceDefinition
		{
			std::uint16_t id;
			std::uint16_t version;
			std::uint32_t requiredPermission;
			std::uint32_t maximumRequest;
			std::uint32_t maximumResponse;
		};

		enum class Handler : std::uint8_t
		{
			Core,
			Input,
			Logging,
			Configuration,
			File,
			Diagnostics,
			Http,
			Timing,
		};

		struct OperationDefinition
		{
			std::uint16_t service;
			std::uint16_t operation;
			std::uint16_t version;
			std::uint32_t permission;
			std::uint32_t maximumRequest;
			std::uint32_t maximumResponse;
			Handler handler;
		};

		// The clipboard, the window, screen capture, web pages, media, the microphone, a mouse, a keyboard's text and
		// changing the frame rate are not there: an operation that is not in this table answers NotSupported.
		constexpr std::array kOperations{
			OperationDefinition{1, 1, 1, 0, 0, 4096, Handler::Core},
			OperationDefinition{1, 2, 1, 0, 8, 8, Handler::Core},
			OperationDefinition{1, 3, 1, 0, 0, 32, Handler::Core},
			OperationDefinition{1, 4, 1, 0, 2, 0, Handler::Core},
			OperationDefinition{1, 5, 1, 0, 2, 0, Handler::Core},
			OperationDefinition{1, 6, 1, 0, 0, 128, Handler::Core},
			OperationDefinition{2, 1, 1, 4, sizeof(cemuextend::wire::ControllerEventPayload), 0, Handler::Input},
			OperationDefinition{2, 2, 1, 4, 1 + sizeof(cemuextend::wire::ObservedVpadState), 0, Handler::Input},
			OperationDefinition{2, 3, 1, 1, 1, sizeof(cemuextend::wire::ObservedVpadState), Handler::Input},
			OperationDefinition{2, 6, 1, 1, sizeof(cemuextend::wire::InputReadRequestV3), 65520, Handler::Input},
			OperationDefinition{3, 1, 1, 2, 4096 + 5, 0, Handler::Logging},
			OperationDefinition{4, 1, 1, 1, 260, 65520, Handler::Configuration},
			OperationDefinition{4, 2, 1, 2, 65520, 0, Handler::Configuration},
			OperationDefinition{4, 3, 1, 2, 260, 0, Handler::Configuration},
			OperationDefinition{4, 4, 1, 1, 65520, 65520, Handler::Configuration},
			OperationDefinition{5, 1, 1, 1, 4096, 64, Handler::File},
			OperationDefinition{5, 2, 1, 1, 4096, 65520, Handler::File},
			OperationDefinition{5, 3, 1, 1, 4096, 65520, Handler::File},
			OperationDefinition{5, 4, 1, 2, 65520, 0, Handler::File},
			OperationDefinition{5, 5, 1, 2, 4096, 0, Handler::File},
			OperationDefinition{5, 6, 1, 2, 4096, 0, Handler::File},
			OperationDefinition{5, 7, 1, 2, 8192, 0, Handler::File},
			OperationDefinition{9, 1, 1, 1, 0, sizeof(cemuextend::wire::DiagnosticsPayload), Handler::Diagnostics},
			OperationDefinition{10, 1, 1, kCemodNetworkPermission, sizeof(cemuextend::wire::HttpStartRequest) + 2048, sizeof(cemuextend::wire::HttpStartResponse), Handler::Http},
			OperationDefinition{10, 2, 1, kCemodNetworkPermission, sizeof(cemuextend::wire::HttpPollRequest), 65520, Handler::Http},
			OperationDefinition{10, 3, 1, kCemodNetworkPermission, 4, 0, Handler::Http},
			OperationDefinition{12, 1, 1, 1, 0, sizeof(cemuextend::wire::TimingFrameRatePayload), Handler::Timing},
		};

		const OperationDefinition* FindOperation(std::uint16_t service, std::uint16_t operation)
		{
			const auto found = std::ranges::find_if(kOperations, [=](const OperationDefinition& definition) {
				return definition.service == service && definition.operation == operation;
			});
			return found == kOperations.end() ? nullptr : &*found;
		}

		constexpr std::array kServices{
			ServiceDefinition{1, 1, 0, 64U * 1024U, 64U * 1024U},
			ServiceDefinition{2, 4, 7, 64U * 1024U, 64U * 1024U},
			ServiceDefinition{3, 1, 2, 4U * 1024U, 64},
			ServiceDefinition{4, 1, 3, 64U * 1024U, 64U * 1024U},
			ServiceDefinition{5, 1, 3, 64U * 1024U, 64U * 1024U},
			ServiceDefinition{9, 1, 1, 64, 4U * 1024U},
			ServiceDefinition{10, 1, 32, 64U * 1024U, 64U * 1024U},
			ServiceDefinition{12, 1, 1, sizeof(cemuextend::wire::TimingFrameRatePayload), sizeof(cemuextend::wire::TimingFrameRatePayload)},
		};

		struct WireServiceDefinition
		{
			cemuextend::wire::Be16 id;
			cemuextend::wire::Be16 version;
			cemuextend::wire::Be32 requiredPermission;
			cemuextend::wire::Be32 maximumRequest;
			cemuextend::wire::Be32 maximumResponse;
		};
		static_assert(sizeof(WireServiceDefinition) == 16);

		std::vector<std::byte> MakeResponse(const RequestHeader& request, Status status,
											std::span<const std::byte> payload = {})
		{
			std::vector<std::byte> result(sizeof(ResponseHeader) + payload.size());
			ResponseHeader header{};
			header.totalSize = static_cast<std::uint32_t>(result.size());
			header.correlationId = request.correlationId.get();
			header.serviceId = request.serviceId.get();
			header.operation = request.operation.get();
			header.status = static_cast<std::uint16_t>(status);
			header.flags = 0;
			std::memcpy(result.data(), &header, sizeof(header));
			if (!payload.empty())
				std::memcpy(result.data() + sizeof(ResponseHeader), payload.data(), payload.size());
			return result;
		}

	} // namespace

	struct Cex2Host::Impl
	{
		struct Session
		{
			struct Pending
			{
				std::uint32_t permission{};
				RequestHeader header{};
				std::chrono::steady_clock::time_point deadline{};
			};
			Cex2Owner* owner{};
			std::uint32_t id{};
			std::uint64_t addressSpaceId{};
			std::uint32_t generation{};
			std::uint16_t negotiatedMajor{cemuextend::transport::kAbiMajor};
			bool inputBaselineDelivered{};
			std::deque<std::vector<std::byte>> responses;
			std::unordered_set<std::uint16_t> subscriptions;
			std::uint64_t acceptedRequests{};
			std::uint64_t completedResponses{};
			std::uint64_t droppedEvents{};
			std::uint64_t bytesCopied{};
			std::uint64_t nextInputEventId{1};
			std::size_t reservedResponses{};
			std::unordered_map<std::uint32_t, Pending> pending;
			// Compact exact-once admission history. Sequential IDs occupy one range;
			// pathological sparse IDs are bounded and reap the session.
			std::map<std::uint32_t, std::uint32_t> admittedRanges;
			double loggingTokens{50.0};
			std::chrono::steady_clock::time_point loggingLastRefill{std::chrono::steady_clock::now()};
			std::array<cemuextend::wire::ObservedVpadState, 2> observedVpad{};
			std::array<bool, 2> hasObservedVpad{};
			std::array<cemuextend::wire::ObservedVpadState, 2> mappedInjection{};
			std::array<bool, 2> hasMappedInjection{};
			std::array<std::chrono::steady_clock::time_point, 2> mappedInjectionTime{};
		};

		std::mutex mutex;
		std::unordered_map<std::uint32_t, Session> sessions;
		std::uint32_t nextSession{1};
		// How many sessions are open, for the VPAD hooks: without one they take no lock.
		std::atomic<std::uint32_t> sessionCount{};

		// Files and settings are written on a thread of their own, started with the first request for one.
		std::mutex workMutex;
		std::condition_variable workReady;
		std::deque<std::function<void()>> work;
		bool stopping{};
		std::thread worker;

		~Impl()
		{
			StopWorker();
		}

		void StopWorker()
		{
			{
				std::lock_guard lock(workMutex);
				stopping = true;
			}
			workReady.notify_all();
			if (worker.joinable())
				worker.join();
			std::lock_guard lock(workMutex);
			stopping = false;
		}

		void Enqueue(std::function<void()> task)
		{
			std::lock_guard lock(workMutex);
			work.push_back(std::move(task));
			if (!worker.joinable())
				worker = std::thread([this] {
					for (;;)
					{
						std::function<void()> next;
						{
							std::unique_lock lock(workMutex);
							workReady.wait(lock, [this] { return stopping || !work.empty(); });
							if (work.empty())
								return;
							next = std::move(work.front());
							work.pop_front();
						}
						next();
					}
				});
			workReady.notify_one();
		}

		void EraseLocked(std::unordered_map<std::uint32_t, Session>::iterator session)
		{
			sessions.erase(session);
			sessionCount.store(static_cast<std::uint32_t>(sessions.size()), std::memory_order_relaxed);
		}

		static bool Owns(const Session& session, Cex2Owner& owner)
		{
			return session.owner == &owner && session.addressSpaceId == owner.AddressSpaceId() &&
				   session.generation == owner.Generation() && !owner.IsStopped();
		}

		static bool HasPermission(const Session& session, std::uint32_t permission,
								  std::uint16_t service = 0, std::uint16_t operation = 0)
		{
			const bool granted = permission == 0 ||
								 (session.owner->GrantedPermissions() & permission) == permission;
			// HTTP is authorized by the dedicated per-Mod Network grant. It is not
			// part of the legacy title-wide read/write/inject service matrix.
			const bool networkService =
				service == static_cast<std::uint16_t>(ServiceId::Http) && permission == kCemodNetworkPermission;
			return granted && (service == 0 || networkService ||
							   session.owner->IsServiceAllowed(service, permission, operation));
		}

		static bool AdmitCorrelation(Session& session, std::uint32_t correlation)
		{
			auto next = session.admittedRanges.upper_bound(correlation);
			auto previous = next == session.admittedRanges.begin() ? session.admittedRanges.end() : std::prev(next);
			if (previous != session.admittedRanges.end() && previous->second >= correlation)
				return false;
			const bool joinsPrevious = previous != session.admittedRanges.end() &&
									   previous->second != std::numeric_limits<std::uint32_t>::max() &&
									   previous->second + 1 == correlation;
			const bool joinsNext = next != session.admittedRanges.end() &&
								   correlation != std::numeric_limits<std::uint32_t>::max() &&
								   correlation + 1 == next->first;
			if (joinsPrevious)
			{
				previous->second = joinsNext ? next->second : correlation;
				if (joinsNext)
					session.admittedRanges.erase(next);
				return true;
			}
			if (joinsNext)
			{
				const auto end = next->second;
				session.admittedRanges.erase(next);
				session.admittedRanges.emplace(correlation, end);
				return true;
			}
			if (session.admittedRanges.size() >= 4096)
				return false;
			session.admittedRanges.emplace(correlation, correlation);
			return true;
		}

		static bool IsValidUtf8(std::string_view text)
		{
			for (std::size_t index = 0; index < text.size();)
			{
				const auto lead = static_cast<std::uint8_t>(text[index]);
				if (lead < 0x80)
				{
					++index;
					continue;
				}
				std::size_t count = (lead & 0xe0) == 0xc0 ? 1 : (lead & 0xf0) == 0xe0 ? 2
															: (lead & 0xf8) == 0xf0	  ? 3
																					  : 0;
				if (!count || index + count >= text.size())
					return false;
				std::uint32_t codepoint = lead & (0x7fU >> count);
				for (std::size_t offset = 1; offset <= count; ++offset)
				{
					const auto next = static_cast<std::uint8_t>(text[index + offset]);
					if ((next & 0xc0) != 0x80)
						return false;
					codepoint = (codepoint << 6) | (next & 0x3f);
				}
				if ((count == 1 && codepoint < 0x80) || (count == 2 && codepoint < 0x800) ||
					(count == 3 && codepoint < 0x10000) || codepoint > 0x10ffff ||
					(codepoint >= 0xd800 && codepoint <= 0xdfff))
					return false;
				index += count + 1;
			}
			return true;
		}

		// ABI 3's batches carry a keyboard and a mouse, which the console's games do not have: a mod is told so with
		// the empty snapshot the ABI starts every reader with, and then with batches without records.
		static Status InputBatch(Session& session, const cemuextend::wire::InputReadRequestV3& request,
								 std::vector<std::byte>& output)
		{
			using namespace cemuextend::wire;
			if (session.negotiatedMajor < 3 || request.flags.get() != 0)
				return Status::NotSupported;
			if (request.maximumBytes.get() < sizeof(InputSnapshotV3Header) || request.maximumBytes.get() > 65520)
				return Status::InvalidArgument;
			InputSnapshotV3Header header{};
			header.generation = 1;
			header.captureTimeNs = static_cast<std::uint64_t>(std::chrono::steady_clock::now().time_since_epoch() / std::chrono::nanoseconds(1));
			std::uint32_t flags = static_cast<std::uint32_t>(InputBatchFlag::Routed);
			if (!session.inputBaselineDelivered || request.generation.get() != 1)
				flags |= static_cast<std::uint32_t>(InputBatchFlag::Baseline);
			else if (request.acknowledgedSequence.get() != 0)
				return Status::InvalidArgument;
			session.inputBaselineDelivered = true;
			header.flags = flags;
			for (std::uint8_t surface = 0; surface < 2; ++surface)
			{
				header.surfaces[surface].surface = surface;
				header.surfaces[surface].focused = 1;
			}
			output.resize(sizeof(header));
			std::memcpy(output.data(), &header, sizeof(header));
			return Status::Ok;
		}

		void EmitEvent(Session& session, ServiceId service, std::uint16_t operation,
					   std::span<const std::byte> payload)
		{
			const auto serviceId = static_cast<std::uint16_t>(service);
			if ((service != ServiceId::Core &&
				 !HasPermission(session, 1U, serviceId, operation)) ||
				!session.subscriptions.contains(serviceId) ||
				session.responses.size() + session.reservedResponses >=
					cemuextend::transport::kMaximumResponseQueue)
			{
				if (session.subscriptions.contains(static_cast<std::uint16_t>(service)))
					++session.droppedEvents;
				return;
			}
			std::vector<std::byte> result(sizeof(ResponseHeader) + payload.size());
			ResponseHeader header{};
			header.totalSize = static_cast<std::uint32_t>(result.size());
			header.correlationId = 0;
			header.serviceId = static_cast<std::uint16_t>(service);
			header.operation = operation;
			header.status = static_cast<std::uint16_t>(Status::Ok);
			header.flags = static_cast<std::uint16_t>(cemuextend::transport::ResponseFlag::Event);
			std::memcpy(result.data(), &header, sizeof(header));
			if (!payload.empty())
				std::memcpy(result.data() + sizeof(ResponseHeader), payload.data(), payload.size());
			session.responses.push_back(std::move(result));
		}

		std::vector<std::byte> Dispatch(Session& session, const RequestHeader& request,
										std::span<const std::byte> payload)
		{
			using namespace cemuextend::wire;
			const auto* definition = FindOperation(request.serviceId.get(), request.operation.get());
			if (!definition)
				return MakeResponse(request, Status::NotSupported);
			if (request.operationVersion.get() != definition->version)
				return MakeResponse(request, Status::NotSupported);
			if (!HasPermission(session, definition->permission,
							   request.serviceId.get(), request.operation.get()))
				return MakeResponse(request, Status::PermissionDenied);
			if (payload.size() > definition->maximumRequest)
				return MakeResponse(request, Status::TooLarge);

			if (definition->handler == Handler::Input)
			{
				if (request.operation.get() == static_cast<std::uint16_t>(InputOperation::ReadBatchV3))
				{
					if (payload.size() != sizeof(InputReadRequestV3))
						return MakeResponse(request, Status::InvalidArgument);
					InputReadRequestV3 inputRequest{};
					std::memcpy(&inputRequest, payload.data(), sizeof(inputRequest));
					std::vector<std::byte> response;
					const auto status = InputBatch(session, inputRequest, response);
					return MakeResponse(request, status, response);
				}
				if (request.operation.get() == static_cast<std::uint16_t>(InputOperation::GetObserved))
				{
					Decoder decoder(payload);
					std::uint8_t channel{};
					if (!decoder.U8(channel) || decoder.remaining() || channel >= session.observedVpad.size())
						return MakeResponse(request, Status::InvalidArgument);
					if (!session.hasObservedVpad[channel])
						return MakeResponse(request, Status::NotFound);
					return MakeResponse(request, Status::Ok,
										{reinterpret_cast<const std::byte*>(&session.observedVpad[channel]),
										 sizeof(session.observedVpad[channel])});
				}
				if (request.operation.get() == static_cast<std::uint16_t>(InputOperation::InjectGuest))
				{
					if (payload.size() != sizeof(ControllerEventPayload))
						return MakeResponse(request, Status::InvalidArgument);
					ControllerEventPayload event{};
					std::memcpy(&event, payload.data(), sizeof(event));
					const std::array values{event.leftX.get(), event.leftY.get(), event.rightX.get(),
											event.rightY.get(), event.leftTrigger.get(), event.rightTrigger.get()};
					if (!std::ranges::all_of(values, [](float value) { return std::isfinite(value); }))
						return MakeResponse(request, Status::InvalidArgument);
					event.identity.eventId = session.nextInputEventId++;
					event.identity.parentEventId = 0;
					event.identity.origin = static_cast<std::uint8_t>(InputOrigin::ClientInjected);
					event.identity.channel = static_cast<std::uint8_t>(InputChannel::Controller);
					event.identity.deviceId = 0;
					event.identity.frameNumber = CurrentFrameNumber();
					event.leftX = std::clamp(event.leftX.get(), -1.0f, 1.0f);
					event.leftY = std::clamp(event.leftY.get(), -1.0f, 1.0f);
					event.rightX = std::clamp(event.rightX.get(), -1.0f, 1.0f);
					event.rightY = std::clamp(event.rightY.get(), -1.0f, 1.0f);
					event.leftTrigger = std::clamp(event.leftTrigger.get(), 0.0f, 1.0f);
					event.rightTrigger = std::clamp(event.rightTrigger.get(), 0.0f, 1.0f);
					EmitEvent(session, ServiceId::Input, static_cast<std::uint16_t>(InputEvent::Controller),
							  {reinterpret_cast<const std::byte*>(&event), sizeof(event)});
					return MakeResponse(request, Status::Ok);
				}
				if (payload.size() != 1 + sizeof(ObservedVpadState))
					return MakeResponse(request, Status::InvalidArgument);
				const auto channel = std::to_integer<std::uint8_t>(payload[0]);
				if (channel >= 2)
					return MakeResponse(request, Status::InvalidArgument);
				ObservedVpadState injected{};
				std::memcpy(&injected, payload.data() + 1, sizeof(injected));
				const auto allowedFlags = static_cast<std::uint8_t>(MappedInputFlag::ReplacePhysical);
				if ((injected.flags & ~allowedFlags) != 0 ||
					injected.reserved[0] != std::byte{} || injected.reserved[1] != std::byte{})
					return MakeResponse(request, Status::InvalidArgument);
				const std::array sticks{injected.leftX.get(), injected.leftY.get(),
										injected.rightX.get(), injected.rightY.get()};
				if (!std::ranges::all_of(sticks, [](float value) { return std::isfinite(value); }))
					return MakeResponse(request, Status::InvalidArgument);
				injected.leftX = std::clamp(injected.leftX.get(), -1.0f, 1.0f);
				injected.leftY = std::clamp(injected.leftY.get(), -1.0f, 1.0f);
				injected.rightX = std::clamp(injected.rightX.get(), -1.0f, 1.0f);
				injected.rightY = std::clamp(injected.rightY.get(), -1.0f, 1.0f);
				const auto now = std::chrono::steady_clock::now();
				const bool startsLease =
					!session.hasMappedInjection[channel] ||
					now - session.mappedInjectionTime[channel] >
						std::chrono::milliseconds(250);
				session.mappedInjection[channel] = injected;
				session.hasMappedInjection[channel] = true;
				session.mappedInjectionTime[channel] = now;
				if (startsLease)
					AuditSensitiveUse(session.owner->Principal(), "the controller's input");
				return MakeResponse(request, Status::Ok);
			}
			if (definition->handler == Handler::Logging)
			{
				Decoder decoder(payload);
				std::uint8_t level{};
				std::string message;
				if (!decoder.U8(level) || !decoder.String(message) || decoder.remaining() ||
					message.size() > 4096 || !IsValidUtf8(message) ||
					level > static_cast<std::uint8_t>(LogLevel::Critical))
					return MakeResponse(request, Status::InvalidArgument);
				const auto now = std::chrono::steady_clock::now();
				const auto elapsed = std::chrono::duration<double>(now - session.loggingLastRefill).count();
				session.loggingLastRefill = now;
				session.loggingTokens = std::min(50.0, session.loggingTokens + elapsed * 20.0);
				if (session.loggingTokens < 1.0)
					return MakeResponse(request, Status::Busy);
				--session.loggingTokens;
				std::string escaped;
				constexpr char hex[] = "0123456789abcdef";
				for (std::size_t index = 0; index < message.size(); ++index)
				{
					const auto character = static_cast<unsigned char>(message[index]);
					if (character < 0x20 || character == 0x7f)
					{
						escaped.append("\\x");
						escaped.push_back(hex[character >> 4]);
						escaped.push_back(hex[character & 15]);
					}
					else if (character == 0xc2 && index + 1 < message.size() &&
							 static_cast<unsigned char>(message[index + 1]) >= 0x80 &&
							 static_cast<unsigned char>(message[index + 1]) <= 0x9f)
					{
						const auto control = static_cast<unsigned char>(message[++index]);
						escaped.append("\\u00");
						escaped.push_back(hex[control >> 4]);
						escaped.push_back(hex[control & 15]);
					}
					else
						escaped.push_back(static_cast<char>(character));
				}
				LogGuestRecord(session.owner->Principal(), level, escaped);
				return MakeResponse(request, Status::Ok);
			}
			if (definition->handler == Handler::Diagnostics)
			{
				if (!payload.empty())
					return MakeResponse(request, Status::InvalidArgument);
				DiagnosticsPayload diagnostics{};
				diagnostics.hostHeartbeat = static_cast<std::uint32_t>(CurrentFrameNumber());
				diagnostics.sessionState = 1;
				diagnostics.queuedResponses = static_cast<std::uint32_t>(session.responses.size());
				diagnostics.reservedResponses = static_cast<std::uint32_t>(session.reservedResponses);
				diagnostics.pendingRequests = static_cast<std::uint32_t>(session.pending.size());
				diagnostics.activeSubscriptions = static_cast<std::uint32_t>(session.subscriptions.size());
				diagnostics.droppedEvents = session.droppedEvents;
				diagnostics.protocolErrors = 0;
				diagnostics.requests = session.acceptedRequests;
				diagnostics.responses = session.completedResponses;
				diagnostics.bytesCopied = session.bytesCopied;
				diagnostics.graphicsApi = static_cast<std::uint32_t>(cemuextend::wire::GraphicsApi::Vulkan);
				return MakeResponse(request, Status::Ok,
									{reinterpret_cast<const std::byte*>(&diagnostics), sizeof(diagnostics)});
			}
			if (definition->handler == Handler::Timing)
			{
				if (!payload.empty())
					return MakeResponse(request, Status::InvalidArgument);
				TimingFrameRatePayload response{};
				response.frequency = EffectiveFrameRate();
				return MakeResponse(request, Status::Ok,
									{reinterpret_cast<const std::byte*>(&response), sizeof(response)});
			}
			if (definition->handler == Handler::Http)
			{
				if (request.operation.get() == static_cast<std::uint16_t>(HttpOperation::Start))
					AuditSensitiveUse(session.owner->Principal(), "the network");
				auto result = Cex2Http::Dispatch(session.addressSpaceId,
												 session.owner->Principal(), request.operation.get(), payload);
				if (result.status != Status::Ok)
					return MakeResponse(request, result.status);
				return MakeResponse(request, Status::Ok, result.payload);
			}
			if (definition->handler != Handler::Core)
				return MakeResponse(request, Status::NotSupported);

			Encoder encoder;
			switch (static_cast<CoreOperation>(request.operation.get()))
			{
			case CoreOperation::GetServices:
				if (!payload.empty())
					return MakeResponse(request, Status::InvalidArgument);
				encoder.U16(static_cast<std::uint16_t>(kServices.size()));
				for (const auto& service : kServices)
				{
					WireServiceDefinition descriptor{};
					descriptor.id = service.id;
					descriptor.version = service.version;
					descriptor.requiredPermission = service.requiredPermission;
					descriptor.maximumRequest = service.maximumRequest;
					descriptor.maximumResponse = service.maximumResponse;
					const auto* bytes = reinterpret_cast<const std::byte*>(&descriptor);
					encoder.Bytes({bytes, sizeof(descriptor)});
				}
				return MakeResponse(request, Status::Ok, encoder.data());
			case CoreOperation::Ping:
				return payload.size() == sizeof(std::uint64_t) ? MakeResponse(request, Status::Ok, payload)
															   : MakeResponse(request, Status::InvalidArgument);
			case CoreOperation::GetVersion:
				if (!payload.empty())
					return MakeResponse(request, Status::InvalidArgument);
				encoder.U16(cemuextend::transport::kAbiMajor);
				encoder.U16(cemuextend::transport::kAbiMinor);
				encoder.U16(1); // core service version
				encoder.U16(cemuextend::transport::kOperationVersion);
				encoder.U64(kHostBuildId);
				return MakeResponse(request, Status::Ok, encoder.data());
			case CoreOperation::Subscribe:
			case CoreOperation::Unsubscribe:
			{
				Decoder decoder(payload);
				std::uint16_t service{};
				if (!decoder.U16(service) || decoder.remaining() != 0 || service == 0)
					return MakeResponse(request, Status::InvalidArgument);
				const auto exists = std::ranges::any_of(kServices,
														[service](const ServiceDefinition& definition) { return definition.id == service; });
				const bool supportsEvents = service == static_cast<std::uint16_t>(ServiceId::Core) ||
											service == static_cast<std::uint16_t>(ServiceId::Input);
				if (!exists || !supportsEvents)
					return MakeResponse(request, Status::NotSupported);
				if (service != static_cast<std::uint16_t>(ServiceId::Core) &&
					!HasPermission(session, 1U, service))
					return MakeResponse(request, Status::PermissionDenied);
				if (static_cast<CoreOperation>(request.operation.get()) == CoreOperation::Subscribe)
					session.subscriptions.insert(service);
				else
					session.subscriptions.erase(service);
				return MakeResponse(request, Status::Ok);
			}
			case CoreOperation::GetStatistics:
				if (!payload.empty())
					return MakeResponse(request, Status::InvalidArgument);
				encoder.U64(session.acceptedRequests);
				encoder.U64(session.completedResponses);
				encoder.U32(static_cast<std::uint32_t>(session.responses.size()));
				return MakeResponse(request, Status::Ok, encoder.data());
			case CoreOperation::Cancel:
				return MakeResponse(request, Status::NotSupported);
			default:
				return MakeResponse(request, Status::NotSupported);
			}
		}
	};

	Cex2Host& Cex2Host::Instance()
	{
		static Cex2Host* const host = new Cex2Host; // the process ends without destructors
		return *host;
	}

	Cex2Host::Cex2Host() : m_impl(std::make_shared<Impl>()) {}
	Cex2Host::~Cex2Host() = default;

	std::int32_t Cex2Host::Query(Cex2Owner& owner, std::uint32_t query,
								 std::span<std::byte> output)
	{
		if (owner.IsStopped())
			return static_cast<std::int32_t>(Error::InvalidArgument);
		if (query == static_cast<std::uint32_t>(cemuextend::transport::Query::MemoryLayout))
		{
			if (output.size() < sizeof(cemuextend::transport::MemoryLayout))
				return static_cast<std::int32_t>(Error::InvalidArgument);
			cemuextend::transport::MemoryLayout layout{};
#ifdef CEMU_CEX2_TESTING
			layout.mem2Base = 0x10000000;
			layout.mem2End = 0x50000000;
			layout.mappedMemoryBase = 0x60000000;
			layout.mappedMemoryEnd = 0xa0000000;
#else
			layout.mem2Base = mmuRange_MEM2.getBase();
			layout.mem2End = mmuRange_MEM2.getEnd();
			layout.mappedMemoryBase = MEMORY_MAPPED_AREA_ADDR;
			layout.mappedMemoryEnd = static_cast<std::uint32_t>(MEMORY_MAPPED_AREA_ADDR) + MEMORY_MAPPED_AREA_SIZE;
#endif
			std::memcpy(output.data(), &layout, sizeof(layout));
			return static_cast<std::int32_t>(Error::Ok);
		}
		if (query == static_cast<std::uint32_t>(cemuextend::transport::Query::InfoV3))
		{
			if (output.size() < sizeof(cemuextend::transport::InfoV3))
				return static_cast<std::int32_t>(Error::InvalidArgument);
			cemuextend::transport::InfoV3 info{};
			info.abiMajor = cemuextend::transport::kLatestAbiMajor;
			info.abiMinor = cemuextend::transport::kLatestAbiMinor;
			info.minimumAbiMajor = cemuextend::transport::kAbiMajor;
			info.minimumAbiMinor = cemuextend::transport::kAbiMinor;
			info.maximumMessageSize = cemuextend::transport::kMaximumMessageSize;
			info.maximumResponseQueue = cemuextend::transport::kMaximumResponseQueue;
			info.maximumPageEntries = cemuextend::transport::kMaximumPageEntries;
			info.maximumInputJournalBytes = 65520;
			info.hostBuildId = kHostBuildId;
			info.features = static_cast<std::uint64_t>(cemuextend::transport::Feature::CopyTransport) |
							static_cast<std::uint64_t>(cemuextend::transport::Feature::Cancellation) |
							static_cast<std::uint64_t>(cemuextend::transport::Feature::Pagination) |
							static_cast<std::uint64_t>(cemuextend::transport::Feature::PermissionRevocation) |
							static_cast<std::uint64_t>(cemuextend::transport::Feature::MemoryLayoutQuery) |
							static_cast<std::uint64_t>(cemuextend::transport::Feature::VersionedSessions) |
							static_cast<std::uint64_t>(cemuextend::transport::Feature::InputSnapshotBatch);
			info.coreServiceVersion = 1;
			info.inputServiceVersion = 3;
			std::memcpy(output.data(), &info, sizeof(info));
			return static_cast<std::int32_t>(Error::Ok);
		}
		if (query != static_cast<std::uint32_t>(cemuextend::transport::Query::Info) ||
			output.size() < sizeof(cemuextend::transport::Info))
			return static_cast<std::int32_t>(Error::NotSupported);
		cemuextend::transport::Info info{};
		info.abiMajor = cemuextend::transport::kAbiMajor;
		info.abiMinor = cemuextend::transport::kAbiMinor;
		info.maximumMessageSize = cemuextend::transport::kMaximumMessageSize;
		info.maximumResponseQueue = cemuextend::transport::kMaximumResponseQueue;
		info.maximumPageEntries = cemuextend::transport::kMaximumPageEntries;
		info.hostBuildId = kHostBuildId;
		info.features = static_cast<std::uint64_t>(cemuextend::transport::Feature::CopyTransport) |
						static_cast<std::uint64_t>(cemuextend::transport::Feature::Cancellation) |
						static_cast<std::uint64_t>(cemuextend::transport::Feature::Pagination) |
						static_cast<std::uint64_t>(cemuextend::transport::Feature::PermissionRevocation) |
						static_cast<std::uint64_t>(cemuextend::transport::Feature::MemoryLayoutQuery);
		info.coreServiceVersion = 1;
		std::memcpy(output.data(), &info, sizeof(info));
		return static_cast<std::int32_t>(Error::Ok);
	}

	std::int32_t Cex2Host::Open(Cex2Owner& owner, std::span<const std::byte> options,
								std::uint32_t& sessionId)
	{
		if (owner.IsStopped())
			return static_cast<std::int32_t>(Error::InvalidArgument);
		std::uint16_t negotiatedMajor{};
		std::uint32_t maximumPendingRequests{};
		if (options.size() == sizeof(cemuextend::transport::OpenOptions))
		{
			cemuextend::transport::OpenOptions requested{};
			std::memcpy(&requested, options.data(), sizeof(requested));
			if (requested.abiMajor.get() != cemuextend::transport::kAbiMajor ||
				requested.abiMinor.get() > cemuextend::transport::kAbiMinor)
				return static_cast<std::int32_t>(Error::AbiMismatch);
			if (requested.flags.get() != 0 || requested.reserved.get() != 0)
				return static_cast<std::int32_t>(Error::InvalidArgument);
			negotiatedMajor = requested.abiMajor.get();
			maximumPendingRequests = requested.maximumPendingRequests.get();
		}
		else if (options.size() == sizeof(cemuextend::transport::OpenOptionsV3))
		{
			cemuextend::transport::OpenOptionsV3 requested{};
			std::memcpy(&requested, options.data(), sizeof(requested));
			constexpr auto supported =
				static_cast<std::uint64_t>(cemuextend::transport::Feature::CopyTransport) |
				static_cast<std::uint64_t>(cemuextend::transport::Feature::Cancellation) |
				static_cast<std::uint64_t>(cemuextend::transport::Feature::Pagination) |
				static_cast<std::uint64_t>(cemuextend::transport::Feature::PermissionRevocation) |
				static_cast<std::uint64_t>(cemuextend::transport::Feature::MemoryLayoutQuery) |
				static_cast<std::uint64_t>(cemuextend::transport::Feature::VersionedSessions) |
				static_cast<std::uint64_t>(cemuextend::transport::Feature::InputSnapshotBatch);
			if (requested.abiMajor.get() != cemuextend::transport::kLatestAbiMajor ||
				requested.abiMinor.get() > cemuextend::transport::kLatestAbiMinor)
				return static_cast<std::int32_t>(Error::AbiMismatch);
			if (requested.flags.get() != 0 || requested.reserved.get() != 0 ||
				(requested.requiredFeatures.get() & supported) != requested.requiredFeatures.get())
				return static_cast<std::int32_t>(Error::InvalidArgument);
			negotiatedMajor = requested.abiMajor.get();
			maximumPendingRequests = requested.maximumPendingRequests.get();
		}
		else
		{
			return static_cast<std::int32_t>(Error::InvalidArgument);
		}
		if (maximumPendingRequests == 0 ||
			maximumPendingRequests > cemuextend::transport::kMaximumResponseQueue)
			return static_cast<std::int32_t>(Error::InvalidArgument);

		std::lock_guard lock(m_impl->mutex);
		if (m_impl->sessions.size() >= 16)
			return static_cast<std::int32_t>(Error::Busy);
		for (const auto& [id, session] : m_impl->sessions)
			if (Impl::Owns(session, owner))
				return static_cast<std::int32_t>(Error::Busy);
		for (std::uint64_t attempt = 0; attempt <= std::numeric_limits<std::uint32_t>::max(); ++attempt)
		{
			sessionId = m_impl->nextSession++;
			if (sessionId != 0 && !m_impl->sessions.contains(sessionId))
				break;
			sessionId = 0;
		}
		if (!sessionId)
			return static_cast<std::int32_t>(Error::Busy);
		auto [inserted, created] = m_impl->sessions.emplace(sessionId, Impl::Session{});
		if (!created)
			return static_cast<std::int32_t>(Error::Busy);
		inserted->second.owner = &owner;
		inserted->second.id = sessionId;
		inserted->second.addressSpaceId = owner.AddressSpaceId();
		inserted->second.generation = owner.Generation();
		inserted->second.negotiatedMajor = negotiatedMajor;
		m_impl->sessionCount.store(static_cast<std::uint32_t>(m_impl->sessions.size()), std::memory_order_relaxed);
		return static_cast<std::int32_t>(Error::Ok);
	}

	std::int32_t Cex2Host::Submit(Cex2Owner& owner, std::uint32_t sessionId,
								  std::span<const std::byte> requestBytes)
	{
		std::unique_lock lock(m_impl->mutex);
		const auto found = m_impl->sessions.find(sessionId);
		if (found == m_impl->sessions.end() || !Impl::Owns(found->second, owner))
			return static_cast<std::int32_t>(Error::PermissionDenied);
		auto& session = found->second;
		if (session.responses.size() + session.reservedResponses >=
			cemuextend::transport::kMaximumResponseQueue)
			return static_cast<std::int32_t>(Error::Busy);
		if (requestBytes.size() < sizeof(RequestHeader) ||
			requestBytes.size() > cemuextend::transport::kMaximumMessageSize)
		{
			m_impl->EraseLocked(found);
			return static_cast<std::int32_t>(Error::ProtocolError);
		}
		RequestHeader request{};
		std::memcpy(&request, requestBytes.data(), sizeof(request));
		if (request.totalSize.get() != requestBytes.size() || request.correlationId.get() == 0 ||
			request.flags.get() != 0)
		{
			m_impl->EraseLocked(found);
			return static_cast<std::int32_t>(Error::ProtocolError);
		}
		const auto correlationId = request.correlationId.get();
		if (!Impl::AdmitCorrelation(session, correlationId))
		{
			m_impl->EraseLocked(found);
			return static_cast<std::int32_t>(Error::ProtocolError);
		}
		const auto payload = requestBytes.subspan(sizeof(RequestHeader));
		const auto* definition = FindOperation(request.serviceId.get(), request.operation.get());
		const bool asynchronous = definition && request.operationVersion.get() == definition->version &&
								  (definition->handler == Handler::Configuration || definition->handler == Handler::File);
		if (asynchronous)
		{
			if (!Impl::HasPermission(session, definition->permission,
									 request.serviceId.get(), request.operation.get()))
			{
				session.responses.push_back(MakeResponse(request, Status::PermissionDenied));
				++session.acceptedRequests;
				return static_cast<std::int32_t>(Error::Ok);
			}
			if (payload.size() > definition->maximumRequest)
			{
				session.responses.push_back(MakeResponse(request, Status::TooLarge));
				++session.acceptedRequests;
				return static_cast<std::int32_t>(Error::Ok);
			}
			const auto copiedHeader = request;
			std::vector<std::byte> copiedPayload(payload.begin(), payload.end());
			const auto titleId = owner.TitleId();
			const auto principal = owner.Principal();
			const auto addressSpaceId = owner.AddressSpaceId();
			const auto generation = owner.Generation();
			const auto permission = definition->permission;
			const auto maximumResponse = definition->maximumResponse;
			const auto service = static_cast<ServiceId>(request.serviceId.get());
			const auto operation = request.operation.get();
#ifdef CEMU_CEX2_TESTING
			constexpr auto asynchronousDeadline = std::chrono::seconds(30);
#else
			constexpr auto asynchronousDeadline = std::chrono::seconds(5);
#endif
			++session.reservedResponses;
			session.pending.emplace(correlationId, Impl::Session::Pending{permission, copiedHeader,
																		  std::chrono::steady_clock::now() + asynchronousDeadline});
			++session.acceptedRequests;
			session.bytesCopied += requestBytes.size();
			m_impl->Enqueue([impl = m_impl.get(), sessionId, addressSpaceId, generation,
							 copiedHeader, copiedPayload = std::move(copiedPayload), titleId, principal,
							 permission, maximumResponse, service, operation, correlationId]() mutable {
				{
					std::lock_guard lock(impl->mutex);
					const auto found = impl->sessions.find(sessionId);
					if (found == impl->sessions.end() || found->second.addressSpaceId != addressSpaceId ||
						found->second.generation != generation)
						return;
					auto& current = found->second;
					const auto pending = current.pending.find(correlationId);
					if (pending == current.pending.end())
						return;
					Status rejected = Status::Ok;
					if (std::chrono::steady_clock::now() >= pending->second.deadline)
						rejected = Status::TimedOut;
					else if (!Impl::HasPermission(current, permission, copiedHeader.serviceId.get(),
												  copiedHeader.operation.get()))
						rejected = Status::PermissionDenied;
					if (rejected != Status::Ok)
					{
						current.responses.push_back(MakeResponse(copiedHeader, rejected));
						current.pending.erase(pending);
						--current.reservedResponses;
						return;
					}
				}
				auto result = Cex2Storage::Dispatch(titleId, principal, service, operation, copiedPayload);
				std::lock_guard lock(impl->mutex);
				const auto found = impl->sessions.find(sessionId);
				if (found == impl->sessions.end() || found->second.addressSpaceId != addressSpaceId ||
					found->second.generation != generation)
					return;
				auto& current = found->second;
				const auto pending = current.pending.find(correlationId);
				if (pending == current.pending.end())
					return;
				if (!Impl::HasPermission(current, permission, copiedHeader.serviceId.get(),
										 copiedHeader.operation.get()))
					result = {Status::PermissionDenied};
				if (result.payload.size() > maximumResponse)
					result = {Status::TooLarge};
				auto response = MakeResponse(copiedHeader, result.status, result.payload);
				current.bytesCopied += response.size();
				current.pending.erase(pending);
				--current.reservedResponses;
				current.responses.push_back(std::move(response));
			});
			return static_cast<std::int32_t>(Error::Ok);
		}
		++session.reservedResponses;
		auto response = m_impl->Dispatch(session, request, payload);
		--session.reservedResponses;
		if (response.size() > cemuextend::transport::kMaximumMessageSize)
			response = MakeResponse(request, Status::TooLarge);
		++session.acceptedRequests;
		session.bytesCopied += requestBytes.size() + response.size();
		session.responses.push_back(std::move(response));
		return static_cast<std::int32_t>(Error::Ok);
	}

	std::int32_t Cex2Host::Poll(Cex2Owner& owner, std::uint32_t sessionId,
								std::span<std::byte> output, std::uint32_t& outputSize)
	{
		outputSize = 0;
		std::lock_guard lock(m_impl->mutex);
		const auto found = m_impl->sessions.find(sessionId);
		if (found == m_impl->sessions.end() || !Impl::Owns(found->second, owner))
			return static_cast<std::int32_t>(Error::PermissionDenied);
		auto& session = found->second;
		for (auto pending = session.pending.begin(); pending != session.pending.end();)
		{
			if (std::chrono::steady_clock::now() < pending->second.deadline)
			{
				++pending;
				continue;
			}
			session.responses.push_back(MakeResponse(pending->second.header, Status::TimedOut));
			pending = session.pending.erase(pending);
			--session.reservedResponses;
		}
		if (session.responses.empty())
			return static_cast<std::int32_t>(Error::NotFound);
		if (output.size() < session.responses.front().size())
			return static_cast<std::int32_t>(Error::TooLarge);
		outputSize = static_cast<std::uint32_t>(session.responses.front().size());
		std::memcpy(output.data(), session.responses.front().data(), outputSize);
		session.responses.pop_front();
		++session.completedResponses;
		return static_cast<std::int32_t>(Error::Ok);
	}

	std::int32_t Cex2Host::Cancel(Cex2Owner& owner, std::uint32_t sessionId,
								  std::uint32_t correlationId)
	{
		if (!correlationId)
			return static_cast<std::int32_t>(Error::InvalidArgument);
		std::lock_guard lock(m_impl->mutex);
		const auto found = m_impl->sessions.find(sessionId);
		if (found == m_impl->sessions.end() || !Impl::Owns(found->second, owner))
			return static_cast<std::int32_t>(Error::PermissionDenied);
		if (const auto pending = found->second.pending.find(correlationId);
			pending != found->second.pending.end())
		{
			found->second.responses.push_back(MakeResponse(pending->second.header, Status::Cancelled));
			found->second.pending.erase(pending);
			--found->second.reservedResponses;
			return static_cast<std::int32_t>(Error::Ok);
		}
		for (auto& response : found->second.responses)
		{
			ResponseHeader header{};
			std::memcpy(&header, response.data(), sizeof(header));
			if (header.correlationId.get() != correlationId)
				continue;
			header.status = static_cast<std::uint16_t>(Status::Cancelled);
			header.totalSize = sizeof(ResponseHeader);
			response.resize(sizeof(ResponseHeader));
			std::memcpy(response.data(), &header, sizeof(header));
			return static_cast<std::int32_t>(Error::Ok);
		}
		return static_cast<std::int32_t>(Error::NotFound);
	}

	std::int32_t Cex2Host::Close(Cex2Owner& owner, std::uint32_t sessionId)
	{
		std::lock_guard lock(m_impl->mutex);
		const auto found = m_impl->sessions.find(sessionId);
		if (found == m_impl->sessions.end())
			return static_cast<std::int32_t>(Error::NotFound);
		if (!Impl::Owns(found->second, owner))
			return static_cast<std::int32_t>(Error::PermissionDenied);
		m_impl->EraseLocked(found);
		return static_cast<std::int32_t>(Error::Ok);
	}

	void Cex2Host::CloseOwner(Cex2Owner& owner)
	{
		std::lock_guard lock(m_impl->mutex);
		std::erase_if(m_impl->sessions, [&owner](const auto& entry) {
			const auto& session = entry.second;
			return session.owner == &owner && session.addressSpaceId == owner.AddressSpaceId() &&
				   session.generation == owner.Generation();
		});
		m_impl->sessionCount.store(static_cast<std::uint32_t>(m_impl->sessions.size()), std::memory_order_relaxed);
		// Transfers are scoped to the address space, so they outlive one session of
		// it but never the owner that started them.
		Cex2Http::ReleaseSession(owner.AddressSpaceId());
	}

	void Cex2Host::CloseAll()
	{
		{
			std::lock_guard lock(m_impl->mutex);
			for (const auto& entry : m_impl->sessions)
				Cex2Http::ReleaseSession(entry.second.addressSpaceId);
			m_impl->sessions.clear();
			m_impl->sessionCount.store(0, std::memory_order_relaxed);
		}
		m_impl->StopWorker(); // what was asked for is written first
		Cex2Storage::Forget();
	}

	void Cex2Host::ObserveVpad(std::int32_t channel, const VPADStatus& status,
							   std::int32_t error, std::int32_t sampleCount)
	{
		if (channel < 0 || channel >= 2 || m_impl->sessionCount.load(std::memory_order_relaxed) == 0)
			return;
		std::lock_guard lock(m_impl->mutex);
		for (auto& [id, session] : m_impl->sessions)
		{
			if (!Impl::HasPermission(session, 1, static_cast<std::uint16_t>(ServiceId::Input)))
				continue;
			cemuextend::wire::ObservedVpadState observed{};
			observed.frameNumber = CurrentFrameNumber();
			observed.sampleError = static_cast<std::uint32_t>(error);
			observed.hold = status.hold;
			observed.trigger = status.trig;
			observed.release = status.release;
			auto stick = [](float value) {
				return std::isfinite(value) ? std::clamp(value, -1.0f, 1.0f) : 0.0f;
			};
			observed.leftX = stick(status.leftStick.x);
			observed.leftY = stick(status.leftStick.y);
			observed.rightX = stick(status.rightStick.x);
			observed.rightY = stick(status.rightStick.y);
			observed.gyroX = status.gyroChange.x;
			observed.gyroY = status.gyroChange.y;
			observed.gyroZ = status.gyroChange.z;
			observed.touchX = static_cast<float>(status.tpData.x);
			observed.touchY = static_cast<float>(status.tpData.y);
			observed.touched = status.tpData.touch != 0;
			session.observedVpad[channel] = observed;
			session.hasObservedVpad[channel] = sampleCount > 0;
			if (sampleCount > 0)
			{
				cemuextend::wire::ControllerEventPayload event{};
				event.identity.eventId = session.nextInputEventId++;
				event.identity.origin = static_cast<std::uint8_t>(cemuextend::wire::InputOrigin::ObservedVpad);
				event.identity.channel = static_cast<std::uint8_t>(channel == 0 ? cemuextend::wire::InputChannel::Vpad0 : cemuextend::wire::InputChannel::Vpad1);
				event.identity.deviceId = static_cast<std::uint16_t>(channel);
				event.identity.frameNumber = static_cast<std::uint32_t>(CurrentFrameNumber());
				event.buttonsLow = status.hold;
				event.buttonsHigh = 0;
				event.leftX = observed.leftX.get();
				event.leftY = observed.leftY.get();
				event.rightX = observed.rightX.get();
				event.rightY = observed.rightY.get();
				m_impl->EmitEvent(session, ServiceId::Input,
								  static_cast<std::uint16_t>(cemuextend::wire::InputEvent::Controller),
								  {reinterpret_cast<const std::byte*>(&event), sizeof(event)});
			}
		}
	}

	void Cex2Host::ApplyMappedVpad(std::int32_t channel, VPADStatus& status)
	{
		if (channel < 0 || channel >= 2 || m_impl->sessionCount.load(std::memory_order_relaxed) == 0)
			return;
		std::lock_guard lock(m_impl->mutex);
		const auto now = std::chrono::steady_clock::now();
		bool replacePhysical{};
		for (auto& [id, session] : m_impl->sessions)
		{
			if (!Impl::HasPermission(session, 4, static_cast<std::uint16_t>(ServiceId::Input),
									 static_cast<std::uint16_t>(cemuextend::wire::InputOperation::InjectMapped)) ||
				!session.hasMappedInjection[channel] ||
				now - session.mappedInjectionTime[channel] >
					std::chrono::milliseconds(250))
			{
				session.hasMappedInjection[channel] = false;
				continue;
			}
			const auto flags = session.mappedInjection[channel].flags;
			replacePhysical |= (flags & static_cast<std::uint8_t>(
											cemuextend::wire::MappedInputFlag::ReplacePhysical)) != 0;
		}
		if (replacePhysical)
		{
			// Keep physical touch, gyro, acceleration, and other sensors intact. Only
			// replace the controller-profile state owned by mapped input.
			status.hold = 0;
			status.trig = 0;
			status.release = 0;
			status.leftStick = {};
			status.rightStick = {};
		}
		for (auto& [id, session] : m_impl->sessions)
		{
			if (!session.hasMappedInjection[channel])
				continue;
			auto& injected = session.mappedInjection[channel];
			status.hold |= injected.hold.get();
			status.trig |= injected.trigger.get();
			status.release |= injected.release.get();
			status.leftStick.x = injected.leftX.get();
			status.leftStick.y = injected.leftY.get();
			status.rightStick.x = injected.rightX.get();
			status.rightStick.y = injected.rightY.get();
			injected.trigger = 0;
			injected.release = 0;
		}
	}

} // namespace cemuextend_hle
