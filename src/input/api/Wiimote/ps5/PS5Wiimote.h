// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a real Wii Remote in one of the four places (platform/ps5/input/WiiRemotes.h) as one of Cemu's
// WiimoteDevices, beside its hidapi and l2cap ones. Neither call waits for USB.
#pragma once

#include "input/api/Wiimote/WiimoteDevice.h"
#include "platform/ps5/input/WiiRemotes.h"

class PS5Wiimote final : public WiimoteDevice
{
public:
	PS5Wiimote(int place, uint32_t connection) : m_place(place), m_connection(connection) {}

	bool write_data(const std::vector<uint8>& data) override
	{
		return ps5::input::WiiRemotes::Instance().Send(m_place, m_connection, data.data(), data.size());
	}

	std::optional<std::vector<uint8_t>> read_data() override
	{
		ps5::input::WiiRemotes::Report report{};
		size_t length = 0;
		if (!ps5::input::WiiRemotes::Instance().Take(m_place, m_connection, report, length))
			return {};
		if (length == 0)
			return std::vector<uint8_t>{};
		return std::vector<uint8_t>(report.begin(), report.end()); // whole: Cemu reads as far as the report's id says
	}

	bool operator==(const WiimoteDevice& o) const override
	{
		const auto* other = dynamic_cast<const PS5Wiimote*>(&o);
		return other && other->m_place == m_place && other->m_connection == m_connection;
	}

	int place() const { return m_place; } // 0 to 3: Cemu's index for it too

	static std::vector<WiimoteDevicePtr> get_devices()
	{
		std::vector<WiimoteDevicePtr> devices;
		for (int place = 0; place < ps5::input::WiiRemotes::kPlaces; ++place)
			if (const uint32_t connection = ps5::input::WiiRemotes::Instance().Connection(place))
				devices.push_back(std::make_shared<PS5Wiimote>(place, connection));
		return devices;
	}

private:
	const int m_place;
	const uint32_t m_connection;
};
