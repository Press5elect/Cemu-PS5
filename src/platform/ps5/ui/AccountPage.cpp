// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Settings > General > Active account's page (Folders.h): Cemu's Account settings on the pad. The account games
// use, its Mii name (the profile name), Mii, birthday, gender, email and country, and making and deleting
// accounts, in Cemu's words (GeneralSettings2.cpp, wxCreateAccountDialog.cpp). Cemu cannot edit a Mii; here a
// Mii file (.ffsd or .cfsd, the 96 bytes the Wii U and the 3DS store) can be given to the account. Every
// change is saved at once, as in Cemu. The first start opens it too, with the rows a player begins with.
#include "ui/Folders.h"

#include "ui/Icons.h"
#include "ui/Widgets.h"

#include <algorithm>
#include <cstdio>
#include <numeric>

namespace ps5::ui
{
	namespace
	{
		constexpr float kX = 320.f, kW = 1280.f, kFirstRow = 250.f, kFirstStartRowH = 76.f, kSettingsFirstRow = 200.f, kRowH = 54.f, kBottomY = 980.f;
		constexpr size_t kMiiNameMax = 10; // Account::GetMiiName
		constexpr size_t kOnlineIdMax = 16; // a PNID, and its password

		enum : int
		{
			kRowActive,
			kRowName,
			kRowMii,
			kRowBirthday,
			kRowGender,
			kRowEmail,
			kRowCountry,
			kRowService,
			kRowOnline,
			kRowSignIn,
			kRowCreate,
			kRowDelete,
			kRowDone, // the first start's page only
			kRowCount
		};

		std::string Name(const AccountRow& a)
		{
			char id[16];
			std::snprintf(id, sizeof(id), " (%08x)", a.persistentId);
			return a.miiName + id;
		}

		// Cemu has the countries' codes only (ncrypto.cpp's table)
		constexpr struct
		{
			const char* code;
			const char* name;
		} kCountryNames[] = {
			{"AD", "Andorra"}, {"AE", "United Arab Emirates"}, {"AG", "Antigua and Barbuda"}, {"AI", "Anguilla"}, {"AL", "Albania"},
			{"AN", "Netherlands Antilles"}, {"AO", "Angola"}, {"AR", "Argentina"}, {"AT", "Austria"}, {"AU", "Australia"}, {"AW", "Aruba"},
			{"AZ", "Azerbaijan"}, {"BA", "Bosnia and Herzegovina"}, {"BB", "Barbados"}, {"BE", "Belgium"}, {"BG", "Bulgaria"}, {"BH", "Bahrain"},
			{"BM", "Bermuda"}, {"BO", "Bolivia"}, {"BR", "Brazil"}, {"BS", "Bahamas"}, {"BW", "Botswana"}, {"BZ", "Belize"}, {"CA", "Canada"},
			{"CH", "Switzerland"}, {"CL", "Chile"}, {"CN", "China"}, {"CO", "Colombia"}, {"CR", "Costa Rica"}, {"CY", "Cyprus"},
			{"CZ", "Czech Republic"}, {"DE", "Germany"}, {"DJ", "Djibouti"}, {"DK", "Denmark"}, {"DM", "Dominica"}, {"DO", "Dominican Republic"},
			{"EC", "Ecuador"}, {"EE", "Estonia"}, {"EG", "Egypt"}, {"ER", "Eritrea"}, {"ES", "Spain"}, {"FI", "Finland"}, {"FR", "France"},
			{"GB", "United Kingdom"}, {"GD", "Grenada"}, {"GF", "French Guiana"}, {"GG", "Guernsey"}, {"GH", "Ghana"}, {"GI", "Gibraltar"},
			{"GP", "Guadeloupe"}, {"GR", "Greece"}, {"GT", "Guatemala"}, {"GY", "Guyana"}, {"HK", "Hong Kong"}, {"HN", "Honduras"},
			{"HR", "Croatia"}, {"HT", "Haiti"}, {"HU", "Hungary"}, {"ID", "Indonesia"}, {"IE", "Ireland"}, {"IM", "Isle of Man"}, {"IN", "India"},
			{"IS", "Iceland"}, {"IT", "Italy"}, {"JE", "Jersey"}, {"JM", "Jamaica"}, {"JO", "Jordan"}, {"JP", "Japan"},
			{"KN", "Saint Kitts and Nevis"}, {"KR", "South Korea"}, {"KW", "Kuwait"}, {"KY", "Cayman Islands"}, {"LC", "Saint Lucia"},
			{"LI", "Liechtenstein"}, {"LS", "Lesotho"}, {"LT", "Lithuania"}, {"LU", "Luxembourg"}, {"LV", "Latvia"}, {"MC", "Monaco"},
			{"ME", "Montenegro"}, {"MK", "North Macedonia"}, {"ML", "Mali"}, {"MO", "Macau"}, {"MQ", "Martinique"}, {"MR", "Mauritania"},
			{"MS", "Montserrat"}, {"MT", "Malta"}, {"MX", "Mexico"}, {"MY", "Malaysia"}, {"MZ", "Mozambique"}, {"NA", "Namibia"}, {"NE", "Niger"},
			{"NG", "Nigeria"}, {"NI", "Nicaragua"}, {"NL", "Netherlands"}, {"NO", "Norway"}, {"NZ", "New Zealand"}, {"OM", "Oman"},
			{"PA", "Panama"}, {"PE", "Peru"}, {"PH", "Philippines"}, {"PL", "Poland"}, {"PT", "Portugal"}, {"PY", "Paraguay"}, {"QA", "Qatar"},
			{"RO", "Romania"}, {"RS", "Serbia"}, {"RU", "Russia"}, {"SA", "Saudi Arabia"}, {"SD", "Sudan"}, {"SE", "Sweden"}, {"SG", "Singapore"},
			{"SI", "Slovenia"}, {"SK", "Slovakia"}, {"SM", "San Marino"}, {"SO", "Somalia"}, {"SR", "Suriname"}, {"SV", "El Salvador"},
			{"SY", "Syria"}, {"SZ", "Eswatini"}, {"TC", "Turks and Caicos Islands"}, {"TD", "Chad"}, {"TH", "Thailand"}, {"TR", "Turkey"},
			{"TT", "Trinidad and Tobago"}, {"TW", "Taiwan"}, {"US", "United States"}, {"UY", "Uruguay"}, {"VA", "Vatican City"},
			{"VC", "Saint Vincent and the Grenadines"}, {"VE", "Venezuela"}, {"VG", "Virgin Islands (UK)"}, {"VI", "Virgin Islands (US)"},
			{"ZA", "South Africa"}, {"ZM", "Zambia"}, {"ZW", "Zimbabwe"},
		};
		std::string CountryName(const std::string& code)
		{
			if (code == "NN")
				return "Not set";
			for (const auto& country : kCountryNames)
				if (code == country.code)
					return country.name;
			return code;
		}

		const char* ServiceName(int service) // Cemu's NetworkService
		{
			return service == 2 ? "Pretendo" : service == 3 ? "Custom" : "Offline";
		}

		// As Cemu makes it: nobody has given it anything
		bool Untouched(const AccountRow& a) { return a.miiName == "default" && a.birthday.empty() && !a.ownMii && a.gender == 0 && a.country == 0; }
	}

	const AccountRow* FoldersUI::ActiveAccount() const
	{
		for (const AccountRow& a : m_accounts)
			if (a.active)
				return &a;
		return nullptr;
	}

	std::vector<int> FoldersUI::AccountRowIds() const
	{
		if (m_accountAsked)
			return {kRowName, kRowMii, kRowBirthday, kRowGender, kRowCountry, kRowDone};
		std::vector<int> rows(kRowDone);
		std::iota(rows.begin(), rows.end(), 0);
		return rows;
	}

	int FoldersUI::AccountRows() const { return static_cast<int>(AccountRowIds().size()); }

	bool FoldersUI::OpenAccountQuestion()
	{
		if (!m_services || !m_services->DataFolder().missing.empty() || !m_services->AccountQuestion())
			return false;
		Open(Page::Account);
		m_accountAsked = true;
		return true;
	}

	void FoldersUI::ReloadAccounts()
	{
		m_accounts = m_services->Accounts();
		m_online = m_accountAsked ? OnlineRow{} : m_services->Online();
		m_accountNote.clear();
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
		if (what == EditCommit::SignInId)
		{
			m_signInId = m_accountText;
			std::erase(m_signInId, ' ');
			m_accountText.clear();
			if (!m_signInId.empty())
				PushKeyboard("Password", m_accountText, false, EditCommit::SignInPassword, kOnlineIdMax, true);
			return;
		}
		if (what == EditCommit::SignInPassword)
		{
			StartSignIn();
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

	void FoldersUI::ChooseOnlineFolder(const std::string& path)
	{
		IFolderServices::JobRequest req;
		req.kind = FolderJobKind::FindOnlineFiles;
		req.path = path;
		if (m_job >= 0)
			m_services->CancelJob(m_job);
		m_jobKind = FolderJobKind::FindOnlineFiles;
		m_accountError.clear();
		m_accountNote.clear();
		m_job = m_services->StartJob(req);
		if (m_job < 0)
			m_accountError = "The folder could not be read.";
	}

	void FoldersUI::StartSignIn()
	{
		IFolderServices::JobRequest req;
		req.kind = FolderJobKind::SignIn;
		req.signInId = m_signInId;
		req.password.swap(m_accountText);
		const AccountRow* active = ActiveAccount();
		if (!active || req.password.empty())
			return;
		req.persistentId = active->persistentId;
		if (m_job >= 0)
			m_services->CancelJob(m_job);
		m_jobKind = FolderJobKind::SignIn;
		m_accountError.clear();
		m_accountNote.clear();
		m_job = m_services->StartJob(req);
		if (m_job < 0)
			m_accountError = "The sign-in could not be started.";
	}

	void FoldersUI::NextNetworkService(int step)
	{
		std::vector<int> services{0, 2};
		if (m_online.customService)
			services.push_back(3);
		const int count = static_cast<int>(services.size());
		const int now = static_cast<int>(std::find(services.begin(), services.end(), m_online.service) - services.begin()) % count;
		std::string error;
		const int next = services[static_cast<size_t>((now + step + count) % count)];
		AccountChanged(m_services->SetNetworkService(next, error), error, next ? "Games play online with this account now." : "Online play is off.");
	}

	void FoldersUI::InputAccount(const NavFrame& in, View& view)
	{
		if (AccountJob())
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
			view.focus = std::min(view.focus + 1, AccountRows() - 1);
		if (in.Repeat(kUp))
			view.focus = std::max(view.focus - 1, 0);
		if (in.Repeat(kDown) || in.Repeat(kUp))
		{
			m_accountError.clear(); // the row's own line again
			m_accountNote.clear();
		}
		if (in.Pressed(kCircle) && !m_accountAsked)
		{
			m_stack.pop_back();
			return;
		}
		const int row = AccountRowIds()[static_cast<size_t>(view.focus)];
		if (row == kRowDone && in.Pressed(kCross))
		{
			m_services->AccountAnswered();
			Close();
			return;
		}
		const AccountRow* active = ActiveAccount();
		if (!active)
			return;
		if (row == kRowMii && in.Pressed(kSquare) && active->ownMii)
		{
			if (!SquareAgain("mii", "Press " UI_SQUARE " again to go back to the default Mii.")) // a Mii from a Wii U may be nowhere else
				return;
			std::string error;
			AccountChanged(m_services->DefaultMii(active->persistentId, error), error, "The Mii is the default one again.");
			return;
		}
		if (row == kRowSignIn && in.Pressed(kSquare) && !m_online.accountId.empty())
		{
			if (!SquareAgain("sign out", "Press " UI_SQUARE " again to sign out. The account and its saves stay."))
				return;
			std::string error;
			AccountChanged(m_services->SignOut(active->persistentId, error), error, "Signed out. Online play is off.");
			return;
		}
		if (row == kRowGender && (in.Pressed(kCross) || in.Pressed(kLeft) || in.Pressed(kRight)))
		{
			AccountRow account = *active;
			account.gender = account.gender ? 0 : 1;
			std::string error;
			AccountChanged(m_services->SaveAccount(account, error), error, "Account saved.");
			return;
		}
		if (row == kRowService && (in.Pressed(kCross) || in.Pressed(kLeft) || in.Pressed(kRight)))
		{
			NextNetworkService(in.Pressed(kLeft) ? -1 : 1);
			return;
		}
		if (!in.Pressed(kCross))
			return;
		m_accountError.clear();
		m_accountNote.clear();
		switch (row)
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
			m_accountText = m_accountAsked && active->miiName == "default" ? "" : active->miiName;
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
			std::ranges::sort(m_countries, [](const CountryRow& a, const CountryRow& b) { // "Not set", then by name
				return (a.code == "NN") != (b.code == "NN") ? a.code == "NN" : CountryName(a.code) < CountryName(b.code);
			});
			std::vector<std::string> rows;
			int focus = 0;
			for (size_t i = 0; i < m_countries.size(); ++i)
			{
				rows.push_back(CountryName(m_countries[i].code));
				if (m_countries[i].index == active->country)
					focus = static_cast<int>(i);
			}
			PushPick(PickFor::Country, "Country", std::move(rows));
			m_stack.back().focus = focus;
			break;
		}
		case kRowOnline: PushBrowser("", true, "Choose the Folder with Your Wii U's Files"); break;
		case kRowSignIn:
			if (!m_online.files)
			{
				m_accountError = "Signing in needs the files of your own Wii U first: Online play requirements.";
				break;
			}
			m_accountText = m_online.accountId;
			PushKeyboard("Pretendo Network ID", m_accountText, false, EditCommit::SignInId, kOnlineIdMax);
			break;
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
		widget::PageTitle(ctx, Icon::Person, m_accountAsked ? "Create Your Account" : "Account settings");
		if (!active)
			return;
		const bool reading = m_job >= 0 && m_jobKind == FolderJobKind::ReadMii;
		const bool searching = m_job >= 0 && m_jobKind == FolderJobKind::FindOnlineFiles;
		const bool signingIn = m_job >= 0 && m_jobKind == FolderJobKind::SignIn;
		const auto set = [](const std::string& value) { return value.empty() ? std::string("\xE2\x80\x94") : value; };
		const struct
		{
			const char* label;
			std::string value;
			const char* help;
		} all[kRowCount] = {
			{"Active account", Name(*active), "Selects the account games use. Each account has its own saves; the number is their folder's name."},
			{"Mii name", m_accountAsked && active->miiName == "default" ? "Not set" : active->miiName, "The mii name is the profile name. Games show it. At most 10 characters."},
			{"Mii", reading ? "Reading the file\xE2\x80\xA6" : active->ownMii ? "From a file" : "Default",
			 active->ownMii ? UI_CROSS " chooses a Mii file (.ffsd, .cfsd); its name becomes the Mii name. " UI_SQUARE " goes back to the default Mii."
							: UI_CROSS " chooses a Mii file (.ffsd, .cfsd); its name becomes the Mii name."},
			{"Birthday", set(active->birthday), "Year, month and day."},
			{"Gender", active->gender ? "Male" : "Female", ""},
			{"Email", set(active->email), ""},
			{"Country", CountryName(active->countryCode), ""},
			{"Network Service", m_online.service && !m_online.ready ? std::string(ServiceName(m_online.service)) + " (not available)" : ServiceName(m_online.service),
			 !m_online.ready				   ? m_online.problem.c_str()
			 : m_online.service == 2 ? "Connects to the Pretendo Network Service. Pretendo is a fan project, not part of Cemu PS5."
			 : m_online.service == 3 ? "Connects to a custom Network Service (configured via network_services.xml)."
									 : "Online functionality disabled for this account."}, // Cemu's words
			{"Online play requirements", searching ? "Searching the folder\xE2\x80\xA6" : m_online.files ? "Complete" : m_online.started ? "Incomplete" : "Not set up",
			 UI_CROSS " chooses the folder with otp.bin, seeprom.bin and the certificates of your own Wii U. An account.dat there, with its password saved, "
					  "signs the active account in."},
			{"Pretendo Network ID", signingIn ? "Signing in\xE2\x80\xA6" : m_online.accountId.empty() ? "Not signed in" : m_online.accountId,
			 m_online.accountId.empty() ? UI_CROSS " signs in with your ID and password. This account takes the name and the Mii of your Pretendo account; its saves stay."
										: UI_CROSS " signs in again or with another ID. " UI_SQUARE " signs out."},
			{"Create new account", std::to_string(m_accounts.size()) + " of 12", "Makes an account with its own saves, and selects it."},
			{"Delete the active account", "", "Deletes the account after a question. Its saves stay in the MLC."},
			{Untouched(*active) ? "Skip" : "Done", "", ""},
		};
		float firstRow = kSettingsFirstRow, rowH = kRowH, lineY = kSettingsFirstRow + kRowCount * kRowH - 48.f; // above the messages
		if (m_accountAsked)
		{
			firstRow = 300.f;
			rowH = kFirstStartRowH;
			lineY = kBottomY - 40.f;
			kit::TextWrapped(dl, regular, size, theme.P(kX, 200.f), theme.S(kW), p.textSecondary,
							 "Games show your name and use your Mii. It is all optional, and you can change it later in Settings.");
		}
		const std::vector<int> ids = AccountRowIds();
		for (size_t at = 0; at < ids.size(); ++at)
		{
			const int i = ids[at];
			const auto& row = all[i];
			const float y = firstRow + static_cast<float>(at) * rowH;
			const Rect r = ctx.R(kX, y, kX + kW, y + rowH - 10.f);
			const bool focus = static_cast<int>(at) == view.focus;
			widget::Row(ctx, r, focus);
			ctx.Point(r, &view.focus, static_cast<int>(at));
			const float ty = r.Centre().y - size * 0.6f;
			const bool enabled = i != kRowDelete || m_accounts.size() > 1;
			kit::Text(dl, bold, size, ImVec2(r.x0 + theme.S(28.f), ty), enabled ? p.text : p.disabled, row.label);
			const float w = std::min(kit::TextSize(regular, size, row.value.c_str()).x, r.W() * 0.6f);
			kit::TextEllipsis(dl, regular, size, ImVec2(r.x1 - theme.S(28.f) - w, ty), r.W() * 0.6f, i < kRowCreate ? p.accentText : p.textSecondary,
							  row.value.c_str());
		}
		const char* line = !m_accountNote.empty() ? m_accountNote.c_str() : m_accountError.empty() ? all[ids[static_cast<size_t>(std::clamp(view.focus, 0, static_cast<int>(ids.size()) - 1))]].help : m_accountError.c_str();
		kit::TextWrapped(dl, small, smallSize, theme.P(kX, lineY), theme.S(kW), m_accountError.empty() ? p.textSecondary : p.bad, line);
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
		if (AccountJob())
		{
			hint(Glyph::Circle, "Cancel");
			return;
		}
		hint(Glyph::DPad, "Navigate");
		const int row = m_stack.empty() ? kRowActive : AccountRowIds()[static_cast<size_t>(m_stack.back().focus)];
		hint(Glyph::Cross, row == kRowDone || row == kRowOnline ? "Choose" : row == kRowSignIn ? "Sign In" : "Change");
		const AccountRow* active = ActiveAccount();
		if (row == kRowMii && active && active->ownMii)
			hint(Glyph::Square, "Restore");
		if (row == kRowSignIn && !m_online.accountId.empty())
			hint(Glyph::Square, "Sign Out");
		if (!m_accountAsked)
			hint(Glyph::Circle, "Back");
	}
}
