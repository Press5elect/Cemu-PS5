// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the files of the save states. See StateFiles.h.
#include "Cafe/SaveState/StateFiles.h"

#include "Common/FileStream.h"
#include "platform/ps5/vfs/CemuVfs.h"
#include "platform/ps5/vfs/ps5_vfs.h"
#include "util/helpers/helpers.h"

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace SaveState::files
{
	bool List(const fs::path& folder, std::vector<Entry>& out)
	{
		std::vector<ps5::vfs::Entry> entries;
		std::error_code ec;
		if (!ps5::vfs::ListFolder(folder, entries, ec))
			return false;
		for (ps5::vfs::Entry& entry : entries)
			out.push_back({std::move(entry.name), entry.isDirectory, entry.size});
		return true;
	}

	bool MakeFolders(const fs::path& folder)
	{
		if (ps5::vfs::IsVirtual(folder))
			return ps5vfs_make_folders(_pathToUtf8(folder).c_str()) == 0;
		std::error_code ec;
		fs::create_directories(folder, ec);
		return fs::is_directory(folder, ec);
	}

	bool Remove(const fs::path& path, bool folder)
	{
		if (ps5::vfs::IsVirtual(path))
			return ps5vfs_remove(_pathToUtf8(path).c_str(), folder ? 1 : 0) == 0;
		std::error_code ec;
		return fs::remove(path, ec) && !ec;
	}

	static bool WriteBeside(const Storage& storage, const std::string& path, uint64 size, const Source& source)
	{
		const int file = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0666);
		if (file < 0)
			return false;
		// in large steps: each is a request of its own to the write helper
		std::vector<uint8> step(std::min<uint64>(size, 8 * 1024 * 1024));
		bool right = true;
		for (uint64 offset = 0; right && offset < size;)
		{
			const size_t length = std::min<uint64>(step.size(), size - offset);
			right = source(step.data(), length, offset) && (storage.write ? storage.write(path.c_str(), file, offset, step.data(), length)
																		  : pwrite(file, step.data(), length, static_cast<off_t>(offset)) == static_cast<ssize_t>(length));
			offset += length;
		}
		return (close(file) == 0) && right;
	}

	bool Write(const Storage& storage, const fs::path& path, uint64 size, const Source& source)
	{
		if (ps5::vfs::IsVirtual(path)) // it writes beside the place itself, and puts nothing there after an error
		{
			const auto piece = [&](void* buffer, uint32_t length, uint64_t offset) -> int64_t {
				if (source(buffer, length, offset))
					return length;
				errno = EIO;
				return -1;
			};
			uint64_t written = 0;
			bool folder = false;
			return ps5vfs_store_from(_pathToUtf8(path).c_str(), size, piece) == 0 && ps5::vfs::Stat(path, &folder, &written) && !folder && written == size;
		}
		fs::path temporary = path;
		temporary += ".new";
		std::error_code ec;
		bool written = WriteBeside(storage, _pathToUtf8(temporary), size, source) && fs::file_size(temporary, ec) == size && !ec;
		if (written && storage.replace)
			written = storage.replace(temporary, path);
		else if (written)
		{
			written = ps5::vfs::ReplaceFile(temporary, path, ec);
		}
		if (!written)
			fs::remove(temporary, ec);
		return written;
	}

	bool WriteStart(const fs::path& path, std::span<const uint8> start)
	{
		auto data = FileStream::LoadIntoMemory(path);
		if (!data)
			return false;
		data->resize(std::max(data->size(), start.size()));
		std::ranges::copy(start, data->begin());
		const std::span<const uint8> whole(*data);
		return Write({}, path, {&whole, 1});
	}

	bool Write(const Storage& storage, const fs::path& path, std::span<const std::span<const uint8>> pieces)
	{
		std::vector<uint64> ends;
		uint64 size = 0;
		for (const auto& piece : pieces)
			ends.push_back(size += piece.size());
		return Write(storage, path, size, [&](void* to, size_t length, uint64 offset) {
			if (offset > size || length > size - offset)
				return false;
			uint8* out = static_cast<uint8*>(to);
			for (size_t n = std::ranges::upper_bound(ends, offset) - ends.begin(); length != 0; n++)
			{
				const uint64 from = offset - (ends[n] - pieces[n].size());
				const size_t part = std::min<uint64>(length, pieces[n].size() - from);
				memcpy(out, pieces[n].data() + from, part);
				out += part;
				offset += part;
				length -= part;
			}
			return true;
		});
	}
}
