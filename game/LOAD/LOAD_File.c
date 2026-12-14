#include <common.h>

void LOAD_StringToUpper(char *path)
{
	for (u8 *letter = (u8 *)path; *letter != 0; letter++)
	{
		// if lowercase letter
		if ((u32)(*letter - 0x61) < 0x1a)
		{
			// uppercase
			*letter -= 0x20;
		}
	}
}

#ifdef CTR_NATIVE
#include <platform/native_cd.h>
#include <platform/native_log.h>
#include <stdlib.h>
static void LOAD_NativeReadFailure(int file, const char *reason)
{
	Platform_LogError("[load] file=%d cannot be loaded: %s; stopping before relocation\n", file, reason);
	Platform_LogFlush();
	Platform_Exit(EXIT_FAILURE);
}
#endif

int LOAD_InitCDvol(void)
{
#ifndef CTR_NATIVE
	if ((SPU_CURRENT_VOL_L == 0) && (SPU_CURRENT_VOL_R == 0))
	{
		SPU_MASTER_VOL_L = 0x3fff;
		SPU_MASTER_VOL_R = 0x3fff;
	}

	SPU_CD_VOL_L = 0x3fff;
	SPU_CD_VOL_R = 0x3fff;
	SPU_CTRL = 0xc001;

	CD_REG(0) = 2;
	CD_REG(2) = 0x80;
	CD_REG(3) = 0;
	CD_REG(0) = 3;
	CD_REG(1) = 0x80;
	CD_REG(2) = 0;
	CD_REG(3) = 0x20;
#else
	// NOTE(aalhendi): Retail CdInit calls this hook to reset SPU volume
	// state before howl_InitGlobals re-applies game defaults. Native has
	// no CdInit path (CDSYS_Init(0) skips it), so mirror the SPU CD
	// volume write through the native SPU API to keep parity with the
	// retail init ordering. Master volume defaults are already handled
	// by NativeAudio_SpuInit (0x3fff), matching retail's "only if zero"
	// guard.
	SpuSetCommonCDVolume(0x3fff, 0x3fff);
#endif

	return 0;
}

void LOAD_InitCD()
{
#ifdef CTR_NATIVE
	NativeCD_Init();
	CDSYS_Init(0);
	// NOTE(aalhendi): Retail chains LOAD_InitCD -> CDSYS_Init(1) -> CdInit
	// -> LOAD_InitCDvol. Native skips CdInit (no disc), so call the volume
	// hook explicitly to preserve the same init ordering.
	LOAD_InitCDvol();
	return;
#endif

	CDSYS_Init(1);
}

void *LOAD_ReadDirectory(char *filename)
{
	CdlFILE cdlFile;
	u8 buf[8];

	CDSYS_SetMode_StreamData();

	if (CdSearchFile(&cdlFile, filename) == NULL)
	{
		return NULL;
	}

	struct BigHeader *bh = MEMPACK_AllocMem(LOAD_BIGFILE_HEADER_ALLOC_BYTES, NULL /* filename */);

	// Search for file on disc
	// Set Cd laser to file position
	// Read the bigfile header
	// Wait for read to end
	CdControl(CdlSetloc, (u8 *)&cdlFile, buf);
	if (CdRead(LOAD_BIGFILE_HEADER_SECTORS, (u32 *)bh, CdlModeSpeed) == 0)
	{
		return NULL;
	}

	if (CdReadSync(0, 0) != 0)
	{
		return NULL;
	}

	// Save position
	bh->cdpos = CdPosToInt(&cdlFile.pos);

	// undo header allocation, only use "needed" size
	MEMPACK_ReallocMem(sizeof(struct BigHeader) + sizeof(struct BigEntry) * bh->numEntry);

	sdata->ptrBigfileCdPos_2 = bh;
	return bh;
}

void LOAD_DramFileCallback(struct LoadQueueSlot *lqs)
{
	char *fileBuf = lqs->ptrDestination;
	void (*callback)(struct LoadQueueSlot *) = lqs->callbackFuncPtr;

	if (fileBuf != NULL)
	{
		int ptrMapOffset = *(int *)&fileBuf[0];
		char *realFileBuf = &fileBuf[4];

		if (ptrMapOffset >= 0)
		{
			struct DramPointerMap *dpm = (struct DramPointerMap *)&realFileBuf[ptrMapOffset];

			LOAD_RunPtrMap(realFileBuf, (int *)DRAM_GETOFFSETS(dpm), dpm->numBytes >> 2);

#if defined(CTR_NATIVE)
			if ((lqs->flags & LT_MEMPACK) != 0)
#else
			if ((lqs->flags & LT_SETADDR) != 0)
#endif
			{
				MEMPACK_ReallocMem(ptrMapOffset + 4);
			}
		}
		else
		{
			lqs->flags |= LT_GETADDR;
		}

		lqs->ptrDestination = &fileBuf[4];
	}

#if defined(CTR_NATIVE)
	// NOTE(aalhendi): CTR_NATIVE keeps host callback pointers and queue sentinels.
	if ((callback != NULL) && (callback != LOAD_DramFileCallback) && (callback != (void (*)(struct LoadQueueSlot *))-1) &&
	    (callback != LOAD_QUEUE_CALLBACK_SET_POINTER))
#else
	if ((callback != NULL) && (((u32)(u32)callback & 0xff000000) == 0x80000000))
#endif
	{
		callback(lqs);
	}

	sdata->queueReady = 1;
}

void *LOAD_DramFile(void *bigfilePtr, int subfileIndex, void *ptrDestination, u32 *sizePtr, int callbackOrFlags)
{
	struct LoadQueueSlot lqs;
	void *loadedFile;

	if (callbackOrFlags == -1)
	{
		loadedFile = LOAD_ReadFile_ex(bigfilePtr, LT_GETADDR, subfileIndex, ptrDestination, sizePtr, NULL);

		lqs.ptrBigfileCdPos_UNUSED = bigfilePtr;
		lqs.flags = 0;
		lqs.type_UNUSED = LT_DRAM;
		lqs.subfileIndex = subfileIndex;
		lqs.ptrDestination = loadedFile;
		lqs.size_UNUSED = *sizePtr;
		lqs.callbackFuncPtr = NULL;

		LOAD_DramFileCallback(&lqs);

		return loadedFile;
	}

	if (callbackOrFlags == -2)
	{
		loadedFile = LOAD_ReadFile_ex(bigfilePtr, LT_GETADDR, subfileIndex, NULL, sizePtr, LOAD_DramFileCallback);
		data.currSlot.ptrDestination = loadedFile;
		*(void **)ptrDestination = loadedFile;
		return loadedFile;
	}

	return LOAD_ReadFile_ex(bigfilePtr, LT_GETADDR, subfileIndex, ptrDestination, sizePtr, LOAD_DramFileCallback);
}

void LOAD_VramFileCallback(struct LoadQueueSlot *lqs)
{
	int *vramBuf = lqs->ptrDestination;

	struct VramHeader *vh = (struct VramHeader *)vramBuf;

	// if just one TIM
	if ((vramBuf != NULL) && (vramBuf[0] != 0x20))
	{
		LoadImage(&vh->rect, VRAMHEADER_GETPIXLES(vh));
	}

	// if multiple TIMs are packed together
	if ((vramBuf != NULL) && (vramBuf[0] == 0x20))
	{
		int size;
		vramBuf++;

		size = vramBuf[0];
		vh = (struct VramHeader *)&vramBuf[1];

		while (size != 0)
		{
			LoadImage(&vh->rect, VRAMHEADER_GETPIXLES(vh));

			// goto next
			vramBuf = (int *)((u8 *)vh + (size & ~3));

			size = vramBuf[0];
			vh = (struct VramHeader *)&vramBuf[1];
		}
	}

	// LOAD_NextQueuedFile waits 3 vsync frames before releasing the queue.
	sdata->frameFinishedVRAM = sdata->gGT->frameTimer_VsyncCallback;
}

void *LOAD_VramFile(void *bigfilePtr, int subfileIndex, void *ptrDestination, u32 *sizePtr, int callbackOrFlags)
{
	struct LoadQueueSlot lqs;
	void *loadedFile;

	if (ptrDestination == NULL)
	{
		MEMPACK_PushState();
	}

	if (callbackOrFlags == -1)
	{
		loadedFile = LOAD_ReadFile_ex(bigfilePtr, LT_VRAM, subfileIndex, ptrDestination, sizePtr, NULL);

		lqs.ptrBigfileCdPos_UNUSED = bigfilePtr;
		lqs.flags = 0;
		lqs.type_UNUSED = LT_VRAM;
		lqs.subfileIndex = subfileIndex;
		lqs.ptrDestination = loadedFile;
		lqs.size_UNUSED = *sizePtr;
		lqs.callbackFuncPtr = NULL;

		LOAD_VramFileCallback(&lqs);

		VSync(2);
		sdata->frameFinishedVRAM = 0;

		if (ptrDestination == NULL)
		{
			MEMPACK_PopState();
		}

		return loadedFile;
	}

	if (callbackOrFlags == -2)
	{
		loadedFile = LOAD_ReadFile_ex(bigfilePtr, LT_VRAM, subfileIndex, NULL, sizePtr, LOAD_VramFileCallback);
		data.currSlot.ptrDestination = loadedFile;
		*(void **)ptrDestination = loadedFile;
		return loadedFile;
	}

	return LOAD_ReadFile_ex(bigfilePtr, LT_VRAM, subfileIndex, ptrDestination, sizePtr, LOAD_VramFileCallback);
}

void LOAD_ReadFileASyncCallback(u8 result, u8 *unk)
{
	(void)unk;
	CdReadCallback(0);
	result &= 0xff;

	struct LoadQueueSlot *lqs = &data.currSlot;

	if (result == CdlComplete)
	{
#if defined(CTR_NATIVE)
		if ((lqs->flags & LT_MEMPACK) != 0)
#else
		if ((lqs->flags & LT_SETADDR) != 0)
#endif
		{
			MEMPACK_ReallocMem(lqs->size_UNUSED);
		}

		if (sdata->callbackCdReadSuccess != NULL)
		{
			sdata->callbackCdReadSuccess(lqs);
		}
	}

	// CdlDiskError
	else
	{
#if defined(CTR_NATIVE)
		if ((lqs->flags & LT_MEMPACK) != 0)
#else
		if ((lqs->flags & LT_SETADDR) != 0)
#endif
		{
			// undo allocation, try again
			MEMPACK_PopState();
		}

		sdata->queueRetry = 1;
	}
}

void *LOAD_ReadFile_ex(struct BigHeader *bigfile, u32 loadType, int subfileIndex, void *ptrDst, u32 *sizePtr, void (*callback)(struct LoadQueueSlot *))
{
	int uVar5;
	CdlLOC cdLoc;
	u8 paramOutput[8];
	void *originalDst;
	int sectorSize;
	int sectorCount;
	int readComplete;
#if defined(CTR_NATIVE)
	int attempts = 0;
	struct Mempack *allocationPack = MEMPACK_ACTIVE;
	void *allocationStart = allocationPack->firstFreeByte;
	s32 previousSize = allocationPack->sizeOfPrevAllocation;
#endif

	(void)loadType;
	CDSYS_SetMode_StreamData();

#if defined(CTR_NATIVE)
	// NOTE(aalhendi): CTR_NATIVE preserves existing queues that pass 0 for the
	// default bigfile; retail callers are expected to pass the real pointer.
	if (bigfile == NULL)
	{
		bigfile = sdata->ptrBigfile1;
	}
	if (bigfile == NULL || sizePtr == NULL || subfileIndex < 0 || subfileIndex >= bigfile->numEntry)
		LOAD_NativeReadFailure(subfileIndex, "invalid directory entry");
#endif

	// get size and offset of subfile
	struct BigEntry *entry = BIG_GETENTRY(bigfile);
	int eSize = entry[subfileIndex].size;
	int eOffs = entry[subfileIndex].offset;
#if defined(CTR_NATIVE)
	if (eSize < 0 || eSize > 0x7fffffff - LOAD_CD_DATA_SECTOR_ROUND_MASK || eOffs < 0 ||
	    (u32)eOffs > 0xffffffu - ((u32)bigfile->cdpos & 0xffffffu))
		LOAD_NativeReadFailure(subfileIndex, "invalid file extent");
#endif

	*sizePtr = eSize;

	CdIntToPos(bigfile->cdpos + eOffs, &cdLoc);

	struct LoadQueueSlot *lqs = &data.currSlot;
	originalDst = ptrDst;
	sectorCount = (eSize + LOAD_CD_DATA_SECTOR_ROUND_MASK) >> LOAD_CD_DATA_SECTOR_SHIFT;
	readComplete = 1;

	// If no address given, then find one.
	if (ptrDst == NULL)
	{
#if defined(CTR_NATIVE)
		lqs->flags |= LT_MEMPACK;
#else
		lqs->flags |= LT_SETADDR;
#endif

		// allocate room for all sectors,
		// remove alignment before next Read
		sectorSize = sectorCount << LOAD_CD_DATA_SECTOR_SHIFT;
#if defined(CTR_NATIVE)
		if (sectorSize > MEMPACK_GetFreeBytes())
		{
			Platform_LogError("[load] file=%d allocation bytes=%d rounded=%d free=%d low=%08x high=%08x\n",
			                  subfileIndex, eSize, sectorSize, MEMPACK_GetFreeBytes(),
			                  (unsigned)(u32)allocationPack->firstFreeByte, (unsigned)(u32)allocationPack->lastFreeByte);
			LOAD_NativeReadFailure(subfileIndex, "insufficient allocator space");
		}
#endif
		ptrDst = (void *)MEMPACK_AllocMem(sectorSize, NULL); // "FILE"
		if (ptrDst == NULL)
		{
			return NULL;
		}
	}
	else
	{
#if defined(CTR_NATIVE)
		lqs->flags &= ~LT_MEMPACK;
#else
		lqs->flags &= ~LT_SETADDR;
#endif
	}

#if defined(CTR_NATIVE)
	// NOTE(aalhendi): native CD reads can call back before wrapper callers store
	// the returned pointer back into data.currSlot.
	lqs->ptrDestination = ptrDst;
	lqs->size_UNUSED = eSize;
#ifdef CTR_BEHOST
	Platform_Log("[behost] read file=%d dst=%08x..%08x pack=%d alloc=%d\n", subfileIndex, (unsigned)(u32)ptrDst, (unsigned)(u32)ptrDst + (unsigned)eSize, sdata->gGT ? sdata->gGT->activeMempackIndex : -1, originalDst == NULL);
#endif
#endif

	while (1)
	{
		uVar5 = CdControl(CdlSetloc, (u8 *)&cdLoc, &paramOutput[0]);

#if defined(CTR_NATIVE)
		/* The native read is synchronous. Delay callbacks until a complete
		 * attempt succeeds, keeping the same allocation through retries. */
		CdReadCallback(NULL);
		sdata->callbackCdReadSuccess = callback;
		if (uVar5 != 0) uVar5 = CdRead(sectorCount, ptrDst, CdlModeSpeed);
		readComplete = CdReadSync(0, NULL) == 0;
		if (uVar5 != 0 && readComplete)
		{
			/* Before relocation: an older image's few raw entries are fixed here. */
			Platform_FixLoadedFile(subfileIndex, ptrDst, eSize);
			if (callback != NULL) LOAD_ReadFileASyncCallback(CdlComplete, NULL);
			break;
		}
		if (++attempts >= 3)
		{
			if (originalDst == NULL)
			{
				allocationPack->firstFreeByte = allocationStart;
				allocationPack->sizeOfPrevAllocation = previousSize;
			}
			*sizePtr = 0;
			lqs->ptrDestination = NULL;
			Platform_LogError("[load] disc read failed file=%d sector=%d bytes=%d after %d attempts; stopping before relocation\n",
			                  subfileIndex, eOffs, eSize, attempts);
			Platform_LogFlush();
			/* No caller can safely resume a half-replaced level. The platform
			 * returns to the dashboard on Xbox; CRT exit would bugcheck it. */
			Platform_Exit(EXIT_FAILURE);
			return NULL;
		}
#else
		if (callback != NULL)
		{
			sdata->callbackCdReadSuccess = callback;
			CdReadCallback(LOAD_ReadFileASyncCallback);
		}
		else
		{
			sdata->callbackCdReadSuccess = NULL;
			CdReadCallback(NULL);
		}

		uVar5 &= CdRead(sectorCount, ptrDst, CdlModeSpeed);

		if (callback == NULL)
		{
			// Wait for all sectors to finish
			readComplete = CdReadSync(0, (u8 *)0x0) == 0;
		}

		// If either command failed, or sync read did not finish, retry.
		if ((uVar5 != 0) && (readComplete != 0))
		{
			break;
		}
#endif
	}

	if ((callback == NULL) && (originalDst == NULL))
	{
		MEMPACK_ReallocMem(*sizePtr);
	}

	return ptrDst;
}

// Used for XNF and only the XNF
void *LOAD_XnfFile(char *filename, void *ptrDestination, int *size)
{
	CdlFILE cdlFile;

	LOAD_StringToUpper(filename);
	CDSYS_SetMode_StreamData();

	if (CdSearchFile(&cdlFile, filename) == 0)
	{
		return ptrDestination;
	}

	*size = cdlFile.size;

	int allocated = ptrDestination == NULL;
	if (allocated)
	{
		// allocate room for all sectors,
		// remove alignment before next Read
		int sectorSize = (cdlFile.size + LOAD_CD_DATA_SECTOR_ROUND_MASK) & LOAD_CD_DATA_SECTOR_ALIGN_MASK;
		ptrDestination = MEMPACK_AllocMem(sectorSize, NULL /* fileName */);
		if (ptrDestination == NULL)
		{
			return NULL;
		}
	}

	u8 buf[8];
	CdControl(CdlSetloc, (u8 *)&cdlFile, buf);

	if (CdRead((cdlFile.size + LOAD_CD_DATA_SECTOR_ROUND_MASK) >> LOAD_CD_DATA_SECTOR_SHIFT, ptrDestination, CdlModeSpeed) == 0)
	{
		return 0;
	}

	if (CdReadSync(0, 0))
	{
		return 0;
	}

	if (allocated)
	{
		MEMPACK_ReallocMem(cdlFile.size);
	}

	return ptrDestination;
}

int LOAD_FindFile(char *filename, CdlFILE *cdlFile)
{
	if (filename == 0)
	{
		return 0;
	}
	if (cdlFile == 0)
	{
		return 0;
	}

	CDSYS_SetMode_StreamData();
	LOAD_StringToUpper(filename);

	return (CdSearchFile(cdlFile, filename) != 0);
}
