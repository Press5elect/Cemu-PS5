// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a made-up ISystemUpdates for the PC preview: the preview says what the updater's state is.
#pragma once

#include "ui/SystemUpdates.h"

namespace ps5::preview
{
	class FakeSystemUpdates final : public ps5::ui::ISystemUpdates
	{
	public:
		using Kind = ps5::updates::NoteLine::Kind;
		std::string Version() override { return "v0.0.1"; }
		ps5::titleupdate::State State() override { return status.state; }
		ps5::titleupdate::Status Status() override { return status; }
		void Check() override { ++checks; }
		void Download() override { ++downloads; }
		void Reinstall() override { ++reinstalls; }
		void Cancel() override { ++cancels; }
		bool Install() override
		{
			++installs;
			status.state = ps5::titleupdate::State::Installed;
			return true;
		}
		std::vector<ps5::updates::NoteLine> NewerNotes() override { return Notes("0.0.2"); }
		std::vector<ps5::updates::NoteLine> Changes() override
		{
			auto lines = Notes("0.0.2");
			for (const char* version : {"0.0.1", "0.0.0"})
				for (auto& line : Notes(version))
					lines.push_back(line);
			return lines;
		}
		std::vector<ps5::updates::NoteLine> ChangesSinceLastStart() override { return std::exchange(sinceLastStart, {}); }
		bool AutomaticCheck(std::string&) override
		{
			++automaticCalls;
			return false;
		}

		static std::vector<ps5::updates::NoteLine> Notes(const std::string& version)
		{
			return {{Kind::Version, "Cemu PS5 v" + version + ", 2027-01-02"},
					{Kind::Section, "Added"},
					{Kind::Item, "A made-up feature of the preview"},
					{Kind::Item, "Another one, whose description is long enough that it does not fit on one line of this window and goes on in the next one"},
					{Kind::Section, "Changed"},
					{Kind::Item, "Something that was there before"},
					{Kind::Section, "Fixed"},
					{Kind::Item, "A made-up crash"},
					{Kind::Item, "A made-up picture that was wrong"}};
		}

		ps5::titleupdate::Status status{.state = ps5::titleupdate::State::UpToDate, .version = "0.0.1", .reinstall = true};
		std::vector<ps5::updates::NoteLine> sinceLastStart;
		int checks = 0, downloads = 0, reinstalls = 0, cancels = 0, installs = 0, automaticCalls = 0;
	};
}
