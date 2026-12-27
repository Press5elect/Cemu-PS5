// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - a file fetched over HTTPS into memory (libcurl, with the options of Cemu's curlDownloadFile):
// the community patches' and the shader caches' downloads. The certificates are the title's own list
// (resources/cacert.pem; the console has no store CURLSSLOPT_NATIVE_CA could use), and a transfer that
// stalls for 30 s ends.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace ps5::frontend
{
	struct HttpAnswer
	{
		long status = 0;	 // 0: no answer
		uint64_t length = 0; // Content-Length, 0 when not said
		std::string etag;	 // as sent, with its quotes; "" when none
	};

	// False and `why` when there is no answer or it is an error (400 and above, `answer` then says which).
	// `progress` (0..1) is set as it goes and `cancel` stops it at once; `answer` may be null. `headOnly`
	// asks for the headers alone (HEAD).
	bool HttpFetch(const std::string& url, std::vector<uint8_t>& out, std::string& why, std::atomic<float>* progress, const std::atomic<bool>* cancel,
				   HttpAnswer* answer = nullptr, bool headOnly = false);

	// The same as they arrive, for files too large for memory: from byte `from` on (the server has to agree),
	// over one connection for all of them, https or http. `sink` false ends it.
	class HttpStream
	{
	public:
		HttpStream();
		~HttpStream();
		HttpStream(const HttpStream&) = delete;
		HttpStream& operator=(const HttpStream&) = delete;
		bool Get(const std::string& url, uint64_t from, const std::function<bool(const uint8_t* data, size_t size)>& sink, std::string& why,
				 const std::atomic<bool>* cancel, long* status = nullptr);

	private:
		void* m_curl;
	};
}
