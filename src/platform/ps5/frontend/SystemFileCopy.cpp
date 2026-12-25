// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a system file copied in from anywhere (SystemFileCopy.h).
#include "frontend/SystemFileCopy.h"

#include "storage/MiiFiles.h"
#include "vfs/CemuVfs.h"

#include <algorithm>
#include <cstdio>

#include <unistd.h> // fsync

namespace fs = std::filesystem;

namespace ps5::frontend
{
	namespace
	{
		std::vector<std::string> ReadList(const fs::path& manifest)
		{
			std::vector<std::string> lines;
			std::vector<uint8_t> bytes;
			std::error_code ec;
			if (!fs::exists(manifest, ec) || !ps5::vfs::ReadWholeFile(manifest, bytes, 1024 * 1024))
				return lines;
			std::string line;
			for (const uint8_t b : bytes)
			{
				if (b == '\n')
				{
					if (!line.empty() && line[0] != '#')
						lines.push_back(line);
					line.clear();
				}
				else if (b != '\r')
					line.push_back(static_cast<char>(b));
			}
			if (!line.empty() && line[0] != '#')
				lines.push_back(line);
			return lines;
		}
	}

	bool WriteFileAtomically(const fs::path& target, const std::vector<uint8_t>& bytes, std::string& error)
	{
		if (bytes.empty())
		{
			error = "The file is empty, so it was not copied.";
			return false;
		}
		std::error_code ec;
		// write-if-changed
		if (fs::exists(target, ec))
		{
			std::vector<uint8_t> current;
			if (ps5::vfs::ReadWholeFile(target, current, kMaxSystemFile) && current == bytes)
				return true;
		}
		fs::create_directories(target.parent_path(), ec);
		fs::path tmp = target;
		tmp += ".new";
		FILE* f = std::fopen(tmp.string().c_str(), "wb");
		if (!f)
		{
			error = "The file could not be written to the console.";
			return false;
		}
		bool wrote = std::fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
		wrote = std::fflush(f) == 0 && wrote;
		wrote = ::fsync(::fileno(f)) == 0 && wrote;
		wrote = std::fclose(f) == 0 && wrote;
		if (!wrote)
		{
			fs::remove(tmp, ec);
			error = "The file could not be written in full.";
			return false;
		}
		if (!ps5::vfs::ReplaceFile(tmp, target, ec))
		{
			std::error_code ignored;
			fs::remove(tmp, ignored);
			error = "The file could not be put in place.";
			return false;
		}
		return true;
	}

	bool CopySystemFileIn(const fs::path& source, const fs::path& target, std::string& error, bool mii)
	{
		std::vector<uint8_t> bytes;
		if (!ps5::vfs::ReadWholeFile(source, bytes, kMaxSystemFile))
		{
			error = "The file could not be read.";
			return false;
		}
		if (mii && !ps5::mii::IsMiiResource(bytes.data(), bytes.size()))
		{
			error = "This is not one of the Wii U's Mii files.";
			return false;
		}
		return WriteFileAtomically(target, bytes, error);
	}

	bool WasCopiedIn(const fs::path& manifest, const fs::path& target)
	{
		const std::vector<std::string> lines = ReadList(manifest);
		return std::find(lines.begin(), lines.end(), target.string()) != lines.end();
	}

	bool RecordCopiedIn(const fs::path& manifest, const fs::path& target, bool copiedIn)
	{
		std::vector<std::string> lines = ReadList(manifest);
		const auto it = std::find(lines.begin(), lines.end(), target.string());
		if ((it != lines.end()) == copiedIn)
			return true; // as it is already: nothing written
		if (copiedIn)
			lines.push_back(target.string());
		else
			lines.erase(it);
		std::error_code ec;
		if (lines.empty())
		{
			fs::remove(manifest, ec);
			return !ec;
		}
		std::string text = "# Cemu-PS5: the system files Settings > Folders copied in (Restore is offered for these only)\n";
		for (const std::string& line : lines)
			text += line + "\n";
		std::string error;
		return WriteFileAtomically(manifest, std::vector<uint8_t>(text.begin(), text.end()), error);
	}
}
