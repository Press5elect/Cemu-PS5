// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - prints the launcher's settings inventory (ui/Settings.cpp, the table the console's
// Settings screen is made from) as JSON, for check-settings.py.

#include "ui/Settings.h"

#include <cstdio>

namespace
{
	void String(const char* s)
	{
		std::putchar('"');
		for (; *s; ++s)
		{
			if (*s == '"' || *s == '\\')
				std::printf("\\%c", *s);
			else if (*s == '\n')
				std::printf("\\n");
			else
				std::putchar(*s);
		}
		std::putchar('"');
	}
}

int main()
{
	int settings = 0, entries = 0;
	const ps5::ui::SettingInfo* first = ps5::ui::Settings(settings);
	// then the In-Game Menu's tiles and entries (checked the same way)
	const ps5::ui::SettingInfo* second = ps5::ui::InGameMenuEntries(entries);
	const int count = settings + entries;
	std::printf("[\n");
	for (int i = 0; i < count; ++i)
	{
		const ps5::ui::SettingInfo& s = i < settings ? first[i] : second[i - settings];
		std::printf("  {\"category\": ");
		String(s.category);
		std::printf(", \"section\": ");
		String(s.section);
		std::printf(", \"key\": ");
		String(s.key);
		std::printf(", \"label\": ");
		String(s.label);
		std::printf(", \"description\": ");
		String(s.description);
		std::printf(", \"origin\": \"%s\", \"source\": ", s.origin == ps5::ui::TextOrigin::CemuExact ? "exact" : "written");
		String(s.source);
		std::printf(", \"default\": %d, \"next_start\": %s, \"choices\": [", s.defaultChoice, s.nextStart ? "true" : "false");
		for (int c = 0; c < s.choiceCount; ++c)
		{
			if (c)
				std::printf(", ");
			String(s.choices[c]);
		}
		std::printf("]");
		if (s.storedValues)
		{
			std::printf(", \"stored\": [");
			for (int c = 0; c < s.choiceCount; ++c)
				std::printf("%s%d", c ? ", " : "", s.storedValues[c]);
			std::printf("]");
		}
		if (s.group)
		{
			std::printf(", \"group\": ");
			String(s.group);
		}
		if (s.choiceSource)
		{
			std::printf(", \"choice_source\": ");
			String(s.choiceSource);
		}
		if (s.cemuConfig)
			std::printf(", \"cemu_config\": true");
		if (s.writtenDescription)
			std::printf(", \"description_origin\": \"written\"");
		std::printf("}%s\n", i + 1 < count ? "," : "");
	}
	std::printf("]\n");
	return 0;
}
