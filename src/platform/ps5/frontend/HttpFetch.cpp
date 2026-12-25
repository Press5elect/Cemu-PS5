// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
#include "frontend/HttpFetch.h"

#include "Common/version.h"
#include "config/ActiveSettings.h"

#include <curl/curl.h>

#include <boost/algorithm/string.hpp>

namespace ps5::frontend
{
	namespace
	{
		struct Transfer
		{
			std::vector<uint8_t>* out;
			std::atomic<float>* progress;
			const std::atomic<bool>* cancel;
			HttpAnswer answer;
		};

		size_t Write(void* data, size_t size, size_t count, void* user)
		{
			auto* out = static_cast<Transfer*>(user)->out;
			const size_t n = size * count;
			if (out->size() + n > 256ull * 1024 * 1024)
				return 0; // far larger than any release or cache: stop
			out->insert(out->end(), static_cast<uint8_t*>(data), static_cast<uint8_t*>(data) + n);
			return n;
		}

		size_t Header(char* data, size_t size, size_t count, void* user)
		{
			auto& answer = static_cast<Transfer*>(user)->answer;
			const std::string_view line(data, size * count);
			if (boost::istarts_with(line, "HTTP/")) // the next answer of a redirection
				answer.etag.clear();
			else if (boost::istarts_with(line, "etag:"))
				answer.etag = boost::trim_copy(std::string(line.substr(5)));
			return size * count;
		}

		int Progress(void* user, curl_off_t total, curl_off_t now, curl_off_t, curl_off_t)
		{
			const auto* transfer = static_cast<Transfer*>(user);
			if (transfer->progress)
				transfer->progress->store(total > 0 ? static_cast<float>(now) / static_cast<float>(total) : 0.f);
			return transfer->cancel && transfer->cancel->load() ? 1 : 0; // non-zero: curl stops at once
		}
	}

	bool HttpFetch(const std::string& url, std::vector<uint8_t>& out, std::string& why, std::atomic<float>* progress, const std::atomic<bool>* cancel,
				   HttpAnswer* answer, bool headOnly)
	{
		out.clear();
		if (answer)
			*answer = {};
		CURL* curl = curl_easy_init();
		if (!curl)
		{
			why = "curl could not start";
			return false;
		}
		static const std::string ca = _pathToUtf8(ActiveSettings::GetDataPath("resources/cacert.pem"));
		char error[CURL_ERROR_SIZE] = "";
		Transfer transfer{&out, progress, cancel, {}};
		curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
		curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, Write);
		curl_easy_setopt(curl, CURLOPT_WRITEDATA, &transfer);
		curl_easy_setopt(curl, CURLOPT_HEADERFUNCTION, Header);
		curl_easy_setopt(curl, CURLOPT_HEADERDATA, &transfer);
		curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, Progress);
		curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &transfer);
		curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
		if (headOnly)
			curl_easy_setopt(curl, CURLOPT_NOBODY, 1L);
		curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
		curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
		curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
		curl_easy_setopt(curl, CURLOPT_CAINFO, ca.c_str());
		curl_easy_setopt(curl, CURLOPT_USERAGENT, BUILD_VERSION_WITH_NAME_STRING);
		curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 20L);
		curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
		curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 30L);
		curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, error);
		curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
		const CURLcode res = curl_easy_perform(curl);
		long status = 0;
		curl_off_t length = -1;
		curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
		curl_easy_getinfo(curl, CURLINFO_CONTENT_LENGTH_DOWNLOAD_T, &length);
		curl_easy_cleanup(curl);
		if (answer)
		{
			*answer = transfer.answer;
			answer->status = status;
			answer->length = length > 0 ? static_cast<uint64_t>(length) : 0;
		}
		if (res != CURLE_OK)
		{
			why = error[0] ? error : curl_easy_strerror(res);
			return false;
		}
		if (status >= 400)
		{
			why = "the server answered " + std::to_string(status);
			return false;
		}
		return true;
	}
}
