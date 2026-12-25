// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the little JSON reader the graphic packs' download needs. Cemu's DownloadGraphicPacksWindow
// reads GitHub's answer about the latest release with rapidjson ("name", "assets"[0]
// "browser_download_url"); the console's build has no rapidjson, so this reads the same answer. It takes
// standard JSON (RFC 8259): objects, arrays, strings with their escapes (\uXXXX and surrogate pairs to
// UTF-8), numbers, true, false, null. Nesting deeper than 64 levels and text after the value are errors.
// No allocation limits beyond the text's own size: the answer is a few kilobytes.
#pragma once

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace ps5::gfxpack
{
	struct JsonValue
	{
		enum class Kind : unsigned char { Null, Bool, Number, String, Array, Object } kind = Kind::Null;
		bool boolean = false;
		double number = 0.0;
		std::string string;
		std::vector<JsonValue> array;
		std::map<std::string, JsonValue> object;

		// A member of an object (nullptr when this is no object or it has none of that name).
		const JsonValue* Member(const std::string& name) const;
		// An element of an array (nullptr past its end or when this is no array).
		const JsonValue* At(size_t index) const;
		// The string, when this is one (nullptr otherwise).
		const std::string* String() const { return kind == Kind::String ? &string : nullptr; }
	};

	// The text parsed into `out`; false and `error` (with the byte offset) when it is not JSON.
	bool ParseJson(std::string_view text, JsonValue& out, std::string& error);
}
