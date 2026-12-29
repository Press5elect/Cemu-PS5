// Cemu-PS5: what nsyskbd and drmapp lack. Own code, after the public interface headers of wut. swkbd's, erreula's and the
// keyboards' settings (lights, sticky keys, SKBD) sit with Cemu's own state, in swkbd.cpp, erreula.cpp and nsyskbd.cpp.
//
// Copyright (C) 2026 Press5elect
#include "Cafe/OS/common/OSCommon.h"
#include "Cafe/SaveState/StateStream.h" // PS5

namespace ps5keyboards
{
	/* KPR: a title gives it a keyboard's characters one by one and gets text back: numbers typed with Alt, accents that
	   go on the next letter, and Japanese written in Latin letters */

	constexpr uint32 KPR_ALT_NUMBERS = 1; // the queue's modes, as bits
	constexpr uint32 KPR_ACCENTS = 2;
	constexpr uint32 KPR_HIRAGANA = 4;
	constexpr uint32 KPR_KATAKANA = 8;

	constexpr uint16 KEYPAD_0 = 0xF130;
	constexpr uint16 NO_CHAR = 0xFFFF;
	constexpr uint32 LEADING_ZERO = 0x80000000;
	constexpr uint32 LARGEST_NUMBER = 0x06666666; // one more digit still fits

	struct KPRQueue
	{
		/* +0x00 */ uint16be chars[6]; // the finished ones, then those that may still change
		/* +0x0C */ uint32be mode;
		/* +0x10 */ uint8be ready;
		/* +0x11 */ uint8be pending;
		/* +0x12 */ uint8be padding[2];
		/* +0x14 */ uint32be number; // typed with Alt so far; 0: none
	};
	static_assert(sizeof(KPRQueue) == 0x18);

	// characters 0x80 and up of the two code pages Alt's numbers mean: a PC's, and with a leading 0 Windows'
	constexpr char16_t s_cp437[] =
		u"ÇüéâäàåçêëèïîìÄÅÉæÆôöòûùÿÖÜ¢£¥₧ƒ"
		u"áíóúñÑªº¿⌐¬½¼¡«»░▒▓│┤╡╢╖╕╣║╗╝╜╛┐"
		u"└┴┬├─┼╞╟╚╔╩╦╠═╬╧╨╤╥╙╘╒╓╫╪┘┌█▄▌▐▀"
		u"αßΓπΣσµτΦΘΩδ∞φε∩≡±≥≤⌠⌡÷≈°∙·√ⁿ²■\u00A0";
	constexpr char16_t s_cp1252[] =
		u"€\0‚ƒ„…†‡ˆ‰Š‹Œ\0Ž\0\0‘’“”•–—˜™š›œ\0žŸ";
	static_assert(std::size(s_cp437) == 128 + 1 && std::size(s_cp1252) == 32 + 1);

	struct Accent
	{
		uint16 code;
		char16_t alone;
		std::u16string_view letters; // pairs: a letter, and the letter with the accent
	};

	constexpr Accent s_accents[] = {
		{0x0300, u'`', u"AÀEÈIÌOÒUÙaàeèiìoòuù"},
		{0x0301, u'´', u"AÁEÉIÍOÓUÚYÝaáeéiíoóuúyýΑΆΕΈΗΉΙΊΟΌΥΎΩΏαάεέηήιίοόυύωώ"},
		{0x0302, u'^', u"AÂEÊIÎOÔUÛaâeêiîoôuû"},
		{0x0303, u'~', u"AÃNÑOÕaãnñoõ"},
		{0x0308, u'¨', u"AÄEËIÏOÖUÜYŸaäeëiïoöuüyÿΙΪΥΫιϊυϋ"},
		{0x0327, u'¸', u"CÇcç"},
		{0x030D, u'\'', u"AÁEÉIÍOÓUÚYÝCÇaáeéiíoóuúyýcç"},
		{0x030E, u'"', u"AÄEËIÏOÖUÜYŸaäeëiïoöuüyÿ"},
		{0x0344, u'΅', u"ιΐυΰ"},
	};

	struct KanaRow
	{
		std::string_view consonants;
		std::u16string_view a, i, u, e, o;
	};

	constexpr KanaRow s_kana[] = {
		{"", u"あ", u"い", u"う", u"え", u"お"}, {"b", u"ば", u"び", u"ぶ", u"べ", u"ぼ"},
		{"c", u"か", u"し", u"く", u"せ", u"こ"}, {"d", u"だ", u"ぢ", u"づ", u"で", u"ど"},
		{"f", u"ふぁ", u"ふぃ", u"ふ", u"ふぇ", u"ふぉ"}, {"g", u"が", u"ぎ", u"ぐ", u"げ", u"ご"},
		{"h", u"は", u"ひ", u"ふ", u"へ", u"ほ"}, {"j", u"じゃ", u"じ", u"じゅ", u"じぇ", u"じょ"},
		{"k", u"か", u"き", u"く", u"け", u"こ"}, {"l", u"ぁ", u"ぃ", u"ぅ", u"ぇ", u"ぉ"},
		{"m", u"ま", u"み", u"む", u"め", u"も"}, {"n", u"な", u"に", u"ぬ", u"ね", u"の"},
		{"p", u"ぱ", u"ぴ", u"ぷ", u"ぺ", u"ぽ"}, {"q", u"くぁ", u"くぃ", u"く", u"くぇ", u"くぉ"},
		{"r", u"ら", u"り", u"る", u"れ", u"ろ"}, {"s", u"さ", u"し", u"す", u"せ", u"そ"},
		{"t", u"た", u"ち", u"つ", u"て", u"と"}, {"v", u"ヴぁ", u"ヴぃ", u"ヴ", u"ヴぇ", u"ヴぉ"},
		{"w", u"わ", u"うぃ", u"う", u"うぇ", u"を"}, {"x", u"ぁ", u"ぃ", u"ぅ", u"ぇ", u"ぉ"},
		{"y", u"や", u"い", u"ゆ", u"いぇ", u"よ"}, {"z", u"ざ", u"じ", u"ず", u"ぜ", u"ぞ"},
		{"by", u"びゃ", u"びぃ", u"びゅ", u"びぇ", u"びょ"}, {"ch", u"ちゃ", u"ち", u"ちゅ", u"ちぇ", u"ちょ"},
		{"cy", u"ちゃ", u"ちぃ", u"ちゅ", u"ちぇ", u"ちょ"}, {"dh", u"でゃ", u"でぃ", u"でゅ", u"でぇ", u"でょ"},
		{"dy", u"ぢゃ", u"ぢぃ", u"ぢゅ", u"ぢぇ", u"ぢょ"}, {"fy", u"ふゃ", u"ふぃ", u"ふゅ", u"ふぇ", u"ふょ"},
		{"gy", u"ぎゃ", u"ぎぃ", u"ぎゅ", u"ぎぇ", u"ぎょ"}, {"hy", u"ひゃ", u"ひぃ", u"ひゅ", u"ひぇ", u"ひょ"},
		{"jy", u"じゃ", u"じぃ", u"じゅ", u"じぇ", u"じょ"}, {"ky", u"きゃ", u"きぃ", u"きゅ", u"きぇ", u"きょ"},
		{"lt", u"", u"", u"っ", u"", u""}, {"lw", u"ゎ", u"", u"", u"", u""},
		{"ly", u"ゃ", u"ぃ", u"ゅ", u"ぇ", u"ょ"}, {"my", u"みゃ", u"みぃ", u"みゅ", u"みぇ", u"みょ"},
		{"ny", u"にゃ", u"にぃ", u"にゅ", u"にぇ", u"にょ"}, {"py", u"ぴゃ", u"ぴぃ", u"ぴゅ", u"ぴぇ", u"ぴょ"},
		{"qy", u"くゃ", u"くぃ", u"くゅ", u"くぇ", u"くょ"}, {"ry", u"りゃ", u"りぃ", u"りゅ", u"りぇ", u"りょ"},
		{"sh", u"しゃ", u"し", u"しゅ", u"しぇ", u"しょ"}, {"sy", u"しゃ", u"しぃ", u"しゅ", u"しぇ", u"しょ"},
		{"th", u"てゃ", u"てぃ", u"てゅ", u"てぇ", u"てょ"}, {"ts", u"つぁ", u"つぃ", u"つ", u"つぇ", u"つぉ"},
		{"ty", u"ちゃ", u"ちぃ", u"ちゅ", u"ちぇ", u"ちょ"}, {"vy", u"ヴゃ", u"ヴぃ", u"ヴゅ", u"ヴぇ", u"ヴょ"},
		{"wh", u"うぁ", u"うぃ", u"う", u"うぇ", u"うぉ"}, {"xt", u"", u"", u"っ", u"", u""},
		{"xw", u"ゎ", u"", u"", u"", u""}, {"xy", u"ゃ", u"ぃ", u"ゅ", u"ぇ", u"ょ"},
		{"zy", u"じゃ", u"じぃ", u"じゅ", u"じぇ", u"じょ"}, {"lts", u"っぁ", u"っぃ", u"っ", u"っぇ", u"っぉ"},
		{"lwh", u"ぅぁ", u"ぅぃ", u"ぅ", u"ぅぇ", u"ぅぉ"}, {"xts", u"っぁ", u"っぃ", u"っ", u"っぇ", u"っぉ"},
		{"xwh", u"ぅぁ", u"ぅぃ", u"ぅ", u"ぅぇ", u"ぅぉ"},
	};

	const Accent* FindAccent(uint16 c)
	{
		for (const Accent& accent : s_accents)
			if (accent.code == c)
				return &accent;
		return nullptr;
	}

	void SetCounts(KPRQueue* queue, uint32 ready, uint32 pending)
	{
		queue->ready = (uint8)ready;
		queue->pending = (uint8)pending;
	}

	// a finished character before those that wait
	void InsertReady(KPRQueue* queue, uint16 c)
	{
		const uint32 ready = queue->ready;
		for (uint32 i = ready + queue->pending; i > ready; i--)
			if (i < std::size(queue->chars))
				queue->chars[i] = queue->chars[i - 1];
		queue->chars[ready] = c;
		queue->ready = (uint8)(ready + 1);
	}

	// true: the character was part of a number and goes no further
	bool AltNumber(KPRQueue* queue, uint16 c)
	{
		const bool isDigit = c >= KEYPAD_0 && c < KEYPAD_0 + 10;
		const uint32 digit = (uint32)c - KEYPAD_0;
		if (queue->number == 0)
		{
			if (isDigit)
				queue->number = digit == 0 ? LEADING_ZERO : digit;
			return isDigit || c == 0;
		}
		const uint32 leadingZero = queue->number & LEADING_ZERO;
		uint32 value = queue->number & ~LEADING_ZERO;
		queue->number = value;
		if (isDigit)
		{
			if (value <= LARGEST_NUMBER)
				queue->number = (value * 10 + digit) | leadingZero;
			return true;
		}
		if (value > LARGEST_NUMBER)
			value = ' ';
		else if (value > 0xFF)
			value &= 0xFF;
		else if (value >= 0x80 && !leadingZero)
			value = s_cp437[value - 0x80];
		else if (value >= 0x80 && value < 0xA0)
			value = s_cp1252[value - 0x80];
		InsertReady(queue, (uint16)value);
		queue->number = 0;
		return c == 0;
	}

	void Accents(KPRQueue* queue)
	{
		const uint32 ready = queue->ready;
		uint16be* wait = queue->chars + ready;
		const Accent* first = FindAccent(wait[0]);
		if (queue->pending == 1)
		{
			if (!first)
				SetCounts(queue, ready + 1, 0);
			return;
		}
		if (!first)
			return;
		const uint16 letter = wait[1];
		if (letter == first->code)
		{
			// twice the same accent: the accent itself, once
			wait[0] = first->alone;
			SetCounts(queue, ready + 1, 0);
			return;
		}
		for (size_t i = 0; i < first->letters.size(); i += 2)
		{
			if (first->letters[i] != letter)
				continue;
			wait[0] = first->letters[i + 1];
			SetCounts(queue, ready + 1, 0);
			return;
		}
		wait[0] = first->alone;
		if (const Accent* second = FindAccent(letter))
			wait[1] = second->alone;
		SetCounts(queue, ready + 2, 0);
	}

	bool IsVowel(uint16 c)
	{
		return c == 'a' || c == 'i' || c == 'u' || c == 'e' || c == 'o';
	}

	// the letters a "h" may follow
	bool TakesH(uint16 c)
	{
		return c == 'c' || c == 's' || c == 'd' || c == 't' || c == 'w';
	}

	bool IsSmallMark(uint16 c)
	{
		return c == 'l' || c == 'x';
	}

	// the longest end of the waiting letters that is a syllable. Its length, or 0
	uint32 FindSyllable(const uint16be* wait, uint32 count, std::u16string_view& kana)
	{
		if (count >= 2 && wait[count - 1] == 'n' && wait[count - 2] == 'n')
		{
			kana = u"ん";
			return 2;
		}
		const uint16 vowel = wait[count - 1];
		if (!IsVowel(vowel))
			return 0;
		const KanaRow* best = nullptr;
		for (const KanaRow& row : s_kana)
		{
			const uint32 length = (uint32)row.consonants.size();
			if (length + 1 > count || (best && length <= best->consonants.size()))
				continue;
			bool matches = !(vowel == 'a' ? row.a : vowel == 'i' ? row.i : vowel == 'u' ? row.u : vowel == 'e' ? row.e : row.o).empty();
			for (uint32 i = 0; i < length; i++)
				matches &= wait[count - 1 - length + i] == (uint8)row.consonants[i];
			if (matches)
				best = &row;
		}
		if (!best)
			return 0;
		kana = vowel == 'a' ? best->a : vowel == 'i' ? best->i : vowel == 'u' ? best->u : vowel == 'e' ? best->e : best->o;
		return (uint32)best->consonants.size() + 1;
	}

	// can these three (or two) letters still become a syllable?
	bool MayGrow3(uint16 a, uint16 b, uint16 c)
	{
		if (IsSmallMark(a) && ((b == 't' && c == 's') || (b == 'w' && c == 'h')))
			return true;
		if (a != b)
			return false;
		if (b != 'w' && b != 'y' && (c == 'y' || (b == 't' && c == 's')))
			return true;
		return (c == 'h' && TakesH(b)) || (IsSmallMark(b) && (c == 't' || c == 'w'));
	}

	bool MayGrow2(uint16 a, uint16 b)
	{
		if (a == b)
			return true;
		if (a != 'w' && (b == 'y' || (a == 't' && b == 's')))
			return true;
		return (b == 'h' && TakesH(a)) || (IsSmallMark(a) && (b == 't' || b == 'w'));
	}

	void Romaji(KPRQueue* queue)
	{
		const bool katakana = (queue->mode & KPR_KATAKANA) != 0;
		const uint16 n = katakana ? u'ン' : u'ん';
		uint32 ready = queue->ready, pending = queue->pending;
		uint16be* wait = queue->chars + ready;
		const uint16 last = wait[pending - 1];
		if (last < 'a' || last > 'z')
		{
			if (pending > 1 && wait[pending - 2] == 'n')
				wait[pending - 2] = n;
			SetCounts(queue, ready + pending, 0);
			return;
		}
		std::u16string_view kana;
		if (const uint32 length = FindSyllable(wait, pending, kana))
		{
			// a doubled consonant before it is a small tsu
			const uint32 before = pending - length;
			if (before != 0 && before != 2 && wait[0] == wait[1])
				wait[0] = katakana ? u'ッ' : u'っ';
			for (size_t i = 0; i < kana.size(); i++)
				wait[before + i] = kana[i] < u'ァ' && katakana ? kana[i] + 0x60 : kana[i];
			SetCounts(queue, ready + before + (uint32)kana.size(), 0);
			return;
		}
		if (pending == 2 && wait[0] == 'n')
		{
			if (wait[1] != 'y')
			{
				wait[0] = n;
				SetCounts(queue, ready + 1, 1);
			}
			return;
		}
		// letters no syllable begins with any more stay as they are
		auto dropFirst = [&]() {
			wait++;
			SetCounts(queue, ++ready, --pending);
		};
		if (pending == 4)
			dropFirst();
		if (pending == 3)
		{
			if (MayGrow3(wait[0], wait[1], wait[2]))
				return;
			dropFirst();
		}
		if (pending == 2 && !MayGrow2(wait[0], wait[1]))
			dropFirst();
	}

	void KPRClearQueue(KPRQueue* queue)
	{
		SetCounts(queue, 0, 0);
		queue->number = 0;
	}

	void KPRSetMode(KPRQueue* queue, uint32 mode)
	{
		queue->mode = mode;
		KPRClearQueue(queue);
	}

	void KPRInitQueue(KPRQueue* queue)
	{
		KPRSetMode(queue, KPR_ALT_NUMBERS);
	}

	uint32 KPRGetMode(KPRQueue* queue)
	{
		return queue->mode;
	}

	// how many characters are finished
	uint32 KPRPutChar(KPRQueue* queue, uint16 c)
	{
		if (queue->ready + queue->pending + 1 >= 5)
		{
			// the console stops here: a title has to take the finished ones out first
			cemuLog_logOnce(LogType::APIErrors, "KPRPutChar(): the queue is full");
			return queue->ready;
		}
		const uint32 mode = queue->mode;
		if ((mode & KPR_ALT_NUMBERS) && AltNumber(queue, c))
			return queue->ready;
		const uint32 pending = queue->pending + 1;
		queue->chars[queue->ready + pending - 1] = c;
		queue->pending = (uint8)pending;
		if (mode & KPR_ACCENTS)
			Accents(queue);
		else if (mode & (KPR_HIRAGANA | KPR_KATAKANA))
			Romaji(queue);
		else
			SetCounts(queue, pending, 0); // as on the console: what a title left in the queue before is no longer counted
		if (c == NO_CHAR) // it only ended what waited
			queue->ready = (uint8)(queue->ready - 1);
		return queue->ready;
	}

	uint32 KPRGetChar(KPRQueue* queue)
	{
		if (queue->ready == 0)
			return 0;
		const uint16 c = queue->chars[0];
		const uint32 count = queue->ready + queue->pending;
		for (uint32 i = 1; i < count && i < std::size(queue->chars); i++)
			queue->chars[i - 1] = queue->chars[i];
		queue->ready = (uint8)(queue->ready - 1);
		return c;
	}

	// backspace: the last letter that waits
	uint32 KPRRemoveChar(KPRQueue* queue)
	{
		if (queue->pending == 0)
			return 0;
		const uint32 last = (queue->ready + queue->pending - 1) % std::size(queue->chars);
		queue->pending = (uint8)(queue->pending - 1);
		return queue->chars[last];
	}

	uint32 KPRLookAhead(KPRQueue* queue, uint16be* buffer, uint32 size)
	{
		const uint32 count = queue->ready + queue->pending;
		if (buffer && size != 0)
		{
			for (uint32 i = 0; i < size && i < count; i++)
				buffer[i] = queue->chars[i % std::size(queue->chars)];
			if (count < size)
				buffer[count] = 0;
		}
		return count;
	}

	// left over from older versions: on the console too they only tell the log that nobody needs them
	uint32 export_NoLongerNeeded()
	{
		cemuLog_logOnce(LogType::APIErrors, "nsyskbd: a function was called that no longer does anything");
		return 0;
	}

	/* drmapp: the console's checks before a title starts what it sells: a system update, the title's own update, its add-ons,
	   its ticket. They run one at a time and share their state. What a title could miss is installed here before it starts, so
	   that a check finds everything in place: it ends by itself, and the state it began with stays */

	constexpr uint32 DRM_STATE_NONE = 0;
	constexpr uint32 DRM_STATE_OK = 1; // set when a check starts; a problem would change it

	uint32 s_drmState = DRM_STATE_NONE;
	bool s_drmRunning = false;

	void export_DrmStart(PPCInterpreter_t* hCPU)
	{
		if (!s_drmRunning) // one check at a time
		{
			s_drmState = DRM_STATE_OK;
			s_drmRunning = true;
		}
		osLib_returnFromFunction(hCPU, 0);
	}

	uint32 DrmGetState()
	{
		return s_drmState;
	}

	// the system update. The problem's kind is only written if there is one
	uint32 NupChkGetState(uint32be* kind)
	{
		return s_drmState;
	}

	uint32 NupDlGetState(uint32be* kind)
	{
		if (kind)
			*kind = 1;
		return s_drmState;
	}

	uint32 DrmZero() // no jump to another title, no progress bar, and HOME, POWER and SYNC only once the check is over
	{
		return 0;
	}

	void DrmCalculate()
	{
		s_drmRunning = false;
	}

	void DrmInitialize()
	{
		s_drmState = DRM_STATE_NONE;
		s_drmRunning = false;
	}

	void DrmNothingToDraw()
	{
	}
} // namespace ps5keyboards

namespace drmapp
{
	uint32 IsFinished()
	{
		// a title that only asks, without ever letting the check run, gets its answer the second time
		return std::exchange(ps5keyboards::s_drmRunning, false) ? 0 : 1;
	}
}

void PS5Keyboards_Register()
{
	using namespace ps5keyboards;
#define KBD_EXPORT(name) cafeExportRegisterFunc(name, "nsyskbd", #name, LogType::Placeholder)
	KBD_EXPORT(KPRClearQueue);
	KBD_EXPORT(KPRSetMode);
	KBD_EXPORT(KPRInitQueue);
	KBD_EXPORT(KPRGetMode);
	KBD_EXPORT(KPRPutChar);
	KBD_EXPORT(KPRGetChar);
	KBD_EXPORT(KPRRemoveChar);
	KBD_EXPORT(KPRLookAhead);
#undef KBD_EXPORT
	for (const char* name : {"KBDInitRegionEU", "KBDInitRegionJP", "KBDInitRegionUS", "KPRInitRegionEU", "KPRInitRegionJP", "KPRInitRegionUS", "KBDSetLeds",
							 "KBDSetLedsAsync", "KBDSetLedsRetry"})
		osLib_addFunction("nsyskbd", name, cafeCallableExportWrapper<export_NoLongerNeeded>);

	DrmInitialize();
	for (const char* check : {"NupChk", "NupDl", "PatchChk", "AocChk", "TicketChk", "AppChk", "Installer"})
	{
		const std::string name = check;
		osLib_addFunction("drmapp", (name + "Start__3RplFRCQ3_2nn6drmapp8StartArg").c_str(), export_DrmStart);
		osLib_addFunction("drmapp", (name + "IsFinished__3RplFv").c_str(), cafeCallableExportWrapper<drmapp::IsFinished>);
		osLib_addFunction("drmapp", (name + "IsHomeButtonAllowed__3RplFv").c_str(), cafeCallableExportWrapper<DrmZero>);
		osLib_addFunction("drmapp", (name + "IsPowerButtonAllowed__3RplFv").c_str(), cafeCallableExportWrapper<DrmZero>);
		if (!name.starts_with("Nup"))
			osLib_addFunction("drmapp", (name + "GetState__3RplFv").c_str(), cafeCallableExportWrapper<DrmGetState>);
	}
	cafeExportRegisterFunc(NupChkGetState, "drmapp", "NupChkGetState__3RplFPi", LogType::Placeholder);
	cafeExportRegisterFunc(NupDlGetState, "drmapp", "NupDlGetState__3RplFPi", LogType::Placeholder);
	cafeExportRegisterFunc(DrmZero, "drmapp", "NupChkIsSyncButtonAllowed__3RplFv", LogType::Placeholder);
	cafeExportRegisterFunc(DrmZero, "drmapp", "PatchChkGetJumpCode__3RplFv", LogType::Placeholder);
	cafeExportRegisterFunc(DrmZero, "drmapp", "AocChkGetJumpCode__3RplFv", LogType::Placeholder);
	cafeExportRegisterFunc(DrmZero, "drmapp", "IsProgressBarVisible__3RplFv", LogType::Placeholder);
	cafeExportRegisterFunc(DrmInitialize, "drmapp", "Initialize__3RplFRCQ3_2nn6drmapp13InitializeArg", LogType::Placeholder);
	cafeExportRegisterFunc(DrmInitialize, "drmapp", "Finalize__3RplFv", LogType::Placeholder);
	cafeExportRegisterFunc(DrmCalculate, "drmapp", "Calculate__3RplFRCQ3_2nn6drmapp14ControllerInfo", LogType::Placeholder);
	cafeExportRegisterFunc(DrmNothingToDraw, "drmapp", "DrawTV__3RplFv", LogType::Placeholder);
	cafeExportRegisterFunc(DrmNothingToDraw, "drmapp", "DrawDRC__3RplFv", LogType::Placeholder);
}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
namespace SaveState // PS5: save states
{
	void KeyboardsPS5State(PS5StateStream& s)
	{
		s.Pod(ps5keyboards::s_drmState);
		s.Pod(ps5keyboards::s_drmRunning);
	}
} // namespace SaveState
#endif
