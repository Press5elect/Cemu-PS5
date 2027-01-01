// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - cemu-guest-host --online-from: what the account page does before a game can play online (frontend/OnlineFiles.cpp),
// with the made-up files of run-online-test.py.
#include "Common/precompiled.h"

#include "frontend/OnlineFiles.h"

#include "Cafe/Account/Account.h"
#include "config/ActiveSettings.h"
#include "config/CemuConfig.h"
#include "config/NetworkSettings.h"

bool TakeOnlineFilesFrom(const std::string& folder);

bool TakeOnlineFilesFrom(const std::string& folder)
{
	using namespace ps5::frontend;
	int failed = 0;
	const auto check = [&](bool ok, const char* what) {
		std::printf("online files: %s   %s\n", ok ? "ok" : "FAILED", what);
		failed += !ok;
	};
	NetworkConfig::LoadOnce();
	Account::RefreshAccounts();
	const uint32 id = Account::GetCurrentAccount().GetPersistentId();
	const fs::path list = ActiveSettings::GetUserDataPath("copied-in.txt");
	std::string text;
	check(!Online().ready && !Online().started && !SetNetworkService(static_cast<int>(NetworkService::Pretendo), text) && !text.empty(), "without the files Pretendo is refused, and says why");
	std::printf("online files:      \"%s\"\n", text.c_str());

	std::atomic<bool> go{false}, stop{true};
	OnlineFilesFound none, some, all;
	const auto names = OnlineCertificateNames();
	check(!FindOnlineFiles(_utf8ToPath(folder), names, stop, none), "a search that is stopped");
	check(!FindOnlineFiles(_utf8ToPath(folder + "/not there"), names, go, none), "a folder that is not there");
	check(FindOnlineFiles(_utf8ToPath(folder + "/wrong"), names, go, some) && some.wrongOtp && some.unlinkedAccount && some.otp.empty() && some.accounts.empty() && !TakeOnlineFiles(some, list, text),
		  "a wrong otp.bin and an account without a PNID are not taken");
	std::printf("online files:      \"%s\"\n", text.c_str());
	check(FindOnlineFiles(_utf8ToPath(folder + "/dump"), names, go, all), "the folder of a dump");
	check(all.otp.size() == 1024 && all.seeprom.size() == 512 && all.accounts.size() == 2 && all.certificates.size() == names.size() && !names.empty(), "all files found in it");
	check(TakeOnlineFiles(all, list, text), "taken");
	std::printf("online files:      \"%s\"\n", text.c_str());
	const Account& account = Account::GetCurrentAccount();
	check(account.GetPersistentId() == id && account.IsValidOnlineAccount() && account.GetAccountId() == "test-player" && account.GetPrincipalId() == 1750000001, "the linked account with the same number is the active one, and keeps its id");
	check(fs::exists(Account::GetFileName(id).concat(".before-online")), "the account before it is kept");
	check(Online().ready && Online().problem.empty() && ActiveSettings::HasRequiredOnlineFiles(), "ready");
	check(!ActiveSettings::IsOnlineEnabled() && ActiveSettings::GetNetworkService() == NetworkService::Offline, "and offline until a service is chosen");
	check(SetNetworkService(static_cast<int>(NetworkService::Pretendo), text) && ActiveSettings::IsOnlineEnabled() && ActiveSettings::GetNetworkService() == NetworkService::Pretendo, "Pretendo chosen");
	GetConfig().SetAccountSelectedService(id, NetworkService::Nintendo);
	check(ActiveSettings::GetNetworkService() == NetworkService::Offline, "Nintendo's, which is closed, counts as Offline");
	// the rest is against run-online-test.py's own server, never anyone else's
	check(NetworkConfig::XMLExists() && SetNetworkService(static_cast<int>(NetworkService::Custom), text) && ActiveSettings::GetNetworkService() == NetworkService::Custom, "Custom chosen");
	std::fflush(stdout);
	return failed == 0;
}
