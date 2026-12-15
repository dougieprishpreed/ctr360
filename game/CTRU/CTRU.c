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
