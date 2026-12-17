#include <stdlib.h>
#include <platform/native_disc_image.h>
#include <string.h>

/* CTR Unlimited (the CTR-Unlimited-patched disc, g_ctrUnlimited): what its hook file
 * (HOOKSC.BIN, loaded at 0x80700000) does, ported from its MIPS code. Addresses in the
 * comments are the mod's. Notes: ctr360/research/20261213_ctr_unlimited.md. */

/* 0x80703e60: in a 2-4 player race on a custom track, the start grid is spread out.
 * The custom tracks keep the arenas' spawn points, which sit close together; each
 * point but the second moves along the second point's heading turned a quarter
 * (angle a), and some along a further, nearly opposite turn (angle b). */
static void CTRU_SpreadStartGrid(struct Level *level)
{
	/* 0x80705764: per point, how far along a (0 = not at all), and whether to also
	 * step 0x100 back along b. Point 1 is never moved. */
	static const s16 alongA[8] = {-0x100, 0, 0x100, 0x200, -0x100, 0, 0x100, 0x200};
	static const u8 backAlongB[8] = {0, 0, 0, 0, 1, 1, 1, 1};
	u32 angleB = ((u32)(u16)level->DriverSpawn[1].rot.y + 0x400) & 0xfff;
	u32 angleA = (angleB - 1000) & 0xfff;
	int i;

	for (i = 0; i < 8; i++)
	{
		SVec3 *pos = &level->DriverSpawn[i].pos;

		if (i == 1)
		{
			continue;
		}

		if (i != 5)
		{
			pos->x = (s16)(pos->x + ((MATH_Sin(angleA) * alongA[i]) >> 12));
			pos->z = (s16)(pos->z + ((MATH_Cos(angleA) * alongA[i]) >> 12));
		}

		if (backAlongB[i])
		{
			pos->x = (s16)(pos->x + ((-MATH_Sin(angleB) * 0x100) >> 12));
			pos->z = (s16)(pos->z + ((-MATH_Cos(angleB) * 0x100) >> 12));
		}
	}
}

/* 0x80704014: the mod's level hook. The mod calls it from loading stage 7 with
 * each level the stages load (LOAD_TenStages) and from the hub pointer swap with
 * the hub becoming level1 (LOAD_HubSwapPtrs), so a hub can pass through it more
 * than once: everything it does is safe to repeat. */
void CTRU_OnLevelLoaded(struct Level *level)
{
	struct GameTracker *gGT = sdata->gGT;

	if (!g_ctrUnlimited || (level == NULL))
	{
		return;
	}
#if defined(_XBOX)
	{
		extern int g_nativeCloseSeamsMinArea2;
		g_nativeCloseSeamsMinArea2 = 16; /* NATIVE_GPU_SEAM_MIN_AREA2_CTRU: see native_gpu.c */
	}
#endif

#ifdef CTR_BEHOST
	Platform_Log("[ctru] level hook: levelID %d gameMode1 %08x players %d spawn1 %d %d %d\n", (int)gGT->levelID, (unsigned)gGT->gameMode1,
	             (int)gGT->numPlyrCurrGame, level->DriverSpawn[1].pos.x, level->DriverSpawn[1].pos.y, level->DriverSpawn[1].pos.z);
	if (getenv("BEHOST_CUSTOMLOD"))
	{
		extern int g_ctruCustomTrackLod;
		g_ctruCustomTrackLod = atoi(getenv("BEHOST_CUSTOMLOD"));
	}
	if (getenv("BEHOST_INSTDUMP"))
	{
		/* the level's models and placed instances (item boxes are PU_RANDOM_CRATE) */
		for (int m = 0; m < 0xe2; m++)
			if (gGT->modelPtr[m])
				Platform_Log("[instdump] level %d global model %d %.16s\n", (int)gGT->levelID, m, gGT->modelPtr[m]->name);
		for (u32 i = 0; i < level->numModels && level->ptrModelsPtrArray; i++)
			if (level->ptrModelsPtrArray[i])
				Platform_Log("[instdump] level %d model %u %.16s id %d\n", (int)gGT->levelID, i, level->ptrModelsPtrArray[i]->name, (int)level->ptrModelsPtrArray[i]->id);
		for (u32 i = 0; i < level->numInstances && level->ptrInstDefs; i++)
		{
			const struct InstDef *d = &level->ptrInstDefs[i];
			Platform_Log("[instdump] level %d inst %u %.16s modelID %d pos %d %d %d rot %d %d %d scale %d %d %d model %.16s\n", (int)gGT->levelID, i, d->name, d->modelID,
			             d->pos.x, d->pos.y, d->pos.z, d->rot.x, d->rot.y, d->rot.z, d->scale.x, d->scale.y, d->scale.z, d->model ? d->model->name : "-");
			if ((d->modelID == PU_RANDOM_CRATE || d->modelID == PU_FRUIT_CRATE || d->modelID == PU_WUMPA_FRUIT) && level->ptr_mesh_info)
			{
				/* how high retail sets its item boxes over the ground below them */
				struct ScratchpadStruct *sps = CTR_SCRATCHPAD_PTR(struct ScratchpadStruct, 0x108);
				SVec3 top = {.x = d->pos.x, .y = (s16)(d->pos.y - 0x400), .z = d->pos.z}, bottom = {.x = d->pos.x, .y = (s16)(d->pos.y + 0x40), .z = d->pos.z};
				sps->ptr_mesh_info = level->ptr_mesh_info;
				sps->Union.QuadBlockColl.quadFlagsWanted = QUADBLOCK_FLAG_GROUND;
				sps->Union.QuadBlockColl.quadFlagsIgnored = 0;
				sps->Union.QuadBlockColl.searchFlags = COLL_SEARCH_HIGH_LOD;
				COLL_SearchBSP_CallbackQUADBLK(&top, &bottom, sps, 0);
				Platform_Log("[instdump] level %d pickup %u model %d over ground %d (hit %d)\n", (int)gGT->levelID, i, (int)d->modelID,
				             sps->boolDidTouchQuadblock ? d->pos.y - sps->Union.QuadBlockColl.hitPos.y : -9999, (int)sps->boolDidTouchQuadblock);
			}
		}
	}
	if (getenv("BEHOST_VERTSTATS") && level->ptr_mesh_info)
	{
		/* Near-duplicate vertices: distinct quadblock vertices a unit or two
		 * apart project to different pixels, so the faces between them crack. */
		const struct mesh_info *mi = level->ptr_mesh_info;
		const struct LevVertex *va = mi->ptrVertexArray;
		int nv = mi->numVertex, counts[5] = {0}, used = 0;
		unsigned char *inUse = (unsigned char *)calloc((size_t)nv + 1, 1);
		for (int q = 0; q < mi->numQuadBlock; q++)
			for (int k = 0; k < 9; k++)
				if (mi->ptrQuadBlockArray[q].index[k] < nv)
					inUse[mi->ptrQuadBlockArray[q].index[k]] = 1;
		for (int i = 0; i < nv; i++)
		{
			if (!inUse[i])
				continue;
			used++;
			int best = 99;
			for (int j = 0; j < nv; j++)
			{
				if (j == i || !inUse[j])
					continue;
				int dx = abs(va[i].pos.x - va[j].pos.x), dy = abs(va[i].pos.y - va[j].pos.y), dz = abs(va[i].pos.z - va[j].pos.z);
				int d = dx > dy ? dx : dy;
				d = d > dz ? d : dz;
				if (d < best)
					best = d;
				if (best == 0)
					break;
			}
			counts[best == 0 ? 0 : best <= 1 ? 1 : best <= 2 ? 2 : best <= 4 ? 3 : 4]++;
		}
		Platform_Log("[vertstats] level %d quadblocks %d vertices %d used %d: nearest other vertex 0 units %d, 1 %d, 2 %d, 3-4 %d, farther %d\n", (int)gGT->levelID,
		             mi->numQuadBlock, nv, used, counts[0], counts[1], counts[2], counts[3], counts[4]);
		free(inUse);
	}
#endif
	/* The mod spreads the grid when two or more players race: its custom tracks
	 * carry no AI paths, so nothing else shares the start. The port generates
	 * paths (CTRU_NavGen.c), so arcade races start eight karts there: they take
	 * the mod's grid too (every spawn point is the same, at the origin). */
	if (((gGT->numPlyrCurrGame >= 2) || ((gGT->gameMode1 & (RELIC_RACE | TIME_TRIAL)) == 0)) &&
	    ((u32)(gGT->levelID - NITRO_COURT) < 7) && ((gGT->gameMode1 & (ADVENTURE_MODE | BATTLE_MODE)) == 0))
	{
		CTRU_SpreadStartGrid(level);
	}

	CTRU_Crates_OnLevelLoaded(level);
	CTRU_ModesOnLevelLoaded(level);
}

/* HOOKSC.BIN's data the port reads from the player's image: the custom tracks'
 * names (0x80706030: seven pointers into the file, one per arena slot). */
#define CTRU_HOOK_BASE 0x80700000u
#define CTRU_HOOK_DATA_SECTOR 10 /* file bytes 0x5000-0x67ff */
#define CTRU_HOOK_DATA_SECTORS 3
#define CTRU_HOOK_TRACK_NAMES 0x6030u
static u8 s_ctruHookData[CTRU_HOOK_DATA_SECTORS * 0x800];
static int s_ctruHookDataState; /* 0 unread, 1 read, -1 unreadable */

static const u8 *CTRU_HookData(u32 address, u32 bytes)
{
	u32 start = CTRU_HOOK_BASE + CTRU_HOOK_DATA_SECTOR * 0x800;

	if (s_ctruHookDataState == 0)
	{
		struct NativeDiscImageFile hook;
		s_ctruHookDataState = -1;
		if (NativeDiscImage_FindFile("HOOKSC.BIN", &hook) && (hook.size >= (CTRU_HOOK_DATA_SECTOR + CTRU_HOOK_DATA_SECTORS) * 0x800) &&
		    NativeDiscImage_ReadDataSectors(&hook, CTRU_HOOK_DATA_SECTOR, CTRU_HOOK_DATA_SECTORS, s_ctruHookData))
		{
			s_ctruHookDataState = 1;
		}
		else
		{
			Platform_Log("[ctru] HOOKSC.BIN couldn't be read; custom tracks keep the arenas' names\n");
		}
	}

	if ((s_ctruHookDataState != 1) || (address < start) || (address + bytes > start + sizeof(s_ctruHookData)))
	{
		return NULL;
	}

	return &s_ctruHookData[address - start];
}

/* 0x800b1404 (overlay 230, the menus): a custom track's name, or NULL for the game's own. */
const char *CTRU_TrackName(int levelID)
{
	const u8 *slot;
	const char *name;
	u32 address;

	if (!g_ctrUnlimited || ((u32)(levelID - NITRO_COURT) >= 7) || ((sdata->gGT->gameMode1 & BATTLE_MODE) != 0))
	{
		return NULL;
	}

	slot = CTRU_HookData(CTRU_HOOK_BASE + CTRU_HOOK_TRACK_NAMES + (u32)(levelID - NITRO_COURT) * 4, 4);
	if (slot == NULL)
	{
		return NULL;
	}

	/* The file is the PS1's: little-endian, never cooked. */
	address = (u32)slot[0] | ((u32)slot[1] << 8) | ((u32)slot[2] << 16) | ((u32)slot[3] << 24);
	name = (const char *)CTRU_HookData(address, 1);
	if ((name == NULL) || (memchr(name, 0, (size_t)(s_ctruHookData + sizeof(s_ctruHookData) - (const u8 *)name)) == NULL))
	{
		return NULL;
	}

	return name;
}
