// SPDX-License-Identifier: MPL-2.0
// From CemuExtend (https://github.com/CemuExtend/CemuExtend, commit 4792e9f), Copyright (C) its contributors. Changed for Cemu-PS5: as Cex2Storage.cpp.

#pragma once

#include "Cafe/OS/libs/cemuextend/Cex2Wire.h"

#include <cstdint>
#include <filesystem>
#include <span>
#include <string_view>
#include <vector>

namespace cemuextend_hle
{

	struct Cex2StorageResult
	{
		cemuextend::wire::Status status{cemuextend::wire::Status::IoError};
		std::vector<std::byte> payload;
	};

	// Host-owned, principal-scoped storage used only by ABI 2. Every request is
	// decoded from a copied message and every result is returned as copied bytes.
	class Cex2Storage
	{
	  public:
		static Cex2StorageResult Dispatch(std::uint64_t titleId, std::string_view principal,
										  cemuextend::wire::ServiceId service, std::uint16_t operation,
										  std::span<const std::byte> payload);
		// Settings that were read: the next title may have another data folder.
		static void Forget();
#ifdef CEMU_CEX2_TESTING
		[[nodiscard]] static std::filesystem::path TestingRoot();
#endif
	};

} // namespace cemuextend_hle
