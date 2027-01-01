// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - cemu-guest-host --online-from: what the account page does before a game can play online (frontend/OnlineFiles.cpp),
// with the made-up files of run-online-test.py.
#include "Common/precompiled.h"

#include "frontend/AccountServices.h"
#include "frontend/OnlineFiles.h"
#include "frontend/OnlineSignIn.h"

#include "Cafe/Account/Account.h"
#include "config/ActiveSettings.h"
#include "config/CemuConfig.h"
#include "config/NetworkSettings.h"
#include "Cemu/ncrypto/ncrypto.h"

#include <fstream>
#include <functional>
#include <utility>

bool TakeOnlineFilesFrom(const std::string& folder);

// The account page's sign-in, with the accounts of run-online-test.py's server; the account is signed in at the end.
static void SignInTest(uint32 id, const std::function<void(bool, const char*)>& check)
{
	using namespace ps5::frontend;
	std::string text;
	const auto signIn = [&](const char* name, const char* password) {
		text.clear();
		const auto ask = PrepareSignIn(name, password, text);
		if (!ask)
			return false;
		AskSignIn(*ask);
		return ask->password.empty() && TakeSignIn(id, *ask, text);
	};
	const auto refused = [&](const char* name, const char* password, const char* why) {
		const bool ok = !signIn(name, password) && text == why && Account::GetCurrentAccount().GetAccountId().empty();
		check(ok, fmt::format("refused: \"{}\"", text).c_str());
	};
	check(Online().files && !Online().ready && Online().accountId.empty(), "the files are complete, and nobody is signed in");
	// no service chosen: Pretendo's server is asked. Here it is one that is not there.
	const std::string pretendo = std::exchange(PretendoURLs::ACTURL, "https://127.0.0.1:1");
	refused("test-player", "Right-1", "The server could not be reached. Check the Internet connection.");
	PretendoURLs::ACTURL = pretendo;
	// the rest is against run-online-test.py's own server, never anyone else's
	GetConfig().SetAccountSelectedService(id, NetworkService::Custom);
	refused("nobody", "Right-1", "There is no account with this ID.");
	refused("a b&c", "Right-1", "There is no account with this ID.");
	refused("busy", "Right-1", "The server asks to wait: try again in a few minutes.");
	refused("garbage", "Right-1", "The server's answer could not be read. Try again later.");
	refused("test-player", "right-1", "The password is wrong.");
	refused("deleted", "Right-1", "The server says this account was deleted.");
	refused("odd", "Right-1", "The server refused: error 1600.");
	check(signIn("test-player", "Right-1") && text.empty(), "signed in");
	const auto good = [&] {
		const Account& account = Account::GetCurrentAccount();
		return account.GetPersistentId() == id && account.IsValidOnlineAccount() && account.GetAccountId() == "Test-Player" && account.GetPrincipalId() == 1750000001 && account.GetMiiName() == L"Nine" && account.GetMiiData()[3] == 0x10 &&
			   account.GetBirthYear() == 1999 && account.GetBirthMonth() == 12 && account.GetBirthDay() == 31 && account.GetGender() == 1 && account.GetSimpleAddressId() == 1627455488 && std::string_view(NCrypto::GetCountryAsString(account.GetCountry())) == "PL";
	};
	check(good(), "with the server's name, Mii and details");
	Account::RefreshAccounts();
	check(good(), "and they are in its file");
	check(fs::exists(Account::GetFileName(id).concat(".before-online")), "the account before it is kept");
	check(Online().ready && Online().accountId == "Test-Player" && ActiveSettings::GetNetworkService() == NetworkService::Custom, "its service is chosen");
	check(SignOut(id, text) && !Online().ready && Online().accountId.empty() && ActiveSettings::GetNetworkService() == NetworkService::Offline && Account::GetCurrentAccount().GetMiiName() == L"Nine", "signed out: no id, no password, Offline; the account stays");
	bool kept = false;
	for (const auto& entry : fs::directory_iterator(Account::GetFileName(id).parent_path()))
	{
		std::ifstream file(entry.path());
		const std::string all{std::istreambuf_iterator<char>(file), {}};
		kept |= all.find("PrincipalId=684ee181") != std::string::npos || all.find("IsPasswordCacheEnabled=1") != std::string::npos;
	}
	check(!kept, "and no file of the account holds the password any more");
	GetConfig().SetAccountSelectedService(id, NetworkService::Custom);
	check(signIn("TEST-PLAYER", "Right-1") && good(), "and in again");
}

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
	if (folder.ends_with("no-account"))
	{
		check(!PrepareSignIn("test-player", "Right-1", text) && !text.empty(), "without the files nobody signs in");
		check(FindOnlineFiles(_utf8ToPath(folder), names, go, all) && all.accounts.empty() && TakeOnlineFiles(all, list, text), "the files without an account");
		std::printf("online files:      \"%s\"\n", text.c_str());
		SignInTest(id, check);
		std::fflush(stdout);
		return failed == 0;
	}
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
