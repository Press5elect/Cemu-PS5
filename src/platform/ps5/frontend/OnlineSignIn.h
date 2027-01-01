// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the active account signed in with a Pretendo Network ID and its password, typed on the account page, in place of an
// account.dat from a Wii U. The service's own account server is asked, with the files of the player's own Wii U, and nobody else:
// for the id's number, for a login, and for the account's profile. The password is never sent or stored: what goes out and into
// account.dat is the hash a Wii U makes of it. Boot-log lines start with "online:" and hold no id, name or address of anyone.
#pragma once

#include "Cemu/napi/napi.h"

#include <cstdint>
#include <memory>
#include <string>

namespace ps5::frontend
{
	struct OnlineSignIn
	{
		NAPI::AuthInfo console;
		std::string id, password;
		NAPI::PS5SignInResult answer;
	};
	// The launcher's thread, with no title running. Null, and a sentence in `error`, when it can't be asked for. The service is the
	// account's own when that is Custom, and Pretendo otherwise.
	std::shared_ptr<OnlineSignIn> PrepareSignIn(const std::string& id, const std::string& password, std::string& error);
	// On any thread: waits for the server.
	void AskSignIn(OnlineSignIn& signIn);
	bool SignInRunning(); // also one that was cancelled and still waits: it uses the console's files
	// The launcher's thread: the account is linked and its Network Service chosen. False and a sentence when it was refused.
	bool TakeSignIn(uint32_t persistentId, const OnlineSignIn& signIn, std::string& error);
}
