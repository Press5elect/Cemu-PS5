// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a system file copied in from anywhere (Settings > Folders > System Files): keys.txt, the
// shared fonts, otp.bin and seeprom.bin. The copy is written beside its target and put in place whole
// (ps5::vfs::ReplaceFile: a plain rename on the console's storage, the move-aside on a USB drive's exFAT,
// where an MLC may be), so a reader sees the old file or the whole new one, never an empty or half-written
// one; an empty source is refused; nothing is written when the target already holds these bytes (the
// internal NVMe). The targets this feature copied in are listed in a small file (system-files.txt), so
// "Restore" is only offered for a file it put there - never for a keys.txt or a font the player put in
// place another way. No Cemu headers: the host tests build it (ps5/tests/folders).
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace ps5::frontend
{
	// The largest system file read (a shared font is the largest).
	constexpr uint64_t kMaxSystemFile = 64ull * 1024 * 1024;

	// `bytes` written to `target` as described above. False and a sentence in `error`.
	bool WriteFileAtomically(const std::filesystem::path& target, const std::vector<uint8_t>& bytes, std::string& error);

	// The source read (a share, a USB drive or the console) and written to `target`. False and `error`.
	// `mii`: one of the Wii U's Mii files, and refused when it does not begin as one.
	bool CopySystemFileIn(const std::filesystem::path& source, const std::filesystem::path& target, std::string& error, bool mii = false);

	// The list of targets copied in (one path a line), kept in `manifest`.
	bool WasCopiedIn(const std::filesystem::path& manifest, const std::filesystem::path& target);
	// `target` added to (or taken off) the list. The list is written only when it changes, and removed when
	// it becomes empty. False when it could not be written.
	bool RecordCopiedIn(const std::filesystem::path& manifest, const std::filesystem::path& target, bool copiedIn);
}
