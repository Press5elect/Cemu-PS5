// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// What a .cemod mod is and asks for, and the player's answers. A mod is run only with an answer "allowed" for exactly
// this package (the SHA-256 of its file) and exactly what it asks for: another build of it, or the same one asking for
// more, is a question again. The answers of a game are in one text file beside its mods:
//
//   <data folder>/mods/<title id>/cemods.txt     "allow <sha-256> <what it asks for, hex> <mod id>", a line each
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

struct CemodPackage;

namespace cemod
{
	// In the order the permission screen has them, the ones to look at first.
	enum Ask : std::uint32_t
	{
		AskNativeCode = 1u << 0,	 // runs inside the game: a WUPS plugin or a trusted ELF
		AskNativeMemory = 1u << 1,
		AskFunctionPatching = 1u << 2,
		AskPhysicalPatching = 1u << 3,
		AskNetwork = 1u << 4,
		AskFilesWrite = 1u << 5,
		AskFilesRead = 1u << 6,
		AskContentRedirection = 1u << 7,
		AskInput = 1u << 8,			 // reads the controller and the game's state
		AskInputInject = 1u << 9,
		AskSettings = 1u << 10,		 // its own settings, files and log lines
		AskMemory = 1u << 11,		 // more memory for the game
		AskModules = 1u << 12,
		AskPlugins = 1u << 13,
		AskNotifications = 1u << 14,
		AskNotHere = 1u << 15,		 // clipboard, screen capture, microphone, web pages: not on this console
	};

	struct Info
	{
		std::string error; // the package cannot be used, and why; the rest is as far as it was read
		std::string modId, name, author, version, description;
		std::string digest;
		std::uint32_t asks = 0;
		std::uint32_t extraMemory = 0; // bytes
		std::vector<std::string> modules;
		bool plugin = false;   // WUPS
		bool isolated = false; // in memory of its own
		bool isSigned = false;
		bool forTitle = false;
	};

	Info Look(const std::filesystem::path& package, std::uint64_t titleId);
	Info Describe(const CemodPackage& package, std::uint64_t titleId);
	// A line of the permission screen.
	const char* AskText(Ask ask);
	std::vector<Ask> Asks(std::uint32_t asks);

	struct Answer
	{
		std::string digest;
		std::uint32_t asks = 0;
		std::string modId;
	};
	std::vector<Answer> ReadAnswers(const std::string& text);
	std::string WriteAnswers(const std::vector<Answer>& answers);
	bool Allowed(const std::vector<Answer>& answers, const Info& info);
	// The answer put in, in place of an older one for the same mod.
	void Allow(std::vector<Answer>& answers, const Info& info);
}
