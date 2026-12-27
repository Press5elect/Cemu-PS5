// SPDX-License-Identifier: MPL-2.0
// From CemuExtend (https://github.com/CemuExtend/CemuExtend, commit 4792e9f), Copyright (C) its contributors. Changed for Cemu-PS5: the wire definitions are Cex2Wire.h.

#include "Common/precompiled.h"

#include "Cafe/OS/libs/cemuextend/Cex2Storage.h"

#ifndef CEMU_CEX2_TESTING
#include "config/ActiveSettings.h"
#endif

#include <openssl/sha.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <filesystem>
#include <limits>
#include <map>
#include <mutex>
#include <optional>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>


namespace cemuextend_hle
{
	namespace
	{

		namespace fs = std::filesystem;
		using namespace cemuextend::wire;

		constexpr std::uint64_t kNamespaceBytes = 64ULL * 1024ULL * 1024ULL;
		constexpr std::uint64_t kMaximumFileBytes = 16ULL * 1024ULL * 1024ULL;
		constexpr std::uint32_t kMaximumFiles = 4096;
		constexpr std::size_t kMaximumConfigEntries = 1024;
		constexpr std::size_t kMaximumConfigBytes = 1024 * 1024;
		constexpr std::size_t kMaximumValueBytes = 64 * 1024;
		constexpr std::size_t kMaximumPageEntries = 128;

		std::mutex s_storageMutex;

		std::string Hex(std::span<const unsigned char> bytes)
		{
			constexpr char digits[] = "0123456789abcdef";
			std::string result(bytes.size() * 2, '0');
			for (std::size_t i = 0; i < bytes.size(); ++i)
			{
				result[i * 2] = digits[bytes[i] >> 4];
				result[i * 2 + 1] = digits[bytes[i] & 15];
			}
			return result;
		}

		std::string PrincipalHash(std::string_view principal)
		{
			std::array<unsigned char, SHA256_DIGEST_LENGTH> digest{};
			SHA256(reinterpret_cast<const unsigned char*>(principal.data()), principal.size(), digest.data());
			return Hex(digest);
		}

		fs::path NamespaceRoot(std::uint64_t titleId, std::string_view principal, std::string_view kind)
		{
#ifdef CEMU_CEX2_TESTING
			auto root = Cex2Storage::TestingRoot();
#else
			auto root = ActiveSettings::GetUserDataPath("cemuextend/abi2");
#endif
			return root / kind / fmt::format("{:016x}", titleId) / PrincipalHash(principal);
		}

		bool IsValidUtf8(std::string_view text)
		{
			for (std::size_t index = 0; index < text.size();)
			{
				const auto lead = static_cast<std::uint8_t>(text[index]);
				if (lead < 0x80)
				{
					++index;
					continue;
				}
				const std::size_t count = (lead & 0xe0) == 0xc0 ? 1 : (lead & 0xf0) == 0xe0 ? 2
																  : (lead & 0xf8) == 0xf0	? 3
																							: 0;
				if (!count || index + count >= text.size())
					return false;
				std::uint32_t cp = lead & (0x7fU >> count);
				for (std::size_t offset = 1; offset <= count; ++offset)
				{
					const auto next = static_cast<std::uint8_t>(text[index + offset]);
					if ((next & 0xc0) != 0x80)
						return false;
					cp = (cp << 6) | (next & 0x3f);
				}
				if ((count == 1 && cp < 0x80) || (count == 2 && cp < 0x800) ||
					(count == 3 && cp < 0x10000) || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff))
					return false;
				index += count + 1;
			}
			return true;
		}

		std::optional<std::vector<std::string>> SplitPath(std::string_view path, bool allowRoot)
		{
			if (!IsValidUtf8(path) || path.find('\0') != std::string_view::npos || path.starts_with('/'))
				return std::nullopt;
			if (allowRoot && (path.empty() || path == "."))
				return std::vector<std::string>{};
			if (path.empty())
				return std::nullopt;
			std::vector<std::string> result;
			for (std::size_t begin = 0; begin <= path.size();)
			{
				const auto end = path.find('/', begin);
				const auto part = path.substr(begin, end == std::string_view::npos ? path.size() - begin : end - begin);
				if (part.empty() || part == "." || part == ".." || part.size() > 255)
					return std::nullopt;
				result.emplace_back(part);
				if (end == std::string_view::npos)
					break;
				begin = end + 1;
			}
			return result;
		}

		// A mod's own folder, by plain paths: the names in them are checked by SplitPath, and nothing here makes a link
		// that could lead out of it.
		class Fd
		{
		  public:
			explicit Fd(int value) : m_value(value) {}
			~Fd()
			{
				if (m_value >= 0)
					::close(m_value);
			}
			Fd(const Fd&) = delete;
			Fd& operator=(const Fd&) = delete;
			[[nodiscard]] int get() const { return m_value; }
			explicit operator bool() const { return m_value >= 0; }

		  private:
			int m_value{-1};
		};

		Status ErrnoStatus(int value)
		{
			if (value == ENOENT)
				return Status::NotFound;
			if (value == EEXIST || value == ENOTEMPTY)
				return Status::Busy;
			if (value == ELOOP || value == ENOTDIR || value == EPERM || value == EACCES)
				return Status::PermissionDenied;
			return Status::IoError;
		}

		bool ReadAll(int file, std::byte* out, std::size_t size, std::uint64_t offset)
		{
			while (size > 0)
			{
				const auto count = ::pread(file, out, size, static_cast<off_t>(offset));
				if (count <= 0)
					return false;
				out += count;
				offset += static_cast<std::uint64_t>(count);
				size -= static_cast<std::size_t>(count);
			}
			return true;
		}

		bool WriteAll(int file, std::span<const std::byte> data, std::uint64_t offset)
		{
			while (!data.empty())
			{
				const auto count = ::pwrite(file, data.data(), data.size(), static_cast<off_t>(offset));
				if (count <= 0)
					return false;
				offset += static_cast<std::uint64_t>(count);
				data = data.subspan(static_cast<std::size_t>(count));
			}
			return true;
		}

		struct Usage
		{
			std::uint64_t bytes{};
			std::uint32_t files{};
		};

		bool Measure(const fs::path& folder, Usage& usage, int depth = 0)
		{
			std::error_code error;
			if (depth > 32)
				return false;
			for (fs::directory_iterator item(folder, error), end; !error && item != end; item.increment(error))
			{
				if (item->is_symlink(error))
					return false;
				if (item->is_directory(error))
				{
					if (!Measure(item->path(), usage, depth + 1))
						return false;
					continue;
				}
				usage.bytes += item->file_size(error);
				++usage.files;
				if (error)
					return false;
			}
			return !error;
		}

		bool ValidConfigValue(ValueType type, std::span<const std::byte> value)
		{
			if (value.size() > kMaximumValueBytes)
				return false;
			switch (type)
			{
			case ValueType::Boolean:
				return value.size() == 1 && std::to_integer<unsigned>(value[0]) <= 1;
			case ValueType::SignedInteger:
			case ValueType::UnsignedInteger:
			case ValueType::Float:
				return value.size() == 8;
			case ValueType::String:
				return IsValidUtf8({reinterpret_cast<const char*>(value.data()), value.size()});
			case ValueType::Bytes:
				return true;
			default:
				return false;
			}
		}

		using ConfigMap = std::map<std::string, std::pair<ValueType, std::vector<std::byte>>>;
		using ConfigCacheKey = std::pair<std::uint64_t, std::string>;
		constexpr std::size_t kMaximumCachedNamespaces = 64;
		std::map<ConfigCacheKey, ConfigMap> s_configCache;

		std::array<unsigned char, SHA256_DIGEST_LENGTH> Digest(std::span<const std::byte> bytes)
		{
			std::array<unsigned char, SHA256_DIGEST_LENGTH> result{};
			SHA256(reinterpret_cast<const unsigned char*>(bytes.data()), bytes.size(), result.data());
			return result;
		}

		Cex2StorageResult LoadConfig(const fs::path& root, ConfigMap& values)
		{
			std::vector<std::byte> bytes;
			{
				const Fd input(::open((root / "config.cxc2").c_str(), O_RDONLY | O_CLOEXEC));
				if (!input)
					return errno == ENOENT ? Cex2StorageResult{Status::Ok} : Cex2StorageResult{Status::IoError};
				struct stat stat{};
				if (::fstat(input.get(), &stat) != 0 || !S_ISREG(stat.st_mode) || stat.st_size < 0 ||
					static_cast<std::uint64_t>(stat.st_size) > kMaximumConfigBytes + 48)
					return {Status::IoError};
				bytes.resize(static_cast<std::size_t>(stat.st_size));
				if (!ReadAll(input.get(), bytes.data(), bytes.size(), 0))
					return {Status::IoError};
			}
			if (bytes.size() < 48 || std::memcmp(bytes.data(), "CEX2CFG\0", 8) != 0)
				return {Status::IoError};
			Decoder header({bytes.data() + 8, 8});
			std::uint16_t version{}, endian{};
			std::uint32_t size{};
			if (!header.U16(version) || !header.U16(endian) || !header.U32(size) || version != 1 || endian != 0x4245 ||
				size != bytes.size() - 48)
				return {Status::IoError};
			const auto digest = Digest({bytes.data() + 48, size});
			if (std::memcmp(digest.data(), bytes.data() + 16, digest.size()) != 0)
				return {Status::IoError};
			Decoder decoder({bytes.data() + 48, size});
			std::uint32_t count{};
			if (!decoder.U32(count) || count > kMaximumConfigEntries)
				return {Status::IoError};
			std::size_t total{};
			for (std::uint32_t i = 0; i < count; ++i)
			{
				std::string key;
				std::uint8_t type{};
				std::uint32_t valueSize{};
				std::span<const std::byte> value;
				if (!decoder.String(key) || !decoder.U8(type) || !decoder.U32(valueSize) || !decoder.Bytes(valueSize, value) ||
					key.empty() || key.size() > 256 || !IsValidUtf8(key) || values.contains(key) ||
					!ValidConfigValue(static_cast<ValueType>(type), value))
					return {Status::IoError};
				total += key.size() + value.size();
				if (total > kMaximumConfigBytes)
					return {Status::IoError};
				values.emplace(std::move(key), std::pair{static_cast<ValueType>(type), std::vector<std::byte>(value.begin(), value.end())});
			}
			return decoder.remaining() ? Cex2StorageResult{Status::IoError} : Cex2StorageResult{Status::Ok};
		}

		Cex2StorageResult SaveConfig(const fs::path& root, const ConfigMap& values)
		{
			Encoder payload;
			payload.U32(static_cast<std::uint32_t>(values.size()));
			for (const auto& [key, typed] : values)
			{
				payload.String(key);
				payload.U8(static_cast<std::uint8_t>(typed.first));
				payload.U32(static_cast<std::uint32_t>(typed.second.size()));
				payload.Bytes(typed.second);
			}
			Encoder file;
			file.Bytes({reinterpret_cast<const std::byte*>("CEX2CFG\0"), 8});
			file.U16(1);
			file.U16(0x4245);
			file.U32(static_cast<std::uint32_t>(payload.data().size()));
			const auto digest = Digest(payload.data());
			file.Bytes({reinterpret_cast<const std::byte*>(digest.data()), digest.size()});
			file.Bytes(payload.data());
			std::error_code error;
			fs::create_directories(root, error);
			if (error)
				return {Status::IoError};
			const auto path = root / "config.cxc2", temporary = root / "config.tmp"; // s_storageMutex: one at a time
			{
				const Fd output(::open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600));
				if (!output || !WriteAll(output.get(), file.data(), 0) || ::fsync(output.get()) != 0)
				{
					fs::remove(temporary, error);
					return {Status::IoError};
				}
			}
			fs::rename(temporary, path, error);
			if (error)
				return {Status::IoError};
			return {Status::Ok};
		}

		Cex2StorageResult Config(std::uint64_t title, std::string_view principal, std::uint16_t operation,
								 std::span<const std::byte> payload)
		{
			Decoder decoder(payload);
			std::string key;
			if (!decoder.String(key) || key.size() > 256 || !IsValidUtf8(key) ||
				(key.empty() && operation != static_cast<std::uint16_t>(ConfigurationOperation::List)))
				return {Status::InvalidArgument};
			const auto root = NamespaceRoot(title, principal, "config");
			const ConfigCacheKey cacheKey{title, PrincipalHash(principal)};
			auto cached = s_configCache.find(cacheKey);
			if (cached == s_configCache.end())
			{
				ConfigMap values;
				if (auto loaded = LoadConfig(root, values); loaded.status != Status::Ok)
					return loaded;
				if (s_configCache.size() >= kMaximumCachedNamespaces)
					s_configCache.erase(s_configCache.begin());
				cached = s_configCache.emplace(cacheKey, std::move(values)).first;
			}
			auto& values = cached->second;
			if (operation == static_cast<std::uint16_t>(ConfigurationOperation::Get))
			{
				if (decoder.remaining())
					return {Status::InvalidArgument};
				const auto found = values.find(key);
				if (found == values.end())
					return {Status::NotFound};
				Encoder out;
				out.U8(static_cast<std::uint8_t>(found->second.first));
				out.U32(found->second.second.size());
				out.Bytes(found->second.second);
				return {Status::Ok, out.Take()};
			}
			if (operation == static_cast<std::uint16_t>(ConfigurationOperation::Set))
			{
				std::uint8_t type{};
				std::uint32_t size{};
				std::span<const std::byte> value;
				if (!decoder.U8(type) || !decoder.U32(size) || !decoder.Bytes(size, value) || decoder.remaining() ||
					!ValidConfigValue(static_cast<ValueType>(type), value))
					return {Status::InvalidArgument};
				if (!values.contains(key) && values.size() >= kMaximumConfigEntries)
					return {Status::TooLarge};
				std::size_t total = key.size() + value.size();
				for (const auto& [other, item] : values)
					if (other != key)
						total += other.size() + item.second.size();
				if (total > kMaximumConfigBytes)
					return {Status::TooLarge};
				const auto existing = values.find(key);
				const bool replacing = existing != values.end();
				std::optional<std::pair<ValueType, std::vector<std::byte>>> previous;
				if (replacing)
					previous = existing->second;
				values[key] = {static_cast<ValueType>(type), {value.begin(), value.end()}};
				auto saved = SaveConfig(root, values);
				if (saved.status != Status::Ok)
				{
					if (previous)
						values[key] = std::move(*previous);
					else
						values.erase(key);
				}
				return saved;
			}
			if (operation == static_cast<std::uint16_t>(ConfigurationOperation::Delete))
			{
				if (decoder.remaining())
					return {Status::InvalidArgument};
				auto removed = values.extract(key);
				if (removed.empty())
					return {Status::NotFound};
				auto saved = SaveConfig(root, values);
				if (saved.status != Status::Ok)
					values.insert(std::move(removed));
				return saved;
			}
			if (operation != static_cast<std::uint16_t>(ConfigurationOperation::List))
				return {Status::NotSupported};
			std::uint16_t maximum{};
			std::uint32_t tokenSize{};
			std::span<const std::byte> token;
			if (!decoder.U16(maximum) || !decoder.U32(tokenSize) || !decoder.Bytes(tokenSize, token) || decoder.remaining() ||
				maximum == 0 || maximum > kMaximumPageEntries || tokenSize > 256)
				return {Status::InvalidArgument};
			const std::string after(reinterpret_cast<const char*>(token.data()), token.size());
			Encoder out;
			std::vector<ConfigMap::const_iterator> page;
			for (auto it = after.empty() ? values.lower_bound(key) : values.upper_bound(after); it != values.end() && it->first.starts_with(key); ++it)
			{
				if (page.size() == maximum)
					break;
				page.push_back(it);
			}
			bool truncated = false;
			if (!page.empty())
			{
				auto next = std::next(page.back());
				truncated = next != values.end() && next->first.starts_with(key);
			}
			out.U32(page.size());
			for (auto it : page)
			{
				out.String(it->first);
				out.U8(static_cast<std::uint8_t>(it->second.first));
			}
			out.U8(truncated);
			const auto nextToken = truncated ? page.back()->first : std::string{};
			out.U32(nextToken.size());
			out.Bytes({reinterpret_cast<const std::byte*>(nextToken.data()), nextToken.size()});
			return {Status::Ok, out.Take()};
		}

		Cex2StorageResult File(std::uint64_t title, std::string_view principal, std::uint16_t operation,
							   std::span<const std::byte> payload)
		{
			Decoder decoder(payload);
			std::string pathText;
			if (!decoder.String(pathText))
				return {Status::InvalidArgument};
			const auto what = static_cast<FileOperation>(operation);
			const auto parts = SplitPath(pathText, what == FileOperation::List);
			if (!parts)
				return {Status::PermissionDenied};
			const fs::path root = NamespaceRoot(title, principal, "files");
			std::error_code error;
			fs::create_directories(root, error);
			if (error)
				return {Status::IoError};
			const auto place = [&root](const std::vector<std::string>& names) {
				fs::path path = root;
				for (const auto& name : names)
					path /= name;
				return path;
			};
			const fs::path path = place(*parts);
			switch (what)
			{
			case FileOperation::Mkdir:
				if (decoder.remaining())
					return {Status::InvalidArgument};
				fs::create_directories(path, error);
				return {error ? ErrnoStatus(error.value()) : Status::Ok};
			case FileOperation::Stat:
			{
				if (decoder.remaining())
					return {Status::InvalidArgument};
				struct stat stat{};
				if (::stat(path.c_str(), &stat) != 0)
					return {ErrnoStatus(errno)};
				if (!S_ISREG(stat.st_mode) && !S_ISDIR(stat.st_mode))
					return {Status::PermissionDenied};
				FileStatPayload out{};
				out.size = S_ISREG(stat.st_mode) ? static_cast<std::uint64_t>(stat.st_size) : 0;
				const auto modified = stat.st_mtim;
				if (modified.tv_sec >= 0 && static_cast<std::uint64_t>(modified.tv_sec) < std::numeric_limits<std::uint64_t>::max() / 1'000'000'000ULL)
					out.modifiedNanoseconds = static_cast<std::uint64_t>(modified.tv_sec) * 1'000'000'000ULL + static_cast<std::uint64_t>(modified.tv_nsec);
				out.mode = S_ISDIR(stat.st_mode) ? 0700 : 0600;
				out.type = S_ISDIR(stat.st_mode) ? 2 : 1;
				const auto* bytes = reinterpret_cast<const std::byte*>(&out);
				return {Status::Ok, {bytes, bytes + sizeof(out)}};
			}
			case FileOperation::List:
			{
				std::uint16_t maximum{};
				std::uint32_t tokenSize{};
				std::span<const std::byte> token;
				if (!decoder.U16(maximum) || !decoder.U32(tokenSize) || !decoder.Bytes(tokenSize, token) || decoder.remaining() || maximum == 0 || maximum > kMaximumPageEntries || tokenSize > 255)
					return {Status::InvalidArgument};
				struct Entry
				{
					std::string name;
					std::uint8_t type;
					std::uint64_t size;
				};
				std::vector<Entry> entries;
				for (fs::directory_iterator item(path, error), end; !error && item != end; item.increment(error))
				{
					const bool folder = item->is_directory(error);
					entries.push_back({item->path().filename().string(), folder ? std::uint8_t{2} : std::uint8_t{1}, folder ? 0 : static_cast<std::uint64_t>(item->file_size(error))});
					if (error)
						return {Status::IoError};
				}
				if (error)
					return {ErrnoStatus(error.value())};
				std::ranges::sort(entries, {}, &Entry::name);
				const std::string after(reinterpret_cast<const char*>(token.data()), token.size());
				auto begin = std::ranges::upper_bound(entries, after, {}, &Entry::name);
				const auto count = std::min<std::size_t>(maximum, entries.end() - begin);
				const bool truncated = count < static_cast<std::size_t>(entries.end() - begin);
				Encoder out;
				out.U32(static_cast<std::uint32_t>(count));
				for (auto it = begin; it != begin + count; ++it)
				{
					out.String(it->name);
					out.U8(it->type);
					out.U64(it->size);
				}
				out.U8(truncated);
				const auto next = truncated ? (begin + count - 1)->name : std::string{};
				out.U32(static_cast<std::uint32_t>(next.size()));
				out.Bytes({reinterpret_cast<const std::byte*>(next.data()), next.size()});
				return {Status::Ok, out.Take()};
			}
			case FileOperation::Read:
			{
				std::uint64_t offset{};
				std::uint32_t size{};
				if (!decoder.U64(offset) || !decoder.U32(size) || decoder.remaining() || size > kMaximumValueBytes || offset > kMaximumFileBytes)
					return {Status::InvalidArgument};
				const Fd file(::open(path.c_str(), O_RDONLY | O_CLOEXEC));
				if (!file)
					return {ErrnoStatus(errno)};
				struct stat stat{};
				if (::fstat(file.get(), &stat) != 0 || !S_ISREG(stat.st_mode))
					return {Status::PermissionDenied};
				if (offset > static_cast<std::uint64_t>(stat.st_size))
					return {Status::InvalidArgument};
				std::vector<std::byte> out(std::min<std::uint64_t>(size, static_cast<std::uint64_t>(stat.st_size) - offset));
				if (!ReadAll(file.get(), out.data(), out.size(), offset))
					return {Status::IoError};
				return {Status::Ok, std::move(out)};
			}
			case FileOperation::Write:
			{
				std::uint64_t offset{};
				if (!decoder.U64(offset) || decoder.remaining() > kMaximumValueBytes || offset > kMaximumFileBytes || decoder.remaining() > kMaximumFileBytes - offset)
					return {Status::InvalidArgument};
				std::span<const std::byte> data;
				decoder.Bytes(decoder.remaining(), data);
				fs::create_directories(path.parent_path(), error);
				Usage usage{};
				if (error || !Measure(root, usage))
					return {Status::IoError};
				struct stat before{};
				const bool exists = ::stat(path.c_str(), &before) == 0;
				if (exists && !S_ISREG(before.st_mode))
					return {Status::PermissionDenied};
				const std::uint64_t oldSize = exists ? static_cast<std::uint64_t>(before.st_size) : 0;
				const auto newSize = std::max<std::uint64_t>(oldSize, offset + data.size());
				if (offset > oldSize)
					return {Status::InvalidArgument};
				if (oldSize > usage.bytes)
					return {Status::IoError};
				if ((!exists && usage.files >= kMaximumFiles) || newSize > kMaximumFileBytes ||
					usage.bytes - oldSize > kNamespaceBytes - newSize)
					return {Status::TooLarge};
				const Fd file(::open(path.c_str(), O_WRONLY | O_CREAT | O_CLOEXEC, 0600));
				if (!file)
					return {ErrnoStatus(errno)};
				return {WriteAll(file.get(), data, offset) ? Status::Ok : Status::IoError};
			}
			case FileOperation::Remove:
				if (decoder.remaining())
					return {Status::InvalidArgument};
				if (!fs::remove(path, error)) // a folder only when it is empty
					return {error ? ErrnoStatus(error.value()) : Status::NotFound};
				return {Status::Ok};
			case FileOperation::Rename:
			{
				std::string destinationText;
				if (!decoder.String(destinationText) || decoder.remaining())
					return {Status::InvalidArgument};
				const auto destination = SplitPath(destinationText, false);
				if (!destination)
					return {Status::PermissionDenied};
				const fs::path to = place(*destination);
				fs::create_directories(to.parent_path(), error);
				if (error)
					return {ErrnoStatus(error.value())};
				// File rename is the commit step for guest-side atomic writes. Match
				// normal rename semantics and replace an existing destination so a
				// temporary file can update a previously saved configuration.
				fs::rename(path, to, error);
				return {error ? ErrnoStatus(error.value()) : Status::Ok};
			}
			}
			return {Status::NotSupported};
		}

	} // namespace

#ifdef CEMU_CEX2_TESTING
	fs::path Cex2Storage::TestingRoot()
	{
		return fs::temp_directory_path() / fmt::format("cemuextend-cex2-tests-{}", static_cast<std::uint64_t>(::getpid()));
	}
#endif

	Cex2StorageResult Cex2Storage::Dispatch(std::uint64_t titleId, std::string_view principal,
											ServiceId service, std::uint16_t operation, std::span<const std::byte> payload)
	{
		std::lock_guard lock(s_storageMutex);
		if (service == ServiceId::Configuration)
			return Config(titleId, principal, operation, payload);
		if (service == ServiceId::File)
			return File(titleId, principal, operation, payload);
		return {Status::NotSupported};
	}

	void Cex2Storage::Forget()
	{
		std::lock_guard lock(s_storageMutex);
		s_configCache.clear();
	}

} // namespace cemuextend_hle
