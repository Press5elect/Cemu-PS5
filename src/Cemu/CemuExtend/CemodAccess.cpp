// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// What a .cemod mod asks for and the player's answers. See CemodAccess.h.
#include "Common/precompiled.h"

#include "Cemu/CemuExtend/CemodAccess.h"
#include "Cemu/CemuExtend/Formats/CemodPackage.h"

#include <algorithm>
#include <charconv>

namespace cemod
{
	namespace
	{
		// The words a mod's author wrote, for the screen: one line, no control characters, not endless.
		std::string Plain(std::string_view text, size_t most)
		{
			std::string out;
			for (const char c : text)
				out += static_cast<unsigned char>(c) < 0x20 || c == 0x7f ? ' ' : c;
			if (out.size() > most)
			{
				size_t cut = most;
				while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) // not inside a UTF-8 character
					--cut;
				out.resize(cut);
				out += "...";
			}
			return out;
		}
	}

	Info Describe(const CemodPackage& package, std::uint64_t titleId)
	{
		const CemodManifest& m = package.manifest;
		Info info;
		info.modId = info.name = m.modId;
		info.digest = package.packageDigest;
		info.plugin = m.payload.format == CemodPayloadFormat::Wups;
		info.isolated = m.executionMode == CemodExecutionMode::Isolated;
		info.isSigned = package.signedPackage;
		info.forTitle = std::ranges::find(m.titleIds, titleId) != m.titleIds.end();
		info.extraMemory = m.mem2ExpansionBytes;
		info.modules = m.nativePermissions.modules;
		if (package.wups)
		{
			const WupsMetadata& w = package.wups->metadata;
			if (!w.name.empty())
				info.name = Plain(w.name, 100);
			info.author = Plain(w.author, 100);
			info.version = Plain(w.version, 40);
			info.description = Plain(w.description, 300);
		}
		const CemodNativePermissions& n = m.nativePermissions;
		const auto ask = [&info](bool on, Ask what) {
			if (on)
				info.asks |= what;
		};
		// the services over CEX2: read 1, write 2, inject 4, clipboard 8, capture 16, network 32, ui 64, microphone 128
		const std::uint32_t services = m.requestedPermissions;
		ask(!info.isolated, AskNativeCode);
		ask(n.nativeMemory, AskNativeMemory);
		ask(n.functionPatching, AskFunctionPatching);
		ask(n.physicalAddressPatching, AskPhysicalPatching);
		ask(n.network || (services & 32), AskNetwork);
		ask(n.filesystemWrite, AskFilesWrite);
		ask(n.filesystemRead, AskFilesRead);
		ask(n.contentRedirection, AskContentRedirection);
		ask(services & 1, AskInput);
		ask(services & 4, AskInputInject);
		ask(services & 2, AskSettings);
		ask(n.mappedMemory || m.mem2ExpansionBytes, AskMemory);
		ask(!n.modules.empty(), AskModules);
		ask(n.pluginManagement, AskPlugins);
		ask(n.notifications, AskNotifications);
		ask(services & (8 | 16 | 64 | 128), AskNotHere);
		return info;
	}

	Info Look(const std::filesystem::path& path, std::uint64_t titleId)
	{
		std::string error;
		const auto package = CemodPackage::Inspect(path, error);
		if (!package)
		{
			Info info;
			info.error = error.empty() ? "the package cannot be read" : error;
			return info;
		}
		Info info = Describe(*package, titleId);
		if (!info.forTitle)
			info.error = "it is made for another game or another region of this one";
		return info;
	}

	const char* AskText(Ask ask)
	{
		switch (ask)
		{
		case AskNativeCode: return "Runs its own code inside the game, with the game's whole memory in reach";
		case AskNativeMemory: return "Reads and changes the game's memory";
		case AskFunctionPatching: return "Replaces functions of the game and of the system";
		case AskPhysicalPatching: return "Changes the game's code at fixed places";
		case AskNetwork: return "Uses the network and the internet";
		case AskFilesWrite: return "Writes files on the SD card folder and in its own folder";
		case AskFilesRead: return "Reads files on the SD card folder and in its own folder";
		case AskContentRedirection: return "Puts other files in place of the game's";
		case AskInput: return "Reads the controller and its own settings and files";
		case AskInputInject: return "Presses buttons for you";
		case AskSettings: return "Keeps settings and files of its own and writes to the log";
		case AskMemory: return "Uses more memory than the game has";
		case AskModules: return "Uses Aroma's modules";
		case AskPlugins: return "Looks at and controls the game's other plugins";
		case AskNotifications: return "Shows messages on the screen";
		case AskNotHere: return "Clipboard, screen capture, microphone or web pages (not available on this console)";
		}
		return "";
	}

	std::vector<Ask> Asks(std::uint32_t asks)
	{
		std::vector<Ask> out;
		for (std::uint32_t bit = AskNativeCode; bit <= AskNotHere; bit <<= 1)
			if (asks & bit)
				out.push_back(static_cast<Ask>(bit));
		return out;
	}

	std::vector<Answer> ReadAnswers(const std::string& text)
	{
		std::vector<Answer> out;
		for (size_t at = 0; at < text.size();)
		{
			const size_t end = std::min(text.find('\n', at), text.size());
			std::string_view line(text.data() + at, end - at);
			at = end + 1;
			if (!line.empty() && line.back() == '\r')
				line.remove_suffix(1);
			// "allow ", 64 digits, a space, 8 digits, a space, the mod's id
			if (!line.starts_with("allow ") || line.size() < 6 + 64 + 1 + 8 + 1 + 1 || line[70] != ' ' || line[79] != ' ')
				continue;
			Answer answer;
			answer.digest = line.substr(6, 64);
			const std::string_view asks = line.substr(71, 8);
			const auto [end2, bad] = std::from_chars(asks.data(), asks.data() + asks.size(), answer.asks, 16);
			if (bad != std::errc{} || end2 != asks.data() + asks.size() ||
				!std::ranges::all_of(answer.digest, [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'); }))
				continue;
			answer.modId = line.substr(80);
			out.push_back(std::move(answer));
		}
		return out;
	}

	std::string WriteAnswers(const std::vector<Answer>& answers)
	{
		std::string out;
		for (const Answer& a : answers)
			out += fmt::format("allow {} {:08x} {}\n", a.digest, a.asks, a.modId);
		return out;
	}

	bool Allowed(const std::vector<Answer>& answers, const Info& info)
	{
		return info.error.empty() && info.digest.size() == 64 && std::ranges::any_of(answers, [&info](const Answer& a) {
			return a.digest == info.digest && a.asks == info.asks && a.modId == info.modId;
		});
	}

	void Allow(std::vector<Answer>& answers, const Info& info)
	{
		std::erase_if(answers, [&info](const Answer& a) { return a.modId == info.modId; });
		answers.push_back({info.digest, info.asks, info.modId});
	}
}
