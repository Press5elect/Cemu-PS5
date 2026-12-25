// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Press5elect
// Additional term (GPL-3.0 section 7(b)): keep the attribution "Cemu-PS5 by Press5elect"; see ps5/notices/NOTICE.
//
// Cemu-PS5 - the little JSON reader. See MiniJson.h.

#include "gfxpack/MiniJson.h"

#include <cstdio>
#include <cstdlib>

namespace ps5::gfxpack
{
	const JsonValue* JsonValue::Member(const std::string& name) const
	{
		if (kind != Kind::Object)
			return nullptr;
		const auto it = object.find(name);
		return it == object.end() ? nullptr : &it->second;
	}

	const JsonValue* JsonValue::At(size_t index) const
	{
		return kind == Kind::Array && index < array.size() ? &array[index] : nullptr;
	}

	namespace
	{
		class Parser
		{
		public:
			explicit Parser(std::string_view text) : m_text(text) {}

			bool Document(JsonValue& out, std::string& error)
			{
				Space();
				if (!Value(out, 0))
					return Fail(error);
				Space();
				if (m_at != m_text.size())
				{
					m_why = "text after the value";
					return Fail(error);
				}
				return true;
			}

		private:
			std::string_view m_text;
			size_t m_at = 0;
			const char* m_why = "";

			bool Fail(std::string& error) const
			{
				char line[96];
				std::snprintf(line, sizeof(line), "%s at byte %zu", m_why, m_at);
				error = line;
				return false;
			}

			void Space()
			{
				while (m_at < m_text.size() && (m_text[m_at] == ' ' || m_text[m_at] == '\t' || m_text[m_at] == '\n' || m_text[m_at] == '\r'))
					++m_at;
			}

			bool Literal(const char* word)
			{
				size_t i = 0;
				for (; word[i]; ++i)
					if (m_at + i >= m_text.size() || m_text[m_at + i] != word[i])
					{
						m_why = "an unknown word";
						return false;
					}
				m_at += i;
				return true;
			}

			static void PutUtf8(std::string& out, unsigned cp)
			{
				if (cp < 0x80)
					out += static_cast<char>(cp);
				else if (cp < 0x800)
				{
					out += static_cast<char>(0xC0 | (cp >> 6));
					out += static_cast<char>(0x80 | (cp & 0x3F));
				}
				else if (cp < 0x10000)
				{
					out += static_cast<char>(0xE0 | (cp >> 12));
					out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
					out += static_cast<char>(0x80 | (cp & 0x3F));
				}
				else
				{
					out += static_cast<char>(0xF0 | (cp >> 18));
					out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
					out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
					out += static_cast<char>(0x80 | (cp & 0x3F));
				}
			}

			bool Hex4(unsigned& out)
			{
				if (m_at + 4 > m_text.size())
				{
					m_why = "a short \\u escape";
					return false;
				}
				out = 0;
				for (int i = 0; i < 4; ++i)
				{
					const char c = m_text[m_at++];
					out <<= 4;
					if (c >= '0' && c <= '9')
						out |= static_cast<unsigned>(c - '0');
					else if (c >= 'a' && c <= 'f')
						out |= static_cast<unsigned>(c - 'a' + 10);
					else if (c >= 'A' && c <= 'F')
						out |= static_cast<unsigned>(c - 'A' + 10);
					else
					{
						m_why = "a bad \\u escape";
						return false;
					}
				}
				return true;
			}

			bool String(std::string& out)
			{
				++m_at; // the opening quote
				out.clear();
				while (m_at < m_text.size())
				{
					const char c = m_text[m_at++];
					if (c == '"')
						return true;
					if (static_cast<unsigned char>(c) < 0x20)
					{
						m_why = "a control character in a string";
						return false;
					}
					if (c != '\\')
					{
						out += c;
						continue;
					}
					if (m_at >= m_text.size())
						break;
					const char e = m_text[m_at++];
					switch (e)
					{
					case '"': out += '"'; break;
					case '\\': out += '\\'; break;
					case '/': out += '/'; break;
					case 'b': out += '\b'; break;
					case 'f': out += '\f'; break;
					case 'n': out += '\n'; break;
					case 'r': out += '\r'; break;
					case 't': out += '\t'; break;
					case 'u':
					{
						unsigned cp = 0;
						if (!Hex4(cp))
							return false;
						if (cp >= 0xD800 && cp < 0xDC00)
						{
							unsigned low = 0;
							if (m_at + 2 > m_text.size() || m_text[m_at] != '\\' || m_text[m_at + 1] != 'u')
							{
								m_why = "a lone surrogate";
								return false;
							}
							m_at += 2;
							if (!Hex4(low) || low < 0xDC00 || low > 0xDFFF)
							{
								m_why = "a lone surrogate";
								return false;
							}
							cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
						}
						else if (cp >= 0xDC00 && cp < 0xE000)
						{
							m_why = "a lone surrogate";
							return false;
						}
						PutUtf8(out, cp);
						break;
					}
					default: m_why = "a bad escape"; return false;
					}
				}
				m_why = "an unterminated string";
				return false;
			}

			bool Number(double& out)
			{
				const size_t start = m_at;
				if (m_at < m_text.size() && m_text[m_at] == '-')
					++m_at;
				auto digits = [&]() {
					const size_t from = m_at;
					while (m_at < m_text.size() && m_text[m_at] >= '0' && m_text[m_at] <= '9')
						++m_at;
					return m_at > from;
				};
				if (!digits())
				{
					m_why = "a bad number";
					return false;
				}
				if (m_at < m_text.size() && m_text[m_at] == '.')
				{
					++m_at;
					if (!digits())
					{
						m_why = "a bad number";
						return false;
					}
				}
				if (m_at < m_text.size() && (m_text[m_at] == 'e' || m_text[m_at] == 'E'))
				{
					++m_at;
					if (m_at < m_text.size() && (m_text[m_at] == '+' || m_text[m_at] == '-'))
						++m_at;
					if (!digits())
					{
						m_why = "a bad number";
						return false;
					}
				}
				const std::string copy(m_text.substr(start, m_at - start));
				out = std::strtod(copy.c_str(), nullptr);
				return true;
			}

			bool Value(JsonValue& out, int depth)
			{
				if (depth > 64)
				{
					m_why = "nesting deeper than 64";
					return false;
				}
				if (m_at >= m_text.size())
				{
					m_why = "the end of the text";
					return false;
				}
				const char c = m_text[m_at];
				if (c == '{')
				{
					out.kind = JsonValue::Kind::Object;
					++m_at;
					Space();
					if (m_at < m_text.size() && m_text[m_at] == '}')
					{
						++m_at;
						return true;
					}
					for (;;)
					{
						Space();
						if (m_at >= m_text.size() || m_text[m_at] != '"')
						{
							m_why = "a member without a name";
							return false;
						}
						std::string name;
						if (!String(name))
							return false;
						Space();
						if (m_at >= m_text.size() || m_text[m_at] != ':')
						{
							m_why = "a member without a colon";
							return false;
						}
						++m_at;
						Space();
						JsonValue member;
						if (!Value(member, depth + 1))
							return false;
						out.object[name] = std::move(member); // a name given twice: the last is kept
						Space();
						if (m_at < m_text.size() && m_text[m_at] == ',')
						{
							++m_at;
							continue;
						}
						if (m_at < m_text.size() && m_text[m_at] == '}')
						{
							++m_at;
							return true;
						}
						m_why = "an object not closed";
						return false;
					}
				}
				if (c == '[')
				{
					out.kind = JsonValue::Kind::Array;
					++m_at;
					Space();
					if (m_at < m_text.size() && m_text[m_at] == ']')
					{
						++m_at;
						return true;
					}
					for (;;)
					{
						Space();
						out.array.emplace_back();
						if (!Value(out.array.back(), depth + 1))
							return false;
						Space();
						if (m_at < m_text.size() && m_text[m_at] == ',')
						{
							++m_at;
							continue;
						}
						if (m_at < m_text.size() && m_text[m_at] == ']')
						{
							++m_at;
							return true;
						}
						m_why = "an array not closed";
						return false;
					}
				}
				if (c == '"')
				{
					out.kind = JsonValue::Kind::String;
					return String(out.string);
				}
				if (c == 't' || c == 'f')
				{
					out.kind = JsonValue::Kind::Bool;
					out.boolean = c == 't';
					return Literal(c == 't' ? "true" : "false");
				}
				if (c == 'n')
				{
					out.kind = JsonValue::Kind::Null;
					return Literal("null");
				}
				out.kind = JsonValue::Kind::Number;
				return Number(out.number);
			}
		};
	}

	bool ParseJson(std::string_view text, JsonValue& out, std::string& error)
	{
		out = JsonValue{};
		Parser parser(text);
		return parser.Document(out, error);
	}
}
