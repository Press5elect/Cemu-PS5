#include "Cafe/HW/Latte/Core/Latte.h"
#include "Cafe/HW/Latte/Core/LattePerformanceMonitor.h"
#include "Cafe/HW/Latte/Renderer/Renderer.h"
#include "Cafe/HW/Latte/Core/LatteTexture.h"
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
#include "platform/ps5/diag/PerfStats.h"
#endif

#define LOG_READBACK_TIME

struct LatteTextureReadbackQueueEntry
{
	HRTick initiateTime;
	uint32 lastUpdateDrawcallIndex;
	LatteTextureView* textureView;
};

std::vector<LatteTextureReadbackQueueEntry> sTextureScheduledReadbacks; // readbacks that have been queued but the actual transfer has not yet been started
std::queue<LatteTextureReadbackInfo*> sTextureActiveReadbackQueue; // readbacks in flight

void LatteTextureReadback_StartTransfer(LatteTextureView* textureView)
{
	cemuLog_log(LogType::TextureReadback, "[TextureReadback-Start] PhysAddr {:08x} Res {}x{} Fmt {} Slice {} Mip {}", textureView->baseTexture->physAddress, textureView->baseTexture->width, textureView->baseTexture->height, textureView->baseTexture->format, textureView->firstSlice, textureView->firstMip);
	HRTick currentTick = HighResolutionTimer().now().getTick();
	// create info entry and store in ordered linked list
	LatteTextureReadbackInfo* readbackInfo = g_renderer->texture_createReadback(textureView);
	if (!readbackInfo)
		return;
	sTextureActiveReadbackQueue.push(readbackInfo);
	readbackInfo->StartTransfer();
	readbackInfo->transferStartTime = currentTick;
}

/*
 * Checks for queued transfers and starts them if at least five drawcalls have passed since the last write
 * Called after a draw sequence is completed
 * Returns true if at least one transfer was started
 */
bool LatteTextureReadback_Update(bool forceStart)
{
	bool hasStartedTransfer = false;
	for (size_t i = 0; i < sTextureScheduledReadbacks.size(); i++)
	{
		LatteTextureReadbackQueueEntry& entry = sTextureScheduledReadbacks[i];
		uint32 numElapsedDrawcalls = LatteGPUState.drawCallCounter - entry.lastUpdateDrawcallIndex;
		if (forceStart || numElapsedDrawcalls >= 5)
		{
#ifdef LOG_READBACK_TIME
			double elapsedSecondsSinceInitiate = HighResolutionTimer::getTimeDiff(entry.initiateTime, HighResolutionTimer().now().getTick());
			cemuLog_log(LogType::TextureReadback, "[TextureReadback-Update] Starting transfer for {:08x} after {} elapsed drawcalls. Time since initiate: {:.4} Force-start: {}", entry.textureView->baseTexture->physAddress, numElapsedDrawcalls, elapsedSecondsSinceInitiate, forceStart?"yes":"no");
#endif
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			if (ps5::perf::s_timeline) // PS5: the boot log's "[gpu] one picture's"
				ps5::perf::s_timeline->ReadBack(entry.textureView->baseTexture->width, entry.textureView->baseTexture->height, (uint32)entry.textureView->baseTexture->format, numElapsedDrawcalls);
#endif
			LatteTextureReadback_StartTransfer(entry.textureView);
			// remove element
			vectorRemoveByIndex(sTextureScheduledReadbacks, i);
			i--;
			hasStartedTransfer = true;
		}
	}
	return hasStartedTransfer;
}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: before a draw into `targets`: starts the transfers of textures the game has left, that is, which the draw does
// not draw into. Cemu starts them five draws later, and the game, which waits for them in GX2DrawDone, waits for those
// draws too: whole-screen ones in 4K. A texture the game comes back to within the same few draws is left to Cemu's rule
// from then on. Returns true if at least one transfer was started
bool LatteTextureReadback_ps5StartLeft(const LatteTextureView* const* targets, sint32 targetCount)
{
	bool hasStartedTransfer = false;
	for (size_t i = 0; i < sTextureScheduledReadbacks.size(); i++)
	{
		const LatteTextureReadbackQueueEntry entry = sTextureScheduledReadbacks[i];
		LatteTexture* const texture = entry.textureView->baseTexture;
		if (texture->ps5ReadbackTooEarly || std::any_of(targets, targets + targetCount, [&](const LatteTextureView* view) { return view->baseTexture == texture; }))
			continue;
		if (ps5::perf::s_timeline)
			ps5::perf::s_timeline->ReadBack(texture->width, texture->height, (uint32)texture->format, LatteGPUState.drawCallCounter - entry.lastUpdateDrawcallIndex);
		texture->ps5ReadbackStartedAt = LatteGPUState.drawCallCounter;
		LatteTextureReadback_StartTransfer(entry.textureView);
		vectorRemoveByIndex(sTextureScheduledReadbacks, i);
		i--;
		hasStartedTransfer = true;
	}
	return hasStartedTransfer;
}
#endif

/*
 * Called when a texture is deleted
 */
void LatteTextureReadback_NotifyTextureDeletion(LatteTexture* texture)
{
	// delete from queue
	for (size_t i = 0; i < sTextureScheduledReadbacks.size(); i++)
	{
		LatteTextureReadbackQueueEntry& entry = sTextureScheduledReadbacks[i];
		if (entry.textureView->baseTexture == texture)
		{
			vectorRemoveByIndex(sTextureScheduledReadbacks, i);
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
			i--; // PS5: every view of the texture: a second one queued was left pointing at freed memory
#else
			break;
#endif
		}
	}
}

#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
// PS5: the readbacks a game left queued or in flight, dropped as its GPU thread ends: their textures and
// their buffer go with its renderer, and the next game in this process must not wait for them or read
// them (as LatteQuery_ps5DropAll). Returns how many.
size_t LatteTextureReadback_ps5DropAll()
{
	const size_t dropped = sTextureScheduledReadbacks.size() + sTextureActiveReadbackQueue.size();
	sTextureScheduledReadbacks.clear();
	while (!sTextureActiveReadbackQueue.empty())
	{
		delete sTextureActiveReadbackQueue.front();
		sTextureActiveReadbackQueue.pop();
	}
	return dropped;
}
#endif

void LatteTextureReadback_Initate(LatteTextureView* textureView)
{
	// currently we don't support readback for resized textures
	if (textureView->baseTexture->overwriteInfo.hasResolutionOverwrite)
	{
		cemuLog_log(LogType::Force, "Texture readback is not supported for textures with modified resolution. Texture: {:08x} {}x{}", textureView->baseTexture->physAddress, textureView->baseTexture->width, textureView->baseTexture->height);
		return;
	}
	// check if texture isn't already queued for transfer
	for (size_t i = 0; i < sTextureScheduledReadbacks.size(); i++)
	{
		LatteTextureReadbackQueueEntry& entry = sTextureScheduledReadbacks[i];
		if (entry.textureView == textureView)
		{
			entry.lastUpdateDrawcallIndex = LatteGPUState.drawCallCounter;
			return;
		}
	}
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
	// PS5: drawn into again soon after it was read back (LatteTextureReadback_ps5StartLeft)
	if (LatteTexture* const texture = textureView->baseTexture; !texture->ps5ReadbackTooEarly && texture->ps5ReadbackStartedAt != 0 && LatteGPUState.drawCallCounter - texture->ps5ReadbackStartedAt < 10)
	{
		texture->ps5ReadbackTooEarly = true;
		cemuLog_log(LogType::Force, "Texture {:08x} {}x{} fmt {:04x} is drawn into again after it was read back: from now on it is read back five draws later", texture->physAddress, texture->width, texture->height, (uint32)texture->format);
	}
#endif
	// queue
	LatteTextureReadbackQueueEntry queueEntry;
	queueEntry.initiateTime = HighResolutionTimer().now().getTick();
	queueEntry.textureView = textureView;
	queueEntry.lastUpdateDrawcallIndex = LatteGPUState.drawCallCounter;
	sTextureScheduledReadbacks.emplace_back(queueEntry);
}

void LatteTextureReadback_UpdateFinishedTransfers(bool forceFinish)
{
	if (forceFinish)
	{
		// start any delayed transfers
		LatteTextureReadback_Update(true);
	}
	performanceMonitor.gpuTime_waitForAsync.beginMeasuring();
	while (!sTextureActiveReadbackQueue.empty())
	{
		LatteTextureReadbackInfo* readbackInfo = sTextureActiveReadbackQueue.front();
		if (forceFinish)
		{
			if (!readbackInfo->IsFinished())
			{
				readbackInfo->waitStartTime = HighResolutionTimer().now().getTick();
#ifdef LOG_READBACK_TIME
				if (cemuLog_isLoggingEnabled(LogType::TextureReadback))
				{
					double elapsedSecondsTransfer = HighResolutionTimer::getTimeDiff(readbackInfo->transferStartTime, HighResolutionTimer().now().getTick());
					cemuLog_log(LogType::TextureReadback, "[Texture-Readback] Force-finish: {:08x} Res {:}/{:} TM {:} FMT {:04x} Transfer time so far: {:.4}ms", readbackInfo->hostTextureCopy.physAddress, readbackInfo->hostTextureCopy.width, readbackInfo->hostTextureCopy.height, readbackInfo->hostTextureCopy.tileMode, (uint32)readbackInfo->hostTextureCopy.format, elapsedSecondsTransfer * 1000.0);
				}
#endif
				readbackInfo->forceFinish = true;
				readbackInfo->ForceFinish();
				// rerun logic since ->ForceFinish() can recurively call this function and thus modify the queue
				continue;
			}
		}
		else
		{
			if (!readbackInfo->IsFinished())
				break;
			readbackInfo->waitStartTime = HighResolutionTimer().now().getTick();
		}
		// performance testing
#ifdef LOG_READBACK_TIME
		if (cemuLog_isLoggingEnabled(LogType::TextureReadback))
		{
			HRTick currentTick = HighResolutionTimer().now().getTick();
			double elapsedSecondsTransfer = HighResolutionTimer::getTimeDiff(readbackInfo->transferStartTime, currentTick);
			double elapsedSecondsWaiting = HighResolutionTimer::getTimeDiff(readbackInfo->waitStartTime, currentTick);
			cemuLog_log(LogType::TextureReadback, "[Texture-Readback] {:08x} Res {}/{} TM {} FMT {:04x} ReadbackLatency: {:6.3}ms WaitTime: {:6.3}ms ForcedWait {}", readbackInfo->hostTextureCopy.physAddress, readbackInfo->hostTextureCopy.width, readbackInfo->hostTextureCopy.height, readbackInfo->hostTextureCopy.tileMode, (uint32)readbackInfo->hostTextureCopy.format, elapsedSecondsTransfer * 1000.0, elapsedSecondsWaiting * 1000.0, readbackInfo->forceFinish ? "yes" : "no");
		}
#endif
		uint8* pixelData = readbackInfo->GetData();
#if defined(__PROSPERO__) || defined(CEMU_GUEST_TEST_HOST)
		// PS5: the first readbacks' data in the boot log (its first 16 bytes and how many of its bytes are
		// not zero), to see whether what the CPU is given is what the GPU drew
		{
			static uint32 s_ps5ReadbacksLogged = 0;
			if (s_ps5ReadbacksLogged < 10)
			{
				++s_ps5ReadbacksLogged;
				const uint32 bytes = readbackInfo->PS5_ImageSize();
				std::string head;
				for (uint32 b = 0; b < std::min<uint32>(bytes, 16); ++b)
					head += fmt::format("{}{:02x}", b ? " " : "", pixelData ? pixelData[b] : 0);
				uint32 nonZero = 0;
				for (uint32 b = 0; pixelData && b < bytes; ++b)
					nonZero += pixelData[b] != 0;
				cemuLog_log(LogType::Force, "[copy] readback {} done: {:08x} {}x{} Wii U format {:#x} tile mode {} slice {} mip {}, {} bytes ({} not zero){}: {}",
					s_ps5ReadbacksLogged, readbackInfo->hostTextureCopy.physAddress, readbackInfo->hostTextureCopy.width, readbackInfo->hostTextureCopy.height,
					(uint32)readbackInfo->hostTextureCopy.format, (uint32)readbackInfo->hostTextureCopy.tileMode, readbackInfo->m_firstSlice,
					readbackInfo->m_firstMip, bytes, nonZero, readbackInfo->forceFinish ? ", waited for" : "", pixelData ? head : std::string("NO DATA"));
			}
		}
#endif
		LatteTextureLoader_writeReadbackTextureToMemory(&readbackInfo->hostTextureCopy, readbackInfo->m_firstSlice, readbackInfo->m_firstMip, pixelData, readbackInfo->m_rowPitch);
		readbackInfo->ReleaseData();
		// get the original texture if it still exists and invalidate the current data hash
		LatteTextureView* origTexView = LatteTextureViewLookupCache::lookupSlice(readbackInfo->hostTextureCopy.physAddress, readbackInfo->hostTextureCopy.width, readbackInfo->hostTextureCopy.height, readbackInfo->hostTextureCopy.pitch, 0, 0, readbackInfo->hostTextureCopy.format);
		if (origTexView)
			LatteTC_ResetTextureChangeTracker(origTexView->baseTexture, true);
		delete readbackInfo;
		// remove from queue
		cemu_assert_debug(!sTextureActiveReadbackQueue.empty());
		cemu_assert_debug(readbackInfo == sTextureActiveReadbackQueue.front());
		sTextureActiveReadbackQueue.pop();
	}
	performanceMonitor.gpuTime_waitForAsync.endMeasuring();
}

bool LatteTextureReadback_ReadbackToLinearBlocking(LatteTextureView* sourceView, uint8* dstPtr, uint32 dstWidth, uint32 dstHeight, uint32 dstPitch)
{
	LatteTextureReadbackInfo* info = g_renderer->texture_createReadback(sourceView);
	if (!info)
		return false;

	info->StartTransfer();
	info->ForceFinish();
	cemu_assert(info->IsFinished());

	uint8* data = info->GetData(); // returned pixel format should match Latte format
	uint32 bpp = Latte::GetFormatBits(sourceView->baseTexture->format) / 8;
	uint32 srcRowBytes = info->m_rowPitch;
	if (Latte::IsCompressedFormat(sourceView->baseTexture->format))
	{
		dstWidth = (dstWidth + 3) / 4;
		dstHeight = (dstHeight + 3) / 4;
	}
	uint32 dstRowBytes = dstWidth * bpp;
	if (dstHeight > 0 && dstRowBytes > 0)
	{
		cemu_assert(dstHeight <= 0x10000 && dstPitch <= 0x10000);
		MEMPTR<uint8>(dstPtr).AssertRange((uint64)(dstHeight - 1) * dstPitch * bpp, dstRowBytes);
	}
	for (uint32 y = 0; y < dstHeight; y++)
		memcpy(dstPtr + y * dstPitch * bpp, data + y * srcRowBytes, dstRowBytes);

	info->ReleaseData();
	delete info;
	return true;
}

uint32 LatteTextureReadbackInfo::GetReadbackRowPitch(LatteTextureView* textureView, uint32 rowAlignment)
{
	uint32 width = textureView->baseTexture->GetMipWidth(textureView->firstMip);
	if (Latte::IsCompressedFormat(textureView->format))
		width = (width + 3) / 4;
	uint32 rowPitch = width * (Latte::GetFormatBits(textureView->format) / 8);
	return (rowPitch + rowAlignment - 1) & ~(rowAlignment - 1);
}

uint32 LatteTextureReadbackInfo::GetReadbackImageSize(LatteTextureView* textureView, uint32 rowPitch)
{
	uint32 height = textureView->baseTexture->GetMipHeight(textureView->firstMip);
	if (Latte::IsCompressedFormat(textureView->format))
		height = (height + 3) / 4;
	return height * rowPitch;
}
