#include <common.h>

#if defined(CTR_NATIVE) && defined(CTR_INTERNAL)
#include <platform/native_checkpoint.h>
#endif

void LOAD_RunPtrMap(char *origin, int *patchArr, int numPtrs)
{
	int *ptrCurrOffset = patchArr;

	for (ptrCurrOffset = &patchArr[0]; ptrCurrOffset < &patchArr[numPtrs]; ptrCurrOffset++)
	{
		int offset = (*ptrCurrOffset >> 2) << 2;
		*(int *)&origin[offset] = *(int *)&origin[offset] + (int)origin;
#if defined(CTR_NATIVE) && defined(CTR_INTERNAL)
		NativeCheckpoint_RegisterPointerSlot(&origin[offset]);
#endif
	}
}

void LOAD_Robots2P(struct BigHeader *bigfile, int p1, int p2, void (*callback)(struct LoadQueueSlot *))
{
	int setIndex;
	u8 *robotSet;
	b32 boolFoundRepeat = false;

	// 8 sets, but only check 7 because the last is the Gem Cups pack (4 bosses).
	for (setIndex = 0; setIndex < LOAD_2P_AI_SET_COUNT; setIndex++)
	{
		robotSet = data.characterIDs_2P_AIs[setIndex];

		boolFoundRepeat = false;
		for (int racerIndex = 0; racerIndex < LOAD_2P_AI_SET_RACER_COUNT; racerIndex++)
		{
			if ((robotSet[racerIndex] == p1) || (robotSet[racerIndex] == p2))
			{
				boolFoundRepeat = true;
				break;
			}
		}

		if (!boolFoundRepeat)
		{
			break;
		}
	}

	if (setIndex >= LOAD_2P_AI_SET_COUNT)
	{
		return;
	}

	data.characterIDs[2] = robotSet[0];
	data.characterIDs[3] = robotSet[1];
	data.characterIDs[4] = robotSet[2];
	data.characterIDs[5] = robotSet[3];

	LOAD_AppendQueue(bigfile, LT_GETADDR, BI_2PARCADEPACK + setIndex, NULL, callback);
}

void LOAD_Robots1P(int characterID)
{
	int newCharacterID = 0;

	data.characterIDs[0] = characterID;

	for (int i = 1; i < LOAD_CHARACTER_ID_COUNT; i++, newCharacterID++)
	{
		if (newCharacterID == characterID)
		{
			newCharacterID++;
		}

		data.characterIDs[i] = newCharacterID;
	}
}

static void (*const LOAD_DriverMPK_SetPointer)(struct LoadQueueSlot *) = LOAD_QUEUE_CALLBACK_SET_POINTER;

/* CTR Unlimited fills driver model slots 3-6 too: the PS1 runs on over the podium model
 * words after data.driverModelExtras (cleared with them at stage 4); here they are apart. */
static DriverModelExtraSlot s_ctruDriverModelExtras[LOAD_CTRU_DRIVER_MODEL_EXTRA_COUNT - LOAD_DRIVER_MODEL_EXTRA_COUNT];

union DriverModelExtraSlot *LOAD_DriverModelExtraSlot(int i)
{
	return (i < LOAD_DRIVER_MODEL_EXTRA_COUNT) ? &data.driverModelExtras[i] : &s_ctruDriverModelExtras[i - LOAD_DRIVER_MODEL_EXTRA_COUNT];
}

int LOAD_DriverModelExtraCount(void)
{
	return g_ctrUnlimited ? LOAD_CTRU_DRIVER_MODEL_EXTRA_COUNT : LOAD_DRIVER_MODEL_EXTRA_COUNT;
}

/* CTR Unlimited (ModSDK highLOD_DriverMPK, the mod's 0x800322fc): the high-detail model of
 * each racer but the last, then the last racer's Time Trial pack (its high model and the
 * shared driver data). */
static void LOAD_CtruHighLodDriverMPK(struct BigHeader *bigfile, int numDrivers, void (*callback)(struct LoadQueueSlot *))
{
	int i;

	for (i = 0; i < numDrivers - 1; i++)
	{
		LOAD_AppendQueue(bigfile, LT_GETADDR, BI_RACERMODELHI + data.characterIDs[i], &LOAD_DriverModelExtraSlot(i)->fileBase, LOAD_DriverMPK_SetPointer);
	}

	LOAD_AppendQueue(bigfile, LT_GETADDR, BI_TIMETRIALPACK + data.characterIDs[i], NULL, callback);
}

/* LOAD_Robots2P's choice of AI set without queueing its pack: -1 if every set clashes. */
static int LOAD_Robots2P_ChooseSet(int p1, int p2)
{
	for (int setIndex = 0; setIndex < LOAD_2P_AI_SET_COUNT; setIndex++)
	{
		const u8 *robotSet = data.characterIDs_2P_AIs[setIndex];
		int racerIndex;

		for (racerIndex = 0; racerIndex < LOAD_2P_AI_SET_RACER_COUNT; racerIndex++)
		{
			if ((robotSet[racerIndex] == p1) || (robotSet[racerIndex] == p2))
			{
				break;
			}
		}

		if (racerIndex == LOAD_2P_AI_SET_RACER_COUNT)
		{
			data.characterIDs[2] = robotSet[0];
			data.characterIDs[3] = robotSet[1];
			data.characterIDs[4] = robotSet[2];
			data.characterIDs[5] = robotSet[3];
			return setIndex;
		}
	}

	return -1;
}

/* CTR Unlimited's rebuilt LOAD_DriverMPK (0x800323c8; ModSDK with USE_DRIVERLOD and
 * USE_OXIDE): every racer is drawn with its high-detail model. */
static int LOAD_CtruDriverMPK(struct BigHeader *bigfile, int levelLOD, void (*callback)(struct LoadQueueSlot *))
{
	struct GameTracker *gGT = sdata->gGT;
	u32 gameMode1 = gGT->gameMode1;

	if ((u32)(levelLOD - LOAD_LEVEL_LOD_3P) < LOAD_LEVEL_LOD_3P4P_COUNT)
	{
		LOAD_CtruHighLodDriverMPK(bigfile, levelLOD, callback);
		return sdata->ptrMPK;
	}

	if (gGT->levelID == MAIN_MENU_LEVEL)
	{
		/* Oxide's model for character select */
		LOAD_AppendQueue(bigfile, LT_GETADDR, BI_RACERMODELHI + NITROS_OXIDE, &data.driverModelExtras[0].fileBase, LOAD_DriverMPK_SetPointer);
	}
	else if (gGT->levelID == ADVENTURE_GARAGE)
	{
		/* Oxide's adventure pack is too big for the garage */
		data.characterIDs[0] = CRASH_BANDICOOT;
	}
	else if (((gameMode1 & (GAME_CUTSCENE | ADVENTURE_ARENA | MAIN_MENU)) == 0) && ((gGT->gameMode2 & CREDITS) == 0))
	{
		if ((gameMode1 & (ADVENTURE_BOSS | RELIC_RACE | TIME_TRIAL)) != 0)
		{
			LOAD_CtruHighLodDriverMPK(bigfile, 2, callback);
		}
		else if (((gameMode1 & ADVENTURE_CUP) != 0) && (gGT->cup.cupID == 4))
		{
			data.characterIDs[1] = RIPPER_ROO;
			data.characterIDs[2] = PAPU_PAPU;
			data.characterIDs[3] = KOMODO_JOE;
			data.characterIDs[4] = PINSTRIPE;
			LOAD_CtruHighLodDriverMPK(bigfile, 5, callback);
		}
		else if (levelLOD == LOAD_LEVEL_LOD_1P)
		{
			LOAD_Robots1P(data.characterIDs[0]);
			LOAD_CtruHighLodDriverMPK(bigfile, 8, callback);
		}
		else
		{
			LOAD_Robots2P_ChooseSet(data.characterIDs[0], data.characterIDs[1]);
			LOAD_CtruHighLodDriverMPK(bigfile, 6, callback);
		}

		return sdata->ptrMPK;
	}

	/* adventure pack when only the MPK's text is needed */
	LOAD_AppendQueue(bigfile, LT_GETADDR, BI_ADVENTUREPACK + data.characterIDs[0], NULL, callback);
	return sdata->ptrMPK;
}

int LOAD_DriverMPK(struct BigHeader *bigfile, int levelLOD, void (*callback)(struct LoadQueueSlot *))
{
	int i;
	int gameMode1;

	struct GameTracker *gGT = sdata->gGT;
	gameMode1 = gGT->gameMode1;

	int lastFileIndexMPK;

	if (g_ctrUnlimited)
	{
		return LOAD_CtruDriverMPK(bigfile, levelLOD, callback);
	}

	// 3P/4P
	if ((u32)(levelLOD - LOAD_LEVEL_LOD_3P) < LOAD_LEVEL_LOD_3P4P_COUNT)
	{
		for (i = 0; i < LOAD_DRIVER_MODEL_EXTRA_COUNT; i++)
		{
			// low lod CTR model
			LOAD_AppendQueue(bigfile, LT_GETADDR, BI_RACERMODELLOW + data.characterIDs[i], &data.driverModelExtras[i].fileBase, LOAD_DriverMPK_SetPointer);
		}

		// load 4P MPK of fourth player
		lastFileIndexMPK = BI_4PARCADEPACK + data.characterIDs[3];
	}

	else if (levelLOD == LOAD_LEVEL_LOD_1P)
	{
		if ((gameMode1 & (TIME_TRIAL | MAIN_MENU)) == TIME_TRIAL)
		{
			goto LoadHighAndPack;
		}

		if (
		    // adv/cutscene mpk when we just need text from MPK
		    ((gameMode1 & (GAME_CUTSCENE | ADVENTURE_ARENA)) != 0) ||

		    // credits
		    ((gGT->gameMode2 & CREDITS) != 0) ||

		    // adventure character select
		    (gGT->levelID == ADVENTURE_GARAGE))
		{
			lastFileIndexMPK = BI_ADVENTUREPACK + data.characterIDs[0];
			goto QueueLastPack;
		}

		if ((gameMode1 & ADVENTURE_BOSS) != 0)
		{
			goto LoadHighAndPack;
		}

		if (
		    // If you are in Adventure cup
		    ((gameMode1 & ADVENTURE_CUP) != 0) &&

		    // purple gem cup
		    (gGT->cup.cupID == 4))
		{
			// high lod model
			LOAD_AppendQueue(bigfile, LT_GETADDR, BI_RACERMODELHI + data.characterIDs[0], &data.driverModelExtras[0].fileBase, LOAD_DriverMPK_SetPointer);

			// pack of four AIs with bosses
			LOAD_AppendQueue(bigfile, LT_GETADDR, BI_2PARCADEPACK + LOAD_PURPLE_GEM_CUP_AI_SET_INDEX, NULL, callback);

			data.characterIDs[1] = RIPPER_ROO;
			data.characterIDs[2] = PAPU_PAPU;
			data.characterIDs[3] = KOMODO_JOE;
			data.characterIDs[4] = PINSTRIPE;

			return sdata->ptrMPK;
		}

		if ((gameMode1 & (TIME_TRIAL | MAIN_MENU)) != MAIN_MENU)
		{
			LOAD_Robots1P(data.characterIDs[0]);
		}

		// arcade mpk
		lastFileIndexMPK = BI_1PARCADEPACK + data.characterIDs[0];
	}

	else if ((levelLOD == LOAD_LEVEL_LOD_RELIC) || ((gameMode1 & TIME_TRIAL) != 0))
	{
	LoadHighAndPack:
		// Do NOT switch the order to optimize Relic,
		// if HI+IDs[1] and PACK+IDs[0] is loaded,
		// then mask-grab breaks for all characters
		// on Hot Air Skyway (except Crash Bandicoot)

		// Load Player 1 [0]
		LOAD_AppendQueue(bigfile, LT_GETADDR, BI_RACERMODELHI + data.characterIDs[0], &data.driverModelExtras[0].fileBase, LOAD_DriverMPK_SetPointer);

		// Load boss or ghost [1]
		lastFileIndexMPK = BI_TIMETRIALPACK + data.characterIDs[1];
	}

	// else if (levelLOD == LOAD_LEVEL_LOD_2P)
	else
	{
		// med models
		for (i = 0; i < LOAD_MED_LOD_DRIVER_MODEL_EXTRA_COUNT; i++)
		{
			// med lod CTR model
			LOAD_AppendQueue(bigfile, LT_GETADDR, BI_RACERMODELMED + data.characterIDs[i], &data.driverModelExtras[i].fileBase, LOAD_DriverMPK_SetPointer);
		}

		LOAD_Robots2P(bigfile, data.characterIDs[0], data.characterIDs[1], callback);
		return sdata->ptrMPK;
	}

QueueLastPack:
	LOAD_AppendQueue(bigfile, LT_GETADDR, lastFileIndexMPK, NULL, callback);
	return sdata->ptrMPK;
}

struct LngFile
{
	int numStrings;
	int offsetToPtrArr;
	char strings[1];
};

// param_1 - Pointer to "cd position of bigfile"
// param_2 - language index - 0 ja, 1 en, 2 en2, 3 fr, 4 de, 5 it, 6 es, 7 ne
void LOAD_LangFile(int bigfilePtr, int lang)
{
	struct LngFile *lngFile;
	u32 size;

	int i;
	int numStrings;
	char **strArray;


	if (sdata->lngFile == 0)
	{
		sdata->lngFile = MEMPACK_AllocMem(sdata->langBufferSize, NULL /* "lang buffer" */);
	}

	lngFile = sdata->lngFile;

	lngFile = LOAD_ReadFile_ex((struct BigHeader *)bigfilePtr, LT_SETADDR, BI_LANGUAGEFILE + lang, lngFile, &size, NULL);
	if (lngFile == NULL)
	{
		return;
	}

	numStrings = lngFile->numStrings;
	strArray = (char **)((u32)lngFile + lngFile->offsetToPtrArr);

	sdata->numLngStrings = numStrings;
	sdata->lngStrings = strArray;

	for (i = 0; i < numStrings; i++)
	{
		strArray[i] = (char *)((u32)strArray[i] + (u32)lngFile);
	}
}

int LOAD_GetBigfileIndex(u32 levelID, int lod, int fileIndexInGroup)
{
	if (g_ctrUnlimited)
	{
		/* CTR Unlimited draws every split-screen view as a 1P view ("Multiplayer
		 * Maxed", CTR-ModSDK USE_HIGHMP), so every player count loads the 1P LOD.
		 * That frees the 3P/4P group of each track; the mod keeps its seven
		 * custom tracks in the battle arenas' (group 4), and races them under
		 * the arenas' level IDs outside battle mode. */
		if (((u32)(levelID - NITRO_COURT) < LOAD_BATTLE_TRACK_COUNT) && ((sdata->gGT->gameMode1 & BATTLE_MODE) == 0))
		{
			return BI_BATTLETRACKS + (levelID - NITRO_COURT) * LOAD_TRACK_FILES_PER_LOD_GROUP + 4 + fileIndexInGroup;
		}
		lod = 1;
	}

	if (levelID < NITRO_COURT)
	{
		return BI_ARCADETRACKS + levelID * LOAD_TRACK_FILES_PER_LOD_GROUP + sdata->levBigLodIndex[lod - 1] + fileIndexInGroup;
	}

	if ((u32)(levelID - NITRO_COURT) < LOAD_BATTLE_TRACK_COUNT)
	{
		return BI_BATTLETRACKS + (levelID - NITRO_COURT) * LOAD_TRACK_FILES_PER_LOD_GROUP + sdata->levBigLodIndex[lod - 1] + fileIndexInGroup;
	}

	if ((u32)(levelID - INTRO_RACE_TODAY) < LOAD_INTRO_CUTSCENE_COUNT)
	{
		return BI_CUTSCENES_INTRO + (levelID - INTRO_RACE_TODAY) * LOAD_CUTSCENE_FILES_PER_LEVEL + fileIndexInGroup;
	}

	if ((u32)(levelID - OXIDE_ENDING) < LOAD_OUTRO_CUTSCENE_COUNT)
	{
		return BI_CUTSCENES_OUTRO + (levelID - OXIDE_ENDING) * LOAD_OUTRO_FILES_PER_LEVEL + fileIndexInGroup;
	}

	if (levelID == ADVENTURE_GARAGE)
	{
		return BI_MAINMENUFILE + LOAD_MAIN_MENU_GARAGE_FILE_OFFSET + fileIndexInGroup;
	}

	if (levelID == NAUGHTY_DOG_CRATE)
	{
		return BI_NDBOX + fileIndexInGroup;
	}

	if ((u32)(levelID - CREDITS_CRASH) < LOAD_CREDIT_LEVEL_COUNT)
	{
		return BI_CREDITS + (levelID - CREDITS_CRASH) * LOAD_CUTSCENE_FILES_PER_LEVEL + fileIndexInGroup;
	}

	if (levelID == MAIN_MENU_LEVEL)
	{
		return BI_MAINMENUFILE + fileIndexInGroup;
	}

	if (levelID == SCRAPBOOK)
	{
		return BI_SCRAPBOOK + fileIndexInGroup;
	}

	return BI_ADVENTUREHUB + (levelID - GEM_STONE_VALLEY) * LOAD_CUTSCENE_FILES_PER_LEVEL + fileIndexInGroup;
}
