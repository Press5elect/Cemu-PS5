// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the .cemod packages (src/Cemu/CemuExtend): the good ones of cemods.py are read, the broken ones refused
// with their reason, no change of any byte of one does harm, and the player's answer holds for one build of a mod and
// for what it asks for, no other.
#include "Cemu/CemuExtend/CemodAccess.h"
#include "Cemu/CemuExtend/Formats/CemodPackage.h"

#include <cstdio>
#include <fstream>
#include <iterator>
#include <random>

static int s_failed = 0, s_checks = 0;
static void Check(bool ok, const std::string& what)
{
	++s_checks;
	if (!ok)
		++s_failed;
	std::printf("cemod: %s   %s\n", ok ? "ok" : "FAILED", what.c_str());
}

int main(int argc, char** argv)
{
	const std::filesystem::path folder = argc > 1 ? argv[1] : ".";
	constexpr std::uint64_t kGame = 0x0005000010aabb00;
	std::ifstream cases(folder / "cases.txt");
	for (std::string line; std::getline(cases, line);)
	{
		const size_t tab = line.find('\t');
		const std::string name = line.substr(0, tab), wanted = line.substr(tab + 1);
		std::string error;
		const auto package = CemodPackage::Inspect(folder / (name + ".cemod"), error);
		if (wanted.empty())
			Check(package && error.empty(), name + " is read" + (error.empty() ? "" : ": " + error));
		else
			Check(!package && !error.empty() && (wanted == "refused" || error.find(wanted) != std::string::npos), name + " is refused: " + error);
	}
	Check(s_checks > 40, "all the packages were there");
	const auto look = [&](const char* name) { return cemod::Look(folder / (std::string(name) + ".cemod"), kGame); };

	const cemod::Info plugin = look("good-plugin"), rebuilt = look("good-plugin-rebuilt"), more = look("good-plugin-more"), trusted = look("good-trusted"),
					  isolated = look("good-isolated"), sign = look("good-signed"), other = look("other-title");
	Check(plugin.plugin && plugin.name == "Small Plugin" && plugin.author == "Somebody" && plugin.version == "1.2" && plugin.description == "Does nothing", "what a plugin says about itself");
	Check(plugin.asks == (cemod::AskNativeCode | cemod::AskNativeMemory | cemod::AskFunctionPatching | cemod::AskNetwork | cemod::AskFilesRead), "what a plugin asks for");
	Check(trusted.asks == (cemod::AskNativeCode | cemod::AskInput | cemod::AskSettings) && !trusted.isolated, "what a trusted mod asks for: its own code first");
	Check(isolated.asks == cemod::AskInput && isolated.isolated, "an isolated mod has no code in the game");
	Check(sign.isSigned && !plugin.isSigned && sign.asks == (cemod::AskNativeCode | cemod::AskNotHere), "a signed one, and services that are not here");
	Check(!other.forTitle && !other.error.empty(), "one for another title: " + other.error);
	std::string error;
	Check(!CemodPackage::Load(folder / "other-title.cemod", kGame, error) && !CemodPackage::Load(folder / "good-plugin.cemod", 0, error), "and it is not loaded");
	for (std::uint32_t bit = 1; bit <= cemod::AskNotHere; bit <<= 1)
		if (!*cemod::AskText(static_cast<cemod::Ask>(bit)))
			Check(false, "each thing asked for has words");

	// the answers
	std::vector<cemod::Answer> answers;
	Check(!cemod::Allowed(answers, plugin), "without an answer it is not allowed");
	cemod::Allow(answers, plugin);
	Check(cemod::Allowed(answers, plugin), "allowed");
	Check(!cemod::Allowed(answers, rebuilt), "another build of it is a question again");
	Check(!cemod::Allowed(answers, more), "the same one that asks for more is a question again");
	cemod::Info same = plugin;
	same.asks |= cemod::AskInputInject;
	Check(!cemod::Allowed(answers, same), "also when only what it asks for is another");
	same = plugin;
	same.error = "broken";
	Check(!cemod::Allowed(answers, same), "one that cannot be used is never allowed");
	cemod::Allow(answers, trusted);
	const std::string text = cemod::WriteAnswers(answers);
	const auto read = cemod::ReadAnswers(text);
	Check(read.size() == 2 && cemod::Allowed(read, plugin) && cemod::Allowed(read, trusted) && cemod::WriteAnswers(read) == text, "written and read back");
	cemod::Allow(answers, rebuilt);
	Check(answers.size() == 2 && !cemod::Allowed(answers, plugin) && cemod::Allowed(answers, rebuilt), "a mod has one answer: the newest");
	for (const char* broken : {"", "\n\n", "allow", "allow  ", "deny 00", "allow zz 00000001 a"})
		Check(cemod::ReadAnswers(broken).empty(), std::string("no answer in \"") + (broken[0] == '\n' ? "(empty lines)" : broken) + "\"");
	const std::string line = text.substr(0, text.find('\n'));
	for (size_t i = 0; i < line.size(); i++)
	{
		std::string bad = line;
		bad[i] = bad[i] == 'x' ? 'y' : 'x';
		if (cemod::Allowed(cemod::ReadAnswers(bad), plugin) || cemod::Allowed(cemod::ReadAnswers(line.substr(0, i)), plugin))
			Check(false, "a changed or cut answer counts at " + std::to_string(i));
	}
	Check(cemod::Allowed(cemod::ReadAnswers("rubbish\r\n" + line + "\r\n"), plugin), "lines of other kinds and Windows line ends do no harm");

	// any byte of a good package changed: refused, or another digest, so the answer does not hold
	std::mt19937 random(20261227);
	const std::filesystem::path changed = folder / "changed.cemod";
	size_t refused = 0, tries = 0;
	bool held = false;
	for (const char* name : {"good-plugin", "good-stored", "good-trusted", "good-isolated", "good-signed"})
	{
		std::ifstream in(folder / (std::string(name) + ".cemod"), std::ios::binary);
		const std::vector<char> good{std::istreambuf_iterator<char>(in), {}};
		std::vector<cemod::Answer> yes;
		cemod::Allow(yes, look(name));
		for (int i = 0; i < 500; i++)
		{
			std::vector<char> bytes = good;
			for (int n = 1 + random() % 4; n > 0; n--)
				bytes[random() % bytes.size()] ^= static_cast<char>(1 + random() % 255);
			if (i % 5 == 0)
				bytes.resize(random() % bytes.size());
			if (bytes == good)
				continue;
			std::ofstream(changed, std::ios::binary).write(bytes.data(), bytes.size());
			const cemod::Info info = cemod::Look(changed, kGame);
			++tries;
			refused += !info.error.empty();
			held = held || cemod::Allowed(yes, info);
		}
	}
	Check(tries > 2400 && refused > tries / 2 && !held, std::to_string(tries) + " packages with changed bytes: " + std::to_string(refused) + " refused, none allowed");
	// the programs in them without the ZIP's checksums before them
	for (const char* name : {"good-plugin", "good-trusted", "good-isolated"})
	{
		const auto package = CemodPackage::Inspect(folder / (std::string(name) + ".cemod"), error);
		size_t good = 0;
		for (int i = 0; package && i < 20000; i++)
		{
			std::vector<std::byte> bytes = package->payload;
			for (int n = 1 + random() % 3; n > 0; n--)
				bytes[random() % bytes.size()] = static_cast<std::byte>(random());
			if (i % 7 == 0)
				bytes.resize(random() % bytes.size());
			good += package->manifest.payload.format == CemodPayloadFormat::Wups ? WupsBinaryInspector::Inspect(bytes, error).has_value() : 0;
		}
		Check(package.has_value(), std::string(name) + "'s program with changed bytes: " + std::to_string(good) + " still read");
	}
	std::filesystem::remove(changed);
	std::printf("cemod: %d checks, %d failed\n", s_checks, s_failed);
	return s_failed != 0;
}
