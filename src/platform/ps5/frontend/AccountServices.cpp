// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Settings > General > Active account with Cemu's accounts. See AccountServices.h.
#include "frontend/AccountServices.h"

#include "diag/bootlog.h"
#include "frontend/CemuLibrary.h" // AccountsLock, AccountsChanged
#include "frontend/LauncherConfig.h"
#include "frontend/OnlineFiles.h" // SetNetworkService
#include "frontend/SystemFileCopy.h" // WriteFileAtomically
#include "vfs/CemuVfs.h"

#include "Cafe/Account/Account.h"
#include "Cemu/ncrypto/ncrypto.h"
#include "config/ActiveSettings.h"
#include "config/CemuConfig.h"
#include "config/NetworkSettings.h"

#include <boost/nowide/convert.hpp>

namespace ps5::frontend
{
	namespace
	{
		using ps5::ui::AccountRow;

		// Whether the account's file may be written: it is not there, or Cemu reads it.
		bool Writable(uint32_t id)
		{
			const fs::path file = Account::GetFileName(id);
			std::error_code ec;
			if (!fs::exists(file, ec) && !ec)
				return true;
			try
			{
				Account account(file.generic_wstring());
				return true;
			}
			catch (const std::exception&)
			{
				return false;
			}
		}

		// `change` made on a copy of the account, saved, and the list read again. Under AccountsLock.
		template<typename Change>
		bool Edit(uint32_t id, const char* what, std::string& error, Change&& change)
		{
			{
				std::lock_guard lock(AccountsLock());
				const Account* found = nullptr;
				for (const Account& a : Account::GetAccounts())
					if (a.GetPersistentId() == id)
						found = &a;
				if (!found)
				{
					error = "The account is not there any more.";
					return false;
				}
				if (!Writable(id))
				{
					error = "The account's file could not be read, so it is left as it is.";
					return false;
				}
				Account account = *found;
				if (!change(account))
					return false;
				if (const std::error_code ec = account.Save())
				{
					error = "The account could not be saved: " + ec.message();
					ps5::bootlog::Line("account: %08x: %s NOT saved (%s)", id, what, ec.message().c_str());
					return false;
				}
				Account::RefreshAccounts();
			}
			ps5::bootlog::Line("account: %08x: %s saved", id, what);
			AccountsChanged();
			return true;
		}

		void Choose(uint32_t id)
		{
			GetConfig().account.m_persistent_id = id;
			GetConfigHandle().Save();
		}

		// The Mii Cemu makes for a new account, whatever its id, name and checksum are
		const std::array<uint8, 96>& CemuMii()
		{
			static const Account reference(Account::kMinPersistendId, L"default");
			return reference.GetMiiData();
		}
		bool IsCemuMii(const std::array<uint8, 96>& mii)
		{
			for (size_t i = 0; i < 94; ++i)
				if (!(i >= 4 && i < 8) && !(i >= 0x1A && i < 0x2E) && mii[i] != CemuMii()[i])
					return false;
			return true;
		}

		// "2001/5/12" (or with '-' or '.'); "" is no birthday. False when it is no date.
		bool ParseBirthday(const std::string& text, int& year, int& month, int& day)
		{
			year = month = day = 0;
			if (text.empty())
				return true;
			char a = 0, b = 0, rest = 0;
			if (std::sscanf(text.c_str(), "%4d%c%2d%c%2d%c", &year, &a, &month, &b, &day, &rest) != 5 || !std::strchr("/-.", a) || !std::strchr("/-.", b))
				return false;
			const std::chrono::year_month_day date{std::chrono::year(year), std::chrono::month(static_cast<unsigned>(month)), std::chrono::day(static_cast<unsigned>(day))};
			return year >= 1900 && month > 0 && day > 0 && date.ok();
		}

		std::wstring Wide(const std::string& name)
		{
			std::wstring wide = boost::nowide::widen(name);
			return wide.empty() ? L"default" : wide; // as Cemu
		}
	}

	std::vector<AccountRow> Accounts()
	{
		std::lock_guard lock(AccountsLock());
		const uint32_t active = Account::GetCurrentAccount().GetPersistentId();
		std::vector<AccountRow> rows;
		for (const Account& a : Account::GetAccounts())
		{
			AccountRow row;
			row.persistentId = a.GetPersistentId();
			row.miiName = boost::nowide::narrow(std::wstring(a.GetMiiName()));
			if (a.GetBirthYear() || a.GetBirthMonth() || a.GetBirthDay())
				row.birthday = fmt::format("{:04}-{:02}-{:02}", a.GetBirthYear(), a.GetBirthMonth(), a.GetBirthDay());
			row.gender = a.GetGender();
			row.email = a.GetEmail();
			row.country = static_cast<int>(a.GetCountry());
			row.countryCode = NCrypto::GetCountryAsString(row.country);
			row.active = row.persistentId == active;
			row.ownMii = !IsCemuMii(a.GetMiiData());
			rows.push_back(std::move(row));
		}
		std::ranges::sort(rows, {}, &AccountRow::persistentId); // Cemu's list is in the folder's order
		return rows;
	}

	std::vector<ps5::ui::CountryRow> Countries()
	{
		// GeneralSettings2's choices: every index with a country, and 0
		std::vector<ps5::ui::CountryRow> rows;
		for (int i = 0; i < static_cast<int>(NCrypto::GetCountryCount()); ++i)
		{
			const std::string code = NCrypto::GetCountryAsString(i);
			if (i == 0 || code != "NN")
				rows.push_back({i, code});
		}
		return rows;
	}

	bool AccountQuestion()
	{
		if (AccountAsked())
			return false;
		const std::vector<AccountRow> rows = Accounts();
		return rows.size() == 1 && rows[0].miiName == "default" && rows[0].birthday.empty() && !rows[0].ownMii && Writable(rows[0].persistentId);
	}

	void AccountAnswered()
	{
		SetAccountAsked();
		ps5::bootlog::Line("account: the first start's page was answered");
	}

	bool ChooseAccount(uint32_t persistentId, std::string& error)
	{
		{
			std::lock_guard lock(AccountsLock());
			const auto& accounts = Account::GetAccounts();
			if (std::none_of(accounts.begin(), accounts.end(), [&](const Account& a) { return a.GetPersistentId() == persistentId; }))
			{
				error = "The account is not there any more.";
				return false;
			}
			Choose(persistentId);
		}
		ps5::bootlog::Line("account: %08x: the active account now", persistentId);
		AccountsChanged();
		return true;
	}

	bool CreateAccount(const std::string& miiName, std::string& error)
	{
		if (miiName.empty())
		{
			error = "Account name may not be empty!"; // wxCreateAccountDialog's words
			return false;
		}
		uint32_t id = 0;
		{
			std::lock_guard lock(AccountsLock());
			(void)Account::GetAccounts(); // read before the slots are counted
			if (!Account::HasFreeAccountSlots())
			{
				error = "There are 12 accounts already.";
				return false;
			}
			std::error_code ec;
			id = Account::GetNextPersistentId();
			while (fs::exists(Account::GetFileName(id), ec)) // one that cannot be read is not in the list
				++id;
			Account account(id, Wide(miiName));
			if (const std::error_code failed = account.Save())
			{
				error = "The account could not be saved: " + failed.message();
				return false;
			}
			Account::RefreshAccounts();
			Choose(id);
		}
		ps5::bootlog::Line("account: %08x: created, the active account now", id);
		AccountsChanged();
		return true;
	}

	bool DeleteAccount(uint32_t persistentId, std::string& error)
	{
		uint32_t now = 0;
		error.clear();
		{
			std::lock_guard lock(AccountsLock());
			const auto& accounts = Account::GetAccounts();
			if (accounts.size() < 2)
			{
				error = "Can't delete the only account!"; // Cemu's words
				return false;
			}
			if (std::none_of(accounts.begin(), accounts.end(), [&](const Account& a) { return a.GetPersistentId() == persistentId; }))
			{
				error = "The account is not there any more.";
				return false;
			}
			std::error_code ec;
			fs::remove_all(Account::GetFileName(persistentId).parent_path(), ec);
			if (ec)
				error = "The account could not be deleted: " + ec.message();
			Account::RefreshAccounts();
			now = Account::GetCurrentAccount().GetPersistentId(); // the first one when the active one went
			Choose(now);
		}
		ps5::bootlog::Line("account: %08x: %s; the active account is %08x", persistentId, error.empty() ? "deleted" : error.c_str(), now);
		AccountsChanged();
		return error.empty();
	}

	bool SaveAccount(const AccountRow& row, std::string& error)
	{
		int year, month, day;
		if (!ParseBirthday(row.birthday, year, month, day))
		{
			error = "The birthday is not a date. Give the year, the month and the day: 2001/5/12.";
			return false;
		}
		return Edit(row.persistentId, "account settings", error, [&](Account& account) {
			if (const std::wstring name = Wide(row.miiName); name != account.GetMiiName())
				account.PS5SetProfileName(name);
			account.SetBirthYear(static_cast<uint16>(year));
			account.SetBirthMonth(static_cast<uint8>(month));
			account.SetBirthDay(static_cast<uint8>(day));
			account.SetGender(static_cast<uint8>(row.gender));
			account.SetEmail(row.email);
			account.SetCountry(static_cast<uint32>(row.country));
			return true;
		});
	}

	bool SetMii(uint32_t persistentId, std::span<const uint8_t> mii, std::string& error)
	{
		return Edit(persistentId, "Mii", error, [&](Account& account) {
			if (account.PS5SetMii(mii))
				return true;
			error = "This is not a Mii file (.ffsd or .cfsd: 96 bytes with a right checksum).";
			return false;
		});
	}

	bool DefaultMii(uint32_t persistentId, std::string& error)
	{
		return Edit(persistentId, "the default Mii", error, [&](Account& account) {
			const std::wstring name(account.GetMiiName());
			account.PS5SetMii(CemuMii());
			account.PS5SetProfileName(name);
			return true;
		});
	}

	void KeepAccountFile(uint32_t persistentId)
	{
		const fs::path file = Account::GetFileName(persistentId);
		fs::path before = file;
		before += ".before-online";
		std::error_code ec;
		std::string error;
		if (std::vector<uint8_t> old; !fs::exists(before, ec) && ps5::vfs::ReadWholeFile(file, old, 64 * 1024))
			(void)WriteFileAtomically(before, old, error);
	}

	bool LinkAccount(uint32_t persistentId, const OnlineAccount& online, std::string& error)
	{
		return Edit(persistentId, "the online account", error, [&](Account& account) {
			KeepAccountFile(persistentId);
			if (!account.PS5SetMii(online.mii))
				ps5::bootlog::Line("account: %08x: the server's Mii is not one, the account keeps its own", persistentId);
			if (!online.miiName.empty())
				account.PS5SetProfileName(Wide(online.miiName));
			if (int year, month, day; !online.birthday.empty() && ParseBirthday(online.birthday, year, month, day))
			{
				account.SetBirthYear(static_cast<uint16>(year));
				account.SetBirthMonth(static_cast<uint8>(month));
				account.SetBirthDay(static_cast<uint8>(day));
			}
			for (int i = 1; i < static_cast<int>(NCrypto::GetCountryCount()); ++i)
				if (online.country == NCrypto::GetCountryAsString(i) && online.country != "NN")
					account.SetCountry(static_cast<uint32>(i));
			account.SetGender(online.male ? 1 : 0);
			account.SetEmail(online.email);
			account.PS5SetOnline(online.accountId, online.principalId, online.passwordHash, online.simpleAddressId);
			return true;
		});
	}

	bool SignOut(uint32_t persistentId, std::string& error)
	{
		if (!ps5::frontend::SetNetworkService(static_cast<int>(NetworkService::Offline), error))
			return false;
		if (!Edit(persistentId, "signed out: the account", error, [&](Account& account) {
				account.PS5SetOnline({}, 0, {}, 0);
				return true;
			}))
			return false;
		fs::path before = Account::GetFileName(persistentId); // the save kept the file before it, with the password's hash
		before += ".bak";
		std::error_code ec;
		fs::remove(before, ec);
		return true;
	}
}
