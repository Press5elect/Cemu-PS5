// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the launcher's settings in Cemu's settings.xml (frontend/LauncherConfig.cpp).
//
// A child of Cemu's config (XMLChildConfig on GetConfigHandle(), as the wx GUI keeps its own):
// loaded and saved with settings.xml, each setting under its inventory section and key
// (ui/Settings.cpp kSettings), e.g. <content><Launcher><clock>0</clock></Launcher>
// <Diagnostics><BootLog>0</BootLog></Diagnostics>. Saved only when a value changed.
#pragma once

#include "ui/HomeOrder.h"
#include "ui/Settings.h"

#include <string>
#include <vector>

namespace ps5::frontend
{
	// The values loaded with settings.xml (the defaults before it is loaded).
	const ps5::ui::UiSettings& LauncherSettings();
	// Graphics > Screen Layout and its two rows, for the pictures from now on (LatteRenderTarget.cpp).
	void ApplyScreenLayout(const ps5::ui::UiSettings& values);

	// A game's own values (ui/GameSettings.h): Begin applies them to Cemu for the game, while settings.xml keeps
	// those of Settings, whoever saves it; End applies the ones of Settings again. SetGlobalValue changes a
	// value of Settings while the game runs (the In-Game Menu's volumes); it is kept with the next save.
	void BeginGameValues(const ps5::ui::UiSettings& values);
	void EndGameValues();
	// One of the running game's values changed (Async shader compile, Latency, the two Devices): used from now on.
	// True when it is another audio device (snd_core::AXOut_ps5RemakeDevice puts it to use).
	bool ApplyRunningValue(const ps5::ui::UiSettings& values, ps5::ui::SettingId id);
	void SetGlobalValue(ps5::ui::SettingId id, int choice);

	// Settings > Folders > Graphic Pack Folders: the folders Cemu loads graphic packs from besides its
	// graphicPacks/ (GraphicPack2.cpp's PS5 hunk). Set saves settings.xml when the list changed.
	std::vector<std::string> GraphicPackFolders();
	bool SetGraphicPackFolders(const std::vector<std::string>& folders);
	// Settings > Folders: the player's own folder for the save states (frontend/StateFolder.h) and the one with the NFC tags'
	// files (frontend/NfcTags.h); "" for those in Cemu's data. Set saves settings.xml.
	std::string SaveStateFolder();
	bool SetSaveStateFolder(const std::string& folder);
	std::string NfcTagFolder();
	bool SetNfcTagFolder(const std::string& folder);
	// The In-Game Menu's layout (Triangle in the menu, ui/QuickLayout.h): one line, "" for the menu as it
	// comes. Set saves settings.xml when the line changed.
	ps5::ui::IHomeOrder& HomeOrderStore(); // Home as the player arranged it
	std::string QuickMenuLayout();
	bool SetQuickMenuLayout(const std::string& line);

	// The first start's account page (ui/AccountPage.cpp) was answered; Set saves settings.xml.
	bool AccountAsked();
	bool SetAccountAsked();
	// The version whose What's New was shown last; "" before the first start of one that has it.
	std::string SeenVersion();
	bool SetSeenVersion(const std::string& version);

	// Phone GamePad (ui/PhonePad.h): on or off, and the key its QR code carries. Set saves settings.xml when one changed.
	struct PhonePadConfig
	{
		bool on = false;
		std::string key;
		bool operator==(const PhonePadConfig&) const = default;
	};
	PhonePadConfig PhonePadSetting();
	bool SetPhonePadSetting(const PhonePadConfig& setting);

	// The launcher's store: Load gives the loaded values; Save changes them and saves settings.xml
	// when something changed.
	class LauncherConfigStore final : public ps5::ui::ISettingsStore
	{
	public:
		bool Load(ps5::ui::UiSettings& out) override;
		bool Save(const ps5::ui::UiSettings& settings) override;
		uint32_t Writes() const override { return m_writes; }

	private:
		uint32_t m_writes = 0;
	};
}
