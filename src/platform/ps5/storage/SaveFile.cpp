// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a save put in place only when it reached the disk whole. See SaveFile.h.

#include "storage/SaveFile.h"

#include <cerrno>
#include <cstring>
#include <string>

#include <unistd.h>

#ifndef CEMU_PS5_HOST_TEST
#include "diag/bootlog.h"
#define SAVE_LOG(...) ps5::bootlog::Line(__VA_ARGS__)
#else
#define SAVE_LOG(...) (std::fprintf(stdout, __VA_ARGS__), std::fputc('\n', stdout))
#endif

namespace ps5::storage
{
	bool FinishSave(std::FILE* file, bool written, const char* temporary, const char* target)
	{
		if (!file || !temporary || !target)
		{
			if (file)
				std::fclose(file);
			return false;
		}
		const char* step = !written ? "the writer" : nullptr;
		int error = 0;
		if (!step && std::ferror(file))
			step = "a write";
		if (!step && std::fflush(file) != 0)
			step = "fflush", error = errno;
		if (!step && fsync(fileno(file)) != 0)
			step = "fsync", error = errno;
		if (std::fclose(file) != 0 && !step)
			step = "fclose", error = errno;
		if (step)
		{
			std::remove(temporary);
			SAVE_LOG("storage: %s NOT saved (%s failed%s%s); the file there is kept", target, step, error ? ": " : "",
					 error ? std::strerror(error) : "");
			return false;
		}
		// The file replaced is kept as <target>.bak: XMLConfig reads it when the file cannot be read.
		const std::string backup = std::string(target) + ".bak";
		const bool kept = std::rename(target, backup.c_str()) == 0;
		if (std::rename(temporary, target) != 0)
		{
			error = errno;
			if (kept)
				std::rename(backup.c_str(), target);
			std::remove(temporary);
			SAVE_LOG("storage: %s NOT saved (rename failed: %s); the file there is kept", target, std::strerror(error));
			return false;
		}
		return true;
	}
}

bool CemuPS5_FinishSave(std::FILE* file, bool written, const char* temporary, const char* target)
{
	return ps5::storage::FinishSave(file, written, temporary, target);
}
