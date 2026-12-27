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

	namespace
	{
		void SetCommon(CURL* curl, char* error)
		{
			static const std::string ca = _pathToUtf8(ActiveSettings::GetDataPath("resources/cacert.pem"));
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
		SetCommon(curl, error);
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

	HttpStream::HttpStream() : m_curl(curl_easy_init()) {}
	HttpStream::~HttpStream()
	{
		if (m_curl)
			curl_easy_cleanup(m_curl);
	}

	bool HttpStream::Get(const std::string& url, uint64_t from, const std::function<bool(const uint8_t*, size_t)>& sink, std::string& why,
						 const std::atomic<bool>* cancel, long* statusOut)
	{
		using Sink = std::function<bool(const uint8_t*, size_t)>;
		struct Context
		{
			CURL* curl;
			uint64_t from;
			const Sink& sink;
			const std::atomic<bool>* cancel;
		};
		why = "curl could not start";
		if (statusOut)
			*statusOut = 0;
		if (!m_curl)
			return false;
		char error[CURL_ERROR_SIZE] = "";
		Context context{m_curl, from, sink, cancel};
		curl_easy_reset(m_curl); // the connection stays
		SetCommon(m_curl, error);
		curl_easy_setopt(m_curl, CURLOPT_URL, url.c_str());
		curl_easy_setopt(m_curl, CURLOPT_FAILONERROR, 1L);
		curl_easy_setopt(m_curl, CURLOPT_BUFFERSIZE, 256L * 1024);
		curl_easy_setopt(m_curl, CURLOPT_WRITEDATA, &context);
		curl_easy_setopt(m_curl, CURLOPT_WRITEFUNCTION, +[](char* data, size_t size, size_t count, void* user) -> size_t {
			auto* const c = static_cast<Context*>(user);
			long status = 0;
			curl_easy_getinfo(c->curl, CURLINFO_RESPONSE_CODE, &status);
			if (c->from && status != 206) // the whole file again
				return 0;
			return c->sink(reinterpret_cast<const uint8_t*>(data), size * count) ? size * count : 0;
		});
		curl_easy_setopt(m_curl, CURLOPT_XFERINFODATA, &context);
		curl_easy_setopt(m_curl, CURLOPT_XFERINFOFUNCTION, +[](void* user, curl_off_t, curl_off_t, curl_off_t, curl_off_t) -> int {
			const auto* const c = static_cast<Context*>(user);
			return c->cancel && c->cancel->load() ? 1 : 0;
		});
		curl_easy_setopt(m_curl, CURLOPT_NOPROGRESS, 0L);
		const std::string range = std::to_string(from) + "-";
		if (from)
			curl_easy_setopt(m_curl, CURLOPT_RANGE, range.c_str());
		const CURLcode res = curl_easy_perform(m_curl);
		long status = 0;
		curl_easy_getinfo(m_curl, CURLINFO_RESPONSE_CODE, &status);
		curl_easy_setopt(m_curl, CURLOPT_ERRORBUFFER, nullptr); // it ends here
		if (statusOut)
			*statusOut = status;
		if (res == CURLE_OK)
			return true;
		why = status >= 400 ? "the server answered " + std::to_string(status) : error[0] ? error : curl_easy_strerror(res);
		return false;
	}
}
