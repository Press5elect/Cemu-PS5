// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Settings > General > Active account with Cemu's accounts (Cafe/Account/Account.h), for FolderServices. As Cemu's
// General Settings do it (GeneralSettings2.cpp OnAccountCreate, OnAccountDelete, OnAccountSettingsChanged),
// with three differences: the Mii name is written into the Mii data too, which is where games read it; an
// account.dat that cannot be read is never written over; and a Mii file can be given to an account. Boot-log
// lines start with "account:" and name accounts by their id only.
#pragma once

#include "ui/Folders.h"

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace ps5::frontend
{
	constexpr size_t kMiiFileSize = 96; // FFLStoreData

	std::vector<ps5::ui::AccountRow> Accounts();
	std::vector<ps5::ui::CountryRow> Countries();
	bool ChooseAccount(uint32_t persistentId, std::string& error);
	bool CreateAccount(const std::string& miiName, std::string& error);
	// The first start's question (ui/AccountPage.cpp): asked while the only account is as Cemu made it, until answered once
	bool AccountQuestion();
	void AccountAnswered();
	bool DeleteAccount(uint32_t persistentId, std::string& error);
	bool SaveAccount(const ps5::ui::AccountRow& account, std::string& error);
	bool SetMii(uint32_t persistentId, std::span<const uint8_t> mii, std::string& error);
	bool DefaultMii(uint32_t persistentId, std::string& error);

	// An online account, as its server describes it (frontend/OnlineSignIn.cpp). LinkAccount gives the account its id, its saved
	// password, its name, Mii and details; the saves stay. SignOut takes the id and the password away again.
	struct OnlineAccount
	{
		std::string accountId;
		uint32_t principalId = 0;
		std::array<uint8_t, 32> passwordHash{};
		std::string miiName, birthday, country, email; // "2001-05-12", "US"; "" keeps what the account has
		std::vector<uint8_t> mii;
		bool male = false;
		uint32_t simpleAddressId = 0;
	};
	bool LinkAccount(uint32_t persistentId, const OnlineAccount& online, std::string& error);
	bool SignOut(uint32_t persistentId, std::string& error);
	// The account's file as it is now, kept beside it as account.dat.before-online; the first one stays. Under AccountsLock.
	void KeepAccountFile(uint32_t persistentId);
}
