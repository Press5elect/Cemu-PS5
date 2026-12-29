#include "Common/CafeStaticVar.h"
#include "fsa_types.h"
#include "iosu_fsa.h"
#include "Cafe/IOSU/kernel/iosu_kernel.h"
#include "Cafe/Filesystem/fsc.h"
#include "util/helpers/helpers.h"

#include "Cafe/OS/libs/coreinit/coreinit_FS.h"	 // get rid of this dependency, requires reworking some of the IPC stuff. See locations where we use coreinit::FSCmdBlockBody_t
#include "Cafe/HW/Latte/Core/LatteBufferCache.h" // also remove this dependency
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
#include "Cafe/SaveState/StateStream.h"
#include "platform/ps5/saves/SaveWatch.h"
#include <semaphore>
#endif

using namespace iosu::kernel;

namespace iosu
{
	namespace fsa
	{
		IOSMsgQueueId sFSAIoMsgQueue;
		constinit IOSUStaticData s_fsaStaticData;
		CafeStaticVar<iosu::kernel::IOSMessage, 352> _m_sFSAIoMsgQueueMsgBuffer{s_fsaStaticData};
		std::thread sFSAIoThread;

		struct FSAClient // IOSU's counterpart to the coreinit FSClient struct
		{
			std::string workingDirectory;
			bool isAllocated{false};

			void AllocateAndInitialize()
			{
				isAllocated = true;
				workingDirectory = std::string("/");
			}

			void ReleaseAndCleanup()
			{
				isAllocated = false;
			}
		};

		std::array<FSAClient, 624> sFSAClientArray;

		IOS_ERROR FSAAllocateClient(sint32& indexOut)
		{
			for (size_t i = 0; i < sFSAClientArray.size(); i++)
			{
				if (sFSAClientArray[i].isAllocated)
					continue;
				sFSAClientArray[i].AllocateAndInitialize();
				indexOut = (sint32)i;
				return IOS_ERROR_OK;
			}
			return (IOS_ERROR)0xFFFCFFEE;
		}

		FSA_RESULT FSA_convertFSCtoFSAStatus(sint32 fscError)
		{
			if (fscError == FSC_STATUS_OK)
				return FSA_RESULT::OK;
			else if (fscError == FSC_STATUS_FILE_NOT_FOUND)
				return FSA_RESULT::NOT_FOUND;
			else if (fscError == FSC_STATUS_ALREADY_EXISTS)
				return FSA_RESULT::ALREADY_EXISTS;
			cemu_assert_unimplemented();
			return FSA_RESULT::FATAL_ERROR;
		}

		std::string __FSATranslatePath(FSAClient* fsaClient, std::string_view input, bool endWithSlash = false)
		{
			std::string tmp;
			if (input.empty())
			{
				tmp.assign(fsaClient->workingDirectory);
				if (endWithSlash)
					tmp.push_back('/');
				return tmp;
			}
			char c = input.front();
			cemu_assert_debug(c != '\\'); // how to handle backward slashes?

			if (c == '/')
			{
				// absolute path
				tmp.assign("/"); // keep the leading slash
			}
			else if (c == '~')
			{
				cemu_assert_debug(false);
				input.remove_prefix(1);
				tmp.assign("/");
			}
			else
			{
				// in all other cases the path is relative to the working directory
				tmp.assign(fsaClient->workingDirectory);
			}
			// parse path
			size_t idx = 0;
			while (idx < input.size())
			{
				c = input[idx];
				if (c == '/')
				{
					idx++;
					continue; // filter leading and repeated slashes
				}

				if (c == '.')
				{
					if ((input.size() - idx) >= 3 && input[idx + 1] == '.' && input[idx + 2] == '/')
					{
						// "../"
                        while(!tmp.empty())
                        {
                            if(tmp.back() == '/')
                            {
                                tmp.pop_back();
                                break;
                            }
                            tmp.pop_back();
                        }
						idx += 3;
						continue;
					}
					else if ((input.size() - idx) == 2 && input[idx + 1] == '.')
					{
						// ".." at the end
                        while(!tmp.empty())
                        {
                            if(tmp.back() == '/')
                            {
                                tmp.pop_back();
                                break;
                            }
                            tmp.pop_back();
                        }
						idx += 2;
						continue;
					}
					else if ((input.size() - idx) >= 2 && input[idx + 1] == '/')
					{
						// "./"
						idx += 2;
						continue;
					}
				}
				if (!tmp.empty() && tmp.back() != '/')
					tmp.push_back('/');

				while (idx < input.size())
				{
					c = input[idx];
					if (c == '/')
						break;
					tmp.push_back(c);
					idx++;
				}
			}
			if (endWithSlash)
			{
				if (tmp.empty() || tmp.back() != '/')
					tmp.push_back('/');
			}
			return tmp;
		}

		FSCVirtualFile* __FSAOpenNode(FSAClient* client, std::string_view path, FSC_ACCESS_FLAG accessFlags, sint32& fscStatus)
		{
			std::string translatedPath = __FSATranslatePath(client, path);
			return fsc_open(translatedPath.c_str(), accessFlags, &fscStatus);
		}

		class _FSAHandleTable {
			struct _FSAHandleResource
			{
				bool isAllocated{false};
				FSCVirtualFile* fscFile;
				uint16 handleCheckValue;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
				std::string ps5Path; // PS5: for a save state
				FSC_ACCESS_FLAG ps5Access{};
#endif
			};

		public:
			FSA_RESULT AllocateHandle(FSResHandle& handleOut, FSCVirtualFile* fscFile)
			{
				for (size_t i = 0; i < m_handleTable.size(); i++)
				{
					auto& it = m_handleTable.at(i);
					if (it.isAllocated)
						continue;
					uint16 checkValue = (uint16)m_currentCounter;
					m_currentCounter++;
					it.handleCheckValue = checkValue;
					it.fscFile = fscFile;
					it.isAllocated = true;
					uint32 handleVal = ((uint32)i << 16) | (uint32)checkValue;
					handleOut = (FSResHandle)handleVal;
					return FSA_RESULT::OK;
				}
				cemuLog_log(LogType::Force, "FSA: Ran out of file handles");
				return FSA_RESULT::FATAL_ERROR;
			}

			FSA_RESULT ReleaseHandle(FSResHandle handle)
			{
				uint16 index = (uint16)((uint32)handle >> 16);
				uint16 checkValue = (uint16)(handle & 0xFFFF);
				if (index >= m_handleTable.size())
					return FSA_RESULT::INVALID_FILE_HANDLE;
				auto& it = m_handleTable.at(index);
				if (!it.isAllocated)
					return FSA_RESULT::INVALID_FILE_HANDLE;
				if (it.handleCheckValue != checkValue)
					return FSA_RESULT::INVALID_FILE_HANDLE;
				it.fscFile = nullptr;
				it.isAllocated = false;
				return FSA_RESULT::OK;
			}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			// PS5: every file still open is closed; how many there were
			uint32 PS5CloseAll()
			{
				uint32 count = 0;
				for (auto& it : m_handleTable)
				{
					if (!it.isAllocated)
						continue;
					fsc_close(it.fscFile);
					ps5::savewatch::Closed(it.fscFile);
					it.fscFile = nullptr;
					it.isAllocated = false;
					++count;
				}
				return count;
			}

			void PS5SetOrigin(FSResHandle handle, std::string path, FSC_ACCESS_FLAG access)
			{
				auto& it = m_handleTable.at((uint32)handle >> 16);
				it.ps5Path = std::move(path);
				it.ps5Access = access;
			}

			// PS5: a save state: the open files (or folders) and where the game is in each. Read from one, they are opened anew
			// beside the present ones, which stay until PS5Use(true).
			void PS5State(PS5StateStream& s)
			{
				uint32 count = std::ranges::count_if(m_handleTable, [](const auto& it) { return it.isAllocated; });
				s.Pod(count);
				uint32 counter = m_currentCounter;
				s.Pod(counter);
				m_ps5NewCounter = counter;
				if (!s.Loading())
				{
					for (uint32 index = 0; index < m_handleTable.size(); index++)
						if (m_handleTable[index].isAllocated)
							PS5EntryState(s, index, m_handleTable[index]);
					return;
				}
				for (uint32 i = 0; i < count && s.Why().empty(); i++)
				{
					_FSAHandleResource entry;
					uint32 index = 0;
					PS5EntryState(s, index, entry);
					if (entry.isAllocated)
						m_ps5New.emplace_back(index, std::move(entry));
				}
			}

			void PS5Use(bool use)
			{
				if (use)
				{
					PS5CloseAll();
					m_currentCounter = m_ps5NewCounter;
				}
				for (auto& [index, entry] : m_ps5New)
				{
					if (!use)
					{
						fsc_close(entry.fscFile);
						continue;
					}
					if (HAS_FLAG(entry.ps5Access, FSC_ACCESS_FLAG::WRITE_PERMISSION))
						ps5::savewatch::Opened(entry.fscFile, entry.ps5Path, false);
					m_handleTable[index] = std::move(entry);
				}
				m_ps5New.clear();
			}
#endif

			FSCVirtualFile* GetByHandle(FSResHandle handle)
			{
				uint16 index = (uint16)((uint32)handle >> 16);
				uint16 checkValue = (uint16)(handle & 0xFFFF);
				if (index >= m_handleTable.size())
					return nullptr;
				auto& it = m_handleTable.at(index);
				if (!it.isAllocated)
					return nullptr;
				if (it.handleCheckValue != checkValue)
					return nullptr;
				return it.fscFile;
			}

		private:
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			void PS5EntryState(PS5StateStream& s, uint32& index, _FSAHandleResource& entry)
			{
				s.Pod(index);
				s.Pod(entry.handleCheckValue);
				s.String(entry.ps5Path);
				s.Pod(entry.ps5Access);
				const bool writes = HAS_FLAG(entry.ps5Access, FSC_ACCESS_FLAG::WRITE_PERMISSION);
				bool isFile = false;
				uint64 position = 0, size = 0;
				std::vector<FSCDirEntry> listing; // a folder's, from the first look into it on: the game goes on with the same one
				if (!s.Loading())
				{
					isFile = entry.fscFile->fscGetType() == FSC_TYPE_FILE;
					if (isFile)
					{
						if (writes)
							entry.fscFile->fscFlush();
						position = entry.fscFile->fscGetSeek();
						size = entry.fscFile->fscQueryValueU64(FSC_QUERY_SIZE);
					}
					else if (entry.fscFile->dirIterator)
					{
						position = entry.fscFile->dirIterator->index;
						listing = entry.fscFile->dirIterator->dirEntries;
					}
				}
				s.Pod(isFile);
				s.Pod(position);
				s.Pod(size);
				s.Vector(listing);
				if (!s.Loading() || !s.Why().empty())
					return;
				// it is there already: opening it again must neither make nor empty it
				const uint8 again = (uint8)entry.ps5Access & ~((uint8)FSC_ACCESS_FLAG::FILE_ALLOW_CREATE | (uint8)FSC_ACCESS_FLAG::FILE_ALWAYS_CREATE);
				sint32 status;
				FSCVirtualFile* file = index < m_handleTable.size() ? fsc_open(entry.ps5Path.c_str(), (FSC_ACCESS_FLAG)again, &status) : nullptr;
				if (!file)
					return s.Fail(fmt::format("the game has a file open in it that is not there now: {}", entry.ps5Path));
				const bool isFileHere = file->fscGetType() == FSC_TYPE_FILE;
				const uint64 sizeHere = isFileHere ? file->fscQueryValueU64(FSC_QUERY_SIZE) : 0;
				// what the game writes itself may have grown since
				if (isFileHere != isFile || (writes ? sizeHere < size : sizeHere != size))
				{
					fsc_close(file);
					return s.Fail(fmt::format("a file the game has open in it is another one now: {}", entry.ps5Path));
				}
				if (isFile)
					file->fscSetSeek(position);
				else if (!listing.empty() && !file->dirIterator)
					file->dirIterator = new FSCVirtualFile::FSCDirIteratorState{(sint32)position, std::move(listing)};
				entry.fscFile = file;
				entry.isAllocated = true;
			}

			std::vector<std::pair<uint32, _FSAHandleResource>> m_ps5New; // from a state, not in use yet
			uint32 m_ps5NewCounter = 1;
#endif
			uint32 m_currentCounter = 1;
			std::array<_FSAHandleResource, 0x3C0> m_handleTable;
		};

		_FSAHandleTable sFileHandleTable;
		_FSAHandleTable sDirHandleTable;

		FSA_RESULT __FSAOpenFile(FSAClient* client, const char* path, const char* accessModifierStr, sint32* fileHandle)
		{
			*fileHandle = FS_INVALID_HANDLE_VALUE;
			FSC_ACCESS_FLAG accessModifier = FSC_ACCESS_FLAG::NONE;
			bool truncateFile = false; // todo: Support for this
			bool isAppend = false;	   // todo: proper support for this (all write operations should move cursor to the end of the file?)
			if (strcmp(accessModifierStr, "r") == 0 || strcmp(accessModifierStr, "rb") == 0)
				accessModifier = FSC_ACCESS_FLAG::READ_PERMISSION;
			else if (strcmp(accessModifierStr, "r+") == 0)
			{
				// the cursor will be set to the beginning of the file
				// allows read and write access
				accessModifier = FSC_ACCESS_FLAG::READ_PERMISSION | FSC_ACCESS_FLAG::WRITE_PERMISSION; // read, write
			}
			else if (strcmp(accessModifierStr, "w") == 0)
			{
				accessModifier = FSC_ACCESS_FLAG::READ_PERMISSION | FSC_ACCESS_FLAG::WRITE_PERMISSION | FSC_ACCESS_FLAG::FILE_ALWAYS_CREATE; // create new file & write
				truncateFile = true;
			}
			else if (strcmp(accessModifierStr, "w+") == 0)
			{
				accessModifier = FSC_ACCESS_FLAG::READ_PERMISSION | FSC_ACCESS_FLAG::WRITE_PERMISSION | FSC_ACCESS_FLAG::FILE_ALWAYS_CREATE; // create new file & read & write
				truncateFile = true;
			}
			else if (strcmp(accessModifierStr, "wb") == 0) // used in Super Meat Boy
			{
				// b flag is allowed has no effect
				accessModifier = FSC_ACCESS_FLAG::READ_PERMISSION | FSC_ACCESS_FLAG::WRITE_PERMISSION | FSC_ACCESS_FLAG::FILE_ALWAYS_CREATE; // create new file & write
				truncateFile = true;
			}
			else if (strcmp(accessModifierStr, "a+") == 0)
			{
				accessModifier = FSC_ACCESS_FLAG::READ_PERMISSION | FSC_ACCESS_FLAG::WRITE_PERMISSION | FSC_ACCESS_FLAG::FILE_ALLOW_CREATE | FSC_ACCESS_FLAG::IS_APPEND;
				isAppend = true;
			}
			else if (strcmp(accessModifierStr, "a") == 0)
			{
				accessModifier = FSC_ACCESS_FLAG::WRITE_PERMISSION | FSC_ACCESS_FLAG::FILE_ALLOW_CREATE | FSC_ACCESS_FLAG::IS_APPEND;
				isAppend = true;
			}
			else
				cemu_assert_debug(false);

			accessModifier |= FSC_ACCESS_FLAG::OPEN_DIR | FSC_ACCESS_FLAG::OPEN_FILE;
			sint32 fscStatus;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			// PS5: a save file opened to be written, for the frontend (SaveWatch.h)
			const bool ps5Writes = HAS_FLAG(accessModifier, FSC_ACCESS_FLAG::WRITE_PERMISSION);
			const std::string ps5Path = __FSATranslatePath(client, path);
			const ps5::savewatch::Request ps5Request(ps5Writes && ps5::savewatch::IsSave(ps5Path));
#endif
			FSCVirtualFile* fscFile = __FSAOpenNode(client, path, accessModifier, fscStatus);
			if (!fscFile)
				return FSA_RESULT::NOT_FOUND;
			if (fscFile->fscGetType() != FSC_TYPE_FILE)
			{
				delete fscFile;
				return FSA_RESULT::NOT_FILE;
			}
			if (isAppend)
				fsc_setFileSeek(fscFile, fsc_getFileSize(fscFile));
			FSResHandle fsFileHandle;
			FSA_RESULT r = sFileHandleTable.AllocateHandle(fsFileHandle, fscFile);
			if (r != FSA_RESULT::OK)
			{
				cemuLog_log(LogType::Force, "Exceeded maximum number of FSA file handles");
				delete fscFile;
				return FSA_RESULT::MAX_FILES;
			}
			*fileHandle = fsFileHandle;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			sFileHandleTable.PS5SetOrigin(fsFileHandle, ps5Path, accessModifier);
			if (ps5Writes)
				ps5::savewatch::Opened(fscFile, ps5Path, HAS_FLAG(accessModifier, FSC_ACCESS_FLAG::FILE_ALWAYS_CREATE));
#endif
			cemuLog_log(LogType::CoreinitFile, "Open file {} (access: {} result: ok handle: 0x{})", path, accessModifierStr, (uint32)*fileHandle);
			return FSA_RESULT::OK;
		}

		FSA_RESULT __FSAOpenDirectory(FSAClient* client, std::string_view path, sint32* dirHandle)
		{
			*dirHandle = FS_INVALID_HANDLE_VALUE;
			sint32 fscStatus;
			FSCVirtualFile* fscFile = __FSAOpenNode(client, path, FSC_ACCESS_FLAG::OPEN_DIR | FSC_ACCESS_FLAG::OPEN_FILE, fscStatus);
			if (!fscFile)
				return FSA_RESULT::NOT_FOUND;
			if (fscFile->fscGetType() != FSC_TYPE_DIRECTORY)
			{
				delete fscFile;
				return FSA_RESULT::NOT_DIR;
			}
			FSResHandle fsDirHandle;
			FSA_RESULT r = sDirHandleTable.AllocateHandle(fsDirHandle, fscFile);
			if (r != FSA_RESULT::OK)
			{
				delete fscFile;
				return FSA_RESULT::MAX_DIRS;
			}
			*dirHandle = fsDirHandle;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			sDirHandleTable.PS5SetOrigin(fsDirHandle, __FSATranslatePath(client, path), FSC_ACCESS_FLAG::OPEN_DIR | FSC_ACCESS_FLAG::OPEN_FILE);
#endif
			cemuLog_log(LogType::CoreinitFile, "Open directory {} (result: ok handle: 0x{})", path, (uint32)*dirHandle);
			return FSA_RESULT::OK;
		}

		FSA_RESULT __FSACloseFile(uint32 fileHandle)
		{
			uint8 handleType = 0;
			FSCVirtualFile* fscFile = sFileHandleTable.GetByHandle(fileHandle);
			if (!fscFile)
			{
				cemuLog_logDebug(LogType::Force, "__FSACloseFile(): Invalid handle (0x{:08x})", fileHandle);
				return FSA_RESULT::INVALID_FILE_HANDLE;
			}
			// unregister file
			sFileHandleTable.ReleaseHandle(fileHandle); // todo - use the error code of this
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			const ps5::savewatch::Request ps5Request(ps5::savewatch::Watched(fscFile)); // PS5: the game saves
#endif
			fsc_close(fscFile);
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			ps5::savewatch::Closed(fscFile);
#endif
			return FSA_RESULT::OK;
		}

		FSA_RESULT FSAProcessCmd_remove(FSAClient* client, FSAShimBuffer* shimBuffer)
		{
			std::string path = __FSATranslatePath(client, (char*)shimBuffer->request.cmdRemove.path);
			sint32 fscStatus = FSC_STATUS_FILE_NOT_FOUND;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			const ps5::savewatch::Request ps5Request(ps5::savewatch::IsSave(path)); // PS5: the game saves
#endif
			fsc_remove(path.c_str(), &fscStatus);
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			ps5::savewatch::Changed(path);
#endif
			return FSA_convertFSCtoFSAStatus(fscStatus);
		}

		FSA_RESULT FSAProcessCmd_makeDir(FSAClient* client, FSAShimBuffer* shimBuffer)
		{
			std::string path = __FSATranslatePath(client, (char*)shimBuffer->request.cmdMakeDir.path);
			sint32 fscStatus = FSC_STATUS_FILE_NOT_FOUND;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			const ps5::savewatch::Request ps5Request(ps5::savewatch::IsSave(path)); // PS5: the game saves
#endif
			fsc_createDir(path.c_str(), &fscStatus);
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			if (fscStatus == FSC_STATUS_OK)
				ps5::savewatch::Changed(path);
#endif
			return FSA_convertFSCtoFSAStatus(fscStatus);
		}

		FSA_RESULT FSAProcessCmd_rename(FSAClient* client, FSAShimBuffer* shimBuffer)
		{
			std::string srcPath = __FSATranslatePath(client, (char*)shimBuffer->request.cmdRename.srcPath);
			std::string dstPath = __FSATranslatePath(client, (char*)shimBuffer->request.cmdRename.dstPath);
			sint32 fscStatus = FSC_STATUS_FILE_NOT_FOUND;
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			const ps5::savewatch::Request ps5Request(ps5::savewatch::IsSave(srcPath) || ps5::savewatch::IsSave(dstPath)); // PS5: the game saves
#endif
			fsc_rename(srcPath.c_str(), dstPath.c_str(), &fscStatus);
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			ps5::savewatch::Changed(srcPath);
			ps5::savewatch::Changed(dstPath);
#endif
			return FSA_convertFSCtoFSAStatus(fscStatus);
		}

		bool __FSA_GetStatFromFSCFile(FSCVirtualFile* fscFile, FSStat_t* fsStatOut)
		{
			memset(fsStatOut, 0x00, sizeof(FSStat_t));
			FSFlag statFlag = FSFlag::NONE;
			if (fsc_isDirectory(fscFile))
			{
				// note: Only quota (save) directories have the size field set. For other directories it's zero.
				// Hyrule Warriors relies on the size field being zero for /vol/content/data/. Otherwise it will try to read it like a file and get stuck in an endless loop.
				// Art Academy reads the size for save directories
				statFlag |= FSFlag::IS_DIR;
				fsStatOut->size = 0;
			}
			else if (fsc_isFile(fscFile))
			{
				fsStatOut->size = fsc_getFileSize(fscFile);
                statFlag |= FSFlag::IS_FILE;
			}
			else
			{
				cemu_assert_suspicious();
			}
			fsStatOut->permissions = 0x777; // format matches unix (fstat) permissions?
			fsStatOut->flag = statFlag;
			return true;
		}

		FSA_RESULT __FSA_GetFileStat(FSAClient* client, const char* path, FSStat_t* fsStatOut)
		{
			sint32 fscStatus;
			FSCVirtualFile* fscFile = __FSAOpenNode(client, path, FSC_ACCESS_FLAG::OPEN_FILE | FSC_ACCESS_FLAG::OPEN_DIR, fscStatus);
			if (!fscFile)
				return FSA_convertFSCtoFSAStatus(fscStatus);
			__FSA_GetStatFromFSCFile(fscFile, fsStatOut);
			delete fscFile;
			return FSA_RESULT::OK;
		}

		FSA_RESULT FSAProcessCmd_queryInfo(FSAClient* client, FSAShimBuffer* shimBuffer)
		{
			char* path = (char*)shimBuffer->request.cmdQueryInfo.query;
			uint32 queryType = shimBuffer->request.cmdQueryInfo.queryType;
			// handle query
			sint32 fscStatus = FSC_STATUS_OK;
			if (queryType == FSA_QUERY_TYPE_STAT)
			{
				FSStat_t* fsStat = &shimBuffer->response.cmdQueryInfo.queryStat.stat;
				FSA_RESULT fsaStatus = __FSA_GetFileStat(client, path, fsStat);
				return fsaStatus;
			}
			else if (queryType == FSA_QUERY_TYPE_FREESPACE)
			{
				sint32 fscStatus;
				FSCVirtualFile* fscFile = __FSAOpenNode(client, path, FSC_ACCESS_FLAG::OPEN_FILE | FSC_ACCESS_FLAG::OPEN_DIR, fscStatus);
				if (!fscFile)
					return FSA_convertFSCtoFSAStatus(fscStatus);
				betype<uint64>* fsStatSize = &shimBuffer->response.cmdQueryInfo.queryFreeSpace.freespace;
				*fsStatSize = 30ull * 1024 * 1024 * 1024; // placeholder value. How is this determined?
				delete fscFile;
				return FSA_RESULT::OK;
			}
			else if (queryType == FSA_QUERY_TYPE_DEVICE_INFO)
			{
				FSADeviceInfo_t* deviceInfo = &shimBuffer->response.cmdQueryInfo.queryDeviceInfo.info;
				// always report hardcoded values for now.
				deviceInfo->deviceSectorSize = 512;
				deviceInfo->deviceSizeInSectors = (32ull * 1024 * 1024 * 1024) / deviceInfo->deviceSectorSize;
				cemu_assert_suspicious();
				return FSA_RESULT::OK;
			}
			else
				cemu_assert_unimplemented();
			return FSA_convertFSCtoFSAStatus(fscStatus);
		}

		FSA_RESULT FSAProcessCmd_getStatFile(FSAClient* client, FSAShimBuffer* shimBuffer)
		{
			FSFileHandle2 fileHandle = shimBuffer->request.cmdGetStatFile.fileHandle;
			FSStat_t* statOut = &shimBuffer->response.cmdStatFile.statOut;
			FSCVirtualFile* fscFile = sFileHandleTable.GetByHandle(fileHandle);
			if (!fscFile)
				return FSA_RESULT::NOT_FOUND;
			cemu_assert_debug(fsc_isFile(fscFile));
			__FSA_GetStatFromFSCFile(fscFile, statOut);
			return FSA_RESULT::OK;
		}

		FSA_RESULT FSAProcessCmd_read(FSAClient* client, FSAShimBuffer* shimBuffer, MEMPTR<void> destPtr, uint32be transferSize)
		{
			uint32 transferElementSize = shimBuffer->request.cmdReadFile.size;
			uint32 filePos = shimBuffer->request.cmdReadFile.filePos;
			uint32 fileHandle = shimBuffer->request.cmdReadFile.fileHandle;
			uint32 flags = shimBuffer->request.cmdReadFile.flag;

			FSCVirtualFile* fscFile = sFileHandleTable.GetByHandle(fileHandle);
			if (!fscFile)
				return FSA_RESULT::INVALID_FILE_HANDLE;

			uint32 bytesToRead = transferSize;
			cemu_assert((uint64)destPtr.GetMPTR() + bytesToRead <= 0x100000000ULL);
			// update file position if flag is set
			if ((flags & FSA_CMD_FLAG_SET_POS) != 0)
				fsc_setFileSeek(fscFile, filePos);
			// todo: File permissions
			uint32 bytesSuccessfullyRead = fsc_readFile(fscFile, destPtr, bytesToRead);
			if (transferElementSize == 0)
				return FSA_RESULT::OK;

			LatteBufferCache_notifyDCFlush(destPtr.GetMPTR(), bytesToRead);

			return (FSA_RESULT)(bytesSuccessfullyRead / transferElementSize); // return number of elements read
		}

		FSA_RESULT FSAProcessCmd_write(FSAClient* client, FSAShimBuffer* shimBuffer, MEMPTR<void> destPtr, uint32be transferSize)
		{
			uint32 transferElementSize = shimBuffer->request.cmdWriteFile.size;
			uint32 filePos = shimBuffer->request.cmdWriteFile.filePos;
			uint32 fileHandle = shimBuffer->request.cmdWriteFile.fileHandle;
			uint32 flags = shimBuffer->request.cmdWriteFile.flag;

			FSCVirtualFile* fscFile = sFileHandleTable.GetByHandle(fileHandle);
			if (!fscFile)
				return FSA_RESULT::INVALID_FILE_HANDLE;
			cemu_assert_debug((transferSize % transferElementSize) == 0);
			uint32 bytesToWrite = transferSize;
			// check for write permission (should this happen before or after setting file position?)
			if (!fsc_isWritable(fscFile))
			{
				cemu_assert_debug(false);
				return FSA_RESULT::PERMISSION_ERROR;
			}
			// update file position if flag is set
			if ((flags & FSA_CMD_FLAG_SET_POS) != 0)
				fsc_setFileSeek(fscFile, filePos);
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			const bool ps5Save = ps5::savewatch::Watched(fscFile);
			const ps5::savewatch::Request ps5Request(ps5Save); // PS5: the game saves
#endif
			uint32 bytesSuccessfullyWritten = fsc_writeFile(fscFile, destPtr, bytesToWrite);
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			if (ps5Save)
			{
				fscFile->fscFlush(); // the console closing the app loses none of it
				ps5::savewatch::Wrote(fscFile);
			}
#endif
			debug_printf("FSAProcessCmd_write(): Writing 0x%08x bytes (bytes actually written: 0x%08x)\n", bytesToWrite, bytesSuccessfullyWritten);
			return (FSA_RESULT)(bytesSuccessfullyWritten / transferElementSize); // return number of elements read
		}

		FSA_RESULT FSAProcessCmd_setPos(FSAClient* client, FSAShimBuffer* shimBuffer)
		{
			uint32 fileHandle = shimBuffer->request.cmdSetPosFile.fileHandle;
			uint32 filePos = shimBuffer->request.cmdSetPosFile.filePos;
			FSCVirtualFile* fscFile = sFileHandleTable.GetByHandle(fileHandle);
			if (!fscFile)
				return FSA_RESULT::INVALID_FILE_HANDLE;
			fsc_setFileSeek(fscFile, filePos);
			return FSA_RESULT::OK;
		}

		FSA_RESULT FSAProcessCmd_getPos(FSAClient* client, FSAShimBuffer* shimBuffer)
		{
			uint32 fileHandle = shimBuffer->request.cmdGetPosFile.fileHandle;
			FSCVirtualFile* fscFile = sFileHandleTable.GetByHandle(fileHandle);
			if (!fscFile)
				return FSA_RESULT::INVALID_FILE_HANDLE;
			uint32 filePos = fsc_getFileSeek(fscFile);
			shimBuffer->response.cmdGetPosFile.filePos = filePos;
			return FSA_RESULT::OK;
		}

		FSA_RESULT FSAProcessCmd_openFile(FSAClient* client, FSAShimBuffer* shimBuffer)
		{
			sint32 fileHandle = 0;
			FSA_RESULT fsaResult = __FSAOpenFile(client, (char*)shimBuffer->request.cmdOpenFile.path, (char*)shimBuffer->request.cmdOpenFile.mode, &fileHandle);
			shimBuffer->response.cmdOpenFile.fileHandleOutput = fileHandle;
			return fsaResult;
		}

		FSA_RESULT FSAProcessCmd_closeFile(FSAClient* client, FSAShimBuffer* shimBuffer)
		{
			return __FSACloseFile(shimBuffer->request.cmdCloseFile.fileHandle);
		}

		FSA_RESULT FSAProcessCmd_openDir(FSAClient* client, FSAShimBuffer* shimBuffer)
		{
			sint32 dirHandle = 0;
			FSA_RESULT fsaResult = __FSAOpenDirectory(client, (const char*)shimBuffer->request.cmdOpenFile.path, &dirHandle);
			shimBuffer->response.cmdOpenDir.dirHandleOutput = dirHandle;
			return fsaResult;
		}

		FSA_RESULT FSAProcessCmd_readDir(FSAClient* client, FSAShimBuffer* shimBuffer)
		{
			FSCVirtualFile* fscFile = sDirHandleTable.GetByHandle((sint32)shimBuffer->request.cmdReadDir.dirHandle);
			if (!fscFile)
				return FSA_RESULT::INVALID_DIR_HANDLE;
			FSDirEntry_t* dirEntryOut = &shimBuffer->response.cmdReadDir.dirEntry;
			FSCDirEntry fscDirEntry;
			if (fsc_nextDir(fscFile, &fscDirEntry) == false)
				return FSA_RESULT::END_OF_DIRECTORY;
			strcpy(dirEntryOut->name, fscDirEntry.path);
			FSFlag statFlag = FSFlag::NONE;
			dirEntryOut->stat.size = 0;
			if (fscDirEntry.isDirectory)
			{
				statFlag |= FSFlag::IS_DIR;
			}
			else if (fscDirEntry.isFile)
			{
				statFlag |= FSFlag::IS_FILE;
				dirEntryOut->stat.size = fscDirEntry.fileSize;
			}
			dirEntryOut->stat.flag = statFlag;
			dirEntryOut->stat.permissions = 0x777;
			return FSA_RESULT::OK;
		}

		FSA_RESULT FSAProcessCmd_closeDir(FSAClient* client, FSAShimBuffer* shimBuffer)
		{
			FSCVirtualFile* fscFile = sDirHandleTable.GetByHandle((sint32)shimBuffer->request.cmdReadDir.dirHandle);
			if (!fscFile)
			{
				cemuLog_logDebug(LogType::Force, "CloseDir: Invalid handle (0x{:08x})", (sint32)shimBuffer->request.cmdReadDir.dirHandle);
				return FSA_RESULT::INVALID_DIR_HANDLE;
			}
			sDirHandleTable.ReleaseHandle(shimBuffer->request.cmdReadDir.dirHandle);
			fsc_close(fscFile);
			return FSA_RESULT::OK;
		}

		FSA_RESULT FSAProcessCmd_flushQuota(FSAClient* client, FSAShimBuffer* shimBuffer)
		{
			return FSA_RESULT::OK;
		}

		FSA_RESULT FSAProcessCmd_rewindDir(FSAClient* client, FSAShimBuffer* shimBuffer)
		{
			FSCVirtualFile* fscFile = sDirHandleTable.GetByHandle((sint32)shimBuffer->request.cmdRewindDir.dirHandle);
			if (!fscFile)
			{
				cemuLog_logDebug(LogType::Force, "RewindDir: Invalid handle (0x{:08x})", (sint32)shimBuffer->request.cmdRewindDir.dirHandle);
				return FSA_RESULT::INVALID_DIR_HANDLE;
			}
			if (!fscFile->fscRewindDir())
				return FSA_RESULT::FATAL_ERROR;

			return FSA_RESULT::OK;
		}

		FSA_RESULT FSAProcessCmd_flushFile(FSAClient* client, FSAShimBuffer* shimBuffer)
		{
			return FSA_RESULT::OK;
		}

		FSA_RESULT FSAProcessCmd_appendFile(FSAClient* client, FSAShimBuffer* shimBuffer)
		{
			FSCVirtualFile* fscFile = sFileHandleTable.GetByHandle(shimBuffer->request.cmdAppendFile.fileHandle);
			if (!fscFile)
				return FSA_RESULT::INVALID_FILE_HANDLE;
#ifdef CEMU_DEBUG_ASSERT
			cemuLog_log(LogType::Force, "FSAProcessCmd_appendFile(): size 0x{:08x} count 0x{:08x} (todo)\n", shimBuffer->request.cmdAppendFile.size, shimBuffer->request.cmdAppendFile.count);
#endif
			return (FSA_RESULT)(shimBuffer->request.cmdAppendFile.count.value());
		}

		FSA_RESULT FSAProcessCmd_truncateFile(FSAClient* client, FSAShimBuffer* shimBuffer)
		{
			FSFileHandle2 fileHandle = shimBuffer->request.cmdTruncateFile.fileHandle;
			FSCVirtualFile* fscFile = sFileHandleTable.GetByHandle(fileHandle);
			if (!fscFile)
				return FSA_RESULT::INVALID_FILE_HANDLE;
			fsc_setFileLength(fscFile, fsc_getFileSeek(fscFile));
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			ps5::savewatch::Wrote(fscFile);
#endif
			return FSA_RESULT::OK;
		}

		FSA_RESULT FSAProcessCmd_isEof(FSAClient* client, FSAShimBuffer* shimBuffer)
		{
			uint32 fileHandle = shimBuffer->request.cmdIsEof.fileHandle;
			FSCVirtualFile* fscFile = sFileHandleTable.GetByHandle(fileHandle);
			if (!fscFile)
				return FSA_RESULT::INVALID_FILE_HANDLE;
			uint32 filePos = fsc_getFileSeek(fscFile);
			uint32 fileSize = fsc_getFileSize(fscFile);
			if (filePos >= fileSize)
				return FSA_RESULT::END_OF_FILE;
			return FSA_RESULT::OK;
		}

		FSA_RESULT FSAProcessCmd_getCwd(FSAClient* client, FSAShimBuffer* shimBuffer)
		{
			char* pathOutput = shimBuffer->response.cmdGetCWD.path;
			sint32 pathOutputMaxLen = sizeof(shimBuffer->response.cmdGetCWD.path);
			cemu_assert(pathOutputMaxLen > 0);
			sint32 fscStatus = FSC_STATUS_OK;
			strncpy(pathOutput, client->workingDirectory.data(), std::min(client->workingDirectory.size() + 1, (size_t)pathOutputMaxLen));
			pathOutput[pathOutputMaxLen - 1] = '\0';
			return FSA_convertFSCtoFSAStatus(fscStatus);
		}

		FSA_RESULT FSAProcessCmd_changeDir(FSAClient* client, FSAShimBuffer* shimBuffer)
		{
			const char* path = (const char*)shimBuffer->request.cmdChangeDir.path;
			shimBuffer->request.cmdChangeDir.path[sizeof(shimBuffer->request.cmdChangeDir.path) - 1] = '\0';
			sint32 fscStatus = FSC_STATUS_OK;
			client->workingDirectory.assign(__FSATranslatePath(client, path, true));
			return FSA_convertFSCtoFSAStatus(fscStatus);
		}

		void FSAHandleCommandIoctlv(FSAClient* client, IPCCommandBody* cmd, FSA_CMD_OPERATION_TYPE operationId, uint32 numIn, uint32 numOut, IPCIoctlVector* vec)
		{
			FSA_RESULT fsaResult = FSA_RESULT::FATAL_ERROR;

			switch (operationId)
			{
			case FSA_CMD_OPERATION_TYPE::READ:
			{
				fsaResult = FSAProcessCmd_read(client, (FSAShimBuffer*)vec[0].basePhys.GetPtr(), vec[1].basePhys, vec[1].size);
				break;
			}
			case FSA_CMD_OPERATION_TYPE::WRITE:
			{
				fsaResult = FSAProcessCmd_write(client, (FSAShimBuffer*)vec[0].basePhys.GetPtr(), vec[1].basePhys, vec[1].size);
				break;
			}
			case FSA_CMD_OPERATION_TYPE::CHANGEDIR:
			case FSA_CMD_OPERATION_TYPE::GETCWD:
			case FSA_CMD_OPERATION_TYPE::MAKEDIR:
			case FSA_CMD_OPERATION_TYPE::RENAME:
			case FSA_CMD_OPERATION_TYPE::OPENDIR:
			case FSA_CMD_OPERATION_TYPE::READDIR:
			case FSA_CMD_OPERATION_TYPE::CLOSEDIR:
			case FSA_CMD_OPERATION_TYPE::OPENFILE:
			case FSA_CMD_OPERATION_TYPE::REMOVE:
			case FSA_CMD_OPERATION_TYPE::GETPOS:
			case FSA_CMD_OPERATION_TYPE::SETPOS:
			case FSA_CMD_OPERATION_TYPE::ISEOF:
			case FSA_CMD_OPERATION_TYPE::GETSTATFILE:
			case FSA_CMD_OPERATION_TYPE::CLOSEFILE:
			case FSA_CMD_OPERATION_TYPE::QUERYINFO:
			case FSA_CMD_OPERATION_TYPE::APPENDFILE:
			case FSA_CMD_OPERATION_TYPE::TRUNCATEFILE:
			case FSA_CMD_OPERATION_TYPE::FLUSHQUOTA:
			{
				// These are IOCTL and no IOCTLV
				cemu_assert_error();
				break;
			}
			default:
			{
				cemu_assert_unimplemented();
				break;
			}
			}

			IOS_ResourceReply(cmd, (IOS_ERROR)fsaResult);
		}

		void FSAHandleCommandIoctl(FSAClient* client, IPCCommandBody* cmd, FSA_CMD_OPERATION_TYPE operationId, void* ptrIn, void* ptrOut)
		{
			FSAShimBuffer* shimBuffer = (FSAShimBuffer*)ptrIn;
			FSA_RESULT fsaResult = FSA_RESULT::FATAL_ERROR;

			switch (operationId)
			{
			case FSA_CMD_OPERATION_TYPE::REMOVE:
			{
				fsaResult = FSAProcessCmd_remove(client, shimBuffer);
				break;
			}
			case FSA_CMD_OPERATION_TYPE::CHANGEDIR:
			{
				fsaResult = FSAProcessCmd_changeDir(client, shimBuffer);
				break;
			}
			case FSA_CMD_OPERATION_TYPE::GETCWD:
			{
				fsaResult = FSAProcessCmd_getCwd(client, shimBuffer);
				break;
			}
			case FSA_CMD_OPERATION_TYPE::MAKEDIR:
			{
				fsaResult = FSAProcessCmd_makeDir(client, shimBuffer);
				break;
			}
			case FSA_CMD_OPERATION_TYPE::RENAME:
			{
				fsaResult = FSAProcessCmd_rename(client, shimBuffer);
				break;
			}
			case FSA_CMD_OPERATION_TYPE::OPENDIR:
			{
				fsaResult = FSAProcessCmd_openDir(client, shimBuffer);
				break;
			}
			case FSA_CMD_OPERATION_TYPE::READDIR:
			{
				fsaResult = FSAProcessCmd_readDir(client, shimBuffer);
				break;
			}
			case FSA_CMD_OPERATION_TYPE::CLOSEDIR:
			{
				fsaResult = FSAProcessCmd_closeDir(client, shimBuffer);
				break;
			}
			case FSA_CMD_OPERATION_TYPE::OPENFILE:
			{
				fsaResult = FSAProcessCmd_openFile(client, shimBuffer);
				break;
			}
			case FSA_CMD_OPERATION_TYPE::GETPOS:
			{
				fsaResult = FSAProcessCmd_getPos(client, shimBuffer);
				break;
			}
			case FSA_CMD_OPERATION_TYPE::SETPOS:
			{
				fsaResult = FSAProcessCmd_setPos(client, shimBuffer);
				break;
			}
			case FSA_CMD_OPERATION_TYPE::ISEOF:
			{
				fsaResult = FSAProcessCmd_isEof(client, shimBuffer);
				break;
			}
			case FSA_CMD_OPERATION_TYPE::GETSTATFILE:
			{
				fsaResult = FSAProcessCmd_getStatFile(client, shimBuffer);
				break;
			}
			case FSA_CMD_OPERATION_TYPE::CLOSEFILE:
			{
				fsaResult = FSAProcessCmd_closeFile(client, shimBuffer);
				break;
			}
			case FSA_CMD_OPERATION_TYPE::QUERYINFO:
			{
				fsaResult = FSAProcessCmd_queryInfo(client, shimBuffer);
				break;
			}
			case FSA_CMD_OPERATION_TYPE::APPENDFILE:
			{
				fsaResult = FSAProcessCmd_appendFile(client, shimBuffer);
				break;
			}
			case FSA_CMD_OPERATION_TYPE::TRUNCATEFILE:
			{
				fsaResult = FSAProcessCmd_truncateFile(client, shimBuffer);
				break;
			}
			case FSA_CMD_OPERATION_TYPE::FLUSHQUOTA:
			{
				fsaResult = FSAProcessCmd_flushQuota(client, shimBuffer);
				break;
			}
			case FSA_CMD_OPERATION_TYPE::REWINDDIR:
			{
				fsaResult = FSAProcessCmd_rewindDir(client, shimBuffer);
				break;
			}
			case FSA_CMD_OPERATION_TYPE::FLUSHFILE:
			{
				fsaResult = FSAProcessCmd_flushFile(client, shimBuffer);
				break;
			}
			case FSA_CMD_OPERATION_TYPE::READ:
			case FSA_CMD_OPERATION_TYPE::WRITE:
			{
				// These commands are IOCTLVs not IOCTL
				cemu_assert_error();
			}
			}
			IOS_ResourceReply(cmd, (IOS_ERROR)fsaResult);
		}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		constexpr IOSMessage kPS5TitleEnds = 1; // no command's address
		std::binary_semaphore s_ps5TitleEnded{0};
#endif

		void FSAIoThread()
		{
			SetThreadName("IOSU-FSA");
			IOSMessage msg;
			while (true)
			{
				IOS_ERROR r = IOS_ReceiveMessage(sFSAIoMsgQueue, &msg, 0);
				cemu_assert(!IOS_ResultIsError(r));
				if (msg == 0)
					return; // shutdown signaled
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
				if (msg == kPS5TitleEnds)
				{
					const uint32 files = sFileHandleTable.PS5CloseAll(), folders = sDirHandleTable.PS5CloseAll();
					if (files || folders)
						cemuLog_log(LogType::Force, "FSA: the title left {} files and {} folders open; closed", files, folders);
					s_ps5TitleEnded.release();
					continue;
				}
#endif
				IPCCommandBody* cmd = MEMPTR<IPCCommandBody>(msg).GetPtr();
				uint32 clientHandle = (uint32)cmd->devHandle;
				if (cmd->cmdId == IPCCommandId::IOS_OPEN)
				{
					sint32 clientIndex = 0;
					r = FSAAllocateClient(clientIndex);
					if (r != IOS_ERROR_OK)
					{
						IOS_ResourceReply(cmd, r);
						continue;
					}
					IOS_ResourceReply(cmd, (IOS_ERROR)clientIndex);
					continue;
				}
				else if (cmd->cmdId == IPCCommandId::IOS_CLOSE)
				{
					cemu_assert(clientHandle < sFSAClientArray.size());
					sFSAClientArray[clientHandle].ReleaseAndCleanup();
					IOS_ResourceReply(cmd, IOS_ERROR_OK);
					continue;
				}
				else if (cmd->cmdId == IPCCommandId::IOS_IOCTL)
				{
					cemu_assert(clientHandle < sFSAClientArray.size());
					cemu_assert(sFSAClientArray[clientHandle].isAllocated);
					FSAHandleCommandIoctl(sFSAClientArray.data() + clientHandle, cmd, (FSA_CMD_OPERATION_TYPE)cmd->args[0].value(), MEMPTR<void>(cmd->args[1]), MEMPTR<void>(cmd->args[3]));
				}
				else if (cmd->cmdId == IPCCommandId::IOS_IOCTLV)
				{
					cemu_assert(clientHandle < sFSAClientArray.size());
					cemu_assert(sFSAClientArray[clientHandle].isAllocated);
					FSA_CMD_OPERATION_TYPE requestId = (FSA_CMD_OPERATION_TYPE)cmd->args[0].value();
					uint32 numIn = cmd->args[1];
					uint32 numOut = cmd->args[2];
					IPCIoctlVector* vec = MEMPTR<IPCIoctlVector>{cmd->args[3]}.GetPtr();
					FSAHandleCommandIoctlv(sFSAClientArray.data() + clientHandle, cmd, requestId, numIn, numOut, vec);
				}
				else
				{
					cemuLog_log(LogType::Force, "/dev/fsa: Unsupported IPC cmdId");
					cemu_assert_suspicious();
					IOS_ResourceReply(cmd, IOS_ERROR_INVALID);
				}
			}
		}

		void Initialize()
		{
			s_fsaStaticData.Allocate();
			for (auto& it : sFSAClientArray)
				it.ReleaseAndCleanup();
			sFSAIoMsgQueue = (IOSMsgQueueId)IOS_CreateMessageQueue(_m_sFSAIoMsgQueueMsgBuffer.GetPtr(), _m_sFSAIoMsgQueueMsgBuffer.GetCount());
			IOS_ERROR r = IOS_RegisterResourceManager("/dev/fsa", sFSAIoMsgQueue);
			IOS_DeviceAssociateId("/dev/fsa", 11);
			cemu_assert(!IOS_ResultIsError(r));
			sFSAIoThread = std::thread(FSAIoThread);
		}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		// PS5: a save state: the title's connections and what it has open. No request is on its way while it is made or loaded,
		// so the service's thread waits for one. What a state brings is only opened here; PS5StateUse puts it in place or drops it.
		static std::vector<std::pair<uint32, std::string>> s_ps5NewClients;

		void PS5State(PS5StateStream& s)
		{
			s_ps5NewClients.clear();
			uint32 count = std::ranges::count_if(sFSAClientArray, [](const FSAClient& client) { return client.isAllocated; });
			s.Pod(count);
			for (uint32 index = 0; !s.Loading() && index < sFSAClientArray.size(); index++)
			{
				if (!sFSAClientArray[index].isAllocated)
					continue;
				uint32 number = index;
				s.Pod(number);
				s.String(sFSAClientArray[index].workingDirectory);
			}
			for (uint32 i = 0; s.Loading() && i < count && s.Why().empty(); i++)
			{
				auto& [number, folder] = s_ps5NewClients.emplace_back();
				s.Pod(number);
				s.String(folder);
				if (number >= sFSAClientArray.size())
					s.Fail("a number in it is too high");
			}
			sFileHandleTable.PS5State(s);
			sDirHandleTable.PS5State(s);
		}

		void PS5StateUse(bool use)
		{
			sFileHandleTable.PS5Use(use);
			sDirHandleTable.PS5Use(use);
			if (use)
			{
				for (FSAClient& client : sFSAClientArray)
					client.ReleaseAndCleanup();
				for (const auto& [number, folder] : s_ps5NewClients)
				{
					sFSAClientArray[number].AllocateAndInitialize();
					sFSAClientArray[number].workingDirectory = folder;
				}
			}
			s_ps5NewClients.clear();
		}

		// PS5: after the title's last request (its threads are gone, its memory still there): what it left open is closed, so
		// nothing written stays in a buffer and the next title has every handle.
		void PS5TitleEnds()
		{
			if (IOS_SendMessage(sFSAIoMsgQueue, kPS5TitleEnds, 0) == IOS_ERROR_OK)
				s_ps5TitleEnded.acquire();
		}
#endif

		void Shutdown()
		{
			IOS_SendMessage(sFSAIoMsgQueue, 0, 0);
			sFSAIoThread.join();
			IOS_DestroyMessageQueue(sFSAIoMsgQueue);
			s_fsaStaticData.Deallocate();
		}
	} // namespace fsa
} // namespace iosu
