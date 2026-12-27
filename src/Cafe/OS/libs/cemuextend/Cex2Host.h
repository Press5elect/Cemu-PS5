// SPDX-License-Identifier: MPL-2.0
// From CemuExtend (https://github.com/CemuExtend/CemuExtend, commit 4792e9f), Copyright (C) its contributors. Changed for Cemu-PS5: as Cex2Host.cpp.

#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>

#include "Cafe/OS/libs/cemuextend/Cex2Wire.h"

namespace cemuextend_hle
{
	class Cex2Owner;
} // namespace cemuextend_hle
struct VPADStatus;

namespace cemuextend_hle
{

	class Cex2Host
	{
	  public:
		static Cex2Host& Instance();

		std::int32_t Query(Cex2Owner& owner, std::uint32_t query,
						   std::span<std::byte> output);
		std::int32_t Open(Cex2Owner& owner, std::span<const std::byte> options,
						  std::uint32_t& sessionId);
		std::int32_t Submit(Cex2Owner& owner, std::uint32_t sessionId,
							std::span<const std::byte> request);
		std::int32_t Poll(Cex2Owner& owner, std::uint32_t sessionId,
						  std::span<std::byte> output, std::uint32_t& outputSize);
		std::int32_t Cancel(Cex2Owner& owner, std::uint32_t sessionId,
							std::uint32_t correlationId);
		std::int32_t Close(Cex2Owner& owner, std::uint32_t sessionId);
		void CloseOwner(Cex2Owner& owner);
		void CloseAll();
		void ObserveVpad(std::int32_t channel, const VPADStatus& status, std::int32_t error,
						 std::int32_t sampleCount);
		void ApplyMappedVpad(std::int32_t channel, VPADStatus& status);

	  private:
		struct Impl;
		Cex2Host();
		~Cex2Host();
		Cex2Host(const Cex2Host&) = delete;
		Cex2Host& operator=(const Cex2Host&) = delete;
		std::shared_ptr<Impl> m_impl;
	};

} // namespace cemuextend_hle
