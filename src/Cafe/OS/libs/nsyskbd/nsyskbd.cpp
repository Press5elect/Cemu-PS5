#include "Cafe/OS/common/OSCommon.h"
#include "Cafe/OS/libs/coreinit/coreinit_Alarm.h"
#include "Cafe/OS/libs/coreinit/coreinit_Time.h"
#include "Cafe/HW/Espresso/PPCCallback.h"
#include "Common/CafeStaticVar.h"
#include "Cafe/CafeSystem.h"
#include "config/CemuConfig.h"
#include "nsyskbd.h"
#include "Cafe/SaveState/StateStream.h" // PS5

// the host keyboard is channel 0 and printable keys use the host Unicode character. Special keys and KBDTranslateHidCode use the US layout
namespace nsyskbd
{
	constinit COSStaticData s_kbdStaticData;

	enum KBDResult : sint32
	{
		KBD_RESULT_SUCCESS = 0,
		KBD_RESULT_NOT_INITIALIZED = 2,
		KBD_RESULT_ALREADY_INITIALIZED = 3,
		KBD_RESULT_INVALID_PARAM = 4,
		KBD_RESULT_NOT_CONNECTED = 5,
	};

	enum KBDChannelStatus : uint32
	{
		KBD_CHANNEL_STATUS_CONNECTED = 0,
		KBD_CHANNEL_STATUS_DISCONNECTED = 1,
	};

	enum KBDKeyState : uint32
	{
		KBD_KEY_STATE_UP = 0,
		KBD_KEY_STATE_DOWN = 1,
		KBD_KEY_STATE_REPEAT = 3,
	};

	enum KBDModState : uint32
	{
		KBD_MS_CTRL = 0x1,
		KBD_MS_SHIFT = 0x2,
		KBD_MS_ALT = 0x4,
		KBD_MS_GUI = 0x8,
		KBD_MS_EXTRA = 0x10,
		KBD_MS_ALTGR = 0x20,
		KBD_MS_NUM_LOCK = 0x100,
		KBD_MS_CAPS_LOCK = 0x200,
		KBD_MS_SCROLL_LOCK = 0x400,
		KBD_MS_KEEP_CTRL_CHARS = 0x800, // ctrl/alt/gui don't drop the shift state during translation
		KBD_MS_SET_ALL = 0x1000, // KBDSetModState overwrites all bits instead of just the lock bits

		KBD_MS_LOCK_MASK = 0xFC0,
		KBD_MS_PRESSED_MASK = 0x3F,
	};

	// special unicode values for keys without a character
	enum KBDSpecialKey : uint16
	{
		KBK_CTRL = 0xF000,
		KBK_SHIFT = 0xF001,
		KBK_ALT = 0xF002,
		KBK_GUI = 0xF003,
		KBK_NUM_LOCK = 0xF007,
		KBK_CAPS_LOCK = 0xF008,
		KBK_PRINT_SCREEN = 0xF020,
		KBK_SCROLL_LOCK = 0xF021,
		KBK_PAUSE = 0xF022,
		KBK_APPLICATION = 0xF02F,
		KBK_INVALID = 0xFFFF,
	};

	constexpr uint32 KBD_MAX_CHANNELS = 4;
	constexpr uint32 KBD_QUEUE_SIZE = 32;
	constexpr uint8 KBD_HID_QUEUE_OVERFLOW = 0xFF;
	constexpr sint32 KBD_COUNTRY_US = 17;
	constexpr sint32 KBD_COUNTRY_COUNT = 19;
	constexpr uint32 KBD_POLL_INTERVAL_MS = 8;

	struct KBDKeyEvent
	{
		/* +0x00 */ uint8be channel;
		/* +0x01 */ uint8be hidCode; // 0 if the queue is empty, 0xFF if events were dropped
		/* +0x02 */ uint8be padding02[2];
		/* +0x04 */ uint32be state;
		/* +0x08 */ uint32be modState;
		/* +0x0C */ uint16be unicode;
		/* +0x0E */ uint8be padding0E[2];
	};
	static_assert(sizeof(KBDKeyEvent) == 0x10);

	struct KBDChannelInfo
	{
		uint8be channel;
	};

	/* US layout */

	enum KeyType : uint16
	{
		KEY_NORMAL,
		KEY_LETTER, // caps lock inverts shift
		KEY_KEYPAD, // num lock selects the digit
		KEY_FIXED, // same code regardless of the modifiers
	};

	// {type, unshifted, shifted} for usage 0x04 to 0x67
	constexpr uint16 s_usKeys[100][3] = {
		{KEY_LETTER, 'a', 'A'}, {KEY_LETTER, 'b', 'B'}, {KEY_LETTER, 'c', 'C'}, {KEY_LETTER, 'd', 'D'}, // 0x04
		{KEY_LETTER, 'e', 'E'}, {KEY_LETTER, 'f', 'F'}, {KEY_LETTER, 'g', 'G'}, {KEY_LETTER, 'h', 'H'}, // 0x08
		{KEY_LETTER, 'i', 'I'}, {KEY_LETTER, 'j', 'J'}, {KEY_LETTER, 'k', 'K'}, {KEY_LETTER, 'l', 'L'}, // 0x0C
		{KEY_LETTER, 'm', 'M'}, {KEY_LETTER, 'n', 'N'}, {KEY_LETTER, 'o', 'O'}, {KEY_LETTER, 'p', 'P'}, // 0x10
		{KEY_LETTER, 'q', 'Q'}, {KEY_LETTER, 'r', 'R'}, {KEY_LETTER, 's', 'S'}, {KEY_LETTER, 't', 'T'}, // 0x14
		{KEY_LETTER, 'u', 'U'}, {KEY_LETTER, 'v', 'V'}, {KEY_LETTER, 'w', 'W'}, {KEY_LETTER, 'x', 'X'}, // 0x18
		{KEY_LETTER, 'y', 'Y'}, {KEY_LETTER, 'z', 'Z'}, {KEY_NORMAL, '1', '!'}, {KEY_NORMAL, '2', '@'}, // 0x1C
		{KEY_NORMAL, '3', '#'}, {KEY_NORMAL, '4', '$'}, {KEY_NORMAL, '5', '%'}, {KEY_NORMAL, '6', '^'}, // 0x20
		{KEY_NORMAL, '7', '&'}, {KEY_NORMAL, '8', '*'}, {KEY_NORMAL, '9', '('}, {KEY_NORMAL, '0', ')'}, // 0x24
		{KEY_NORMAL, 0xF1CD, 0xF1CD}, {KEY_NORMAL, 0xF1DB, 0xF1DB}, {KEY_NORMAL, 0xF1C8, 0xF1C8}, {KEY_NORMAL, 0xF1C9, 0xF1C9}, // 0x28 enter, escape, backspace, tab
		{KEY_NORMAL, ' ', ' '}, {KEY_NORMAL, '-', '_'}, {KEY_NORMAL, '=', '+'}, {KEY_NORMAL, '[', '{'}, // 0x2C
		{KEY_NORMAL, ']', '}'}, {KEY_NORMAL, '\\', '|'}, {KEY_NORMAL, 0, 0}, {KEY_NORMAL, ';', ':'}, // 0x30
		{KEY_NORMAL, '\'', '"'}, {KEY_NORMAL, '`', '~'}, {KEY_NORMAL, ',', '<'}, {KEY_NORMAL, '.', '>'}, // 0x34
		{KEY_NORMAL, '/', '?'}, {KEY_FIXED, KBK_CAPS_LOCK, KBK_CAPS_LOCK}, {KEY_NORMAL, 0xF061, 0xF061}, {KEY_NORMAL, 0xF062, 0xF062}, // 0x38 caps lock, F1, F2
		{KEY_NORMAL, 0xF063, 0xF063}, {KEY_NORMAL, 0xF064, 0xF064}, {KEY_NORMAL, 0xF065, 0xF065}, {KEY_NORMAL, 0xF066, 0xF066}, // 0x3C F3 - F6
		{KEY_NORMAL, 0xF067, 0xF067}, {KEY_NORMAL, 0xF068, 0xF068}, {KEY_NORMAL, 0xF069, 0xF069}, {KEY_NORMAL, 0xF06A, 0xF06A}, // 0x40 F7 - F10
		{KEY_NORMAL, 0xF06B, 0xF06B}, {KEY_NORMAL, 0xF06C, 0xF06C}, {KEY_FIXED, KBK_PRINT_SCREEN, KBK_PRINT_SCREEN}, {KEY_FIXED, KBK_SCROLL_LOCK, KBK_SCROLL_LOCK}, // 0x44 F11, F12
		{KEY_FIXED, KBK_PAUSE, KBK_PAUSE}, {KEY_NORMAL, 0xF1B0, 0xF1B0}, {KEY_NORMAL, 0xF1B7, 0xF1B7}, {KEY_NORMAL, 0xF1B9, 0xF1B9}, // 0x48 pause, insert, home, page up
		{KEY_NORMAL, 0xF1AE, 0xF1AE}, {KEY_NORMAL, 0xF1B1, 0xF1B1}, {KEY_NORMAL, 0xF1B3, 0xF1B3}, {KEY_NORMAL, 0xF1B6, 0xF1B6}, // 0x4C delete, end, page down, right
		{KEY_NORMAL, 0xF1B4, 0xF1B4}, {KEY_NORMAL, 0xF1B2, 0xF1B2}, {KEY_NORMAL, 0xF1B8, 0xF1B8}, {KEY_FIXED, KBK_NUM_LOCK, KBK_NUM_LOCK}, // 0x50 left, down, up, num lock
		{KEY_NORMAL, 0xF12F, 0xF12F}, {KEY_NORMAL, 0xF12A, 0xF12A}, {KEY_NORMAL, 0xF12D, 0xF12D}, {KEY_NORMAL, 0xF12B, 0xF12B}, // 0x54 keypad / * - +
		{KEY_NORMAL, 0xF10D, 0xF10D}, {KEY_KEYPAD, 0xF171, 0xF131}, {KEY_KEYPAD, 0xF172, 0xF132}, {KEY_KEYPAD, 0xF173, 0xF133}, // 0x58 keypad enter, 1 - 3
		{KEY_KEYPAD, 0xF174, 0xF134}, {KEY_KEYPAD, 0xF175, 0xF135}, {KEY_KEYPAD, 0xF176, 0xF136}, {KEY_KEYPAD, 0xF177, 0xF137}, // 0x5C keypad 4 - 7
		{KEY_KEYPAD, 0xF178, 0xF138}, {KEY_KEYPAD, 0xF179, 0xF139}, {KEY_KEYPAD, 0xF170, 0xF130}, {KEY_KEYPAD, 0xF16E, 0xF12E}, // 0x60 keypad 8, 9, 0, .
		{KEY_NORMAL, 0, 0}, {KEY_FIXED, KBK_APPLICATION, KBK_APPLICATION}, {KEY_NORMAL, 0, 0}, {KEY_NORMAL, 0xF13D, 0xF13D}, // 0x64 non-us \, application, power, keypad =
	};

	// left and right ctrl, shift, alt, gui
	constexpr uint16 s_usModifiers[4] = {KBK_CTRL, KBK_SHIFT, KBK_ALT, KBK_GUI};

	uint16 TranslateHidCode(uint8 hidCode, uint32 modState)
	{
		if (hidCode < 4)
			return KBK_INVALID;
		if (hidCode >= 0xE0 && hidCode < 0xE8)
			return s_usModifiers[(hidCode - 0xE0) % 4];
		if (hidCode >= 4 + std::size(s_usKeys))
			return 0;
		const uint16* entry = s_usKeys[hidCode - 4];
		if (entry[0] == KEY_FIXED)
			return entry[1];
		// the US layout has no altgr characters
		if ((modState & KBD_MS_ALTGR) || (modState & (KBD_MS_CTRL | KBD_MS_ALT)) == (KBD_MS_CTRL | KBD_MS_ALT))
			return 0;
		if ((modState & KBD_MS_KEEP_CTRL_CHARS) == 0 && (modState & (KBD_MS_CTRL | KBD_MS_ALT | KBD_MS_GUI | KBD_MS_EXTRA)) != 0)
			return entry[1];
		bool shifted = (modState & KBD_MS_SHIFT) != 0;
		if (entry[0] == KEY_LETTER && (modState & KBD_MS_CAPS_LOCK))
			shifted = !shifted;
		else if (entry[0] == KEY_KEYPAD)
			shifted = (modState & KBD_MS_NUM_LOCK) && !shifted;
		return entry[shifted ? 2 : 1];
	}

	uint16 SanitizeHostUnicode(uint32 codepoint)
	{
		if (codepoint < 0x20 || codepoint == 0x7F || codepoint > 0xFFFF)
			return 0;
		// exclude UTF-16 surrogates and private use area (used by Wii U special keys)
		if (codepoint >= 0xD800 && codepoint <= 0xF8FF)
			return 0;
		return (uint16)codepoint;
	}

	/* channels */

	struct KBDChannel
	{
		uint8 index;
		uint32 status;
		sint32 country;
		uint32 lockProcessing;
		uint32 modState;
		sint32 modCounters[4]; // held ctrl, shift, alt and gui keys
		uint16 repeatDelay;
		uint16 repeatRate;
		uint8 repeatHidCode;
		uint16 repeatUnicode;
		uint64 repeatTime;
		std::bitset<256> keysDown;
		std::array<uint16, 256> keyUnicode{};
		std::deque<KBDKeyEvent> queue;
		std::vector<KBDKeyEvent> pendingEvents; // host keys not yet seen by the poll alarm
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		// PS5: for the functions Cemu lacks (at the end of this file)
		uint32 accessSticky{0};
		sint32 modCountersMore[2]{}; // held extra and altgr keys
		uint8 lastReport[8]{};		 // modifiers, and six keys
		bool hasReports{false};		 // its keys come from SKBDKeyEvent
		uint32 leds{16};			 // 16: not set yet
#endif
	};

	static std::mutex s_mutex;
	static KBDChannel s_channels[KBD_MAX_CHANNELS];
	static bool s_kbdSetup{false};
	static MPTR s_attachCallback{MPTR_NULL};
	static MPTR s_detachCallback{MPTR_NULL};
	static MPTR s_keyCallback{MPTR_NULL};
	static CafeStaticVar<coreinit::OSAlarm_t, 1> s_pollAlarm{s_kbdStaticData};
	static std::atomic_bool s_hostKeyboardConnected = false;

	void ResetChannel(KBDChannel& channel)
	{
		channel.modState = 0;
		std::fill(std::begin(channel.modCounters), std::end(channel.modCounters), 0);
		channel.repeatHidCode = 0;
		channel.repeatUnicode = 0;
		channel.keysDown.reset();
		channel.keyUnicode.fill(0);
		channel.queue.clear();
		channel.pendingEvents.clear();
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		channel.modCountersMore[0] = channel.modCountersMore[1] = 0;
		std::fill(std::begin(channel.lastReport), std::end(channel.lastReport), 0);
		channel.leds = 16;
#endif
	}

	void InitChannel(KBDChannel& channel, uint8 index)
	{
		channel.index = index;
		channel.status = KBD_CHANNEL_STATUS_DISCONNECTED;
		channel.country = KBD_COUNTRY_US;
		channel.lockProcessing = 1;
		channel.repeatDelay = 500;
		channel.repeatRate = 33;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		channel.accessSticky = 0;
		channel.hasReports = false;
#endif
		ResetChannel(channel);
	}

	KBDChannel* GetChannel(uint32 channelIndex, std::string_view funcName)
	{
		// callers report success for invalid channels
		if (channelIndex >= KBD_MAX_CHANNELS)
		{
			cemuLog_log(LogType::APIErrors, "{}(): Invalid channel {}", funcName, channelIndex);
			return nullptr;
		}
		return s_channels + channelIndex;
	}

	void HandleModifierKey(KBDChannel& channel, uint16 code, bool isDown)
	{
		auto updateModifier = [&](uint32 counterIndex, uint32 modBit) {
			channel.modCounters[counterIndex] += isDown ? 1 : -1;
			channel.modState = (channel.modState & ~modBit) | (channel.modCounters[counterIndex] > 0 ? modBit : 0);
		};
		auto toggleLock = [&](uint32 modBit) {
			if (isDown && channel.lockProcessing)
				channel.modState ^= modBit;
		};
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		// PS5: with sticky keys a modifier stays on until it's pressed again. 0xF004 and 0xF005 are other layouts' extra and altgr
		if (code >= KBK_CTRL && code <= KBK_GUI + 2)
		{
			const uint32 modBit = 1u << (code - KBK_CTRL);
			if (channel.accessSticky)
			{
				if (isDown)
					channel.modState ^= modBit;
				return;
			}
			if (code > KBK_GUI)
			{
				sint32& counter = channel.modCountersMore[code - KBK_GUI - 1];
				counter += isDown ? 1 : -1;
				channel.modState = (channel.modState & ~modBit) | (counter > 0 ? modBit : 0);
				return;
			}
		}
#endif
		switch (code)
		{
		case KBK_CTRL:
			updateModifier(0, KBD_MS_CTRL);
			break;
		case KBK_SHIFT:
			updateModifier(1, KBD_MS_SHIFT);
			break;
		case KBK_ALT:
			updateModifier(2, KBD_MS_ALT);
			break;
		case KBK_GUI:
			updateModifier(3, KBD_MS_GUI);
			break;
		case KBK_NUM_LOCK:
			toggleLock(KBD_MS_NUM_LOCK);
			break;
		case KBK_CAPS_LOCK:
			toggleLock(KBD_MS_CAPS_LOCK);
			break;
		case KBK_SCROLL_LOCK:
			toggleLock(KBD_MS_SCROLL_LOCK);
			break;
		default:
			break;
		}
	}

	bool IsRepeatableKey(uint16 code)
	{
		switch (code)
		{
		case KBK_CAPS_LOCK:
		case KBK_NUM_LOCK:
		case KBK_SCROLL_LOCK:
		case KBK_PRINT_SCREEN:
		case KBK_PAUSE:
		case KBK_APPLICATION:
			return false;
		default:
			return true;
		}
	}

	void ProcessKey(KBDChannel& channel, uint8 hidCode, uint32 keyState, uint16 hostUnicode, std::vector<KBDKeyEvent>& events)
	{
		// the US layout reports the non-US # key as backslash
		if (hidCode == 0x32)
			hidCode = 0x31;
		uint16 code = TranslateHidCode(hidCode, channel.modState);
		uint32 modState = channel.modState;
		// use the host character for printable keys, keeping Wii U's 0xF0xx/0xF1xx special codes intact
		if (code < 0xF000 && hostUnicode != 0)
		{
			code = hostUnicode;
			// AltGr / Option sets ALT (and fake CTRL on Windows). Report it as ALTGR so games don't drop the character
			if (modState & KBD_MS_ALT)
				modState = (modState & ~(KBD_MS_CTRL | KBD_MS_ALT)) | KBD_MS_ALTGR;
		}
		KBDKeyEvent& keyEvent = events.emplace_back();
		keyEvent = {};
		keyEvent.channel = channel.index;
		keyEvent.hidCode = hidCode;
		keyEvent.state = keyState;
		keyEvent.modState = modState;
		keyEvent.unicode = code;

		const bool isDown = (keyState & 1) != 0;
		if (keyState != KBD_KEY_STATE_REPEAT)
			HandleModifierKey(channel, code, isDown);
		// modifiers don't interrupt the repeating key
		if (code >= KBK_CTRL && code <= KBK_GUI)
			return;
		if (isDown)
		{
			channel.repeatHidCode = 0;
			channel.repeatUnicode = 0;
			const uint16 delay = keyState == KBD_KEY_STATE_REPEAT ? channel.repeatRate : channel.repeatDelay;
			if (IsRepeatableKey(code) && delay != 0)
			{
				channel.repeatHidCode = hidCode;
				channel.repeatUnicode = hostUnicode;
				channel.repeatTime = coreinit::OSGetTime() + (uint64)delay * ESPRESSO_TIMER_CLOCK / 1000;
			}
		}
		else if (hidCode == channel.repeatHidCode)
		{
			channel.repeatHidCode = 0;
			channel.repeatUnicode = 0;
		}
	}

	void Enqueue(KBDChannel& channel, const KBDKeyEvent& keyEvent)
	{
		if (channel.queue.size() >= KBD_QUEUE_SIZE)
			return;
		if (channel.queue.size() == KBD_QUEUE_SIZE - 1)
		{
			// the last free entry signals that events were dropped
			KBDKeyEvent& overflowEvent = channel.queue.emplace_back();
			overflowEvent = {};
			overflowEvent.channel = keyEvent.channel;
			overflowEvent.hidCode = KBD_HID_QUEUE_OVERFLOW;
			return;
		}
		channel.queue.push_back(keyEvent);
	}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	static KBDChannel s_softChannels[KBD_MAX_CHANNELS]; // PS5: SKBD's own, for keys a title makes up
	static uint32 s_softMode = 0;						// 0: apart; else the two keyboards' keys go to both
	static MPTR s_softKeyCallback{MPTR_NULL};
#endif

	/* host keyboard */

	void SetHostChannelStatus(uint32 status)
	{
		s_channels[0].status = status;
		const bool connected = status == KBD_CHANNEL_STATUS_CONNECTED;
		if (s_hostKeyboardConnected.exchange(connected) != connected)
			CafeSystem::NotifyUSBInputChanged();
	}

	bool IsHostKeyboardConnected()
	{
		return s_hostKeyboardConnected;
	}

	void SetHostKeyState(uint8 usage, bool pressed, uint32 unicode)
	{
		std::unique_lock _l(s_mutex);
		KBDChannel& channel = s_channels[0];
		if (channel.status != KBD_CHANNEL_STATUS_CONNECTED)
			return;
		// key repeat, or the release of a key which was already held when the keyboard was connected
		if (channel.keysDown.test(usage) == pressed)
			return;
		channel.keysDown.set(usage, pressed);
		uint16 hostUnicode;
		if (pressed)
		{
			hostUnicode = SanitizeHostUnicode(unicode);
			channel.keyUnicode[usage] = hostUnicode;
		}
		else
		{
			hostUnicode = channel.keyUnicode[usage];
			channel.keyUnicode[usage] = 0;
		}
		ProcessKey(channel, usage, pressed ? KBD_KEY_STATE_DOWN : KBD_KEY_STATE_UP, hostUnicode, channel.pendingEvents);
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		if (s_softMode != 0)
			ProcessKey(s_softChannels[0], usage, pressed ? KBD_KEY_STATE_DOWN : KBD_KEY_STATE_UP, hostUnicode, s_softChannels[0].pendingEvents);
#endif
	}

	void ReleaseHostKeys()
	{
		std::unique_lock _l(s_mutex);
		KBDChannel& channel = s_channels[0];
		if (channel.status != KBD_CHANNEL_STATUS_CONNECTED)
			return;
		for (uint32 usage = 0; usage < channel.keysDown.size(); usage++)
		{
			if (channel.keysDown.test(usage))
			{
				ProcessKey(channel, (uint8)usage, KBD_KEY_STATE_UP, channel.keyUnicode[usage], channel.pendingEvents);
				channel.keyUnicode[usage] = 0;
			}
		}
		channel.keysDown.reset();
	}

	void CallChannelCallback(MPTR callback, uint8 channelIndex)
	{
		if (callback == MPTR_NULL)
			return;
		StackAllocator<KBDChannelInfo> channelInfo;
		channelInfo->channel = channelIndex;
		PPCCoreCallback(callback, channelInfo.GetPointer());
	}

	void ppcPollAlarmHandler(PPCInterpreter_t* hCPU)
	{
		const bool keyboardEnabled = GetConfig().emulated_usb_devices.emulate_keyboard;
		MPTR channelCallback = MPTR_NULL;
		MPTR keyCallback;
		std::vector<KBDKeyEvent> events;
		{
			std::unique_lock _l(s_mutex);
			if (!s_kbdSetup)
			{
				osLib_returnFromFunction(hCPU, 0);
				return;
			}
			KBDChannel& channel = s_channels[0];
			const bool connected = channel.status == KBD_CHANNEL_STATUS_CONNECTED;
			if (keyboardEnabled && !connected)
			{
				ResetChannel(channel);
				SetHostChannelStatus(KBD_CHANNEL_STATUS_CONNECTED);
				channelCallback = s_attachCallback;
			}
			else if (!keyboardEnabled && connected
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
					 && !channel.hasReports
#endif
			)
			{
				SetHostChannelStatus(KBD_CHANNEL_STATUS_DISCONNECTED);
				channelCallback = s_detachCallback;
			}
			else if (connected)
			{
				if (channel.repeatHidCode != 0 && coreinit::OSGetTime() >= channel.repeatTime)
					ProcessKey(channel, channel.repeatHidCode, KBD_KEY_STATE_REPEAT, channel.repeatUnicode, channel.pendingEvents);
				events.swap(channel.pendingEvents);
			}
			keyCallback = s_keyCallback;
		}
		CallChannelCallback(channelCallback, 0);
		// the key callback runs before each event is queued, and outside the lock since it can call back into KBD
		for (const KBDKeyEvent& keyEvent : events)
		{
			if (keyCallback != MPTR_NULL)
			{
				StackAllocator<KBDKeyEvent> callbackEvent;
				*callbackEvent.GetPointer() = keyEvent;
				PPCCoreCallback(keyCallback, callbackEvent.GetPointer());
			}
			std::unique_lock _l(s_mutex);
			Enqueue(s_channels[0], keyEvent);
		}
		osLib_returnFromFunction(hCPU, 0);
	}

	/* exports */

	sint32 KBDSetup(MPTR attachCallback, MPTR detachCallback, MPTR keyCallback)
	{
		{
			std::unique_lock _l(s_mutex);
			if (s_kbdSetup)
				return KBD_RESULT_ALREADY_INITIALIZED;
			s_kbdSetup = true;
			s_attachCallback = attachCallback;
			s_detachCallback = detachCallback;
			s_keyCallback = keyCallback;
		}
		const uint64 pollInterval = (uint64)ESPRESSO_TIMER_CLOCK * KBD_POLL_INTERVAL_MS / 1000;
		coreinit::OSCreateAlarm(s_pollAlarm.GetPtr());
		coreinit::OSSetPeriodicAlarm(s_pollAlarm.GetPtr(), coreinit::OSGetTime() + pollInterval, pollInterval, RPLLoader_MakePPCCallable(ppcPollAlarmHandler));
		return KBD_RESULT_SUCCESS;
	}

	sint32 KBDInit(uint32 ukn, MPTR attachCallback, MPTR detachCallback, MPTR keyCallback)
	{
		return KBDSetup(attachCallback, detachCallback, keyCallback);
	}

	sint32 KBDTeardown()
	{
		{
			std::unique_lock _l(s_mutex);
			if (!s_kbdSetup)
				return KBD_RESULT_NOT_INITIALIZED;
			s_kbdSetup = false;
			SetHostChannelStatus(KBD_CHANNEL_STATUS_DISCONNECTED);
			s_attachCallback = MPTR_NULL;
			s_detachCallback = MPTR_NULL;
			s_keyCallback = MPTR_NULL;
		}
		coreinit::OSCancelAlarm(s_pollAlarm.GetPtr());
		return KBD_RESULT_SUCCESS;
	}

	sint32 KBDExit()
	{
		return KBDTeardown();
	}

	sint32 KBDGetChannelStatus(uint32 channelIndex, uint32be* status)
	{
		KBDChannel* channel = GetChannel(channelIndex, "KBDGetChannelStatus");
		if (!channel)
			return KBD_RESULT_SUCCESS;
		std::unique_lock _l(s_mutex);
		*status = channel->status;
		return KBD_RESULT_SUCCESS;
	}

	sint32 KBDGetKey(uint32 channelIndex, KBDKeyEvent* keyEvent)
	{
		// used by MSX VC
		KBDChannel* channel = GetChannel(channelIndex, "KBDGetKey");
		if (!channel)
			return KBD_RESULT_SUCCESS;
		std::unique_lock _l(s_mutex);
		if (channel->status != KBD_CHANNEL_STATUS_CONNECTED)
			return KBD_RESULT_NOT_CONNECTED;
		if (channel->queue.empty())
		{
			*keyEvent = {};
			keyEvent->channel = channel->index;
			return KBD_RESULT_SUCCESS;
		}
		*keyEvent = channel->queue.front();
		channel->queue.pop_front();
		return KBD_RESULT_SUCCESS;
	}

	sint32 KBDEmptyQueue(uint32 channelIndex)
	{
		KBDChannel* channel = GetChannel(channelIndex, "KBDEmptyQueue");
		if (!channel)
			return KBD_RESULT_SUCCESS;
		std::unique_lock _l(s_mutex);
		channel->queue.clear();
		return KBD_RESULT_SUCCESS;
	}

	sint32 KBDResetChannel(uint32 channelIndex)
	{
		KBDChannel* channel = GetChannel(channelIndex, "KBDResetChannel");
		if (!channel)
			return KBD_RESULT_SUCCESS;
		std::unique_lock _l(s_mutex);
		ResetChannel(*channel);
		return KBD_RESULT_SUCCESS;
	}

	sint32 KBDSetCountry(uint32 channelIndex, sint32 country)
	{
		KBDChannel* channel = GetChannel(channelIndex, "KBDSetCountry");
		if (!channel)
			return KBD_RESULT_SUCCESS;
		if (country < 0 || country >= KBD_COUNTRY_COUNT)
			return KBD_RESULT_INVALID_PARAM;
		std::unique_lock _l(s_mutex);
		channel->country = country;
		ResetChannel(*channel);
		return KBD_RESULT_SUCCESS;
	}

	sint32 KBDGetCountry(uint32 channelIndex, uint32be* country)
	{
		KBDChannel* channel = GetChannel(channelIndex, "KBDGetCountry");
		if (!channel)
			return KBD_RESULT_SUCCESS;
		std::unique_lock _l(s_mutex);
		*country = channel->country;
		return KBD_RESULT_SUCCESS;
	}

	sint32 KBDSetLockProcessing(uint32 channelIndex, uint32 enable)
	{
		KBDChannel* channel = GetChannel(channelIndex, "KBDSetLockProcessing");
		if (!channel)
			return KBD_RESULT_SUCCESS;
		std::unique_lock _l(s_mutex);
		channel->lockProcessing = enable;
		return KBD_RESULT_SUCCESS;
	}

	sint32 KBDSetModState(uint32 channelIndex, uint32 modState)
	{
		KBDChannel* channel = GetChannel(channelIndex, "KBDSetModState");
		if (!channel)
			return KBD_RESULT_SUCCESS;
		std::unique_lock _l(s_mutex);
		if (modState & KBD_MS_SET_ALL)
			channel->modState = modState & ~KBD_MS_SET_ALL;
		else
			channel->modState = (modState & KBD_MS_LOCK_MASK) | (channel->modState & KBD_MS_PRESSED_MASK);
		return KBD_RESULT_SUCCESS;
	}

	sint32 KBDGetModState(uint32 channelIndex, uint32be* modState)
	{
		KBDChannel* channel = GetChannel(channelIndex, "KBDGetModState");
		if (!channel)
			return KBD_RESULT_SUCCESS;
		std::unique_lock _l(s_mutex);
		*modState = channel->modState;
		return KBD_RESULT_SUCCESS;
	}

	sint32 KBDSetRepeat(uint32 channelIndex, uint16 delay, uint16 rate)
	{
		KBDChannel* channel = GetChannel(channelIndex, "KBDSetRepeat");
		if (!channel)
			return KBD_RESULT_SUCCESS;
		std::unique_lock _l(s_mutex);
		channel->repeatDelay = delay;
		channel->repeatRate = rate;
		return KBD_RESULT_SUCCESS;
	}

	sint32 KBDGetRepeat(uint32 channelIndex, uint16be* delay, uint16be* rate)
	{
		KBDChannel* channel = GetChannel(channelIndex, "KBDGetRepeat");
		if (!channel)
			return KBD_RESULT_SUCCESS;
		std::unique_lock _l(s_mutex);
		*delay = channel->repeatDelay;
		*rate = channel->repeatRate;
		return KBD_RESULT_SUCCESS;
	}

	uint16 KBDTranslateHidCode(uint8 hidCode, uint32 modState, sint32 country)
	{
		if (country < 0 || country >= KBD_COUNTRY_COUNT)
			return KBK_INVALID;
		if (country != KBD_COUNTRY_US)
			cemuLog_logOnce(LogType::Placeholder, "KBDTranslateHidCode(): Only the US layout is supported, translating with it instead of country {}", country);
		return TranslateHidCode(hidCode, modState);
	}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	/* PS5: what Cemu lacks: lights, sticky keys, and SKBD, a keyboard whose reports the title itself sends */

	static CafeStaticVar<coreinit::OSAlarm_t, 1> s_softAlarm{s_kbdStaticData};
	static bool s_softAlarmSet = false;

	struct LedCallback
	{
		MPTR function;
		uint32 userParam;
		uint8 channel;
		uint32 leds;
	};
	static std::vector<LedCallback> s_ledCallbacks;

	struct KBDLedInfo
	{
		uint8be channel;
		uint8be padding[3];
		uint32be leds;
	};

	static void DeliverEvents(KBDChannel& channel, MPTR keyCallback, const std::vector<KBDKeyEvent>& events)
	{
		for (const KBDKeyEvent& keyEvent : events)
		{
			if (keyCallback != MPTR_NULL)
			{
				StackAllocator<KBDKeyEvent> callbackEvent;
				*callbackEvent.GetPointer() = keyEvent;
				PPCCoreCallback(keyCallback, callbackEvent.GetPointer());
			}
			std::unique_lock _l(s_mutex);
			Enqueue(channel, keyEvent);
		}
	}

	// repeats of made-up keys, host keys for SKBD, and what is told about lights
	static void ppcSoftAlarmHandler(PPCInterpreter_t* hCPU)
	{
		std::vector<LedCallback> ledCallbacks;
		{
			std::unique_lock _l(s_mutex);
			ledCallbacks.swap(s_ledCallbacks);
		}
		for (const LedCallback& entry : ledCallbacks)
		{
			StackAllocator<KBDLedInfo> info;
			*info.GetPointer() = {};
			info->channel = entry.channel;
			info->leds = entry.leds;
			PPCCoreCallback(entry.function, info.GetPointer(), entry.userParam);
		}
		for (uint32 i = 0; i < KBD_MAX_CHANNELS * 2; i++)
		{
			const bool isSoft = i < KBD_MAX_CHANNELS;
			KBDChannel& channel = isSoft ? s_softChannels[i] : s_channels[i - KBD_MAX_CHANNELS];
			std::vector<KBDKeyEvent> events;
			MPTR keyCallback;
			{
				std::unique_lock _l(s_mutex);
				if (!isSoft && (!channel.hasReports || (&channel == s_channels && s_kbdSetup)))
					continue; // Cemu's own alarm looks after it
				if (channel.repeatHidCode != 0 && coreinit::OSGetTime() >= channel.repeatTime)
					ProcessKey(channel, channel.repeatHidCode, KBD_KEY_STATE_REPEAT, channel.repeatUnicode, channel.pendingEvents);
				events.swap(channel.pendingEvents);
				keyCallback = isSoft ? s_softKeyCallback : s_keyCallback;
			}
			DeliverEvents(channel, keyCallback, events);
		}
		osLib_returnFromFunction(hCPU, 0);
	}

	static void StartSoftAlarm()
	{
		if (std::exchange(s_softAlarmSet, true))
			return;
		const uint64 interval = (uint64)ESPRESSO_TIMER_CLOCK * KBD_POLL_INTERVAL_MS / 1000;
		coreinit::OSCreateAlarm(s_softAlarm.GetPtr());
		coreinit::OSSetPeriodicAlarm(s_softAlarm.GetPtr(), coreinit::OSGetTime() + interval, interval, RPLLoader_MakePPCCallable(ppcSoftAlarmHandler));
	}

	static void StopSoftAlarm()
	{
		if (std::exchange(s_softAlarmSet, false))
			coreinit::OSCancelAlarm(s_softAlarm.GetPtr());
	}

	static void LedsFromLocks(KBDChannel& channel)
	{
		channel.leds = (channel.modState >> 8) & 7; // num, caps, scroll
	}

	// a keyboard's boot report: modifiers, an unused byte, six keys that are down
	static void ProcessReport(KBDChannel& channel, const uint8* report, MPTR keyCallback)
	{
		std::vector<KBDKeyEvent> events;
		{
			std::unique_lock _l(s_mutex);
			channel.hasReports = true;
			const uint8* keys = report + 2;
			if (keys[0] >= 1 && keys[0] <= 3)
			{
				// too many keys at once, or an error of the keyboard: nothing in it counts
				channel.repeatHidCode = 0;
				channel.status |= keys[0] == 1 ? 2 : 4;
				return;
			}
			channel.status = KBD_CHANNEL_STATUS_CONNECTED;
			const uint32 oldModState = channel.modState;
			const uint8 oldModifiers = channel.lastReport[0];
			uint8* oldKeys = channel.lastReport + 2;
			for (uint32 bit = 0; bit < 8; bit++)
			{
				const bool isDown = (report[0] >> bit) & 1;
				if (isDown != ((oldModifiers >> bit) & 1))
					ProcessKey(channel, 0xE0 + bit, isDown ? KBD_KEY_STATE_DOWN : KBD_KEY_STATE_UP, 0, events);
			}
			for (uint32 i = 0; i < 6; i++)
				if (oldKeys[i] != 0 && std::find(keys, keys + 6, oldKeys[i]) == keys + 6)
					ProcessKey(channel, oldKeys[i], KBD_KEY_STATE_UP, 0, events);
			for (uint32 i = 0; i < 6; i++)
				if (keys[i] != 0 && std::find(oldKeys, oldKeys + 6, keys[i]) == oldKeys + 6)
					ProcessKey(channel, keys[i], KBD_KEY_STATE_DOWN, 0, events);
			std::copy(report, report + 8, channel.lastReport);
			if (channel.modState != oldModState)
				LedsFromLocks(channel);
		}
		DeliverEvents(channel, keyCallback, events);
	}

	static sint32 SetLeds(uint32 channelIndex, uint32 leds, MPTR callback, uint32 userParam)
	{
		std::unique_lock _l(s_mutex);
		if (channelIndex >= KBD_MAX_CHANNELS)
			return KBD_RESULT_INVALID_PARAM;
		KBDChannel& channel = s_channels[channelIndex];
		if (channel.status == KBD_CHANNEL_STATUS_DISCONNECTED || channel.status == 4)
			return KBD_RESULT_NOT_CONNECTED;
		channel.leds = leds; // a host keyboard keeps its own lights
		if (callback)
		{
			s_ledCallbacks.push_back({callback, userParam, (uint8)channelIndex, leds});
			_l.unlock();
			StartSoftAlarm();
		}
		return KBD_RESULT_SUCCESS;
	}

	static sint32 KBDSetLedsEx(uint32 channelIndex, uint32 leds)
	{
		return SetLeds(channelIndex, leds, MPTR_NULL, 0);
	}

	static sint32 KBDSetLedsRetryEx(uint32 channelIndex, uint32 leds)
	{
		return SetLeds(channelIndex, leds, MPTR_NULL, 0);
	}

	static sint32 KBDSetLedsAsyncEx(uint32 channelIndex, uint32 leds, MPTR callback, uint32 userParam)
	{
		return SetLeds(channelIndex, leds, callback, userParam);
	}

	// the same settings, of the real keyboards (KBD) and of the made-up ones (SKBD)
	template<bool SOFT, typename Func>
	static sint32 WithChannel(uint32 channelIndex, Func&& func)
	{
		if (channelIndex >= KBD_MAX_CHANNELS)
			return KBD_RESULT_SUCCESS;
		std::unique_lock _l(s_mutex);
		func((SOFT ? s_softChannels : s_channels)[channelIndex]);
		return KBD_RESULT_SUCCESS;
	}

	template<bool SOFT>
	static sint32 GetLockProcessing(uint32 channelIndex, uint32be* enabled)
	{
		return WithChannel<SOFT>(channelIndex, [&](KBDChannel& channel) { *enabled = channel.lockProcessing; });
	}

	template<bool SOFT>
	static sint32 SetAccessSticky(uint32 channelIndex, uint32 enable)
	{
		return WithChannel<SOFT>(channelIndex, [&](KBDChannel& channel) { channel.accessSticky = enable; });
	}

	template<bool SOFT>
	static sint32 GetAccessSticky(uint32 channelIndex, uint32be* enabled)
	{
		return WithChannel<SOFT>(channelIndex, [&](KBDChannel& channel) { *enabled = channel.accessSticky; });
	}

	static sint32 SKBDSetLockProcessing(uint32 channelIndex, uint32 enable)
	{
		return WithChannel<true>(channelIndex, [&](KBDChannel& channel) { channel.lockProcessing = enable; });
	}

	static sint32 SKBDGetChannelStatus(uint32 channelIndex, uint32be* status)
	{
		return WithChannel<true>(channelIndex, [&](KBDChannel& channel) { *status = channel.status; });
	}

	static sint32 SKBDResetChannel(uint32 channelIndex)
	{
		return WithChannel<true>(channelIndex, [](KBDChannel& channel) { ResetChannel(channel); });
	}

	static sint32 SKBDSetCountry(uint32 channelIndex, sint32 country)
	{
		if (country >= KBD_COUNTRY_COUNT)
			return KBD_RESULT_INVALID_PARAM;
		return WithChannel<true>(channelIndex, [&](KBDChannel& channel) { channel.country = country; ResetChannel(channel); });
	}

	static sint32 SKBDGetCountry(uint32 channelIndex, uint32be* country)
	{
		return WithChannel<true>(channelIndex, [&](KBDChannel& channel) { *country = channel.country; });
	}

	static sint32 SKBDSetModState(uint32 channelIndex, uint32 modState)
	{
		return WithChannel<true>(channelIndex, [&](KBDChannel& channel) {
			if (modState & KBD_MS_SET_ALL)
				channel.modState = modState & ~KBD_MS_SET_ALL;
			else
				channel.modState = (modState & KBD_MS_LOCK_MASK) | (channel.modState & KBD_MS_PRESSED_MASK);
		});
	}

	static sint32 SKBDGetModState(uint32 channelIndex, uint32be* modState)
	{
		return WithChannel<true>(channelIndex, [&](KBDChannel& channel) { *modState = channel.modState; });
	}

	static sint32 SKBDSetRepeat(uint32 channelIndex, uint16 delay, uint16 rate)
	{
		return WithChannel<true>(channelIndex, [&](KBDChannel& channel) { channel.repeatDelay = delay; channel.repeatRate = rate; });
	}

	static sint32 SKBDGetRepeat(uint32 channelIndex, uint16be* delay, uint16be* rate)
	{
		return WithChannel<true>(channelIndex, [&](KBDChannel& channel) { *delay = channel.repeatDelay; *rate = channel.repeatRate; });
	}

	static sint32 SKBDGetKey(uint32 channelIndex, KBDKeyEvent* keyEvent)
	{
		sint32 result = KBD_RESULT_SUCCESS;
		WithChannel<true>(channelIndex, [&](KBDChannel& channel) {
			if (channel.status == KBD_CHANNEL_STATUS_DISCONNECTED || channel.status == 4)
			{
				result = KBD_RESULT_NOT_CONNECTED;
				return;
			}
			*keyEvent = {};
			keyEvent->channel = channel.index;
			if (channel.queue.empty())
				return;
			*keyEvent = channel.queue.front();
			channel.queue.pop_front();
		});
		return result;
	}

	static sint32 SKBDEmptyQueue(uint32 channelIndex)
	{
		return WithChannel<true>(channelIndex, [](KBDChannel& channel) {
			if (channel.status != KBD_CHANNEL_STATUS_DISCONNECTED && channel.status != 4)
				channel.queue.clear();
		});
	}

	static sint32 SKBDSetup(MPTR keyCallback)
	{
		{
			std::unique_lock _l(s_mutex);
			s_softKeyCallback = keyCallback;
		}
		StartSoftAlarm();
		return KBD_RESULT_SUCCESS;
	}

	static sint32 SKBDTeardown()
	{
		std::unique_lock _l(s_mutex);
		s_softKeyCallback = MPTR_NULL;
		return KBD_RESULT_SUCCESS;
	}

	static void SKBDKeyEvent(uint32 channelIndex, const uint8* report)
	{
		if (channelIndex >= KBD_MAX_CHANNELS)
			return;
		StartSoftAlarm();
		ProcessReport(s_softChannels[channelIndex], report, s_softKeyCallback);
		if (s_softMode != 0)
			ProcessReport(s_channels[channelIndex], report, s_keyCallback);
	}

	static void SKBDSetMode(uint32 mode)
	{
		std::unique_lock _l(s_mutex);
		if (s_softMode == mode)
			return;
		s_softMode = mode;
		// one keyboard goes on where the other is: keys held, locks, layout, repeat
		auto copyState = [](KBDChannel& to, const KBDChannel& from) {
			to.country = from.country;
			to.lockProcessing = from.lockProcessing;
			to.modState = from.modState;
			std::copy(std::begin(from.modCounters), std::end(from.modCounters), to.modCounters);
			std::copy(std::begin(from.modCountersMore), std::end(from.modCountersMore), to.modCountersMore);
			std::copy(std::begin(from.lastReport), std::end(from.lastReport), to.lastReport);
			to.repeatDelay = from.repeatDelay;
			to.repeatRate = from.repeatRate;
			to.repeatHidCode = from.repeatHidCode;
			to.repeatUnicode = from.repeatUnicode;
			to.repeatTime = from.repeatTime;
			to.accessSticky = from.accessSticky;
		};
		for (uint32 i = 0; i < KBD_MAX_CHANNELS; i++)
		{
			if (mode == 1)
			{
				copyState(s_channels[i], s_softChannels[i]);
				LedsFromLocks(s_channels[i]);
			}
			else if (mode == 2)
				copyState(s_softChannels[i], s_channels[i]);
		}
	}

	static void RegisterMore()
	{
		cafeExportRegister("nsyskbd", KBDSetLedsEx, LogType::Placeholder);
		cafeExportRegister("nsyskbd", KBDSetLedsRetryEx, LogType::Placeholder);
		cafeExportRegister("nsyskbd", KBDSetLedsAsyncEx, LogType::Placeholder);
		cafeExportRegisterFunc(GetLockProcessing<false>, "nsyskbd", "KBDGetLockProcessing", LogType::Placeholder);
		cafeExportRegisterFunc(SetAccessSticky<false>, "nsyskbd", "KBDSetAccessSticky", LogType::Placeholder);
		cafeExportRegisterFunc(GetAccessSticky<false>, "nsyskbd", "KBDGetAccessSticky", LogType::Placeholder);
		cafeExportRegisterFunc(GetLockProcessing<true>, "nsyskbd", "SKBDGetLockProcessing", LogType::Placeholder);
		cafeExportRegisterFunc(SetAccessSticky<true>, "nsyskbd", "SKBDSetAccessSticky", LogType::Placeholder);
		cafeExportRegisterFunc(GetAccessSticky<true>, "nsyskbd", "SKBDGetAccessSticky", LogType::Placeholder);
		cafeExportRegister("nsyskbd", SKBDSetLockProcessing, LogType::Placeholder);
		cafeExportRegister("nsyskbd", SKBDGetChannelStatus, LogType::Placeholder);
		cafeExportRegister("nsyskbd", SKBDResetChannel, LogType::Placeholder);
		cafeExportRegister("nsyskbd", SKBDSetCountry, LogType::Placeholder);
		cafeExportRegister("nsyskbd", SKBDGetCountry, LogType::Placeholder);
		cafeExportRegister("nsyskbd", SKBDSetModState, LogType::Placeholder);
		cafeExportRegister("nsyskbd", SKBDGetModState, LogType::Placeholder);
		cafeExportRegister("nsyskbd", SKBDSetRepeat, LogType::Placeholder);
		cafeExportRegister("nsyskbd", SKBDGetRepeat, LogType::Placeholder);
		cafeExportRegister("nsyskbd", SKBDGetKey, LogType::Placeholder);
		cafeExportRegister("nsyskbd", SKBDEmptyQueue, LogType::Placeholder);
		cafeExportRegister("nsyskbd", SKBDSetup, LogType::Placeholder);
		cafeExportRegister("nsyskbd", SKBDTeardown, LogType::Placeholder);
		cafeExportRegister("nsyskbd", SKBDKeyEvent, LogType::Placeholder);
		cafeExportRegister("nsyskbd", SKBDSetMode, LogType::Placeholder);
	}
#endif

	void Reset()
	{
		std::unique_lock _l(s_mutex);
		for (uint8 i = 0; i < KBD_MAX_CHANNELS; i++)
			InitChannel(s_channels[i], i);
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		for (uint8 i = 0; i < KBD_MAX_CHANNELS; i++)
			InitChannel(s_softChannels[i], i);
		s_softMode = 0;
		s_softKeyCallback = MPTR_NULL;
		s_ledCallbacks.clear();
		StopSoftAlarm();
#endif
		if (s_hostKeyboardConnected.exchange(false))
			CafeSystem::NotifyUSBInputChanged();
		s_kbdSetup = false;
		s_attachCallback = MPTR_NULL;
		s_detachCallback = MPTR_NULL;
		s_keyCallback = MPTR_NULL;
	}

	class : public COSModule
	{
		public:
		std::string_view GetName() override
		{
			return "nsyskbd";
		}

		void RPLMapped() override
		{
			s_kbdStaticData.Allocate();
			cafeExportRegister("nsyskbd", KBDSetup, LogType::Placeholder);
			cafeExportRegister("nsyskbd", KBDInit, LogType::Placeholder);
			cafeExportRegister("nsyskbd", KBDTeardown, LogType::Placeholder);
			cafeExportRegister("nsyskbd", KBDExit, LogType::Placeholder);
			cafeExportRegister("nsyskbd", KBDGetChannelStatus, LogType::Placeholder);
			cafeExportRegister("nsyskbd", KBDGetKey, LogType::Placeholder);
			cafeExportRegister("nsyskbd", KBDEmptyQueue, LogType::Placeholder);
			cafeExportRegister("nsyskbd", KBDResetChannel, LogType::Placeholder);
			cafeExportRegister("nsyskbd", KBDSetCountry, LogType::Placeholder);
			cafeExportRegister("nsyskbd", KBDGetCountry, LogType::Placeholder);
			cafeExportRegister("nsyskbd", KBDSetLockProcessing, LogType::Placeholder);
			cafeExportRegister("nsyskbd", KBDSetModState, LogType::Placeholder);
			cafeExportRegister("nsyskbd", KBDGetModState, LogType::Placeholder);
			cafeExportRegister("nsyskbd", KBDSetRepeat, LogType::Placeholder);
			cafeExportRegister("nsyskbd", KBDGetRepeat, LogType::Placeholder);
			cafeExportRegister("nsyskbd", KBDTranslateHidCode, LogType::Placeholder);
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			RegisterMore();
#endif
		};

		void RPLUnmapped() override
		{
			coreinit::OSCancelAlarm(s_pollAlarm.GetPtr());
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			StopSoftAlarm();
#endif
			s_kbdStaticData.Deallocate();
		}

		void rpl_entry(uint32 moduleHandle, coreinit::RplEntryReason reason) override
		{
			// a title can exit without tearing the keyboard down
			if (reason == coreinit::RplEntryReason::Loaded || reason == coreinit::RplEntryReason::Unloaded)
				Reset();
		}
	}s_COSnsyskbdModule;

	COSModule* GetModule()
	{
		return &s_COSnsyskbdModule;
	}
}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
namespace nsyskbd // PS5: save states
{
	static void PS5ChannelState(PS5StateStream& s, KBDChannel& channel)
	{
		s.Pod(channel.index);
		s.Pod(channel.status);
		s.Pod(channel.country);
		s.Pod(channel.lockProcessing);
		s.Pod(channel.modState);
		s.Pod(channel.modCounters);
		s.Pod(channel.repeatDelay);
		s.Pod(channel.repeatRate);
		s.Pod(channel.repeatHidCode);
		s.Pod(channel.repeatUnicode);
		s.Pod(channel.repeatTime);
		s.Pod(channel.keysDown);
		s.Pod(channel.keyUnicode);
		std::vector<KBDKeyEvent> queue(channel.queue.begin(), channel.queue.end());
		s.Vector(queue);
		channel.queue.assign(queue.begin(), queue.end());
		s.Vector(channel.pendingEvents);
		s.Pod(channel.accessSticky);
		s.Pod(channel.modCountersMore);
		s.Pod(channel.lastReport);
		s.Pod(channel.hasReports);
		s.Pod(channel.leds);
	}

	void PS5State(PS5StateStream& s)
	{
		std::unique_lock lock(s_mutex);
		for (KBDChannel& channel : s_channels)
			PS5ChannelState(s, channel);
		for (KBDChannel& channel : s_softChannels)
			PS5ChannelState(s, channel);
		s.Pod(s_kbdSetup);
		s.Pod(s_attachCallback);
		s.Pod(s_detachCallback);
		s.Pod(s_keyCallback);
		s.Pod(s_softMode);
		s.Pod(s_softKeyCallback);
		s.Pod(s_softAlarmSet);
		s.Vector(s_ledCallbacks);
	}
} // namespace nsyskbd
#endif
