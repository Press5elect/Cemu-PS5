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

#include <cstdint>
#include <span>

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
}
