#include <mutex>
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
#include <deque> // PS5: keys added while the list is read (KeyCache_PS5Reload)
#endif

#include "Cemu/Logging/CemuLogging.h"
#include "WindowSystem.h"
#include "config/ActiveSettings.h"
#include "util/crypto/aes128.h"
#include "Common/FileStream.h"
#include "util/helpers/StringHelpers.h"
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
#include "CemuVfs.h" // PS5: a keys.txt on a network share
#endif

std::mutex mtxKeyCache;

struct KeyCacheEntry
{
	uint8 aes128key[16];
};

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: a keys.txt copied in from Settings > Folders takes effect at once (KeyCache_PS5Reload): keys are only
// added, never removed while the title runs, and a deque keeps the keys already handed out where they are
std::deque<KeyCacheEntry> g_keyCache;
#else
std::vector<KeyCacheEntry> g_keyCache;
#endif

bool strishex(std::string_view str)
{
	for(size_t i=0; i<str.size(); i++)
	{
		char c = str[i];
		if( (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F') )
			continue;
		return false;
	}
	return true;
}

/*
 * Returns AES-128 key from the key cache
 * nullptr is returned if index >= max_keys
 */
uint8* KeyCache_GetAES128(sint32 index)
{
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	std::lock_guard _lock(mtxKeyCache); // PS5: the list may grow on another thread (KeyCache_PS5Reload)
#endif
	if( index < 0 || index >= (sint32)g_keyCache.size())
		return nullptr;
	KeyCacheEntry* keyCacheEntry = &g_keyCache[index];
	return keyCacheEntry->aes128key;
}

void KeyCache_AddKey128(uint8* key)
{
	KeyCacheEntry newEntry = {0};
	memcpy(newEntry.aes128key, key, 16);
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	// PS5: read again after a reload: a key already known is not added twice
	for (const KeyCacheEntry& known : g_keyCache)
		if (memcmp(known.aes128key, key, 16) == 0)
			return;
#endif
	g_keyCache.emplace_back(newEntry);
}

bool sKeyCachePrepared = false;

void KeyCache_Prepare()
{
	mtxKeyCache.lock();
	if (sKeyCachePrepared)
	{
		mtxKeyCache.unlock();
		return;
	}
	sKeyCachePrepared = true;
#if !(defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST))
	g_keyCache.clear(); // PS5: kept (KeyCache_PS5Reload only adds)
#endif
	// load keys
	auto keysPath = ActiveSettings::GetUserDataPath("keys.txt");
	FileStream* fs_keys = FileStream::openFile2(keysPath);
	if( !fs_keys )
	{
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		// PS5: Cemu makes the file below when it can't open it, and making it empties one that is there: a
		// keys.txt copied over FTP, which belongs to another user, would lose its keys. So here it is made only
		// where there was none ("x"), and never on a network share.
		FILE* const made = ps5::vfs::IsVirtual(keysPath) ? nullptr : std::fopen(_pathToUtf8(keysPath).c_str(), "wbx");
		if (!made && (errno == EEXIST || ps5::vfs::IsVirtual(keysPath)))
		{
			cemuLog_log(LogType::Force, "keys.txt could not be read, and is left as it is: {}", _pathToUtf8(keysPath));
			mtxKeyCache.unlock();
			return;
		}
		if (made)
			std::fclose(made);
		fs_keys = made ? FileStream::createFile2(keysPath) : nullptr;
#else
		fs_keys = FileStream::createFile2(keysPath);
#endif
		if(fs_keys)
		{
			fs_keys->writeString("# this file contains keys needed for decryption of disc file system data (WUD/WUX)\r\n");
			fs_keys->writeString("# 1 key per line, any text after a '#' character is considered a comment\r\n");
			fs_keys->writeString("# the emulator will automatically pick the right key\r\n");
			fs_keys->writeString("541b9889519b27d363cd21604b97c67a # example key (can be deleted)\r\n");
			delete fs_keys;
		}
		else
		{
			WindowSystem::ShowErrorDialog(_tr("Unable to create file keys.txt\nThis can happen if Cemu does not have write permission to its own directory, the disk is full or if anti-virus software is blocking Cemu."), _tr("Error"), WindowSystem::ErrorCategory::KEYS_TXT_CREATION);
		}
		mtxKeyCache.unlock();
		return;
	}
	sint32 lineNumber = 0;
	std::string line;
	while( fs_keys->readLine(line) )
	{
		lineNumber++;
		// truncate anything after '#' or ';'
		for(size_t i=0; i<line.size(); i++)
		{
			if(line[i] == '#' || line[i] == ';' )
			{
				line.resize(i);
				break;
			}
		}
		// remove whitespaces and other common formatting characters
		auto itr = line.begin();
		while (itr != line.end())
		{
			char c = *itr;
			if (c == ' ' || c == '\t' || c == '-' || c == '_')
				itr = line.erase(itr);
			else
				itr++;
		}
		if (line.empty())
			continue;
		if( strishex(line) == false )
		{
			auto errorMsg = _tr("Error in keys.txt at line {}", lineNumber);
			WindowSystem::ShowErrorDialog(errorMsg, WindowSystem::ErrorCategory::KEYS_TXT_CREATION);
			continue;
		}
		if(line.size() == 32 )
		{
			// 128-bit key
			uint8 keyData128[16];
			StringHelpers::ParseHexString(line, keyData128, 16);
			KeyCache_AddKey128(keyData128);
		}
		else
		{
			// invalid key length
		}
	}
	delete fs_keys;
	mtxKeyCache.unlock();
}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: keys.txt read again (a keys.txt copied in from Settings > Folders): its keys added to those known.
// A keys.txt that cannot be read is left as it is, as at the start.
void KeyCache_PS5Reload()
{
	mtxKeyCache.lock();
	sKeyCachePrepared = false;
	mtxKeyCache.unlock();
	KeyCache_Prepare();
}
#endif
