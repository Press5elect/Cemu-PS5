// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the PC preview's settings store: the launcher's settings in the shape Cemu's settings.xml
// gives them on the console (<content><Section><key>value</key>...), through pugixml. The console's
// store is frontend/LauncherConfig.cpp, a child of Cemu's own config.
#pragma once

#include "ui/Settings.h"

#include <pugixml.hpp>

#include <cstdio>
#include <string>

namespace ps5::preview
{
	class XmlSettingsStore final : public ps5::ui::ISettingsStore
	{
	public:
		explicit XmlSettingsStore(std::string path) : m_path(std::move(path)) {}

		bool Load(ps5::ui::UiSettings& out) override
		{
			pugi::xml_document doc;
			if (!doc.load_file(m_path.c_str()))
				return false;
			const pugi::xml_node content = doc.child("content");
			int count = 0;
			const ps5::ui::SettingInfo* all = ps5::ui::Settings(count);
			for (int i = 0; i < count; ++i)
			{
				// section "": a key of Cemu's own, directly under <content> (cpu_mode)
				const pugi::xml_node value = all[i].section[0] ? content.child(all[i].section).child(all[i].key) : content.child(all[i].key);
				if (value)
					out.Set(all[i].id, ps5::ui::ChoiceOfStored(all[i], value.text().as_int(ps5::ui::StoredValue(all[i], all[i].defaultChoice))));
			}
			return true;
		}

		bool Save(const ps5::ui::UiSettings& settings) override
		{
			pugi::xml_document doc;
			pugi::xml_node declaration = doc.append_child(pugi::node_declaration);
			declaration.append_attribute("version") = "1.0";
			declaration.append_attribute("encoding") = "UTF-8";
			pugi::xml_node content = doc.append_child("content");
			int count = 0;
			const ps5::ui::SettingInfo* all = ps5::ui::Settings(count);
			for (int i = 0; i < count; ++i)
			{
				const int stored = ps5::ui::StoredValue(all[i], settings.Get(all[i].id));
				if (!all[i].section[0])
				{
					content.append_child(all[i].key).text().set(stored);
					continue;
				}
				pugi::xml_node section = content.child(all[i].section);
				if (!section)
					section = content.append_child(all[i].section);
				section.append_child(all[i].key).text().set(stored);
			}
			// Written whole to a new file, then renamed over the old one (never a half-written file).
			const std::string temp = m_path + ".new";
			if (!doc.save_file(temp.c_str(), "    ") || std::rename(temp.c_str(), m_path.c_str()) != 0)
			{
				std::remove(temp.c_str());
				return false;
			}
			++m_writes;
			return true;
		}

		uint32_t Writes() const override { return m_writes; }

	private:
		std::string m_path;
		uint32_t m_writes = 0;
	};
}
