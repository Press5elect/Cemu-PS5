// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Cemu's graphic packs on the pad: the Graphic Packs page of a game (from its options in the
// launcher, and from the In-Game Menu while it runs) and the community graphic packs' download.
//
// The page is Cemu's graphic packs window (src/gui/wxgui/GraphicPacksWindow2.cpp at the pin) for one
// game, in one list: the game's packs under their folders of Cemu's tree (a pack's "path" in its
// rules.txt, without the game's own name), each turned on or off with Cross as Cemu's check box does,
// and under a pack that is on, its presets, one row for each of Cemu's preset boxes (a category's name, or
// Cemu's "Active preset"), changed with left and right. The focused pack's description is shown as Cemu
// shows it ("This graphic pack has no description" without one). While its game runs a change applies at
// once as Cemu applies it, unless Cemu needs a restart for it (a pack that redefines textures): then the
// page says "You have to restart the game in order to apply the new settings." and the In-Game Menu offers
// Restart Game. The page's last row is Cemu's download, "Download latest community patches".
//
// The download is Cemu's (DownloadGraphicPacksWindow.cpp): it asks cemu.info where the latest release of
// the community's graphic packs is (GitHub's cemu-project/cemu_graphic_packs), compares its name with
// graphicPacks/downloadedGraphicPacks/version.txt, asks before replacing packs already downloaded, then
// downloads the release into memory and extracts it. Here the extraction goes into a new folder that
// replaces downloadedGraphicPacks only once it is whole, so a failed or cancelled download leaves the
// packs that were there. It is only ever started by the user, never while a game runs ("Graphic packs
// cannot be updated while a game is running."), and has nothing to do with the account's Network Service.
//
// The data comes from IGraphicPacks (frontend/GraphicPackServices.cpp on the console, with Cemu's
// GraphicPack2; a stand-in with made-up packs in the PC preview). The rows (MakePackRows) are used by the
// In-Game Menu too (ui/InGameMenu.cpp), which draws them in the game's own frame.
#pragma once

#include "ui/DrawKit.h"
#include "ui/Fonts.h"
#include "ui/Input.h"
#include "ui/Theme.h"
#include "ui/Widgets.h" // Ctx

#include <cstdint>
#include <string>
#include <vector>

namespace ps5::ui
{
	// One of Cemu's preset boxes of a pack: its category ("" for Cemu's "Active preset") and the presets
	// that can be chosen now (Cemu's visible ones), with the one active.
	struct PackPresetBox
	{
		std::string category;
		std::vector<std::string> presets;
		int active = 0;
	};

	struct PackInfo
	{
		std::string id;			 // Cemu's key for it in settings.xml (GetNormalizedPathString)
		std::string name;		 // GetName
		std::string folder;		 // its folder in Cemu's tree, without the game's own name ("Graphics", "Mods")
		std::string description; // "" when it has none
		bool enabled = false;
		bool defaultEnabled = false; // rules.txt says "default = true" (Cemu turns it on by itself)
		bool activated = false;		 // active in the game that runs now
		bool needsRestart = false;	 // Cemu needs a restart to change it while its game runs (texture rules)
		int vsyncFrequency = 0;		 // its vsyncFrequency (0: none)
		std::vector<PackPresetBox> presets;
	};

	enum class PackDownloadStage : uint8_t
	{
		Idle,
		Checking,	 // Cemu's "Checking version..."
		Question,	 // "Updated graphic packs are available. Do you want to download and install them?"
		Downloading, // "Downloading graphic packs..."
		Extracting,	 // "Extracting..."
		Finished,	 // `message` says how it ended (Cemu's words where Cemu has them)
		Failed,
	};

	struct PackDownloadStatus
	{
		PackDownloadStage stage = PackDownloadStage::Idle;
		float progress = 0.f; // 0..1 while downloading or extracting
		std::string message;  // Finished / Failed: what happened
		std::string release;  // the release's name (GitHub's "name"), once known
	};

	class IGraphicPacks
	{
	public:
		virtual ~IGraphicPacks() = default;
		// The packs of a game (its title id; Cemu's universal packs too), in Cemu's tree order.
		virtual std::vector<PackInfo> PacksFor(uint64_t titleId) = 0;
		// Every pack loaded.
		virtual size_t Count() = 0;
		// On or off / a preset: returns false when Cemu needs a restart for it to take effect (only while its
		// game runs; in the launcher a change is for the next start anyway).
		virtual bool SetEnabled(const std::string& id, bool on) = 0;
		virtual bool SetPreset(const std::string& id, const std::string& category, const std::string& preset) = 0;
		// A change made since the game started that waits for a restart.
		virtual bool RestartPending() = 0;
		// Cemu's settings.xml written, once, when something changed (on leaving the page).
		virtual void Save() = 0;
		// The release downloaded last (version.txt), "" when none.
		virtual std::string DownloadedRelease() = 0;
		virtual bool GameRunning() = 0;
		// The download: started by the user; Answer takes the question's answer; Cancel stops it (the packs
		// that were there are kept); Poll gives where it is (and loads the packs again when it has finished).
		virtual void StartDownload() = 0;
		virtual void Answer(bool yes) = 0;
		virtual void CancelDownload() = 0;
		virtual PackDownloadStatus PollDownload() = 0;
		// Called each frame of the launcher while no page of the packs is open: the community packs' check once a
		// start (downloaded when there are none, else when there is a newer release). True with a line to show.
		virtual bool AutomaticUpdate(std::string& notice) = 0;
	};

	// The Graphic Packs page's rows, as both the launcher and the In-Game Menu show them.
	struct PackRow
	{
		enum class Kind : uint8_t { Folder, Pack, Preset, Download } kind = Kind::Pack;
		int pack = -1;	   // the pack (an index into the PacksFor list)
		int box = -1;	   // Preset: the preset box
		std::string label; // the folder's, the pack's or the box's name ("Active preset")
		std::string value; // Pack: "On" / "Off"; Preset: the active preset
	};
	std::vector<PackRow> MakePackRows(const std::vector<PackInfo>& packs, bool withDownload);
	// Whether a row can be focused (a folder's name is a heading).
	inline bool PackRowFocusable(const PackRow& row) { return row.kind != PackRow::Kind::Folder; }
	// The words under the focused row: the pack's description, with what the page knows about it.
	std::string PackRowHelp(const std::vector<PackInfo>& packs, const PackRow& row, bool gameRunning);

	// Cemu's own words (GraphicPacksWindow2.cpp, DownloadGraphicPacksWindow.cpp at the pin), with "community
	// patches" where Cemu says "graphic packs": the name this port shows. Files and keys keep Cemu's.
	inline constexpr const char* kPackNoDescription = "This community patch has no description";
	inline constexpr const char* kPackActivePreset = "Active preset";
	// Cemu's words for a game's settings; its packs window says "Restart of Cemu", more than it takes
	// (ps5/tests/guest/run-settings-live.py)
	inline constexpr const char* kPackRestartRequired = "You have to restart the game in order to apply the new settings.";
	inline constexpr const char* kPackDownloadLabel = "Download latest community patches";
	inline constexpr const char* kPackDownloadWhileRunning = "Community patches cannot be updated while a game is running.";
	inline constexpr const char* kPackNoUpdates = "No updates available.";
	inline constexpr const char* kPackUpdateQuestion = "Updated community patches are available. Do you want to download and install them?";
	inline constexpr const char* kPackConnectFailed = "Failed to connect to server";
	inline constexpr const char* kPackCheckingTitle = "Checking version...";
	inline constexpr const char* kPackDownloadingTitle = "Downloading community patches...";
	inline constexpr const char* kPackExtractingTitle = "Extracting...";
	inline constexpr const char* kPackRemovedWarning = "This update removed or renamed the following community patches:";
	inline constexpr const char* kPackSetUpAgain = "You may need to set them up again.";
	// The download's description, in Cemu's style (Cemu's button has no tooltip).
	inline constexpr const char* kPackDownloadHelp =
		"Downloads the latest community patches from the Cemu community's collection on GitHub and installs them in the graphicPacks "
		"folder. Cemu does this by itself when it starts; choose this to look again now.";

	// The launcher's Graphic Packs page for a game, and the download's window, drawn full-screen over the
	// launcher while open. The launcher routes input and drawing to it while Active().
	class GraphicPacksUI
	{
	public:
		void Bind(IGraphicPacks* packs) { m_packs = packs; }
		// The page of a game.
		void Open(uint64_t titleId, const std::string& gameName);
		// The download's window alone (Settings > Graphics).
		void OpenDownload();
		bool Active() const { return m_open; }
		// Returns false when it has closed itself.
		bool Input(const NavFrame& in, float dt);
		void Draw(Ctx& ctx, Theme& theme, Fonts& fonts, float dt);
		void Hints(Ctx& ctx, Theme& theme) const;
		// For the preview's checks.
		int Focus() const { return m_focus; }
		const std::vector<PackRow>& Rows() const { return m_rows; }
		const PackDownloadStatus& Download() const { return m_download; }

	private:
		void Reload();
		void Close();
		void StartDownload();
		void DrawDownload(Ctx& ctx, Theme& theme);
		void DownloadInput(const NavFrame& in);

		IGraphicPacks* m_packs = nullptr;
		bool m_open = false;
		bool m_downloadOnly = false;
		bool m_downloadShown = false; // the download's window is up
		uint64_t m_titleId = 0;
		std::string m_gameName;
		std::vector<PackInfo> m_list;
		std::vector<PackRow> m_rows;
		int m_focus = 0, m_scroll = 0;
		bool m_changed = false;
		PackDownloadStatus m_download;
		std::string m_message;
		float m_messageTime = 0.f;
	};
}
