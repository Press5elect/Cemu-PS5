// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Debug > Title Mount Test. See TitleTest.h.

#include "frontend/TitleTest.h"

#include "frontend/GuestRun.h"
#include "frontend/GuestTestReport.h"

#include "Cafe/CafeSystem.h"
#include "Cafe/Filesystem/fsc.h"
#include "Cafe/TitleList/GameInfo.h"
#include "Cafe/TitleList/TitleId.h"
#include "Cafe/TitleList/TitleList.h"
#include "Cemu/Logging/CemuLogging.h"

#include <algorithm>
#include <mutex>

namespace ps5::frontend
{
	namespace
	{
		constexpr std::string_view kTestProgram = "cemu-guest-test.rpx";

		std::mutex s_lineLock;
		const TitleTestOptions* s_options = nullptr; // while a test runs
		unsigned s_mountLines = 0;

		// To the caller's lines, else to Cemu's log.
		void Line(const std::string& text)
		{
			std::lock_guard lock(s_lineLock);
			if (s_options && s_options->line)
				s_options->line(text);
			else
				cemuLog_log(LogType::Force, "{}", text);
		}

		const char* PriorityName(sint32 priority)
		{
			switch (priority)
			{
			case FSC_PRIORITY_BASE: return "base";
			case FSC_PRIORITY_AOC: return "aoc";
			case FSC_PRIORITY_PATCH: return "patch";
			case FSC_PRIORITY_REDIRECT: return "redirect";
			default: return "?";
			}
		}

		// fsc.h's mount observer: each mount as it happens (on whichever thread mounts it: the
		// MLC's titles are mounted when the game first opens them).
		void OnMount(const FSCPS5MountEvent& event)
		{
			if (event.mountPath.starts_with("/internal/tempMount")) // TitleInfo's look into a title (its XML files)
				return;
			std::string text;
			if (event.unmount) // Cemu also unmounts what a title may not have mounted (/internal/code/)
				text = fmt::format("mount: unmounted {} ({}){}", event.mountPath, PriorityName(event.priority), event.ok ? "" : ": nothing was mounted there");
			else if (event.source.empty())
				text = fmt::format("mount: {}{} <- {} ({})", event.ok ? "" : "FAILED: ", event.mountPath, event.target, PriorityName(event.priority));
			else
				text = fmt::format("mount: {}{} <- {}: {} ({})", event.ok ? "" : "FAILED: ", event.mountPath, event.source, event.target,
								   PriorityName(event.priority));
			{
				std::lock_guard lock(s_lineLock);
				++s_mountLines;
			}
			Line(text);
		}

		const char* FormatName(TitleInfo::TitleDataFormat format)
		{
			switch (format)
			{
			case TitleInfo::TitleDataFormat::HOST_FS: return "Folder";
			case TitleInfo::TitleDataFormat::WUD: return "WUD/WUX";
			case TitleInfo::TitleDataFormat::WIIU_ARCHIVE: return "WUA";
			case TitleInfo::TitleDataFormat::NUS: return "NUS";
			case TitleInfo::TitleDataFormat::WUHB: return "WUHB";
			default: return "invalid";
			}
		}

		void PartLine(const char* part, TitleInfo& info, const char* note = "")
		{
			Line(fmt::format("title test:   {} {:016x} v{} {}: {}{}", part, info.GetAppTitleId(), info.GetAppTitleVersion(), FormatName(info.GetFormat()),
							 info.GetPrintPath(), note));
		}

		// A part's state as the title list holds it, for a title that was not prepared.
		void PartState(const char* part, TitleInfo& info)
		{
			Line(fmt::format("title test:   {} {}: {}", part, info.IsValid() ? "valid" : "NOT valid", info.IsValid() ? "nothing amiss" : info.PS5WhyNotUsable()));
		}

		// The executable through the title's mounts: the one cos.xml names, else the first RPX in code.
		bool ReadExecutable()
		{
			const std::string code = "/internal/current_title/code/";
			std::string name;
			const std::string argstr = CafeSystem::GetForegroundTitleArgStr();
			if (const size_t at = argstr.find(".rpx"); at != std::string::npos)
				name = argstr.substr(0, at + 4);
			sint32 status = 0;
			unsigned files = 0;
			if (FSCVirtualFile* dir = fsc_openDirIterator(code.c_str(), &status))
			{
				FSCDirEntry entry;
				while (fsc_nextDir(dir, &entry))
				{
					if (!entry.isFile)
						continue;
					++files;
					const std::string_view path = entry.GetPath();
					if (name.empty() && path.size() > 4 && boost::iequals(path.substr(path.size() - 4), ".rpx"))
						name = std::string(path);
				}
				fsc_close(dir);
			}
			if (name.empty())
			{
				Line(fmt::format("title test:   executable: FAILED: no RPX in code ({} files)", files));
				return false;
			}
			const auto data = fsc_extractFile((code + name).c_str());
			if (!data)
			{
				Line(fmt::format("title test:   executable code/{}: FAILED: it could not be read", name));
				return false;
			}
			uint64 hash = 0xcbf29ce484222325ull; // FNV-1a 64
			for (const uint8 b : *data)
				hash = (hash ^ b) * 0x100000001b3ull;
			// An RPX: a 32-bit big-endian ELF for the Cafe OS ABI (0xCA)
			const bool elf = data->size() > 0x10 && (*data)[0] == 0x7F && (*data)[1] == 'E' && (*data)[2] == 'L' && (*data)[3] == 'F' &&
							 (*data)[4] == 1 && (*data)[5] == 2 && (*data)[7] == 0xCA;
			Line(fmt::format("title test:   executable code/{}: {} bytes, fnv1a {:016x}, {} ({} files in code)", name, data->size(), hash,
							 elf ? "an RPX header" : "FAILED: not an RPX header", files));
			return elf;
		}
	}

	bool IsTestTitleArgStr(std::string_view argstr)
	{
		return argstr.starts_with(kTestProgram) && (argstr.size() == kTestProgram.size() || argstr[kTestProgram.size()] == ' ');
	}

	TitleTestResult RunTitleMountTest(const TitleTestOptions& options)
	{
		TitleTestResult result;
		{
			std::lock_guard lock(s_lineLock);
			s_options = &options;
			s_mountLines = 0;
		}
		// The list as the scan leaves it (the launcher's own scan runs at the start)
		CafeTitleList::JoinRefresh();
		std::vector<TitleId> ids;
		for (const TitleId id : CafeTitleList::GetAllTitleIds())
		{
			const auto type = TitleIdParser(id).GetType();
			if (type == TitleIdParser::TITLE_TYPE::BASE_TITLE || type == TitleIdParser::TITLE_TYPE::BASE_TITLE_DEMO)
				ids.push_back(id);
		}
		std::sort(ids.begin(), ids.end());
		Line(fmt::format("title test: {} base titles in the list", ids.size()));
		g_fscPS5MountObserver = OnMount;
		for (const TitleId id : ids)
		{
			GameInfo2 info = CafeTitleList::GetGameInfo(id);
			if (!info.IsValid())
				continue;
			++result.titles;
			Line(fmt::format("title test: {:016x} \"{}\"", id, info.GetBase().GetMetaTitleName()));
			PartLine("base  ", info.GetBase());
			if (info.HasUpdate())
				PartLine("update", info.GetUpdate());
			// CafeSystem mounts the first DLC only (its "todo - support for multi-title AOC")
			bool firstDlc = true;
			for (TitleInfo& aoc : info.GetAOC())
			{
				PartLine("dlc   ", aoc, firstDlc ? "" : " (not mounted: Cemu mounts the first DLC only)");
				firstDlc = false;
			}

			bool test = false, executable = false;
			GuestTestReport report;
			GuestRunOptions run;
			run.titleId = id;
			run.timeoutSeconds = options.timeoutSeconds;
			run.afterPrepare = [&] {
				executable = ReadExecutable();
				test = executable && IsTestTitleArgStr(CafeSystem::GetForegroundTitleArgStr());
				if (test && options.attachReport)
					options.attachReport(&report);
				if (!test)
					Line("title test:   mounted only, and taken down again (only the test titles are run)");
				return test;
			};
			const GuestRunResult ran = RunGuestProgram(run);
			if (test && options.attachReport)
				options.attachReport(nullptr);
			if (!ran.prepared)
			{
				Line(fmt::format("title test:   FAILED: the title was not prepared (CafeSystem status {})", ran.prepareStatus));
				PartState("base  ", info.GetBase());
				if (info.HasUpdate())
					PartState("update", info.GetUpdate());
				for (TitleInfo& aoc : info.GetAOC())
					PartState("dlc   ", aoc);
				continue;
			}
			if (executable)
				++result.mounted;
			if (!ran.launched)
				continue;
			++result.launched;
			const bool passed = ran.exited && report.Passed();
			if (passed)
				++result.passed;
			Line(fmt::format("title test:   ran {:.1f} s, {}: {}", ran.seconds, ran.exited ? "exited" : "TIME LIMIT", report.Summary()));
		}
		g_fscPS5MountObserver = nullptr;
		for (const auto& [path, reason] : CafeTitleList::PS5NotListed())
		{
			++result.notListed;
			Line(fmt::format("title test: not listed: {}: {}", _pathToUtf8(path), reason));
		}
		{
			std::lock_guard lock(s_lineLock);
			result.mountLines = s_mountLines;
		}
		Line(fmt::format("title test: {} of {} titles mounted, {} of {} test titles passed, {} not listed, {} mount lines; {}", result.mounted,
						 result.titles, result.passed, result.launched, result.notListed, result.mountLines, result.Passed() ? "PASSED" : "FAILED"));
		{
			std::lock_guard lock(s_lineLock);
			s_options = nullptr;
		}
		return result;
	}
}
