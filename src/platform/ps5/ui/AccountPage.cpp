// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Settings > General > Active account's page (Folders.h): Cemu's Account settings on the pad. The account games
// use, its Mii name (the profile name), Mii, birthday, gender, email and country, and making and deleting
// accounts, in Cemu's words (GeneralSettings2.cpp, wxCreateAccountDialog.cpp). Cemu cannot edit a Mii; here a
// Mii file (.ffsd or .cfsd, the 96 bytes the Wii U and the 3DS store) can be given to the account. Every
// change is saved at once, as in Cemu.
#include "ui/Folders.h"

#include "ui/Icons.h"
#include "ui/Widgets.h"

#include <algorithm>
#include <cstdio>

namespace ps5::ui
{
	namespace
	{
		constexpr float kX = 320.f, kW = 1280.f, kFirstRow = 250.f, kRowH = 76.f, kBottomY = 980.f;
		constexpr size_t kMiiNameMax = 10; // Account::GetMiiName

		enum : int
		{
			kRowActive,
			kRowName,
			kRowMii,
			kRowBirthday,
			kRowGender,
			kRowEmail,
			kRowCountry,
			kRowCreate,
			kRowDelete,
			kRowCount
		};

		std::string Name(const AccountRow& a)
		{
			char id[16];
			std::snprintf(id, sizeof(id), " (%08x)", a.persistentId);
			return a.miiName + id;
		}
	}

	const AccountRow* FoldersUI::ActiveAccount() const
	{
		for (const AccountRow& a : m_accounts)
			if (a.active)
				return &a;
		return nullptr;
	}

	int FoldersUI::AccountRows() const { return kRowCount; }

	void FoldersUI::ReloadAccounts()
	{
		m_accounts = m_services->Accounts();
		m_accountError.clear();
		m_deleteAccount = 0;
	}

	void FoldersUI::AccountChanged(bool ok, const std::string& error, const char* message)
	{
		ReloadAccounts();
		if (ok)
			SetMessage(message);
		else
			m_accountError = error.empty() ? "The account could not be saved." : error;
	}

	void FoldersUI::AccountTyped(EditCommit what)
	{
		std::string error;
		if (what == EditCommit::NewAccount)
		{
			AccountChanged(m_services->CreateAccount(m_accountText, error), error, "Account created.");
			return;
		}
		const AccountRow* active = ActiveAccount();
		if (!active)
			return;
		AccountRow account = *active;
		if (what == EditCommit::MiiName)
			account.miiName = m_accountText;
		else if (what == EditCommit::Birthday)
			account.birthday = m_accountText;
		else
			account.email = m_accountText;
		AccountChanged(m_services->SaveAccount(account, error), error, "Account saved.");
	}

	void FoldersUI::AccountPicked(PickFor what, size_t row)
	{
		std::string error;
		if (what == PickFor::Account && row < m_accounts.size())
			AccountChanged(m_services->ChooseAccount(m_accounts[row].persistentId, error), error, "Games use this account now.");
		else if (what == PickFor::Country && row < m_countries.size())
			if (const AccountRow* active = ActiveAccount())
			{
				AccountRow account = *active;
				account.country = m_countries[row].index;
				AccountChanged(m_services->SaveAccount(account, error), error, "Account saved.");
			}
	}

	void FoldersUI::ChooseMiiFile(const std::string& path)
	{
		const AccountRow* active = ActiveAccount();
		if (!active)
			return;
		IFolderServices::JobRequest req;
		req.kind = FolderJobKind::ReadMii;
		req.path = path;
		req.persistentId = active->persistentId;
		if (m_job >= 0)
			m_services->CancelJob(m_job);
		m_jobKind = FolderJobKind::ReadMii;
		m_accountError.clear();
		m_job = m_services->StartJob(req);
		if (m_job < 0)
			m_accountError = "The file could not be read.";
	}

	void FoldersUI::InputAccount(const NavFrame& in, View& view)
	{
		if (m_job >= 0 && m_jobKind == FolderJobKind::ReadMii)
		{
			// a Mii file on a share can take seconds: its answer lands on the account it was chosen for
			if (in.Pressed(kCircle))
			{
				m_services->CancelJob(m_job);
				m_job = -1;
			}
			return;
		}
		if (m_deleteAccount)
		{
			if (in.Pressed(kCross))
			{
				std::string error;
				const uint32_t id = m_deleteAccount;
				AccountChanged(m_services->DeleteAccount(id, error), error, "Account deleted.");
			}
			else if (in.Pressed(kCircle))
				m_deleteAccount = 0;
			return;
		}
		if (in.Repeat(kDown))
			view.focus = std::min(view.focus + 1, kRowCount - 1);
		if (in.Repeat(kUp))
			view.focus = std::max(view.focus - 1, 0);
		if (in.Pressed(kCircle))
		{
			m_stack.pop_back();
			return;
		}
		const AccountRow* active = ActiveAccount();
		if (!active)
			return;
		if (view.focus == kRowMii && in.Pressed(kSquare) && active->ownMii)
		{
			if (!SquareAgain("mii", "Press Square again to go back to Cemu's own Mii.")) // a Mii from a Wii U may be nowhere else
				return;
			std::string error;
			AccountChanged(m_services->DefaultMii(active->persistentId, error), error, "The Mii is Cemu's own again.");
			return;
		}
		if (view.focus == kRowGender && (in.Pressed(kCross) || in.Pressed(kLeft) || in.Pressed(kRight)))
		{
			AccountRow account = *active;
			account.gender = account.gender ? 0 : 1;
			std::string error;
			AccountChanged(m_services->SaveAccount(account, error), error, "Account saved.");
			return;
		}
		if (!in.Pressed(kCross))
			return;
		m_accountError.clear();
		switch (view.focus)
		{
		case kRowActive:
		{
			std::vector<std::string> rows;
			int focus = 0;
			for (size_t i = 0; i < m_accounts.size(); ++i)
			{
				rows.push_back(Name(m_accounts[i]));
				if (m_accounts[i].active)
					focus = static_cast<int>(i);
			}
			PushPick(PickFor::Account, "Active account", std::move(rows));
			m_stack.back().focus = focus;
			break;
		}
		case kRowName:
			m_accountText = active->miiName;
			PushKeyboard("Mii name", m_accountText, false, EditCommit::MiiName, kMiiNameMax);
			break;
		case kRowMii:
			PushBrowser("", false, "Choose a Mii File");
			break;
		case kRowBirthday:
			m_accountText = active->birthday;
			std::replace(m_accountText.begin(), m_accountText.end(), '-', '/'); // the number pad has no '-'
			PushKeyboard("Birthday (year/month/day)", m_accountText, true, EditCommit::Birthday, kMiiNameMax);
			break;
		case kRowEmail:
			m_accountText = active->email;
			PushKeyboard("Email", m_accountText, false, EditCommit::Email);
			break;
		case kRowCountry:
		{
			m_countries = m_services->Countries();
			std::vector<std::string> rows;
			int focus = 0;
			for (size_t i = 0; i < m_countries.size(); ++i)
			{
				rows.push_back(m_countries[i].code);
				if (m_countries[i].index == active->country)
					focus = static_cast<int>(i);
			}
			PushPick(PickFor::Country, "Country", std::move(rows));
			m_stack.back().focus = focus;
			break;
		}
		case kRowCreate:
			m_accountText.clear();
			PushKeyboard("Create new account: Mii name", m_accountText, false, EditCommit::NewAccount, kMiiNameMax);
			break;
		case kRowDelete:
			if (m_accounts.size() < 2)
				m_accountError = "Can't delete the only account!"; // Cemu's words
			else
				m_deleteAccount = active->persistentId;
			break;
		default: break;
		}
	}

	void FoldersUI::DrawAccount(Ctx& ctx, Theme& theme, View& view)
	{
		const Palette& p = theme.colours;
		ImDrawList* dl = ctx.dl;
		ImFont* bold = ctx.F(Weight::SemiBold, theme.m.fontBody);
		ImFont* regular = ctx.F(Weight::Regular, theme.m.fontBody);
		ImFont* small = ctx.F(Weight::Regular, theme.m.fontSmall);
		const float size = theme.S(theme.m.fontBody), smallSize = theme.S(theme.m.fontSmall);
		const AccountRow* active = ActiveAccount();

		if (m_deleteAccount && active)
		{
			widget::PageTitle(ctx, Icon::Person, "Confirmation");
			char text[256];
			std::snprintf(text, sizeof(text), "Are you sure you want to delete the account %s with id %x? Its saves stay in the MLC.", active->miiName.c_str(),
						  active->persistentId);
			kit::TextWrapped(dl, regular, size, theme.P(kX, kFirstRow), theme.S(kW), p.text, text);
			return;
		}

		// Cemu's box
		widget::PageTitle(ctx, Icon::Person, "Account settings");
		if (!active)
			return;
		const bool reading = m_job >= 0 && m_jobKind == FolderJobKind::ReadMii;
		const auto set = [](const std::string& value) { return value.empty() ? std::string("\xE2\x80\x94") : value; };
		const struct
		{
			const char* label;
			std::string value;
			const char* help;
		} rows[kRowCount] = {
			{"Active account", Name(*active), "Selects the account games use. Each account has its own saves; the number is their folder's name."},
			{"Mii name", active->miiName, "The mii name is the profile name. Games show it. At most 10 characters."},
			{"Mii", reading ? "Reading the file\xE2\x80\xA6" : active->ownMii ? "From a file" : "Cemu's own",
			 active->ownMii ? "Cross chooses a Mii file (.ffsd, .cfsd); its name becomes the Mii name. Square goes back to Cemu's own Mii."
							: "Cross chooses a Mii file (.ffsd, .cfsd); its name becomes the Mii name."},
			{"Birthday", set(active->birthday), "Year, month and day."},
			{"Gender", active->gender ? "Male" : "Female", ""},
			{"Email", set(active->email), ""},
			{"Country", active->countryCode, ""},
			{"Create new account", std::to_string(m_accounts.size()) + " of 12", "Makes an account with its own saves, and selects it."},
			{"Delete the active account", "", "Deletes the account after a question. Its saves stay in the MLC."},
		};
		for (int i = 0; i < kRowCount; ++i)
		{
			const float y = kFirstRow + static_cast<float>(i) * kRowH;
			const Rect r = ctx.R(kX, y, kX + kW, y + kRowH - 10.f);
			const bool focus = i == view.focus;
			widget::Row(ctx, r, focus);
			const float ty = r.Centre().y - size * 0.6f;
			const bool enabled = i != kRowDelete || m_accounts.size() > 1;
			kit::Text(dl, bold, size, ImVec2(r.x0 + theme.S(28.f), ty), enabled ? p.text : p.disabled, rows[i].label);
			const float w = std::min(kit::TextSize(regular, size, rows[i].value.c_str()).x, r.W() * 0.6f);
			kit::TextEllipsis(dl, regular, size, ImVec2(r.x1 - theme.S(28.f) - w, ty), r.W() * 0.6f, i < kRowCreate ? p.accentText : p.textSecondary,
							  rows[i].value.c_str());
		}
		const char* line = m_accountError.empty() ? rows[std::clamp(view.focus, 0, kRowCount - 1)].help : m_accountError.c_str();
		kit::Text(dl, small, smallSize, theme.P(kX, kBottomY - 30.f), m_accountError.empty() ? p.textSecondary : p.bad, line);
	}

	void FoldersUI::HintsAccount(Ctx& ctx, Theme& theme) const
	{
		const float y = theme.P(0, theme.m.hintY).y;
		float x = theme.P(64.f, 0).x;
		auto hint = [&](Glyph g, const char* label) { x += widget::Hint(ctx, x, y, g, label, false) + theme.S(40.f); };
		if (m_deleteAccount)
		{
			hint(Glyph::Cross, "Yes");
			hint(Glyph::Circle, "No");
			return;
		}
		if (m_job >= 0 && m_jobKind == FolderJobKind::ReadMii)
		{
			hint(Glyph::Circle, "Cancel");
			return;
		}
		hint(Glyph::DPad, "Navigate");
		hint(Glyph::Cross, "Change");
		const AccountRow* active = ActiveAccount();
		if (!m_stack.empty() && m_stack.back().focus == kRowMii && active && active->ownMii)
			hint(Glyph::Square, "Restore");
		hint(Glyph::Circle, "Back");
	}
}
