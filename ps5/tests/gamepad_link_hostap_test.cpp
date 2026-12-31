// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the GamePad's access point against somebody else's program: hostap's WPS enrollee and WPA2 supplicant, from
// its fork with the Wii U's changes (drc-hostap, CONFIG_TENDONIN; BSD licence). Not part of run-host-tests.sh, as hostap
// is not in this repository. With HOSTAP a checkout of it, from this repository's root:
//
//   ps5/tests/gamepad-link-hostap.sh HOSTAP WORK_FOLDER
//
// The radio and everything around the two protocols are gamepad_link_test.cpp's.
#define main MainOfTheOtherTest
#include "gamepad_link_test.cpp"
#undef main

extern "C"
{
#include "utils/includes.h"

#include "utils/common.h"
#include "utils/eloop.h"
#include "utils/wpabuf.h"
#include "common/defs.h"
#include "common/wpa_common.h"
#include "rsn_supp/wpa.h"
#include "wps/wps.h"
#include "wps/wps_defs.h"
}

namespace
{
	class HostapGamePad final : public MadeUpGamePad
	{
	public:
		explicit HostapGamePad(MadeUpRadio& radio) : MadeUpGamePad(radio)
		{
			m_context.ap = 0;
			m_context.wps_state = WPS_STATE_NOT_CONFIGURED;
			std::memset(m_context.uuid, 9, 16);
			std::copy(kPad.begin(), kPad.end(), m_context.dev.mac_addr);
			m_context.dev.device_name = m_name;
			m_context.dev.manufacturer = m_maker;
			m_context.dev.model_name = m_name;
			m_context.dev.model_number = m_number_;
			m_context.dev.serial_number = m_number_;
			m_context.dev.rf_bands = WPS_RF_50GHZ;
			m_context.config_methods = WPS_CONFIG_LABEL | WPS_CONFIG_DISPLAY;
			m_context.auth_types = WPS_AUTH_WPA2PSK;
			m_context.encr_types = WPS_ENCR_AES;
			m_context.cb_ctx = this;
			m_context.rf_band_cb = [](void*) -> int { return WPS_RF_50GHZ; };
			m_context.cred_cb = [](void* self, const wps_credential* c) {
				auto& me = *static_cast<HostapGamePad*>(self);
				me.credentialName.assign(reinterpret_cast<const char*>(c->ssid), c->ssid_len);
				me.credentialKey = FromHex(std::string_view(reinterpret_cast<const char*>(c->key), c->key_len));
				CHECK(c->auth_type == WPS_AUTH_WPA2PSK && c->encr_type == WPS_ENCR_AES, "the credential's kind");
				me.paired = true;
				return 0;
			};
		}
		~HostapGamePad() override
		{
			Do([this] {
				if (m_wps)
					wps_deinit(m_wps);
				if (m_sm)
					wpa_sm_deinit(m_sm);
				m_radio.pad = {};
			});
		}
		std::atomic<int> failures{0}, groupKeys{0};

	private:
		void Eap(const Bytes& eap) override
		{
			if (eap.size() < 5 || eap[0] != 1)
				return;
			m_eapId = eap[1];
			if (eap[4] == 1)
			{
				if (m_wps)
					wps_deinit(m_wps);
				wps_config config{};
				config.wps = &m_context;
				config.pin = reinterpret_cast<const u8*>(pin.data());
				config.pin_len = pin.size();
				config.peer_addr = kConsole.data();
				m_wps = wps_init(&config);
				CHECK(m_wps, "hostap's enrollee");
				MadeUpGamePad::Eap(eap);
				return;
			}
			if (eap.size() < 14)
				return;
			const auto operation = static_cast<wsc_op_code>(eap[12]);
			if (operation == WSC_FRAG_ACK)
			{
				MadeUpGamePad::Eap(eap);
				return;
			}
			if (operation != WSC_Start)
			{
				wpabuf* in = wpabuf_alloc_copy(eap.data() + 14, eap.size() - 14);
				const wps_process_res result = wps_process_msg(m_wps, operation, in);
				wpabuf_free(in);
				if (result == WPS_FAILURE)
					failures++;
			}
			wsc_op_code next = WSC_UPnP;
			wpabuf* out = wps_get_msg(m_wps, &next);
			if (!out)
				return;
			if (next == WSC_NACK)
				nacked++;
			const Bytes message(wpabuf_head_u8(out), wpabuf_head_u8(out) + wpabuf_len(out));
			wpabuf_free(out);
			Wsc(static_cast<uint8_t>(next), message);
		}

		void KeyFrame(const Bytes& f) override
		{
			if (!m_sm || !(Be(&f[5]) & 0x100))
			{
				if (m_sm)
					wpa_sm_deinit(m_sm);
				Supplicant();
			}
			Bytes copy = f;
			wpa_sm_rx_eapol(m_sm, kConsole.data(), copy.data(), copy.size(), FRAME_NOT_ENCRYPTED);
			if (m_state == WPA_COMPLETED && !keyed)
			{
				handshakes++;
				keyed = true;
				Dhcp(1);
			}
		}

		void Supplicant()
		{
			auto* c = static_cast<wpa_sm_ctx*>(os_zalloc(sizeof(wpa_sm_ctx))); // the state machine frees it
			c->ctx = c->msg_ctx = this;
			c->set_state = [](void* self, wpa_states s) { static_cast<HostapGamePad*>(self)->m_state = s; };
			c->get_state = [](void* self) { return static_cast<HostapGamePad*>(self)->m_state; };
			c->deauthenticate = [](void* self, u16) { static_cast<HostapGamePad*>(self)->failures++; };
			c->reconnect = [](void*) {};
			c->set_key = [](void* self, int, wpa_alg algorithm, const u8*, int index, int, const u8*, size_t, const u8* k, size_t size, key_flag flag) {
				auto& me = *static_cast<HostapGamePad*>(self);
				if (algorithm != WPA_ALG_CCMP || size != 16)
					return 0;
				if (flag & KEY_FLAG_PAIRWISE)
				{
					me.m_tk.assign(k, k + size);
					me.used.push_back(me.m_tk);
				}
				else
				{
					CHECK(index == 1, "the group key's number %d", index);
					me.groupKeys++;
				}
				return 0;
			};
			c->get_network_ctx = [](void* self) { return self; };
			c->get_bssid = [](void*, u8* bssid) {
				std::copy(kConsole.begin(), kConsole.end(), bssid);
				return 0;
			};
			c->ether_send = [](void* self, const u8*, u16 type, const u8* data, size_t size) {
				auto& me = *static_cast<HostapGamePad*>(self);
				me.Out(me.Data(Llc(type, Bytes(data, data + size)), {.tid = 7}));
				return 0;
			};
			c->get_beacon_ie = [](void*) { return 0; };
			c->cancel_auth_timeout = [](void*) {};
			c->alloc_eapol = [](void*, u8 type, const void* data, u16 size, size_t* whole, void** at) {
				*whole = 4u + size;
				auto* frame = static_cast<u8*>(os_zalloc(*whole));
				frame[0] = 1;
				frame[1] = type;
				frame[2] = static_cast<u8>(size >> 8);
				frame[3] = static_cast<u8>(size);
				if (data)
					std::memcpy(frame + 4, data, size);
				if (at)
					*at = frame + 4;
				return frame;
			};
			c->add_pmkid = [](void*, void*, const u8*, const u8*, const u8*, const u8*, size_t, u32, u8, int) { return 0; };
			c->remove_pmkid = [](void*, void*, const u8*, const u8*, const u8*) { return 0; };
			c->mark_authenticated = [](void*, const u8*) { return 0; };
			c->mlme_setprotection = [](void*, const u8*, int, int) { return 0; };
			c->set_rekey_offload = [](void*, const u8*, size_t, const u8*, size_t, const u8*) {};
			c->key_mgmt_set_pmk = [](void*, const u8*, size_t) { return 0; };
			m_state = WPA_ASSOCIATED;
			m_sm = wpa_sm_init(c);
			CHECK(m_sm, "hostap's supplicant");
			wpa_sm_set_own_addr(m_sm, kPad.data());
			wpa_sm_set_param(m_sm, WPA_PARAM_RSN_ENABLED, 1);
			wpa_sm_set_param(m_sm, WPA_PARAM_PROTO, WPA_PROTO_RSN);
			wpa_sm_set_param(m_sm, WPA_PARAM_PAIRWISE, WPA_CIPHER_CCMP);
			wpa_sm_set_param(m_sm, WPA_PARAM_GROUP, WPA_CIPHER_CCMP);
			wpa_sm_set_param(m_sm, WPA_PARAM_KEY_MGMT, WPA_KEY_MGMT_PSK);
			wpa_sm_notify_assoc(m_sm, kConsole.data());
			wpa_sm_set_pmk(m_sm, key.data(), key.size(), nullptr, nullptr);
			// the beacon's element, which it compares with message 3's, and its own from the join
			const Bytes beacon = m_radio.Beacon();
			for (size_t at = 36; at + 2 <= beacon.size(); at += 2u + beacon[at + 1])
				if (beacon[at] == 0x30)
					CHECK(wpa_sm_set_ap_rsn_ie(m_sm, &beacon[at], 2u + beacon[at + 1]) == 0, "the beacon's element");
			wpa_ie_data read;
			CHECK(wpa_parse_wpa_ie(m_rsn.data(), m_rsn.size(), &read) == 0 && read.pairwise_cipher == WPA_CIPHER_CCMP && read.key_mgmt == WPA_KEY_MGMT_PSK, "hostap reads Nintendo's numbers");
			CHECK(wpa_sm_set_assoc_wpa_ie(m_sm, m_rsn.data(), m_rsn.size()) == 0, "its own element");
		}

		wps_context m_context{};
		char m_name[16] = "WiiUGamePad", m_maker[16] = "Made up", m_number_[4] = "1";
		wps_data* m_wps = nullptr;
		wpa_sm* m_sm = nullptr;
		wpa_states m_state = WPA_ASSOCIATED;
	};
}

int main()
{
	wpa_debug_level = MSG_ERROR;
	eloop_init();
	for (int which = 0; which < 3; ++which)
	{
		MadeUpRadio radio;
		HostapGamePad pad(radio);
		Prepare(pad);
		if (which == 1)
			pad.pin = "01325678"; // the third symbol
		pad.pieceSize = which == 2 ? 150 : 0;
		Owner owner;
		const auto link = MakeLink(radio, owner.Events());
		std::string error;
		CHECK(link->Pair(kConsole, TestKey(), 60, error), "begins");
		pad.Post([&] { pad.Begin(true); });
		CHECK(Until([&] { return link->Now() == Link::State::Waiting || link->Now() == Link::State::Failed; }), "pairing ends");
		if (which == 1)
		{
			CHECK(link->Now() == Link::State::Failed && !pad.paired && pad.nacked, "wrong symbols: %s", owner.log.c_str());
			CHECK(owner.log.find("symbols entered are not") != std::string::npos, "the reason: %s", owner.log.c_str());
			continue;
		}
		CHECK(pad.paired && pad.credentialName == kNetwork && pad.credentialKey == pad.key && owner.pairing.gamepad == kPad, "paired: %s", owner.log.c_str());
		for (int again = 0; again < 2; ++again)
		{
			pad.Do([&] { pad.Begin(false); });
			CHECK(Until([&] { return pad.addressed && link->Now() == Link::State::Connected; }), "connected: %s", owner.log.c_str());
		}
		CHECK(pad.handshakes == 2 && pad.groupKeys == 2 && pad.failures == 0, "key exchanges %d, group keys %d, failures %d", pad.handshakes.load(), pad.groupKeys.load(), pad.failures.load());
		CHECK(link->Send(50020, 50120, Bytes(1500, 7), true), "media");
		pad.Do([&] { pad.Say(50123, 50023, Bytes(900, 8)); });
		CHECK(Until([&] {
			std::lock_guard g(pad.lock);
			return owner.Count() == 1 && pad.got.size() == 1 && pad.got[0].second == Bytes(1500, 7);
		}), "both ways with hostap's keys");
		if (which == 0)
			std::printf("%s", owner.log.c_str());
	}
	eloop_destroy();
	std::printf("gamepad link with hostap: %u checks, %u failed\n", g_checks, g_failed);
	return g_failed != 0;
}
