// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - reads the CPU test program's results. See GuestTestReport.h.

#include "frontend/GuestTestReport.h"

#include <cinttypes>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace ps5::frontend
{
	namespace
	{
		bool StartsWith(std::string_view s, std::string_view prefix)
		{
			return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
		}

		std::string_view Trim(std::string_view s)
		{
			while (!s.empty() && (s.back() == '\r' || s.back() == '\n' || s.back() == ' '))
				s.remove_suffix(1);
			return s;
		}
	}

	bool GuestTestReport::Feed(std::string_view line, uint64_t hostNanoseconds)
	{
		const size_t at = line.find(kPrefix);
		if (at == std::string_view::npos)
			return false;
		const std::string_view body = Trim(line.substr(at + kPrefix.size()));
		const std::string text(body);
		if (StartsWith(body, "begin "))
			m_begun = true;
		else if (StartsWith(body, "sum ") || StartsWith(body, "probe ") || StartsWith(body, "value "))
			m_deterministic.push_back(text);
		else if (StartsWith(body, "check "))
		{
			if (body.find(" FAIL") != std::string_view::npos)
				++m_failLines;
		}
		else if (StartsWith(body, "timer "))
		{
			if (body.size() >= 5 && body.substr(body.size() - 5) == " FAIL")
				++m_failLines;
		}
		else if (StartsWith(body, "clock rate "))
			m_clockRate = std::strtoull(text.c_str() + 11, nullptr, 10);
		else if (StartsWith(body, "clock mark "))
		{
			unsigned n = 0;
			unsigned long long ticks = 0;
			if (std::sscanf(text.c_str() + 11, "%u %llx", &n, &ticks) == 2)
				m_marks.push_back({static_cast<uint64_t>(ticks), hostNanoseconds});
		}
		else if (StartsWith(body, "end "))
		{
			unsigned checks = 0, failed = 0;
			unsigned long long checksum = 0;
			if (std::sscanf(text.c_str(), "end checks %u failed %u checksum %llx", &checks, &failed, &checksum) == 3)
			{
				m_ended = true;
				m_checks = checks;
				m_failed = failed;
				m_checksum = checksum;
			}
		}
		return true;
	}

	bool GuestTestReport::HasDrift() const
	{
		return m_clockRate != 0 && m_marks.size() >= 2 && m_marks.back().hostNanoseconds > m_marks.front().hostNanoseconds;
	}

	double GuestTestReport::MarkSeconds() const
	{
		if (m_marks.size() < 2)
			return 0.0;
		return static_cast<double>(m_marks.back().hostNanoseconds - m_marks.front().hostNanoseconds) / 1e9;
	}

	double GuestTestReport::DriftPpm() const
	{
		if (!HasDrift())
			return 0.0;
		const double guest = static_cast<double>(m_marks.back().guestTicks - m_marks.front().guestTicks) / static_cast<double>(m_clockRate);
		return (guest / MarkSeconds() - 1.0) * 1e6;
	}

	bool GuestTestReport::Passed() const
	{
		if (!m_ended || m_failed != 0 || m_failLines != 0)
			return false;
		if (HasDrift())
		{
			const double drift = DriftPpm();
			if (drift > kDriftLimitPpm || drift < -kDriftLimitPpm)
				return false;
		}
		return true;
	}

	std::string GuestTestReport::Summary() const
	{
		char text[256];
		if (!m_begun)
			return "FAILED: the program printed nothing";
		if (!m_ended)
		{
			std::snprintf(text, sizeof(text), "FAILED: the program did not finish (%zu results, %u failed lines so far)", m_deterministic.size(),
						  m_failLines);
			return text;
		}
		char drift[96] = "no clock marks";
		if (HasDrift())
			std::snprintf(drift, sizeof(drift), "clock drift %+.1f ppm over %.1f s (limit %.0f)", DriftPpm(), MarkSeconds(), kDriftLimitPpm);
		std::snprintf(text, sizeof(text), "%s: %u checks, %u failed, checksum %016" PRIx64 ", %zu results to compare, %s",
					  Passed() ? "passed" : "FAILED", m_checks, m_failed, m_checksum, m_deterministic.size(), drift);
		return text;
	}
}
