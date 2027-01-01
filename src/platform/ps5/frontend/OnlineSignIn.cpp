// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - an account signed in with its PNID. See OnlineSignIn.h.
#include "frontend/OnlineSignIn.h"

#include "diag/bootlog.h"
#include "frontend/AccountServices.h"
#include "frontend/CemuLibrary.h" // AccountsLock
#include "frontend/OnlineFiles.h"

#include "Cafe/Account/Account.h"
#include "Cafe/CafeSystem.h"
#include "config/CemuConfig.h"
#include "config/NetworkSettings.h"

#include <atomic>

namespace ps5::frontend
{
	namespace
	{
		std::atomic<int> s_running{0};

		const char* Refusal(const NAPI::PS5SignInResult& answer)
		{
			using Step = NAPI::PS5SignInResult::Step;
			if (answer.apiError == NAPI_RESULT::DATA_ERROR)
				return "There is no account with this ID.";
			if (answer.apiError == NAPI_RESULT::XML_ERROR)
				return "The server's answer could not be read. Try again later.";
			if (answer.apiError == NAPI_RESULT::FAILED)
				return answer.httpStatus == 429 ? "The server asks to wait: try again in a few minutes."
					   : answer.step == Step::Lookup && !answer.httpStatus ? "The server could not be reached. Check the Internet connection."
																		   : "The server did not answer as expected. Try again in a few minutes.";
			switch (static_cast<int>(answer.serviceError))
			{
			case 106: return "The password is wrong.";
			case 108: return "The server says this account is banned.";
			case 112: return "The server says this account was deleted.";
			case 12: return "The server says this console is banned.";
			case 110: return "The server did not accept this console. Are otp.bin and seeprom.bin of the same Wii U?";
			default: return nullptr;
			}
		}
	}

	std::shared_ptr<OnlineSignIn> PrepareSignIn(const std::string& id, const std::string& password, std::string& error)
	{
		if (CafeSystem::IsTitleRunning())
		{
			error = "Close the game first.";
			return nullptr;
		}
		const ps5::ui::OnlineRow now = Online();
		auto signIn = std::make_shared<OnlineSignIn>();
		std::lock_guard lock(AccountsLock());
		if (!now.files || !NAPI::PS5_MakeAuthInfoFromConsole(signIn->console, Account::GetCurrentAccount().GetCountry()))
		{
			error = "Signing in needs the files of your own Wii U first: Online play requirements.";
			return nullptr;
		}
		const auto chosen = static_cast<NetworkService>(now.service);
		signIn->console.serviceOverwrite = chosen == NetworkService::Custom && now.customService ? NetworkService::Custom : NetworkService::Pretendo;
		signIn->id = id;
		signIn->password = password;
		return signIn;
	}

	void AskSignIn(OnlineSignIn& signIn)
	{
		++s_running;
		signIn.answer = NAPI::ACT_PS5SignIn(signIn.console, signIn.id, signIn.password);
		signIn.password.clear();
		--s_running;
	}

	bool SignInRunning() { return s_running.load() != 0; }

	bool TakeSignIn(uint32_t persistentId, const OnlineSignIn& signIn, std::string& error)
	{
		const NAPI::PS5SignInResult& answer = signIn.answer;
		if (!answer.isValid())
		{
			const char* refusal = Refusal(answer);
			error = refusal ? refusal : fmt::format("The server refused: error {}.", static_cast<int>(answer.serviceError));
			static constexpr const char* kSteps[] = {"looking up the ID", "the login", "the profile"};
			ps5::bootlog::Line("online: not signed in: %s failed (result %d, error %d, HTTP %d)", kSteps[static_cast<size_t>(answer.step)], static_cast<int>(answer.apiError), static_cast<int>(answer.serviceError), answer.httpStatus);
			return false;
		}
		OnlineAccount online;
		online.accountId = answer.accountId;
		online.principalId = answer.principalId;
		online.passwordHash = answer.passwordHash;
		online.miiName = answer.miiName;
		online.birthday = answer.birthDate;
		online.country = answer.country;
		online.email = answer.email;
		online.mii = answer.mii;
		online.male = answer.male;
		online.simpleAddressId = answer.simpleAddressId;
		if (!LinkAccount(persistentId, online, error))
			return false;
		ps5::bootlog::Line("online: the account is signed in");
		return SetNetworkService(static_cast<int>(*signIn.console.serviceOverwrite), error);
	}
}
