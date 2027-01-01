// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - what online play needs. See OnlineFiles.h.
#include "frontend/OnlineFiles.h"

#include "diag/bootlog.h"
#include "frontend/AccountServices.h" // KeepAccountFile
#include "frontend/CemuLibrary.h" // AccountsLock, AccountsChanged
#include "frontend/OnlineSignIn.h" // SignInRunning
#include "frontend/SystemFileCopy.h"
#include "vfs/CemuVfs.h"

#include "Cafe/Account/Account.h"
#include "Cafe/CafeSystem.h"
#include "Cafe/IOSU/legacy/iosu_crypto.h"
#include "Cemu/napi/napi.h"
#include "config/ActiveSettings.h"
#include "config/CemuConfig.h"
#include "config/NetworkSettings.h"

#include <boost/nowide/convert.hpp>

#include <algorithm>
#include <deque>
#include <map>
#include <set>

namespace ps5::frontend
{
	namespace
	{
		constexpr const char* kCertificateFolder = "sys/title/0005001b/10054000/content";
		constexpr size_t kOtpSize = 1024, kSeepromSize = 512;
		constexpr size_t kMaxFolders = 20'000; // a whole MLC on a slow share ends somewhere too

		std::string Lower(std::string text)
		{
			std::ranges::transform(text, text.begin(), [](unsigned char c) { return static_cast<char>(c < 0x80 ? std::tolower(c) : c); });
			return text;
		}

		bool IsTitleHalf(const std::string& name) { return name.size() == 8 && std::ranges::all_of(name, [](unsigned char c) { return std::isxdigit(c); }); }

		// A whole dump of a Wii U is searched too: its games, and what no wanted file is in, are passed over
		bool WorthLooking(const std::string& parent, const std::string& name)
		{
			if (parent == "title" && IsTitleHalf(name))
				return name == "0005001b";
			if (parent == "0005001b" && IsTitleHalf(name))
				return name == "10054000";
			if (parent == "save" && IsTitleHalf(name))
				return false; // save/system/act stays
			return name != "code" && name != "meta" && name != "graphicpacks" && name != "shadercache";
		}

		std::string Value(const std::vector<uint8_t>& account, std::string_view key)
		{
			const std::string_view text(reinterpret_cast<const char*>(account.data()), account.size());
			for (size_t at = 0; at < text.size();)
			{
				const size_t end = std::min(text.find('\n', at), text.size());
				std::string_view line = text.substr(at, end - at);
				if (!line.empty() && line.back() == '\r')
					line.remove_suffix(1);
				if (line.size() > key.size() && line.starts_with(key) && line[key.size()] == '=')
					return std::string(line.substr(key.size() + 1));
				at = end + 1;
			}
			return {};
		}

		// As Account::GetOnlineAccountError has it
		bool Linked(const std::vector<uint8_t>& account)
		{
			const auto set = [&](std::string_view key) { return Value(account, key).find_first_not_of('0') != std::string::npos; };
			return !Value(account, "AccountId").empty() && set("IsPasswordCacheEnabled") && set("AccountPasswordCache") && set("PrincipalId");
		}

		const char* AccountProblem(OnlineAccountError error)
		{
			switch (error)
			{
			case OnlineAccountError::kNoAccountId: return "Not signed in. Choose Pretendo Network ID below.";
			case OnlineAccountError::kNoPasswordCached:
			case OnlineAccountError::kPasswordCacheEmpty: return "The account.dat of your Wii U holds no saved password. Sign in with Pretendo Network ID below.";
			case OnlineAccountError::kNoPrincipalId: return "The account.dat of your Wii U has no PrincipalId. Sign in with Pretendo Network ID below.";
			default: return "";
			}
		}
	}

	std::vector<std::string> OnlineCertificateNames()
	{
		std::vector<std::string> names;
		for (const wchar_t* name : iosuCrypt_getCertificateNames())
			names.push_back(boost::nowide::narrow(name));
		for (const wchar_t* name : iosuCrypt_getCertificateKeys())
			names.push_back(boost::nowide::narrow(name));
		std::ranges::sort(names); // two certificates stand in Cemu's list twice
		names.erase(std::unique(names.begin(), names.end()), names.end());
		return names;
	}

	bool FindOnlineFiles(const fs::path& folder, const std::vector<std::string>& certificateNames, const std::atomic<bool>& cancelled, OnlineFilesFound& found)
	{
		std::map<std::string, std::string> wanted; // by the file's name alone; no two are the same
		for (const std::string& name : certificateNames)
			wanted[Lower(name.substr(name.find('/') + 1))] = name;
		struct Folder
		{
			fs::path path;
			std::string name; // lower case
			int depth;
		};
		// the nearest folders first: what the player put at the top counts before a copy further down
		std::deque<Folder> folders{{folder, Lower(_pathToUtf8(folder.filename())), 0}};
		size_t looked = 0;
		bool any = false;
		while (!folders.empty())
		{
			if (cancelled.load())
				return false;
			if (++looked > kMaxFolders)
			{
				found.tooLarge = true;
				break;
			}
			const Folder now = std::move(folders.front());
			folders.pop_front();
			std::vector<ps5::vfs::Entry> entries;
			std::error_code ec;
			if (!ps5::vfs::ListFolder(now.path, entries, ec))
				continue;
			any = true;
			ps5::vfs::SortByName(entries);
			for (const ps5::vfs::Entry& e : entries)
			{
				const std::string name = Lower(e.name);
				if (name.starts_with('.'))
					continue;
				if (e.isDirectory)
				{
					if (now.depth < 12 && WorthLooking(now.name, name))
						folders.push_back({e.path, name, now.depth + 1});
					continue;
				}
				std::vector<uint8_t> bytes;
				if (name == "otp.bin" && found.otp.empty())
				{
					if (e.size == kOtpSize && ps5::vfs::ReadWholeFile(e.path, bytes, kOtpSize) && bytes.size() == kOtpSize)
						found.otp = std::move(bytes);
					else
						found.wrongOtp = true;
				}
				else if (name == "seeprom.bin" && found.seeprom.empty())
				{
					if (e.size == kSeepromSize && ps5::vfs::ReadWholeFile(e.path, bytes, kSeepromSize) && bytes.size() == kSeepromSize)
						found.seeprom = std::move(bytes);
					else
						found.wrongSeeprom = true;
				}
				else if (name == "account.dat")
				{
					if (!ps5::vfs::ReadWholeFile(e.path, bytes, 64 * 1024) || bytes.empty())
						continue;
					if (Linked(bytes))
						found.accounts.push_back(std::move(bytes));
					else
						found.unlinkedAccount = true;
				}
				else if (const auto it = wanted.find(name); it != wanted.end())
				{
					// The largest is about 2 KiB. Cemu reads a key into 4 KiB.
					if (e.size == 0 || e.size > 4096 || !ps5::vfs::ReadWholeFile(e.path, bytes, 4096) || bytes.empty())
						continue;
					found.certificates.push_back({it->second, std::move(bytes)});
					wanted.erase(it);
				}
			}
		}
		return any;
	}

	ps5::ui::OnlineRow Online()
	{
		ps5::ui::OnlineRow row;
		std::lock_guard lock(AccountsLock());
		const Account& account = Account::GetCurrentAccount();
		row.service = static_cast<int>(GetConfig().GetAccountNetworkService(account.GetPersistentId()));
		row.customService = NetworkConfig::XMLExists();
		const OnlineValidator check = account.ValidateOnlineFiles();
		using State = OnlineValidator::FileState;
		const size_t wanted = OnlineCertificateNames().size(), missing = std::set<std::wstring>(check.missing_files.begin(), check.missing_files.end()).size();
		const bool files = check.otp == State::Ok && check.seeprom == State::Ok && missing == 0;
		if (files && !ActiveSettings::HasRequiredOnlineFiles())
			RecheckOnlineFiles(); // put in place by FTP since the start
		row.files = files;
		row.accountId = account.GetAccountId();
		row.ready = files && check.valid_account && ActiveSettings::HasRequiredOnlineFiles();
		if (row.ready)
			;
		else if (check.otp == State::Missing && check.seeprom == State::Missing && missing == wanted && !check.valid_account)
			row.problem = "Online play is not set up. It needs files from your own Wii U.";
		else if (check.otp == State::Corrupted)
			row.problem = "otp.bin is invalid: it must be 1024 bytes.";
		else if (check.seeprom == State::Corrupted)
			row.problem = "seeprom.bin is invalid: it must be 512 bytes.";
		else if (check.otp == State::Missing || check.seeprom == State::Missing)
			row.problem = "OTP.bin or SEEPROM.bin is missing.";
		else if (missing == wanted)
			row.problem = "OTP and SEEPROM present but no certificate files were found.";
		else if (missing)
			row.problem = fmt::format("{} of the {} certificate and key files are missing.", missing, wanted);
		else if (!check.valid_account)
			row.problem = AccountProblem(check.account_error);
		else
			row.problem = "The files are there now: they count from the next start of Cemu PS5.";
		row.started = check.otp != State::Missing || check.seeprom != State::Missing || missing != wanted || check.valid_account;
		return row;
	}

	bool SetNetworkService(int service, std::string& error)
	{
		const auto chosen = static_cast<NetworkService>(service);
		if (chosen != NetworkService::Offline)
			if (const ps5::ui::OnlineRow row = Online(); !row.ready)
			{
				error = row.problem;
				return false;
			}
		{
			std::lock_guard lock(AccountsLock());
			GetConfig().SetAccountSelectedService(Account::GetCurrentAccount().GetPersistentId(), chosen);
			GetConfigHandle().Save();
		}
		ps5::bootlog::Line("online: the active account's network service is %s now", chosen == NetworkService::Pretendo ? "Pretendo" : chosen == NetworkService::Custom ? "Custom" : "Offline");
		AccountsChanged();
		return true;
	}

	void RecheckOnlineFiles()
	{
		if (CafeSystem::IsTitleRunning())
			return;
		iosuCrypto_PS5Reload();
		ActiveSettings::Init();
		ps5::bootlog::Line("online: the files of a Wii U are %s", ActiveSettings::HasRequiredOnlineFiles() ? "complete" : "not complete");
	}

	bool TakeOnlineFiles(const OnlineFilesFound& found, const fs::path& copiedInList, std::string& message)
	{
		if (CafeSystem::IsTitleRunning())
		{
			message = "Close the game first.";
			return false;
		}
		if (SignInRunning()) // cancelled, and the server has not answered: its connection uses the certificates
		{
			message = "The sign-in is still ending. Try again in a minute.";
			return false;
		}
		std::vector<std::string> taken;
		std::string error;
		const auto put = [&](const fs::path& target, const std::vector<uint8_t>& bytes, bool restorable) {
			if (!WriteFileAtomically(target, bytes, error))
				return false;
			if (restorable)
				RecordCopiedIn(copiedInList, target, true);
			return true;
		};
		if (!found.otp.empty() && put(ActiveSettings::GetUserDataPath("otp.bin"), found.otp, true))
			taken.emplace_back("otp.bin");
		if (!found.seeprom.empty() && put(ActiveSettings::GetUserDataPath("seeprom.bin"), found.seeprom, true))
			taken.emplace_back("seeprom.bin");
		size_t certificates = 0;
		for (const OnlineFilesFound::Certificate& certificate : found.certificates)
			certificates += put(ActiveSettings::GetMlcPath(fmt::format("{}/{}", kCertificateFolder, certificate.name)), certificate.bytes, false);
		if (certificates)
			taken.push_back(fmt::format("{} certificate files", certificates));

		if (!found.accounts.empty())
		{
			std::lock_guard lock(AccountsLock());
			const uint32_t id = Account::GetCurrentAccount().GetPersistentId();
			// of several, the one with the same number on the Wii U
			const std::vector<uint8_t>* source = &found.accounts.front();
			for (const std::vector<uint8_t>& account : found.accounts)
				if (std::strtoul(Value(account, "PersistentId").c_str(), nullptr, 16) == id)
					source = &account;
			const fs::path target = Account::GetFileName(id);
			fs::path candidate = target;
			candidate += ".import";
			std::error_code ec;
			try
			{
				if (!WriteFileAtomically(candidate, *source, error))
					throw std::runtime_error(error);
				Account account(candidate.generic_wstring()); // Cemu reads it, or it is not taken
				if (!account.IsValidOnlineAccount())
					throw std::runtime_error("it is not linked to an online account");
				// the account as it was, the first time: its name and its Mii are replaced
				KeepAccountFile(id);
				account.PS5SetPersistentId(id);
				if (const std::error_code failed = account.Save())
					throw std::runtime_error(failed.message());
				Account::RefreshAccounts();
				taken.emplace_back("the account");
			}
			catch (const std::exception& e)
			{
				error = "The account.dat could not be used.";
				ps5::bootlog::Line("online: an account.dat was not taken: %s", e.what());
			}
			fs::remove(candidate, ec);
		}
		RecheckOnlineFiles();
		AccountsChanged();

		const ps5::ui::OnlineRow now = Online();
		if (taken.empty())
		{
			message = !error.empty() ? error
					  : found.wrongOtp || found.wrongSeeprom ? "The otp.bin or seeprom.bin there has the wrong size."
					  : found.unlinkedAccount ? "The account.dat there is not linked to an online account, or its password is not saved."
					  : found.tooLarge ? "Nothing was found in the first 20,000 folders. Choose a folder nearer to the files."
									   : "No otp.bin, seeprom.bin, certificates or account.dat in this folder.";
			ps5::bootlog::Line("online: nothing was taken from the chosen folder");
			return false;
		}
		message = "Copied ";
		for (size_t i = 0; i < taken.size(); ++i)
			message += (i == 0 ? "" : i + 1 == taken.size() ? " and " : ", ") + taken[i];
		message += now.ready ? ". Pretendo can be chosen now." : ". " + (error.empty() ? now.problem : error);
		ps5::bootlog::Line("online: taken from the chosen folder: otp.bin %s, seeprom.bin %s, %zu of %zu certificate files, %s", found.otp.empty() ? "no" : "yes",
						   found.seeprom.empty() ? "no" : "yes", certificates, OnlineCertificateNames().size(), taken.back() == "the account" ? "an account" : "no account");
		return true;
	}
}
