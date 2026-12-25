// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - Phone GamePad's page's work. See PhoneServices.h.

#include "frontend/PhoneServices.h"

#include "diag/bootlog.h"
#include "frontend/LauncherConfig.h"
#include "phone/PhoneGamePad.h"
#include "phone/PhoneServer.h"

namespace ps5::frontend
{
	namespace
	{
		class Services final : public ps5::ui::IPhonePad
		{
		public:
			ps5::ui::PhonePadInfo Info() override
			{
				ps5::ui::PhonePadInfo info;
				const PhonePadConfig config = PhonePadSetting();
				info.on = config.on;
				if (!config.on)
					return info;
				if (!ps5::phone::On())
				{
					info.status = "Another program uses port " + std::to_string(ps5::phone::kPort) + ". Close it, then turn this off and on.";
					return info;
				}
				const std::string address = ps5::phone::LocalAddress();
				if (address.empty())
				{
					info.status = "The console is not connected to a network.";
					return info;
				}
				info.link = ps5::phone::Address(address, ps5::phone::kPort, config.key);
				info.status = ps5::phone::Connected() ? "A phone is connected." : "Waiting for a phone.";
				return info;
			}

			void SetOn(bool on) override
			{
				PhonePadConfig config = PhonePadSetting();
				config.on = on;
				if (on && !ps5::phone::ValidKey(config.key))
					config.key = ps5::phone::NewKey();
				Keep(config);
				ps5::phone::Use(on, config.key);
				ps5::bootlog::Line("phone: Phone GamePad %s%s", on ? "enabled" : "disabled", on && !ps5::phone::On() ? "; the port could not be opened" : "");
			}

			void NewKey() override
			{
				PhonePadConfig config = PhonePadSetting();
				config.key = ps5::phone::NewKey();
				Keep(config);
				ps5::phone::ChangeKey(config.key);
				ps5::bootlog::Line("phone: a new key");
			}

		private:
			void Keep(const PhonePadConfig& config)
			{
				if (!SetPhonePadSetting(config))
					ps5::bootlog::Line("phone: the setting could NOT be saved");
			}
		};
	}

	ps5::ui::IPhonePad& PhonePad()
	{
		static Services services;
		return services;
	}

	void StartPhonePad()
	{
		if (PhonePadSetting().on && !ps5::phone::On())
			PhonePad().SetOn(true); // a key the config lost is made anew
	}
}
