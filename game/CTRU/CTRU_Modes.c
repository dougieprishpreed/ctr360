#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* CTR Unlimited's game-mode menu and its modes, ported from its hook file
 * (HOOKSC.BIN at 0x80700000). Addresses in the comments are the mod's; its menu
 * table is at 0x807059a4. Notes: ctr360/research/20261213_ctr_unlimited.md. */

enum
{
	CTRU_ROWS_PER_PAGE = 9,  /* 0x80705c1a */
	CTRU_PAGES = 2,
	CTRU_ROW_DIFFICULTY = 5, /* page 0 rows with their own handlers */
	CTRU_ROW_ITEM_CHAOS = 6,
	CTRU_ROW_LIGHTING = 8,
	CTRU_LIGHT_NORMAL = 0xff, /* 0x807058fc */
	CTRU_LIGHT_NIGHT = 0x40,
	CTRU_LIGHT_UDARK = 5,
	CTRU_GRAVITY_NORMAL = 900, /* 0x8070590c */
	CTRU_GRAVITY_MOON = 0x171,
	CTRU_UDARK_MAX_VERTICES = 40000,
};

/* The toggle bytes, 0x807060c8 on (one per row with a flag). */
enum
{
	CTRU_T_RETRO_FUELED,
	CTRU_T_MOON,
	CTRU_T_MIRROR,
	CTRU_T_NVERTED,
	CTRU_T_ICY,
	CTRU_T_UNUSED5,
	CTRU_T_UNUSED6,
	CTRU_T_SHORTCUTLESS,
	CTRU_T_BOSS,
	CTRU_T_BOUNDLESS,
	CTRU_T_WALL_RIDE,
	CTRU_T_SPEEDWAY,
	CTRU_T_FLY,
	CTRU_T_COUNT = 18,
};

struct CtruModeRow
{
	const char *name;
	s8 toggle; /* index into toggles, or -1 */
	const char *desc[3];
};

static const struct CtruModeRow s_ctruRows[CTRU_ROWS_PER_PAGE * CTRU_PAGES] = {
    {"Retro Fueled", CTRU_T_RETRO_FUELED, {"Enables Nitro Fueled", "Blue fire and u-turn", "by Redhot"}},
    {"Moon Gravity", CTRU_T_MOON, {"Low gravity everywhere", "", ""}},
    {"Mirror Mode", CTRU_T_MIRROR, {"Mirror the entire track", "left-right - by Niko", ""}},
    {"N-Verted", CTRU_T_NVERTED, {"Race tracks in the opposite", "direction - disables bots", "by Anfrost"}},
    {"Icy Tracks", CTRU_T_ICY, {"Enable icy tracks cheat code", "", ""}},
    {"Difficulty", -1, {"Select difficulty of bots", "Each level increases speed", "Swap with d-pad - by Niko"}},
    {"Item Chaos", -1, {"Unfair-chaotic item spawns", "Each level increases the rate", "Swap with d-pad - by Anfrost"}},
    {"Shortcutless", CTRU_T_SHORTCUTLESS, {"All shortcuts are banned", "Does not work on N-verted", "or customs - by Anfrost"}},
    {"Lighting", -1, {"Normal - Night - U-Dark", "U-Dark enables dynamic light", "Swap with d-pad - by Anfrost"}},
    {"Boss Challenge", CTRU_T_BOSS, {"Race against track owner", "Only works in 1p Arcade/Adv.", ""}},
    {"Boundless", CTRU_T_BOUNDLESS, {"Disable invisible walls,", "killplanes and offroad", ""}},
    {"Wall Ride", CTRU_T_WALL_RIDE, {"Allows driving on any wall", "by penta3", ""}},
    {"Speedway Phys", CTRU_T_SPEEDWAY, {"Sewer speedway physics", "everywhere", ""}},
    {"Fly Cheat", CTRU_T_FLY, {"Hold L1+^ to fly", "", ""}},
    /* Rows 14-17 have no name: the cursor never reaches them (the mod's 14th
     * flag, 0x807060d5 -> 0x807060a8, can never be switched on). */
};

static const char *const s_ctruDifficultyNames[9] = {"EASY", "MEDIUM", "HARD", "S-HARD", "???", "???", "???", "U-HARD", "USF"};
static const char *const s_ctruChaosNames[4] = {"OFF", "FLICK", "BASH", "RAGE"};
/* 0x807058b0 (left) and 0x807058bc (right): the difficulty levels the d-pad steps
 * through, 1 2 3 4 8 9. */
static const s8 s_ctruDifficultyLeft[9] = {9, 1, 2, 3, 1, 1, 1, 4, 8};
static const s8 s_ctruDifficultyRight[8] = {2, 3, 4, 8, 1, 1, 1, 9};

static struct
{
	u8 open;          /* 0x80705c08 */
	u8 frozen;        /* 0x8070604c: player 1's driver uses the menu's funcs */
	u8 fromTrack;     /* 0x80706054: opened by Track Select's confirm */
	u8 trackGo;       /* 0x80706058 */
	u8 trackCancel;   /* 0x8070605c */
	u8 fromNewLoad;   /* 0x80706060: opened by Adventure's New/Load */
	u8 newLoadGo;     /* 0x80706064 */
	u8 newLoadCancel; /* 0x80706068 */
	s16 row;          /* 0x80705c04 */
	s16 page;         /* 0x80705c24 */
	u8 toggles[CTRU_T_COUNT];
	s8 itemChaos;      /* 0x80706074, 0-3 */
	s16 lighting;      /* 0x807058fc */
	s16 lightingBlue;  /* 0x80705900 */
	s16 gravity;       /* 0x8070590c */
	u8 raceStarted;    /* 0x80767bd8 */
	u8 blueFire;       /* 0x8070606c */
} s_ctru = {.lighting = CTRU_LIGHT_NORMAL, .lightingBlue = 0xf, .gravity = CTRU_GRAVITY_NORMAL};

/* The effective flags (0x80706078...), copied from the toggles by CTRU_ApplyToggles. */
u8 g_ctruRetroFueled, g_ctruNVerted, g_ctruItemChaos, g_ctruBossChallenge;
static u8 s_ctruMoon, s_ctruMirror, s_ctruShortcutless, s_ctruLightingOn, s_ctruBoundless, s_ctruWallRide, s_ctruSpeedway, s_ctruFly;
/* 0x80012658: the difficulty value the mod patches into BOTS_Adv_AdjustDifficulty
 * (the Super Hard cheat's 0x140 until the row is first changed), and whether the
 * adventure computations have been patched to it. */
s16 g_ctruBotDifficulty = 0x140;
u8 g_ctruBotDifficultyPatched;

/* 0x807000b4 */
static void CTRU_ApplyToggles(void)
{
	struct GameTracker *gGT = sdata->gGT;

	s_ctruMoon = s_ctru.toggles[CTRU_T_MOON];
	g_ctruRetroFueled = s_ctru.toggles[CTRU_T_RETRO_FUELED];
	if (g_ctruRetroFueled)
	{
		gGT->gameMode2 |= CHEAT_TURBOPAD;
	}
	else
	{
		gGT->gameMode2 &= ~CHEAT_TURBOPAD;
	}
	s_ctruMirror = s_ctru.toggles[CTRU_T_MIRROR];
	g_ctruNVerted = s_ctru.toggles[CTRU_T_NVERTED];
	if (s_ctru.toggles[CTRU_T_ICY])
	{
		gGT->gameMode2 |= CHEAT_ICY;
	}
	else
	{
		gGT->gameMode2 &= ~CHEAT_ICY;
	}
	g_ctruItemChaos = (s_ctru.itemChaos > 0);
	s_ctruShortcutless = s_ctru.toggles[CTRU_T_SHORTCUTLESS];
	s_ctruLightingOn = (s_ctru.lighting < CTRU_LIGHT_NORMAL);
	g_ctruBossChallenge = s_ctru.toggles[CTRU_T_BOSS];
	s_ctruBoundless = s_ctru.toggles[CTRU_T_BOUNDLESS];
	s_ctruWallRide = s_ctru.toggles[CTRU_T_WALL_RIDE];
	s_ctruSpeedway = s_ctru.toggles[CTRU_T_SPEEDWAY];
	s_ctruFly = s_ctru.toggles[CTRU_T_FLY];
}

/* 0x80703154 and 0x80703360: the difficulty becomes a constant for the bots
 * (patched into BOTS_Adv_AdjustDifficulty at 0x800126b8...). */
static void CTRU_SetDifficulty(int level)
{
	struct GameTracker *gGT = sdata->gGT;

	g_ctruBotDifficulty = (s16)(((level > 9) ? 9 : level) * 0x50);
	if (level < 4)
	{
		gGT->gameMode2 &= ~CHEAT_SUPERHARD;
	}
	else
	{
		gGT->gameMode2 |= CHEAT_SUPERHARD;
	}
	g_ctruBotDifficultyPatched = 1;
	/* the mod only patches the constants; the race's own BOTS_Adv_AdjustDifficulty
	 * (MainInit) takes them up. Calling it here, in the menu, reads null drivers. */
}

/* 0x807001c4 */
static void CTRU_DifficultyInput(u32 tap)
{
	int level = g_ctruBotDifficulty / 0x50;

	if (tap & BTN_LEFT)
	{
		level = ((u32)(level - 1) < 9) ? s_ctruDifficultyLeft[level - 1] : 1;
		OtherFX_Play(3, 1);
	}
	if (tap & BTN_RIGHT)
	{
		level = ((u32)(level - 1) < 8) ? s_ctruDifficultyRight[level - 1] : 1;
		OtherFX_Play(3, 1);
	}
	g_ctruBotDifficulty = (s16)(level * 0x50);
	CTRU_SetDifficulty(level);
}

/* 0x8070029c */
static void CTRU_ItemChaosInput(u32 tap)
{
	if (tap & BTN_LEFT)
	{
		if (--s_ctru.itemChaos < 0)
		{
			s_ctru.itemChaos = 3;
		}
		OtherFX_Play(3, 1);
	}
	if (tap & BTN_RIGHT)
	{
		if (++s_ctru.itemChaos > 3)
		{
			s_ctru.itemChaos = 0;
		}
		OtherFX_Play(3, 1);
	}
	g_ctruItemChaos = (s_ctru.itemChaos > 0);
}

/* 0x80700338: NORMAL -> NIGHT -> U-DARK to the right. */
static void CTRU_LightingInput(u32 tap)
{
	if (tap & BTN_LEFT)
	{
		if (s_ctru.lighting == CTRU_LIGHT_NORMAL)
		{
			s_ctru.lighting = CTRU_LIGHT_UDARK;
			s_ctru.lightingBlue = 0;
		}
		else if (s_ctru.lighting == CTRU_LIGHT_UDARK)
		{
			s_ctru.lighting = CTRU_LIGHT_NIGHT;
			s_ctru.lightingBlue = 0xf;
		}
		else
		{
			s_ctru.lighting = CTRU_LIGHT_NORMAL;
			s_ctru.lightingBlue = 0;
		}
		OtherFX_Play(3, 1);
	}
	if (tap & BTN_RIGHT)
	{
		if (s_ctru.lighting == CTRU_LIGHT_NORMAL)
		{
			s_ctru.lighting = CTRU_LIGHT_NIGHT;
			s_ctru.lightingBlue = 0xf;
		}
		else
		{
			s_ctru.lighting = (s_ctru.lighting == CTRU_LIGHT_NIGHT) ? CTRU_LIGHT_UDARK : CTRU_LIGHT_NORMAL;
			s_ctru.lightingBlue = 0;
		}
		OtherFX_Play(3, 1);
	}
	s_ctruLightingOn = (s_ctru.lighting < CTRU_LIGHT_NORMAL);
}

/* 0x80700000 and 0x8070005c: while the menu is open in the hub, player 1's kart
 * runs the end-of-race freeze's physics (EXE tables 0x80062d44 / 0x80062c2c). */
static void CTRU_FreezeDriver(int freeze)
{
	struct Driver *d = sdata->gGT->drivers[0];

	if ((d == NULL) || (s_ctru.frozen == (u8)freeze))
	{
		return;
	}

	d->funcPtrs[DRIVER_FUNC_INIT] = NULL;
	d->funcPtrs[DRIVER_FUNC_UPDATE] = freeze ? NULL : VehPhysProc_Driving_Update;
	d->funcPtrs[DRIVER_FUNC_PHYS_LINEAR] = freeze ? VehPhysProc_FreezeEndEvent_PhysLinear : VehPhysProc_Driving_PhysLinear;
	d->funcPtrs[DRIVER_FUNC_AUDIO] = VehPhysProc_Driving_Audio;
	d->funcPtrs[DRIVER_FUNC_PHYS_ANGULAR] = VehPhysGeneral_PhysAngular;
	d->funcPtrs[DRIVER_FUNC_APPLY_FORCES] = VehPhysForce_OnApplyForces;
	d->funcPtrs[DRIVER_FUNC_COLL_MOVED] = COLL_MOVED_PlayerSearch;
	d->funcPtrs[DRIVER_FUNC_COLLIDE_DRIVERS] = VehPhysForce_CollideDrivers;
	d->funcPtrs[DRIVER_FUNC_COLL_FIXED] = COLL_FIXED_PlayerSearch;
	d->funcPtrs[DRIVER_FUNC_JUMP_FRICTION] = VehPhysGeneral_JumpAndFriction;
	d->funcPtrs[DRIVER_FUNC_TRANSLATE_MATRIX] = VehPhysForce_TranslateMatrix;
	d->funcPtrs[DRIVER_FUNC_ANIMATE] = VehFrameProc_Driving;
	d->funcPtrs[DRIVER_FUNC_PARTICLES] = VehEmitter_DriverMain;
	s_ctru.frozen = (u8)freeze;
}

static void CTRU_ClearMenuInput(void)
{
	RECTMENU_ClearInput();
	memset(sdata->buttonTapPerPlayer, 0, sizeof(sdata->buttonTapPerPlayer));
}

/* 0x80700410: Track Select's confirm opens the menu first. */
void CTRU_ModeMenuOpenFromTrackSelect(void)
{
	s_ctru.open = 1;
	s_ctru.fromTrack = 1;
	s_ctru.trackGo = 0;
	CTRU_ApplyToggles();
}

int CTRU_ModeMenuIsOpenFromTrackSelect(void)
{
	return s_ctru.fromTrack;
}

/* Track Select, each frame (overlay 230, 0x800b0x): 1 when the menu was closed
 * with X/O, so the track's confirm goes ahead. */
int CTRU_ModeMenuTrackSelectPoll(void)
{
	int go = 0;

	if (s_ctru.fromTrack && s_ctru.trackGo)
	{
		go = 1;
		s_ctru.open = 0;
		s_ctru.fromTrack = 0;
		s_ctru.trackGo = 0;
		CTRU_ClearMenuInput();
	}
	if (s_ctru.trackCancel)
	{
		s_ctru.trackCancel = 0;
		RECTMENU_ClearInput();
	}
	return go;
}

/* 0x800acd9c, the mod's New/Load callback: nonzero when it swallows the input. */
int CTRU_ModeMenuNewLoadPoll(void)
{
	if (s_ctru.newLoadCancel)
	{
		s_ctru.newLoadCancel = 0;
		RECTMENU_ClearInput();
		return 1;
	}
	if (s_ctru.fromNewLoad)
	{
		RECTMENU_ClearInput();
		return 1;
	}
	return 0;
}

/* 0x80700440 */
void CTRU_ModeMenuOpenFromNewLoad(void)
{
	s_ctru.open = 1;
	s_ctru.fromNewLoad = 1;
	s_ctru.newLoadGo = 0;
	CTRU_ApplyToggles();
}

/* 0x8070066c, the menu's input, from player 1's pad. */
static void CTRU_MenuInput(struct GamepadBuffer *pad)
{
	struct GameTracker *gGT = sdata->gGT;
	struct Driver *d = gGT->drivers[0];
	u32 tap = (u32)pad->buttonsTapped;

	if ((tap & BTN_SELECT) && (gGT->gameMode1 & ADVENTURE_ARENA) && !s_ctru.fromTrack && !s_ctru.fromNewLoad)
	{
		if (!s_ctru.open && (d != NULL) && ((u8)(d->kartState - KS_WARP_PAD) < 2))
		{
			return;
		}
		s_ctru.open ^= 1;
		CTRU_FreezeDriver(s_ctru.open);
		return;
	}
	if ((d != NULL) && (d->kartState == KS_WARP_PAD))
	{
		if (s_ctru.open)
		{
			s_ctru.open = 0;
			s_ctru.frozen = 0;
		}
		return;
	}
	if (sdata->load_inProgress != 0)
	{
		if (s_ctru.open)
		{
			s_ctru.open = 0;
			CTRU_FreezeDriver(0);
		}
		return;
	}
	if (!s_ctru.open)
	{
		return;
	}

	if (s_ctru.fromTrack)
	{
		if (tap & (BTN_TRIANGLE | BTN_SQUARE_one))
		{
			/* 0x807004e8 */
			s_ctru.fromTrack = 0;
			s_ctru.open = 0;
			OtherFX_Play(2, 1);
			s_ctru.trackCancel = 1;
			CTRU_ClearMenuInput();
			RECTMENU_ClearInput();
			return;
		}
		if (tap & (BTN_CROSS_one | BTN_CIRCLE))
		{
			s_ctru.trackGo = 1;
			OtherFX_Play(1, 1);
			pad->buttonsTapped &= ~(BTN_CROSS_one | BTN_CIRCLE);
			return;
		}
	}
	if (s_ctru.fromNewLoad)
	{
		if (tap & (BTN_TRIANGLE | BTN_SQUARE_one))
		{
			/* 0x807005dc */
			s_ctru.fromNewLoad = 0;
			s_ctru.open = 0;
			OtherFX_Play(2, 1);
			s_ctru.newLoadCancel = 1;
			CTRU_ClearMenuInput();
			RECTMENU_ClearInput();
			return;
		}
		if (tap & (BTN_CROSS_one | BTN_CIRCLE))
		{
			/* 0x80700578 */
			s_ctru.newLoadGo = 1;
			s_ctru.open = 0;
			s_ctru.fromNewLoad = 0;
			MM_MenuFlow_CtruStartTitleExit();
			CTRU_ClearMenuInput();
			OtherFX_Play(1, 1);
			pad->buttonsTapped &= ~(BTN_CROSS_one | BTN_CIRCLE);
			return;
		}
	}

	if ((tap & BTN_L1) && (s_ctru.page > 0))
	{
		s_ctru.row = 0;
		s_ctru.page--;
		OtherFX_Play(0, 1);
	}
	if ((tap & BTN_R1) && (s_ctru.page < 1))
	{
		s_ctru.row = 0;
		s_ctru.page++;
		OtherFX_Play(0, 1);
	}
	if ((tap & BTN_UP) && (s_ctru.row > 0))
	{
		do
		{
			s_ctru.row--;
		} while ((s_ctru.row > 0) && (s_ctruRows[s_ctru.row + CTRU_ROWS_PER_PAGE * s_ctru.page].name == NULL));
		OtherFX_Play(0, 1);
	}
	if ((tap & BTN_DOWN) && (s_ctru.row < CTRU_ROWS_PER_PAGE - 1))
	{
		int base = CTRU_ROWS_PER_PAGE * s_ctru.page;
		do
		{
			s_ctru.row++;
			if (s_ctru.row >= CTRU_ROWS_PER_PAGE - 1)
			{
				while ((s_ctru.row > 0) && (s_ctruRows[s_ctru.row + base].name == NULL))
				{
					s_ctru.row--;
				}
				break;
			}
		} while (s_ctruRows[s_ctru.row + base].name == NULL);
		OtherFX_Play(0, 1);
	}

	if ((s_ctru.page == 0) && (s_ctru.row == CTRU_ROW_DIFFICULTY))
	{
		CTRU_DifficultyInput(tap);
	}
	else if ((s_ctru.page == 0) && (s_ctru.row == CTRU_ROW_ITEM_CHAOS))
	{
		CTRU_ItemChaosInput(tap);
	}
	else if ((s_ctru.page == 0) && (s_ctru.row == CTRU_ROW_LIGHTING))
	{
		CTRU_LightingInput(tap);
	}
	else if (tap & (BTN_LEFT | BTN_RIGHT))
	{
		const struct CtruModeRow *row = &s_ctruRows[CTRU_ROWS_PER_PAGE * s_ctru.page + s_ctru.row];
		if ((row->name != NULL) && (row->toggle >= 0))
		{
			s_ctru.toggles[row->toggle] ^= 1;
			OtherFX_Play(3, 1);
		}
	}
	CTRU_ApplyToggles();
}

/* 0x80700b1c */
static void CTRU_MenuDraw(void)
{
	/* 0x80705c0a and 0x80705c12 */
	static RECT top = {0xe6, 0x19, 0x113, 0x6e};
	static RECT bottom = {0xe6, 0x91, 0x113, 0x37};
	struct GameTracker *gGT = sdata->gGT;
	char line[32];
	int base = CTRU_ROWS_PER_PAGE * s_ctru.page;
	const struct CtruModeRow *sel;
	int i;

	if (!s_ctru.open)
	{
		return;
	}

	DecalFont_DrawLine("ON/OFF with D-Pad", 0xf0, 0x7d, FONT_SMALL, 0xe);
	for (i = 0; i < CTRU_ROWS_PER_PAGE; i++)
	{
		const struct CtruModeRow *row = &s_ctruRows[base + i];
		int y = 0x1e + i * 10;

		if (row->name == NULL)
		{
			continue;
		}
		DecalFont_DrawLine((char *)row->name, 0xf0, y, FONT_SMALL, (i == s_ctru.row) ? 0xe : 0);

		if ((s_ctru.page == 0) && (i == CTRU_ROW_DIFFICULTY))
		{
			u32 level = (u32)(g_ctruBotDifficulty / 0x50 - 1) & 0xffff;
			DecalFont_DrawLine((char *)((level < 9) ? s_ctruDifficultyNames[level] : "???"), 0x1b8, 0x50, FONT_SMALL, 5);
		}
		else if ((s_ctru.page == 0) && (i == CTRU_ROW_ITEM_CHAOS))
		{
			DecalFont_DrawLine((char *)((s_ctru.itemChaos < 4) ? s_ctruChaosNames[s_ctru.itemChaos] : "???"), 0x1b8, 0x5a, FONT_SMALL,
			                   (s_ctru.itemChaos > 0) ? 5 : 6);
		}
		else if ((s_ctru.page == 0) && (i == CTRU_ROW_LIGHTING))
		{
			DecalFont_DrawLine((char *)((s_ctru.lighting == CTRU_LIGHT_NORMAL) ? "NORMAL" : (s_ctru.lighting == CTRU_LIGHT_NIGHT) ? "NIGHT" : "U-DARK"),
			                   0x1b8, 0x6e, FONT_SMALL, 5);
		}
		else if (row->toggle >= 0)
		{
			int on = s_ctru.toggles[row->toggle];
			DecalFont_DrawLine(on ? "on" : "off", 0x1b8, y, FONT_SMALL, on ? 7 : 6);
		}
	}

	sel = &s_ctruRows[base + s_ctru.row];
	DecalFont_DrawLine((char *)(sel->name ? sel->desc[0] : ""), 0xf0, 0x96, FONT_SMALL, 0);
	DecalFont_DrawLine((char *)(sel->name ? sel->desc[1] : ""), 0xf0, 0xa0, FONT_SMALL, 0);
	DecalFont_DrawLine((char *)(sel->name ? sel->desc[2] : ""), 0xf0, 0xaa, FONT_SMALL, 0);
	sprintf(line, "Page %d/2 (L1/R1)", s_ctru.page + 1);
	DecalFont_DrawLine(line, 0xf0, 0xb4, FONT_SMALL, 0xe);
	RECTMENU_DrawInnerRect(&top, 0, gGT->backBuffer->otMem.uiOT);
	RECTMENU_DrawInnerRect(&bottom, 0, gGT->backBuffer->otMem.uiOT);
}

/* ---- Retro Fueled: blue fire (0x80701650-0x80701704) ---- */

static void CTRU_LoadFireClut(int blue)
{
	/* 0x80705994 and 0x8070599c: the fire's and the exhaust plume's palettes. */
	static RECT flames = {176, 256, 16, 1};
	static RECT plumes = {464, 257, 16, 1};
	static u16 red[2][16] = {
	    {0x809a, 0x80da, 0x80ba, 0x805a, 0x803a, 0x811a, 0x81da, 0x819a, 0x817a, 0x813a, 0x821a, 0x829a, 0x839a, 0x835a, 0x831a, 0x82da},
	    {0x83ff, 0x0000, 0x833e, 0x821b, 0x81b8, 0x829d, 0x800d, 0x80f6, 0x8054, 0x819a, 0x8011, 0x80d9, 0x8019, 0x8007, 0x8015, 0x8400}};
	static u16 bluePal[2][16] = {
	    {0xff65, 0xff25, 0xff45, 0xffa5, 0xffc5, 0xfee5, 0xfe25, 0xfe65, 0xfe85, 0xfec5, 0xfde5, 0xfd65, 0xfc65, 0xfca5, 0xfce5, 0xfd25},
	    {0xf260, 0x7fff, 0xf980, 0xfc20, 0xfc20, 0xf400, 0xac00, 0xf980, 0xf980, 0xf260, 0xfca0, 0xb400, 0xfc20, 0x8800, 0xfc20, 0x8800}};

	if (s_ctru.blueFire == (u8)blue)
	{
		return;
	}
	LoadImage(&flames, blue ? bluePal[0] : red[0]);
	LoadImage(&plumes, blue ? bluePal[1] : red[1]);
	s_ctru.blueFire = (u8)blue;
}

static void CTRU_RetroFueledFrame(void)
{
	struct GameTracker *gGT = sdata->gGT;
	int i;

	for (i = 0; i < gGT->numPlyrCurrGame; i++)
	{
		struct Driver *d = gGT->drivers[i];
		if (!g_ctruRetroFueled)
		{
			CTRU_LoadFireClut(0);
			return;
		}
		if ((d == NULL) || (d->reserves == 0))
		{
			continue;
		}
		CTRU_LoadFireClut(d->fireSpeedCap == 0x4800);
	}
}

/* ---- Shortcutless (0x80701908-0x80701fe8) ---- */

static struct QuadBlock *s_ctruLastValid[4]; /* 0x807060ec, shared with N-Verted */
static struct QuadBlock *s_ctruLastTouch[4]; /* 0x807060fc */
static int s_ctruPenalties[4];               /* 0x807060dc */
static int s_ctruPenaltyTimer[4];            /* 0x8070610c */

static int CTRU_Abs(int v)
{
	return (v < 0) ? -v : v;
}

/* 0x807017e8: caught; the mask carries the kart back where it was. */
static void CTRU_Penalty(struct Thread *t, struct Driver *d)
{
	struct GameTracker *gGT = sdata->gGT;
	int x, y, z, i;

	if (d->kartState == KS_MASK_GRABBED)
	{
		return;
	}
	OtherFX_Play(5, 0);
	x = d->posCurr.x;
	y = d->posCurr.y;
	z = d->posCurr.z;
	VehStuckProc_MaskGrab_Init(t, d);
	d->posCurr.x = x;
	d->posCurr.y = y;
	d->posCurr.z = z;
	d->posPrev.x = x;
	d->posPrev.y = y;
	d->posPrev.z = z;
	if (d->KartStates.MaskGrab.maskObj != NULL)
	{
		d->KartStates.MaskGrab.maskObj->pos.x = (s16)(x >> 8);
		d->KartStates.MaskGrab.maskObj->pos.y = (s16)((y >> 8) + 0x140);
		d->KartStates.MaskGrab.maskObj->pos.z = (s16)(z >> 8);
	}
	for (i = 0; i < 4; i++)
	{
		if (gGT->drivers[i] == d)
		{
			s_ctruPenalties[i]++;
			s_ctruPenaltyTimer[i] = 0x5a;
			return;
		}
	}
}

static void CTRU_PenaltyCaught(struct Driver *d)
{
	CTRU_Penalty((d->instSelf != NULL) ? d->instSelf->thread : NULL, d);
}

/* 0x80701908: a jump of checkpoints the track's layout does not allow. */
static void CTRU_ShortcutCheck(struct Driver *d, int i)
{
	struct GameTracker *gGT = sdata->gGT;
	u32 levelID = (u32)gGT->levelID;
	int n, t, t5;
	u32 last, cur, prev;
	struct QuadBlock *prevQ, *q;

	if ((d == NULL) || (d->lastValid == NULL))
	{
		return;
	}
	n = gGT->level1->cnt_restart_points;
	last = (u32)(n - 1);
	if ((levelID & ~8u) == 5)
	{
		t = (int)(last * 7) / 100;
	}
	else if (levelID == 8)
	{
		t = (int)last / 4;
	}
	else if (levelID == 7)
	{
		t = (int)(last * 9) / 100;
	}
	else
	{
		t = (int)(last * 0xd) / 100;
		if (levelID == 0xc)
		{
			t = (int)(last * 0x11) / 100;
		}
	}

	prevQ = s_ctruLastValid[i];
	if (prevQ == NULL)
	{
		goto checkTouch;
	}
	cur = d->lastValid->checkpointIndex;
	if ((int)(s8)prevQ->checkpointIndex == (int)cur)
	{
		goto checkTouch;
	}
	prev = prevQ->checkpointIndex;
	t5 = 0;
	if (levelID == 0xc)
	{
		if (prev < 0x39)
		{
		lC80:
			if (last == cur)
			{
				goto l9FC;
			}
		}
		else
		{
			t5 = (int)last * 8;
			if (prev < 0x57)
			{
				goto lB5C;
			}
			if (prev > 0x82)
			{
				t5 = (int)last * 6;
				goto lB2C;
			}
			t = (int)last / 0x19;
			if (last == cur)
			{
				goto lAF0;
			}
		}
		if (cur != 0xff)
		{
		lA14:
			if ((cur == 0) || (n - 2 <= (int)prev) || (prev < 6) || (CTRU_Abs((int)cur - (int)prev) <= t))
			{
				goto lB70;
			}
			goto lB08;
		}
	}
	else
	{
		if (levelID == 7)
		{
			t5 = (int)last * 2;
			if (prev < 0x92)
			{
				goto lC80;
			}
		lB5C:
			t5 = t5 + (int)last;
		lB2C:
			t = t5 / 100;
			if (last == cur)
			{
				goto lAF0;
			}
			if (prev == 0xff)
			{
				goto checkTouch;
			}
		lA0C:
			if (cur != 0xff)
			{
				goto lA14;
			}
		}
		else
		{
			if (last == cur)
			{
			l9FC:
				if (prev < 6)
				{
					goto lA0C;
				}
			lAF0:
				if (CTRU_Abs((int)cur - (int)prev) < 0x10)
				{
					goto lB64;
				}
				goto lB08;
			}
		lB64:
			if (prev != 0xff)
			{
				goto lA0C;
			}
		}
	lB70:
		if ((levelID == 0xf) && ((last == prev) || ((u32)(n - 2) == prev)) && (cur == 0x8d))
		{
		lB08:
			d->lastValid = prevQ;
			CTRU_PenaltyCaught(d);
		}
	}

checkTouch:
	q = d->currBlockTouching;
	if (q != NULL)
	{
		if (((q->quadFlags & 0x20) == 0) || ((s8)q->checkpointIndex != -1) || (q == s_ctruLastTouch[i]))
		{
			if ((levelID == 0xb) && ((s8)d->lastValid->checkpointIndex >= 'e') && ((q->blockID == 0x2b6) || (q->blockID == 0x2ad)) &&
			    (q != s_ctruLastTouch[i]))
			{
				d->lastValid = s_ctruLastValid[i];
				CTRU_PenaltyCaught(d);
			}
		}
		else
		{
			CTRU_PenaltyCaught(d);
		}
	}
	s_ctruLastTouch[i] = d->currBlockTouching;
	s_ctruLastValid[i] = d->lastValid;
}

static void CTRU_ShortcutlessRaceStart(void)
{
	memset(s_ctruLastValid, 0, sizeof(s_ctruLastValid));
	memset(s_ctruLastTouch, 0, sizeof(s_ctruLastTouch));
	memset(s_ctruPenaltyTimer, 0, sizeof(s_ctruPenaltyTimer));
	memset(s_ctruPenalties, 0, sizeof(s_ctruPenalties));
}

/* 0x80701d30 */
static void CTRU_ShortcutlessFrame(void)
{
	static const char *const taunts[11] = {"NO SHORTCUTS!",
	                                       "SERIOUSLY, NO SHORTCUTS!",
	                                       "HEY! DID YOU NOT READ THE RULES?",
	                                       "CHEATERS NEVER PROSPER",
	                                       "I SAW THAT",
	                                       "WHAT PART OF 'NO SHORTCUTS' IS UNCLEAR?",
	                                       "OKAY, NOW YOU'RE JUST MESSING WITH ME",
	                                       "THIS IS GETTING RIDICULOUS...",
	                                       "FINE, KEEP TRYING. IT WON'T WORK",
	                                       "YOU'RE VERY PERSISTENT, AREN'T YOU?",
	                                       "YOU COULD'VE FINISHED THE RACE BY NOW"};
	struct GameTracker *gGT = sdata->gGT;
	int i;

	for (i = 0; i < gGT->numPlyrCurrGame; i++)
	{
		struct Driver *d = gGT->drivers[i];
		if ((d == NULL) || (gGT->levelID >= NITRO_COURT))
		{
			continue;
		}
		CTRU_ShortcutCheck(d, i);
		if (s_ctruPenaltyTimer[i] > 0)
		{
			if (gGT->numPlyrCurrGame == 1)
			{
				DecalFont_DrawLine((char *)taunts[(u32)(s_ctruPenalties[i] - 1) % 11], 0x100, 200, FONT_SMALL, 0x8003);
			}
			s_ctruPenaltyTimer[i]--;
		}
	}
}

/* 0x80701e90: blocks the mod bans by ID, per track. */
static int CTRU_BannedBlock(int blockID, int levelID)
{
	static const s16 t3[] = {0x602, 0x5fb, 0x4bf, 0x5fa};
	static const s16 t5[] = {0xb4, 0x21c, 0x1c9, 0x1c8, 0x1f0};
	static const s16 t7[] = {0x1d2, 0x1d3};
	static const s16 t8[] = {0x673, 0x672};
	static const s16 t10[] = {0xa0c};
	static const s16 t12[] = {0x322, 0x32e};
	static const s16 t16[] = {0x57a, 0x5bd, 0x5bc, 0x5d4, 0x5d3, 0x325, 0x326, 0x350, 0x27d, 0x27c, 0x246, 0x1a5, 0x1a4, 0x1a3, 0x184};
	const s16 *list;
	int count, i;

	switch (levelID)
	{
	case 3: list = t3; count = 4; break;
	case 5: list = t5; count = 5; break;
	case 7: list = t7; count = 2; break;
	case 8: list = t8; count = 2; break;
	case 10: list = t10; count = 1; break;
	case 12: list = t12; count = 2; break;
	case 16: list = t16; count = 15; break;
	default: return 0;
	}
	for (i = 0; i < count; i++)
	{
		if (list[i] == blockID)
		{
			return 1;
		}
	}
	return 0;
}

/* 0x80701fe8: shortcut ground (and the banned blocks) loses its checkpoint. */
static void CTRU_ShortcutlessLevel(struct Level *level)
{
	struct mesh_info *mesh = level->ptr_mesh_info;
	int levelID = sdata->gGT->levelID;
	int i;

	for (i = 0; i < mesh->numQuadBlock; i++)
	{
		struct QuadBlock *q = &mesh->ptrQuadBlockArray[i];
		u32 t = q->terrain_type;
		if (t < 0x15)
		{
			if (((0x180206u >> t) & 1) || ((t == 4) && (levelID == 1)))
			{
				q->checkpointIndex = 0xff;
				q->quadFlags |= 0x20;
			}
		}
		if (CTRU_BannedBlock(q->blockID, levelID))
		{
			q->checkpointIndex = 0xff;
			q->quadFlags |= 0x20;
		}
	}
}

/* ---- N-Verted (0x80702110-0x807029e0) ---- */

struct CtruNVertedRamp
{
	s16 blockID;
	u8 jumpFrames; /* frames of forced high jump */
	u8 fireFrames; /* then frames of fire */
};

/* 0x80705830 / 0x80705894: per track, the blocks that launch the kart. */
static const struct CtruNVertedRamp s_nv0[] = {{0x3bd, 13, 0}, {0x371, 13, 0}};
static const struct CtruNVertedRamp s_nv2[] = {{0x613, 12, 0}, {0x614, 12, 0}, {0x616, 12, 0}, {0x617, 12, 0}, {0x615, 12, 0}, {0x524, 12, 0},
                                               {0x522, 12, 0}, {0x5ca, 13, 0}, {0x5f6, 13, 0}, {0x5c9, 13, 0}, {0x5c1, 13, 0}, {0x5c0, 13, 0},
                                               {0x5c4, 13, 0}, {0x5cd, 13, 0}, {0x5d1, 13, 0}, {0x5c3, 13, 0}};
static const struct CtruNVertedRamp s_nv5[] = {{0x1d8, 3, 0}, {0x206, 3, 0}, {0x1b0, 19, 0}, {0x21d, 19, 0}, {0x8c, 10, 0}, {0xde, 10, 0}};
static const struct CtruNVertedRamp s_nv7[] = {{0x64c, 28, 4}, {0x64b, 28, 4}, {0x1d2, 20, 0}, {0x1ae, 28, 0}, {0x1af, 28, 0},
                                               {0x657, 0, 0},  {0x656, 0, 0},  {0x1d3, 0, 0},  {0x1b1, 0, 0},  {0x1b0, 0, 0}};
static const struct CtruNVertedRamp s_nv8[] = {{0x8e, 1, 0},  {0x8d, 1, 0},  {0x4a4, 9, 0}, {0x4ad, 9, 0}, {0x4d2, 9, 0}, {0x4d1, 9, 0}, {0x605, 4, 0},
                                               {0x606, 4, 0}, {0x607, 4, 0}, {0x608, 4, 0}, {0x4bd, 0, 0}, {0x4a8, 0, 0}, {0x4a9, 0, 0}, {0x4ce, 0, 0}};
static const struct CtruNVertedRamp s_nv9[] = {{0x909, 4, 0}, {0x6fd, 4, 0}, {0x97b, 2, 0}, {0x9b5, 3, 0}, {0x9b0, 3, 0}, {0x9eb, 3, 0},
                                               {0x300, 1, 1}, {0x301, 1, 1}, {0x4c9, 1, 1}, {0x4ca, 1, 1}, {0x570, 1, 1}, {0x544, 1, 1},
                                               {0x2c9, 1, 1}, {0x2fb, 1, 1}, {0x25f, 1, 1}, {0x1f9, 1, 1}};
static const struct CtruNVertedRamp s_nv10[] = {{0x273, 65, 9}, {0x579, 34, 0}, {0x57a, 34, 1}, {0x57b, 34, 0}, {0x57f, 34, 1}, {0x541, 35, 3}, {0x57e, 35, 3},
                                                {0x558, 3, 0},  {0x556, 3, 0},  {0x55d, 3, 0},  {0x54d, 3, 0},  {0x500, 3, 0},  {0x502, 3, 0},  {0x555, 3, 3},
                                                {0x557, 3, 3},  {0x54c, 3, 3},  {0x55c, 3, 3},  {0x501, 3, 3},  {0x53f, 3, 3},  {0x5dd, 9, 4}};
static const struct CtruNVertedRamp s_nv11[] = {{0x2c1, 29, 0}, {0x44d, 5, 6}, {0x38e, 6, 1}, {0x207, 9, 16}, {0x71d, 4, 13}};
static const struct CtruNVertedRamp s_nv12[] = {{0x340, 37, 0}, {0x344, 37, 0}, {0x3bf, 37, 0}, {0x3be, 37, 0}, {0x470, 11, 0}, {0x471, 11, 0},
                                                {0x20a, 1, 1},  {0x130, 2, 1},  {0x12f, 2, 5},  {0x236, 2, 2},  {0x226, 2, 1}};
static const struct CtruNVertedRamp s_nv13[] = {
    {0x6ca, 0, 0}, {0x26c, 0, 0},  {0x26b, 0, 0},  {0x275, 0, 0}, {0x264, 0, 0}, {0x263, 0, 0},  {0x2aa, 0, 0},  {0x265, 0, 0},
    {0x2ac, 0, 0}, {0x2ab, 0, 0},  {0xf3, 0, 0},   {0xef, 0, 0},  {0x8c5, 0, 0}, {0x6c8, 0, 8},  {0x6a9, 0, 8},  {0x6a7, 0, 8},
    {0x6a8, 0, 8}, {0x245, 52, 1}, {0x6c9, 52, 5}, {0xf4, 44, 6}, {0xf0, 41, 6}, {0x54, 1, 0},   {0x55, 1, 0},   {0x1a7, 30, 0},
    {0x1a8, 30, 0}, {0x1a6, 30, 0}, {0x1a5, 30, 0}, {0x880, 4, 0}, {0x881, 4, 0}, {0x927, 4, 0}, {0x928, 4, 0}, {0x8c6, 4, 3}};
static const struct CtruNVertedRamp s_nv18[] = {{0x24c, 1, 0}, {0x254, 1, 0},  {0x253, 1, 0},  {0x229, 2, 0}, {0x228, 2, 0}, {0x19e, 1, 0},
                                                {0x17f, 10, 0}, {0x140, 10, 0}, {0x3e, 3, 0},   {0x3c, 3, 0},  {0x4cc, 7, 0}, {0x4c9, 7, 0},
                                                {0x618, 7, 0}, {0x5d5, 7, 0},  {0x5d7, 7, 0},  {0x5e3, 10, 8}};
static const struct CtruNVertedRamp s_nv19[] = {{0x81f, 70, 10}, {0x1ae, 2, 0}, {0x194, 25, 0}, {0x2ec, 11, 0}, {0x2f2, 11, 0}, {0x2f0, 11, 0}};
static const struct CtruNVertedRamp s_nv20[] = {{0x808, 6, 0}, {0xa4e, 6, 0}, {0xa4d, 6, 0}, {0x488, 65, 0}, {0x48f, 65, 0}, {0x48e, 65, 0}};
static const struct CtruNVertedRamp s_nv21[] = {{0x67, 60, 0}, {0x68, 60, 0}, {0x28f, 18, 0}, {0x18c, 18, 0}, {0x1a1, 5, 0}, {0x1a2, 5, 0}};
static const struct CtruNVertedRamp s_nv22[] = {{0x2fd, 2, 3}, {0x2c0, 2, 3}, {0x2fe, 1, 0}, {0x2ff, 1, 0}, {0x290, 5, 2}};
static const struct CtruNVertedRamp s_nv23[] = {{0x5b7, 35, 0}, {0x640, 35, 0}, {0xdac, 35, 0}, {0xdab, 35, 0}, {0xf47, 37, 0}, {0xf42, 37, 0}, {0xf10, 37, 0},
                                                {0xaf9, 2, 2},  {0xafa, 2, 2},  {0xa0d, 2, 0},  {0xa0e, 2, 0},  {0xc36, 5, 0},  {0x9f5, 5, 0}};
static const struct CtruNVertedRamp s_nv24[] = {{0x4f4, 20, 0}, {0x4cc, 20, 0}};

#define CTRU_NV(t) {t, (u8)(sizeof(t) / sizeof(t[0]))}
static const struct
{
	const struct CtruNVertedRamp *ramps;
	u8 count;
} s_ctruNVertedRamps[25] = {CTRU_NV(s_nv0),  {NULL, 0},      CTRU_NV(s_nv2),  {NULL, 0},       {NULL, 0},       CTRU_NV(s_nv5),  {NULL, 0},
                            CTRU_NV(s_nv7),  CTRU_NV(s_nv8), CTRU_NV(s_nv9),  CTRU_NV(s_nv10), CTRU_NV(s_nv11), CTRU_NV(s_nv12), CTRU_NV(s_nv13),
                            {NULL, 0},       {NULL, 0},      {NULL, 0},       {NULL, 0},       CTRU_NV(s_nv18), CTRU_NV(s_nv19), CTRU_NV(s_nv20),
                            CTRU_NV(s_nv21), CTRU_NV(s_nv22), CTRU_NV(s_nv23), CTRU_NV(s_nv24)};

/* 0x8070246c */
static int CTRU_NVertedRamp(u32 levelID, int blockID, u8 *jump, u8 *fire)
{
	int i;

	levelID &= 0xffff;
	if (levelID >= 25)
	{
		return 0;
	}
	for (i = 0; i < s_ctruNVertedRamps[levelID].count; i++)
	{
		const struct CtruNVertedRamp *r = &s_ctruNVertedRamps[levelID].ramps[i];
		if (r->blockID == blockID)
		{
			if (jump != NULL)
			{
				*jump = r->jumpFrames;
			}
			if (fire != NULL)
			{
				*fire = r->fireFrames;
			}
			return 1;
		}
	}
	return 0;
}

static u8 CTRU_ReverseIndex(u8 index, int count)
{
	return ((index != 0xff) && (index != 0)) ? (u8)(count - index) : index;
}

/* 0x8070240c, 0x80702110 and 0x807021dc: the start grid turns round and the
 * checkpoints run the other way. */
static void CTRU_NVertedLevel(struct Level *level)
{
	static struct CheckpointNode tmp[256];
	int cnt = level->cnt_restart_points;
	struct CheckpointNode *nodes = level->ptr_restart_points;
	struct mesh_info *mesh;
	u16 d0;
	int k, sum;

	if ((cnt < 1) || (nodes == NULL))
	{
		return;
	}

	for (k = 0; k < 8; k++)
	{
		u32 angle = ((u32)(u16)level->DriverSpawn[k].rot.y + 0x400) & 0xfff;
		level->DriverSpawn[k].pos.x = (s16)(level->DriverSpawn[k].pos.x + ((MATH_Sin(angle) * 0x300) >> 12));
		level->DriverSpawn[k].pos.z = (s16)(level->DriverSpawn[k].pos.z + ((MATH_Cos(angle) * 0x300) >> 12));
		level->DriverSpawn[k].rot.y = (s16)(((u32)(u16)level->DriverSpawn[k].rot.y + 0x800) & 0xfff);
	}

	if (cnt > 256)
	{
		Platform_Log("[ctru] N-Verted: %d checkpoints, more than the port reverses\n", cnt);
		return;
	}
	d0 = nodes[0].distToFinish;
	tmp[0] = nodes[0];
	for (k = 1; k < cnt; k++)
	{
		tmp[k] = nodes[cnt - k];
	}
	sum = cnt * d0;
	for (k = 0; k < cnt; k++)
	{
		u8 forward = tmp[k].nextIndex_forward;
		u8 left = tmp[k].nextIndex_left;
		tmp[k].nextIndex_forward = CTRU_ReverseIndex(tmp[k].nextIndex_backward, cnt);
		tmp[k].nextIndex_backward = CTRU_ReverseIndex(forward, cnt);
		tmp[k].nextIndex_left = CTRU_ReverseIndex(tmp[k].nextIndex_right, cnt);
		tmp[k].nextIndex_right = CTRU_ReverseIndex(left, cnt);
		tmp[k].distToFinish = (k == 0) ? d0 : (u16)(sum / cnt);
		sum -= d0;
	}
	if (cnt != 1)
	{
		tmp[0].nextIndex_forward = 1;
		tmp[0].nextIndex_backward = (u8)(cnt - 1);
		tmp[cnt - 1].nextIndex_forward = 0;
	}
	memcpy(nodes, tmp, (size_t)cnt * sizeof(nodes[0]));

	mesh = level->ptr_mesh_info;
	for (k = 0; k < mesh->numQuadBlock; k++)
	{
		struct QuadBlock *q = &mesh->ptrQuadBlockArray[k];
		u8 cp = q->checkpointIndex;
		if ((u8)(cp + 1) > 1)
		{
			s8 reversed = (s8)(cnt - cp);
			q->checkpointIndex = (u8)reversed;
			if (CTRU_NVertedRamp((u32)sdata->gGT->levelID, q->blockID, NULL, NULL) && (reversed > 2))
			{
				q->checkpointIndex = (u8)(reversed - 2);
			}
		}
	}
}

static struct
{
	u8 jump;
	u8 fire;
	s16 lastBlock;
} s_ctruRamp[4]; /* 0x8070611c */

static void CTRU_NVertedRaceStart(void)
{
	int i;

	for (i = 0; i < 4; i++)
	{
		s_ctruRamp[i].jump = 0;
		s_ctruRamp[i].fire = 0;
		s_ctruRamp[i].lastBlock = -1;
	}
	memset(s_ctruLastValid, 0, sizeof(s_ctruLastValid));
}

/* 0x807025a0: 1 while the kart is launched off a ramp it now drives up the back of. */
static int CTRU_NVertedRampFrame(int i, struct Driver *d)
{
	struct GameTracker *gGT = sdata->gGT;
	struct QuadBlock *q;
	u8 jump = 0, fire = 0;
	int id;

	if (s_ctruRamp[i].fire != 0)
	{
		s_ctruRamp[i].fire--;
		if (d != NULL)
		{
			VehFire_Increment(d, 0x3c0, 5, 0x100);
		}
		if ((s_ctruRamp[i].fire == 0) && (s_ctruRamp[i].jump != 0))
		{
			OtherFX_Play_Echo(9, 0, 1);
		}
		return 0;
	}
	if (s_ctruRamp[i].jump != 0)
	{
		s_ctruRamp[i].jump--;
		return 1;
	}
	if ((d == NULL) || ((q = d->currBlockTouching) == NULL))
	{
		return 0;
	}
	id = q->blockID;
	if (s_ctruRamp[i].lastBlock == id)
	{
		return 0;
	}
	if (CTRU_NVertedRamp((u32)(s16)gGT->levelID, id, &jump, &fire))
	{
		s_ctruRamp[i].jump = jump;
		s_ctruRamp[i].fire = fire;
		if ((id != 0) && ((q->quadFlags & 0x2200) == 0))
		{
			s_ctruRamp[i].lastBlock = (s16)id;
		}
		if ((fire == 0) && (jump != 0))
		{
			OtherFX_Play_Echo(9, 0, 1);
			VehFire_Increment(d, 0x3c0, 5, 0x100);
		}
		return 0;
	}
	if ((id != 0) && ((q->quadFlags & 0x2200) == 0))
	{
		s_ctruRamp[i].lastBlock = (s16)id;
	}
	return 0;
}

/* 0x8070285c: driving the track the normal way round is caught too. */
static void CTRU_NVertedWrongWay(struct Driver *d, int i)
{
	struct GameTracker *gGT = sdata->gGT;
	int n, t;
	u32 last, cur, prev;
	struct QuadBlock *prevQ;

	if ((d == NULL) || (d->lastValid == NULL))
	{
		return;
	}
	n = gGT->level1->cnt_restart_points;
	last = (u32)(n - 1);
	if (gGT->levelID == 10)
	{
		t = (int)last / 5;
	}
	else if (gGT->levelID == 7)
	{
		t = (int)(last * 0xd) / 0x32;
	}
	else
	{
		t = n;
	}
	prevQ = s_ctruLastValid[i];
	if (prevQ == NULL)
	{
		goto done;
	}
	cur = d->lastValid->checkpointIndex;
	if ((int)(s8)prevQ->checkpointIndex == (int)cur)
	{
		goto done;
	}
	prev = prevQ->checkpointIndex;
	if (last == cur)
	{
		if (prev < 6)
		{
			goto l97C;
		}
		if (CTRU_Abs((int)last - (int)prev) < 0x10)
		{
			goto l974;
		}
	}
	else
	{
	l974:
		if (prev == 0xff)
		{
			goto done;
		}
	l97C:
		if ((cur == 0xff) || (n - 2 <= (int)prev) || (prev < 6) || (CTRU_Abs((int)cur - (int)prev) <= t))
		{
			goto done;
		}
	}
	d->lastValid = prevQ;
	CTRU_PenaltyCaught(d);
done:
	s_ctruLastValid[i] = d->lastValid;
}

/* 0x80702730 */
static void CTRU_NVertedFrame(void)
{
	struct GameTracker *gGT = sdata->gGT;
	int i;

	for (i = 0; i < gGT->numPlyrCurrGame; i++)
	{
		struct Driver *d = gGT->drivers[i];
		if ((d != NULL) && (gGT->levelID < 0x19) && ((gGT->gameMode1 & BATTLE_MODE) == 0) &&
		    (((gGT->gameMode1 & ADVENTURE_MODE) == 0) || (gGT->levelID < NITRO_COURT)))
		{
			u32 tire = 0x2e808080;
			if (CTRU_NVertedRampFrame(i, d))
			{
				d->forcedJumpType = 2;
				d->jump_HighJumpTimerMS = 0x180;
				d->jump_InitialVelY = (s16)(d->const_JumpForce * 3);
				tire = 0x2e0c0cc2;
			}
			d->tireColor = tire;
			CTRU_NVertedWrongWay(d, i);
		}
	}
}

/* ---- Difficulty boosts (0x80703190, 0x80703268) ---- */

static int CTRU_BotCanBoost(struct Driver *d)
{
	return (d != NULL) && ((d->actionsFlagSet & ACTION_BOT) != 0) && (d->instTntRecv == NULL) && (d->clockReceive == 0) &&
	       ((d->botData.botFlags & 2) == 0);
}

static void CTRU_DifficultyFrame(void)
{
	struct GameTracker *gGT = sdata->gGT;
	int i;

	if ((u32)(g_ctruBotDifficulty - 0x280) < 0x50)
	{
		/* U-HARD: bots on the last lap keep a fire. */
		for (i = 0; i < gGT->numPlyrCurrGame + gGT->numBotsNextGame; i++)
		{
			struct Driver *d = gGT->drivers[i];
			if ((d != NULL) && ((int)gGT->numLaps - 1 <= (int)d->lapIndex) && CTRU_BotCanBoost(d))
			{
				VehFire_Increment(d, 0x3c0, 5, 0x100);
			}
		}
	}
	else if (g_ctruBotDifficulty > 0x2cf)
	{
		/* USF: the mod's loop runs over drivers 0 to the bot count. */
		for (i = 0; i <= gGT->numBotsNextGame; i++)
		{
			if (CTRU_BotCanBoost(gGT->drivers[i]))
			{
				VehFire_Increment(gGT->drivers[i], 0x3c0, 5, 0x800);
			}
		}
	}
}

/* ---- Item Chaos (0x807033cc-0x80703614) ---- */

static int s_ctruChaosTimer;    /* 0x80706070 */
static int s_ctruChaosWarpMax;  /* 0x807058f8 */

static int CTRU_ChaosTarget(struct Driver *d)
{
	int ok = 0;

	if (d != NULL)
	{
		if (d->instTntRecv != NULL)
		{
			return 0;
		}
		if (d->clockReceive == 0)
		{
			u32 bot = d->actionsFlagSet & ACTION_BOT;
			if (bot == 0)
			{
				if ((d->kartState & 0xfd) != 0)
				{
					return 0;
				}
			}
			else if ((d->botData.botFlags & 2) != 0)
			{
				return 0;
			}
			ok = 1;
			if (sdata->gGT->gameMode1 & ADVENTURE_BOSS)
			{
				return bot != 0;
			}
		}
	}
	return ok;
}

static int CTRU_CountWarpballs(void)
{
	struct Thread *t;
	int n = 0;

	for (t = sdata->gGT->threadBuckets[TRACKING].thread; t != NULL; t = t->siblingThread)
	{
		if ((t->inst != NULL) && (t->inst->model != NULL) && (t->inst->model->id == 0x36))
		{
			n++;
		}
	}
	return n;
}

static void CTRU_ItemChaosFrame(void)
{
	struct GameTracker *gGT = sdata->gGT;
	struct Driver *leader, *target;
	int i, total, finalLap, item, flags, eligible, roll;
	int wBomb, wMid, wTop;

	for (i = 0; i < gGT->numPlyrCurrGame + gGT->numBotsNextGame; i++)
	{
		struct Driver *d = gGT->drivers[i];
		if ((d != NULL) && ((u32)d->lapIndex == (u32)(gGT->numLaps - 1)))
		{
			d->numWumpas = 99;
		}
	}
	if ((gGT->levelID > 0x18) || (gGT->trafficLightsTimer >= 0))
	{
		return;
	}
	if (s_ctruChaosTimer > 0)
	{
		s_ctruChaosTimer--;
		return;
	}
	leader = gGT->driversInRaceOrder[0];
	finalLap = (leader != NULL) && ((u32)(gGT->numLaps - 1) == (u32)leader->lapIndex);
	s_ctruChaosTimer = (s_ctru.itemChaos == 1) ? 0x3c : (s_ctru.itemChaos == 3) ? 0x1e : 0x2d;
	if (finalLap)
	{
		s_ctruChaosTimer >>= 1;
	}
	roll = rand();
	i = 1;
	if ((gGT->gameMode1 & ADVENTURE_BOSS) == 0)
	{
		total = gGT->numPlyrCurrGame + gGT->numBotsNextGame;
		if (total == 0)
		{
			return;
		}
		i = roll % total;
	}
	target = gGT->drivers[i];
	eligible = CTRU_ChaosTarget(target);
	if (!eligible || (target == NULL) || (leader == NULL))
	{
		return;
	}
	if ((leader->actionsFlagSet & ACTION_BOT) == 0)
	{
		wMid = 4;
		wTop = 0xe;
	}
	else
	{
		eligible = 0;
		wMid = 2;
		wTop = 7;
	}
	wBomb = 0x1e;
	if ((target->driverRank == 0) || ((target->actionsFlagSet & ACTION_BOT) == 0))
	{
		wTop = 0;
		wMid = 0;
		wBomb = 0;
	}
	wMid = wBomb + 0x6e + wMid;
	total = wMid + wTop;
	roll = rand() % total;
	if (roll < 0xf)
	{
		item = HELD_ITEM_BOMB_1X;
	}
	else if (roll < wBomb + 0xf)
	{
		item = HELD_ITEM_MISSILE_1X;
	}
	else if (roll < wBomb + 0x4b)
	{
		item = HELD_ITEM_TNT;
	}
	else if (roll < wBomb + 0x6e)
	{
		item = HELD_ITEM_POTION;
	}
	else
	{
		item = HELD_ITEM_CLOCK;
		if (roll >= wMid)
		{
			if (CTRU_CountWarpballs() >= s_ctruChaosWarpMax)
			{
				return;
			}
			item = HELD_ITEM_WARPBALL;
			if (eligible && finalLap)
			{
				target = gGT->driversInRaceOrder[1];
			}
		}
	}
	flags = 0;
	if ((gGT->gameMode1 & ADVENTURE_BOSS) && ((u32)(item - HELD_ITEM_CLOCK) < 2))
	{
		if ((rand() & 3) == 0)
		{
			item = HELD_ITEM_TURBO;
		}
	}
	else if ((u32)(item - HELD_ITEM_TNT) < 2)
	{
		flags = ((rand() & 3) == 0) ? 4 : 0;
	}
	if (target != NULL)
	{
		VehPickupItem_ShootNow(target, item, flags);
	}
}

/* ---- Lighting (0x80703b7c-0x8070456c) ---- */

/* 0x80703fd4: the track already has a night sky. */
static int CTRU_LevelIsNight(struct Level *level)
{
	return (level->ptr_skybox == NULL) && ((level->configFlags & 1) != 0) && (level->stars.numStars > 0);
}

/* 0x80703b7c */
static void CTRU_NightSky(struct Level *level)
{
	struct GameTracker *gGT = sdata->gGT;
	u32 levelID = (u32)gGT->levelID;

	if (((levelID - 8) <= 1) || (levelID == 0xb))
	{
		return;
	}
	if (!s_ctruMirror)
	{
		gGT->renderFlags |= 8;
		level->stars.numStars = 0x300;
		level->stars.spread = 0;
		level->stars.seed = -1;
		level->stars.distance = 0x3fe;
	}
	level->configFlags |= 1;
	level->glowGradient[0].pointFrom = 0x8c;
	level->glowGradient[0].pointTo = 0x5a;
	level->glowGradient[0].colorFrom = 0x250006;
	level->glowGradient[0].colorTo = 0x47001a;
	level->glowGradient[1].pointFrom = 0x5a;
	level->glowGradient[1].pointTo = 0x3c;
	level->glowGradient[1].colorFrom = 0x47001a;
	level->glowGradient[1].colorTo = 0x130000;
	level->glowGradient[2].pointFrom = 0x3c;
	level->glowGradient[2].pointTo = -0x78;
	level->glowGradient[2].colorFrom = 0x130000;
	level->glowGradient[2].colorTo = 0;
	level->ptr_skybox = NULL;
	level->clearColorRGBA = 0;
}

/* 0x80703c48: the track's vertex colours darken, blue lifted. */
static void CTRU_NightLevel(struct Level *level, int scale, int blue)
{
	static u8 used[0x10000 / 8];
	struct mesh_info *mesh;
	int numVertex, k, j;

	CTRU_NightSky(level);
	mesh = level->ptr_mesh_info;
	numVertex = mesh->numVertex;
	if (numVertex > 0x10000)
	{
		numVertex = 0x10000;
	}
	memset(used, 0, sizeof(used));
	for (k = 0; k < mesh->numQuadBlock; k++)
	{
		struct QuadBlock *q = &mesh->ptrQuadBlockArray[k];
		int animated = 0;
		for (j = 0; j < 4; j++)
		{
			animated |= (int)((uintptr_t)q->ptr_texture_mid[j] & 1);
		}
		if (animated)
		{
			continue;
		}
		for (j = 0; j < 9; j++)
		{
			int v = (s16)q->index[j];
			if ((v >= 0) && (v < numVertex))
			{
				used[v >> 3] |= (u8)(1 << (v & 7));
			}
		}
	}
	for (k = 0; k < numVertex; k++)
	{
		struct LevVertex *v;
		u32 g;
		int b;
		if (((used[k >> 3] >> (k & 7)) & 1) == 0)
		{
			continue;
		}
		v = &mesh->ptrVertexArray[k];
		g = v->color_hi[1];
		if ((g < 0x51) || (g <= (u32)v->color_hi[0] + 0x1e) || (g <= (u32)v->color_hi[2] + 0x1e))
		{
			v->color_hi[0] = (u8)((scale * v->color_hi[0]) >> 8);
			v->color_hi[1] = (u8)((scale * g) >> 8);
			b = ((scale * v->color_hi[2]) >> 8 & 0xff) + blue;
			v->color_hi[2] = (u8)((b > 0xff) ? 0xff : b);
			v->color_lo[0] = (u8)((v->color_lo[0] * scale) >> 8);
			v->color_lo[1] = (u8)((v->color_lo[1] * scale) >> 8);
			b = ((v->color_lo[2] * scale) >> 8 & 0xff) + blue;
			v->color_lo[2] = (u8)((b > 0xff) ? 0xff : b);
		}
	}
}

/* U-DARK: the darkened colours are kept, and each frame the karts light the
 * ground around them (0x8070614c, 0x8072d24c, 0x80754350). */
static u8 (*s_ctruUdarkHi)[4];
static u8 (*s_ctruUdarkLo)[4];
static s16 *s_ctruUdarkIndex;
static int s_ctruUdarkCount; /* 0x8075434c */
static u8 s_ctruUdarkSaved;  /* 0x80767bd0 */
static s8 s_ctruUdarkLevel = -1; /* 0x80705904 */
static s8 s_ctruUdarkFew;        /* 0x80705908: fewer than 3 players */

static int CTRU_UdarkAlloc(void)
{
	if (s_ctruUdarkIndex == NULL)
	{
		s_ctruUdarkHi = malloc(CTRU_UDARK_MAX_VERTICES * 4);
		s_ctruUdarkLo = malloc(CTRU_UDARK_MAX_VERTICES * 4);
		s_ctruUdarkIndex = malloc(CTRU_UDARK_MAX_VERTICES * sizeof(s16));
		if ((s_ctruUdarkHi == NULL) || (s_ctruUdarkLo == NULL) || (s_ctruUdarkIndex == NULL))
		{
			free(s_ctruUdarkHi);
			free(s_ctruUdarkLo);
			free(s_ctruUdarkIndex);
			s_ctruUdarkHi = NULL;
			s_ctruUdarkLo = NULL;
			s_ctruUdarkIndex = NULL;
			Platform_Log("[ctru] U-DARK: no memory for the light buffers\n");
			return 0;
		}
	}
	return 1;
}

/* 0x80704220 */
static void CTRU_UdarkSave(struct Level *level)
{
	struct mesh_info *mesh = level->ptr_mesh_info;
	int n, k;

	if (s_ctruUdarkSaved || (mesh == NULL) || (mesh->ptrVertexArray == NULL) || !CTRU_UdarkAlloc())
	{
		return;
	}
	n = mesh->numVertex;
	if (n > CTRU_UDARK_MAX_VERTICES)
	{
		n = CTRU_UDARK_MAX_VERTICES;
	}
	s_ctruUdarkCount = 0;
	for (k = 0; k < n; k++)
	{
		memcpy(s_ctruUdarkHi[k], mesh->ptrVertexArray[k].color_hi, 4);
		memcpy(s_ctruUdarkLo[k], mesh->ptrVertexArray[k].color_lo, 4);
		s_ctruUdarkIndex[k] = (s16)k;
	}
	s_ctruUdarkCount = (n < 0) ? 0 : n;
	s_ctruUdarkSaved = 1;
}

/* 0x80704308 */
static void CTRU_UdarkRestore(struct Level *level)
{
	struct mesh_info *mesh = level->ptr_mesh_info;
	int k;

	if (!s_ctruUdarkSaved || (mesh == NULL) || (mesh->ptrVertexArray == NULL))
	{
		return;
	}
	for (k = 0; k < s_ctruUdarkCount; k++)
	{
		int v = s_ctruUdarkIndex[k];
		if ((v >= 0) && (v < mesh->numVertex))
		{
			memcpy(mesh->ptrVertexArray[v].color_hi, s_ctruUdarkHi[k], 4);
			memcpy(mesh->ptrVertexArray[v].color_lo, s_ctruUdarkLo[k], 4);
		}
	}
}

/* 0x807043dc */
static void CTRU_UdarkReset(struct Level *level)
{
	struct GameTracker *gGT = sdata->gGT;
	s8 few = (gGT->numPlyrCurrGame < 3);
	int same = (s_ctruUdarkLevel == (s8)gGT->levelID) && (s_ctruUdarkFew == few);

	if (same && s_ctruUdarkSaved)
	{
		CTRU_UdarkRestore(level);
	}
	s_ctruUdarkCount = 0;
	s_ctruUdarkSaved = 0;
	if (!same)
	{
		s_ctruUdarkLevel = (s8)gGT->levelID;
		s_ctruUdarkFew = few;
	}
}

/* 0x8070497c */
static void CTRU_UdarkRaceStart(struct Level *level)
{
	struct GameTracker *gGT = sdata->gGT;

	CTRU_UdarkReset(level);
	CTRU_UdarkSave(level);
	s_ctruUdarkLevel = (s8)gGT->levelID;
	s_ctruUdarkFew = (gGT->numPlyrCurrGame < 3);
}

/* 0x8070456c */
static void CTRU_UdarkFrame(struct Level *level)
{
	struct GameTracker *gGT = sdata->gGT;
	s8 few = (gGT->numPlyrCurrGame < 3);
	struct mesh_info *mesh;
	s16 box[4][6], centre[4][3];
	int radius[4];
	int n, lights, i, k;

	if ((s_ctruUdarkLevel != (s8)gGT->levelID) || (s_ctruUdarkFew != few))
	{
		CTRU_UdarkReset(level);
		CTRU_UdarkSave(level);
		s_ctruUdarkLevel = (s8)gGT->levelID;
		s_ctruUdarkFew = few;
		return;
	}
	mesh = level->ptr_mesh_info;
	if (!s_ctruUdarkSaved || (mesh == NULL) || (mesh->ptrVertexArray == NULL))
	{
		return;
	}
	CTRU_UdarkRestore(level);
	n = gGT->numPlyrCurrGame;
	lights = 0;
	for (i = 0; (i < n) && (lights < 4); i++)
	{
		struct Driver *d = gGT->drivers[i];
		s16 x, y, z, r;
		if ((d == NULL) || ((d->actionsFlagSet & ACTION_BOT) != 0))
		{
			continue;
		}
		x = (s16)(d->posCurr.x >> 8);
		y = (s16)(d->posCurr.y >> 8);
		z = (s16)(d->posCurr.z >> 8);
		r = (s16)(0x4b0 / n);
		radius[lights] = 0x4b0 / n;
		centre[lights][0] = x;
		centre[lights][2] = z;
		box[lights][0] = (s16)(x - r);
		box[lights][1] = (s16)(y - r);
		box[lights][2] = (s16)(z - r);
		box[lights][3] = (s16)(x + r);
		box[lights][4] = (s16)(r + y);
		box[lights][5] = (s16)(r + z);
		lights++;
	}
	if (lights == 0)
	{
		return;
	}
	for (k = 0; k < s_ctruUdarkCount; k++)
	{
		int v = s_ctruUdarkIndex[k];
		struct LevVertex *vert;
		int light = 0, l, c;
		if ((v < 0) || (v >= mesh->numVertex))
		{
			continue;
		}
		vert = &mesh->ptrVertexArray[v];
		for (l = 0; l < lights; l++)
		{
			int px = vert->pos.x, py = vert->pos.y, pz = vert->pos.z;
			if ((box[l][0] <= px) && (px <= box[l][3]) && (box[l][1] <= py) && (py <= box[l][4]) && (box[l][2] <= pz) && (pz <= box[l][5]))
			{
				int dx = px - centre[l][0], dz = pz - centre[l][2];
				int dist = MATH_FastSqrt((u32)(dx * dx + dz * dz), 0);
				int r = radius[l];
				if (dist < r)
				{
					int amount = 100;
					if ((dist > 9) && (r != 10))
					{
						amount = ((r - dist) * 100) / (r - 10);
					}
					if (light < amount)
					{
						light = amount;
					}
					if (light > 99)
					{
						break;
					}
				}
			}
		}
		if (light <= 0)
		{
			continue;
		}
		for (c = 0; c < 3; c++)
		{
			int hi = s_ctruUdarkHi[k][c] + light;
			int lo = s_ctruUdarkLo[k][c] + light;
			vert->color_hi[c] = (u8)((hi > 0xff) ? 0xff : hi);
			vert->color_lo[c] = (u8)((lo > 0xff) ? 0xff : lo);
		}
	}
}

/* ---- Boundless, Wall Ride, Speedway (0x80703970-0x80703acc) ---- */

static void CTRU_BoundlessLevel(struct Level *level)
{
	struct mesh_info *mesh = level->ptr_mesh_info;
	int levelID = sdata->gGT->levelID;
	int k;

	for (k = 0; k < mesh->numQuadBlock; k++)
	{
		struct QuadBlock *q = &mesh->ptrQuadBlockArray[k];
		u16 f = q->quadFlags;
		u32 t;
		if (((f & 0x40) != 0) || ((levelID == 0xb) && ((f & 0x100) != 0)))
		{
			continue;
		}
		q->quadFlags = f & 0xfdef;
		t = q->terrain_type;
		if ((s16)(f & 0xfdef) < 0)
		{
			if (t == 0xe)
			{
				q->terrain_type = 0;
				continue;
			}
			if ((q->weather_intensity == 0) && (((levelID != 3) && ((u32)(levelID - 9) > 2)) || ((f & 0x1000) == 0)))
			{
				q->quadFlags = f & 0xcdef;
			}
		}
		if ((t <= 0x14) && ((0x184296u >> t) & 1))
		{
			q->terrain_type = 0;
		}
	}
}

static void CTRU_WallRideLevel(struct Level *level)
{
	struct mesh_info *mesh = level->ptr_mesh_info;
	int k;

	for (k = 0; k < mesh->numQuadBlock; k++)
	{
		struct QuadBlock *q = &mesh->ptrQuadBlockArray[k];
		if (q->quadFlags & 0x2000)
		{
			q->quadFlags = (q->quadFlags & ~0x2000) | 0x1000;
		}
	}
}

static void CTRU_SpeedwayLevel(struct Level *level)
{
	struct mesh_info *mesh = level->ptr_mesh_info;
	int k;

	for (k = 0; k < mesh->numQuadBlock; k++)
	{
		struct QuadBlock *q = &mesh->ptrQuadBlockArray[k];
		if (q->quadFlags & 0x3000)
		{
			q->mulNormVecY = (s8)0x81;
		}
	}
}

/* 0x80704014, after the start-grid spread (CTRU_OnLevelLoaded). */
static void CTRU_ModesOnLevelLoaded(struct Level *level)
{
	int levelID = sdata->gGT->levelID;

	if (s_ctruShortcutless && (levelID < NITRO_COURT))
	{
		CTRU_ShortcutlessLevel(level);
	}
	if (g_ctruNVerted && (levelID < 0x19))
	{
		CTRU_NVertedLevel(level);
	}
	if (s_ctruLightingOn && ((levelID < 0x27) || (levelID == 0x28)) && !CTRU_LevelIsNight(level))
	{
		CTRU_NightLevel(level, s_ctru.lighting, s_ctru.lightingBlue);
	}
	if (s_ctruBoundless && (levelID < 0x1e))
	{
		CTRU_BoundlessLevel(level);
	}
	if (s_ctruWallRide && (levelID < 0x1e))
	{
		CTRU_WallRideLevel(level);
	}
	if (s_ctruSpeedway && (levelID <= 0x18))
	{
		CTRU_SpeedwayLevel(level);
	}
}

/* ---- Mirror (0x80702fac, 0x807029fc, 0x80703000) ---- */

static void CTRU_MirrorSteering(int mirrored)
{
	data.gamepadMapBtn[2].buttons = mirrored ? BTN_RIGHT : BTN_LEFT;
	data.gamepadMapBtn[3].buttons = mirrored ? BTN_LEFT : BTN_RIGHT;
}

#define CTRU_SWAP(a, b)                                                                                                                                                  \
	do                                                                                                                                                                   \
	{                                                                                                                                                                    \
		int swapTmp = (a);                                                                                                                                               \
		(a) = (b);                                                                                                                                                       \
		(b) = swapTmp;                                                                                                                                                   \
	} while (0)

/* Before the game's ordering table is drawn: each primitive of the 3D views is
 * flipped left-right (CTR-ModSDK MirrorModeV2, the mod's 0x807029fc). */
void CTRU_MirrorOT(struct GameTracker *gGT)
{
	u8 *header, *end;
	int w;

	if (!g_ctrUnlimited || !s_ctruMirror || (gGT->levelID >= 0x1e))
	{
		return;
	}
	header = (u8 *)&gGT->pushBuffer[0].ptrOT[0x3ff];
	if (RaceFlag_IsFullyOnScreen() == 1)
	{
		/* the title flag drawn behind keeps its side */
		header = (u8 *)&gGT->pushBuffer[0].ptrOT[0x3fe];
	}
	end = (u8 *)&gGT->pushBuffer[gGT->numPlyrCurrGame - 1].ptrOT[-1];
	w = gGT->pushBuffer[0].rect.w;

	while (!isendprim(header))
	{
		header = (u8 *)nextPrim(header);
		if ((header == NULL) || (header == end))
		{
			break;
		}
		if (getlen(header) == 0)
		{
			continue;
		}
		switch (getcode(header) & 0x7c)
		{
		case 0x20: /* POLY_F3 */
		case 0x48: /* LINE_F3 */
		{
			POLY_F3 *p = (POLY_F3 *)header;
			p->x0 = (s16)(w - p->x0);
			p->x1 = (s16)(w - p->x1);
			p->x2 = (s16)(w - p->x2);
			CTRU_SWAP(p->x0, p->x1);
			CTRU_SWAP(p->y0, p->y1);
			break;
		}
		case 0x24: /* POLY_FT3 */
		{
			POLY_FT3 *p = (POLY_FT3 *)header;
			p->x0 = (s16)(w - p->x0);
			p->x1 = (s16)(w - p->x1);
			p->x2 = (s16)(w - p->x2);
			CTRU_SWAP(p->x0, p->x1);
			CTRU_SWAP(p->y0, p->y1);
			CTRU_SWAP(p->u0, p->u1);
			CTRU_SWAP(p->v0, p->v1);
			break;
		}
		case 0x30: /* POLY_G3 */
		{
			POLY_G3 *p = (POLY_G3 *)header;
			p->x0 = (s16)(w - p->x0);
			p->x1 = (s16)(w - p->x1);
			p->x2 = (s16)(w - p->x2);
			CTRU_SWAP(p->x0, p->x1);
			CTRU_SWAP(p->y0, p->y1);
			CTRU_SWAP(p->r0, p->r1);
			CTRU_SWAP(p->g0, p->g1);
			CTRU_SWAP(p->b0, p->b1);
			break;
		}
		case 0x28: /* POLY_F4 */
		case 0x4c: /* LINE_F4 */
		{
			POLY_F4 *p = (POLY_F4 *)header;
			p->x0 = (s16)(w - p->x0);
			p->x1 = (s16)(w - p->x1);
			p->x2 = (s16)(w - p->x2);
			p->x3 = (s16)(w - p->x3);
			CTRU_SWAP(p->x0, p->x3);
			CTRU_SWAP(p->x1, p->x2);
			CTRU_SWAP(p->y0, p->y3);
			CTRU_SWAP(p->y1, p->y2);
			break;
		}
		case 0x38: /* POLY_G4 */
		{
			POLY_G4 *p = (POLY_G4 *)header;
			p->x0 = (s16)(w - p->x0);
			p->x1 = (s16)(w - p->x1);
			p->x2 = (s16)(w - p->x2);
			p->x3 = (s16)(w - p->x3);
			CTRU_SWAP(p->x0, p->x3);
			CTRU_SWAP(p->x1, p->x2);
			CTRU_SWAP(p->y0, p->y3);
			CTRU_SWAP(p->y1, p->y2);
			CTRU_SWAP(p->r0, p->r3);
			CTRU_SWAP(p->r1, p->r2);
			CTRU_SWAP(p->g0, p->g3);
			CTRU_SWAP(p->g1, p->g2);
			CTRU_SWAP(p->b0, p->b3);
			CTRU_SWAP(p->b1, p->b2);
			break;
		}
		case 0x2c: /* POLY_FT4 */
		{
			POLY_FT4 *p = (POLY_FT4 *)header;
			p->x0 = (s16)(w - p->x0);
			p->x1 = (s16)(w - p->x1);
			p->x2 = (s16)(w - p->x2);
			p->x3 = (s16)(w - p->x3);
			CTRU_SWAP(p->x0, p->x3);
			CTRU_SWAP(p->x1, p->x2);
			CTRU_SWAP(p->y0, p->y3);
			CTRU_SWAP(p->y1, p->y2);
			CTRU_SWAP(p->u0, p->u3);
			CTRU_SWAP(p->u1, p->u2);
			CTRU_SWAP(p->v0, p->v3);
			CTRU_SWAP(p->v1, p->v2);
			break;
		}
		case 0x34: /* POLY_GT3 */
		{
			POLY_GT3 *p = (POLY_GT3 *)header;
			p->x0 = (s16)(w - p->x0);
			p->x1 = (s16)(w - p->x1);
			p->x2 = (s16)(w - p->x2);
			CTRU_SWAP(p->x0, p->x1);
			CTRU_SWAP(p->y0, p->y1);
			CTRU_SWAP(p->u0, p->u1);
			CTRU_SWAP(p->v0, p->v1);
			CTRU_SWAP(p->r0, p->r1);
			CTRU_SWAP(p->g0, p->g1);
			CTRU_SWAP(p->b0, p->b1);
			break;
		}
		case 0x3c: /* POLY_GT4 */
		{
			POLY_GT4 *p = (POLY_GT4 *)header;
			p->x0 = (s16)(w - p->x0);
			p->x1 = (s16)(w - p->x1);
			p->x2 = (s16)(w - p->x2);
			p->x3 = (s16)(w - p->x3);
			CTRU_SWAP(p->x0, p->x3);
			CTRU_SWAP(p->x1, p->x2);
			CTRU_SWAP(p->y0, p->y3);
			CTRU_SWAP(p->y1, p->y2);
			CTRU_SWAP(p->u0, p->u3);
			CTRU_SWAP(p->u1, p->u2);
			CTRU_SWAP(p->v0, p->v3);
			CTRU_SWAP(p->v1, p->v2);
			CTRU_SWAP(p->r0, p->r3);
			CTRU_SWAP(p->r1, p->r2);
			CTRU_SWAP(p->g0, p->g3);
			CTRU_SWAP(p->g1, p->g2);
			CTRU_SWAP(p->b0, p->b3);
			CTRU_SWAP(p->b1, p->b2);
			break;
		}
		case 0x40: /* LINE_F2 */
		{
			LINE_F2 *p = (LINE_F2 *)header;
			p->x0 = (s16)(w - p->x0);
			p->x1 = (s16)(w - p->x1);
			break;
		}
		case 0x50: /* LINE_G2 */
		{
			LINE_G2 *p = (LINE_G2 *)header;
			p->x0 = (s16)(w - p->x0);
			p->x1 = (s16)(w - p->x1);
			break;
		}
		default:
			break;
		}
	}
}

/* ModSDK USE_OXIDE (in the mod's TenStages main menu stage and its cheat
 * handler): an unlocked scrapbook unlocks Oxide's icon, unlock bit 0. */
void CTRU_UnlockOxide(void)
{
	if (g_ctrUnlimited && CHECK_ADV_BIT(GAME_PROGRESS.unlocks, GAME_UNLOCK_BIT_SCRAPBOOK))
	{
		GAME_PROGRESS.unlocks[0] |= 1;
	}
}

/* ---- Per frame (0x80704a2c, after GameLogic, before the frame is drawn) ---- */

static u8 s_ctruHudMoved;

void CTRU_ModesFrame(void)
{
	struct GameTracker *gGT = sdata->gGT;
	struct GamepadSystem *pads = sdata->gGamepads;
	int i;

	if (!g_ctrUnlimited)
	{
		return;
	}

	if (!s_ctruHudMoved)
	{
		/* Side-by-side 2P (ModSDK USE_NEW2P; the mod's executable holds these
		 * tables at retail's address): player 1's HUD in the left view, player
		 * 2's in the right, and the battle "p1:00" counts at view x 0x80. */
		static const s16 sideBySide[][4] = {
		    {0, 1, 242, 181}, {0, 2, 40, 194},  {0, 3, 171, 18},  {0, 4, 195, 10},  {0, 5, 60, 191},  {0, 8, 242, 212}, {0, 12, 141, 4}, {0, 13, 166, 193},
		    {1, 0, 279, 8},   {1, 2, 299, 194}, {1, 3, 430, 18},  {1, 4, 454, 10},  {1, 5, 319, 191}, {1, 8, 501, 212}, {1, 11, -3, -2}, {1, 12, 141, 4},
		};
		for (i = 0; i < (int)(sizeof(sideBySide) / sizeof(sideBySide[0])); i++)
		{
			struct UiElement2D *element = &(sideBySide[i][0] ? data.hud_2P_P2 : data.hud_2P_P1)[sideBySide[i][1]];
			element->x = sideBySide[i][2];
			element->y = sideBySide[i][3];
		}
		sdata->Battle_EndOfRace.textPos2P[0].x = 0x80;
		sdata->Battle_EndOfRace.textPos2P[1].x = 0x80;

		/* ModSDK BoostBar's entry hook (the mod's 0x800376a0): the reserves bar
		 * goes under the 2P/4P slide meters, so they and the lap counters
		 * above them move up 6. */
		struct UiElement2D *huds[6] = {data.hud_2P_P1, data.hud_2P_P2, data.hud_4P_P1, data.hud_4P_P2, data.hud_4P_P3, data.hud_4P_P4};
		for (i = 0; i < 6; i++)
		{
			huds[i][8].y -= 6;
			huds[i][1].y -= 6;
		}
#ifdef _XBOX
		{
			extern void NativeHD_WidenSideBySideHud(void);
			NativeHD_WidenSideBySideHud();
		}
#endif
		s_ctruHudMoved = 1;
	}

#ifdef CTR_BEHOST
	// Test host only: BEHOST_CTRU="2,3,7 c2 l5 d8" switches modes on without the
	// menu (numbers = toggle rows, c = item chaos, l = lighting value, d = difficulty).
	{
		static u8 s_behostCtruDone;
		const char *spec = getenv("BEHOST_CTRU");
		if (!s_behostCtruDone && (spec != NULL) && (spec[0] != 0))
		{
			const char *s = spec;
			s_behostCtruDone = 1;
			while (*s)
			{
				char kind = 0;
				if ((*s == 'c') || (*s == 'l') || (*s == 'd'))
				{
					kind = *s++;
				}
				if ((*s >= '0') && (*s <= '9'))
				{
					int v = (int)strtol(s, (char **)&s, 10);
					if (kind == 'c')
						s_ctru.itemChaos = (s8)v;
					else if (kind == 'l')
					{
						s_ctru.lighting = (s16)v;
						s_ctru.lightingBlue = (v == CTRU_LIGHT_NIGHT) ? 0xf : 0;
					}
					else if (kind == 'd')
						CTRU_SetDifficulty(v);
					else if (v < CTRU_T_COUNT)
						s_ctru.toggles[v] = 1;
				}
				else
				{
					s++;
				}
			}
			CTRU_ApplyToggles();
			Platform_Log("[behost] ctru modes %s\n", spec);
		}
	}
#endif

	if (gGT->gameMode1 & (LOADING | GAME_CUTSCENE | END_OF_RACE | MAIN_MENU | START_OF_RACE))
	{
		CTRU_MirrorSteering(0);
	}
	if ((gGT->gameMode1 & PAUSE_ALL) != 0)
	{
		return;
	}

	CTRU_MenuInput(&pads->gamepad[0]);
	CTRU_MenuDraw();
	if ((gGT->gameMode1 & MAIN_MENU) && MM_MenuFlow_CtruTitleShown())
	{
		DecalFont_DrawLine("CTR UNLIMITED v1.0.0", 5, 0xc5, FONT_SMALL, 0x21);
		DecalFont_DrawLine("Jun 23 2025", 5, 0xce, FONT_SMALL, 0);
		DecalFont_DrawLine("18:01:08", 0xaa, 0xce, FONT_SMALL, 0);
	}
	s_ctru.gravity = s_ctruMoon ? CTRU_GRAVITY_MOON : CTRU_GRAVITY_NORMAL;

	if (gGT->gameMode1 & (LOADING | GAME_CUTSCENE | END_OF_RACE | MAIN_MENU | START_OF_RACE))
	{
		return;
	}

	if (gGT->trafficLightsTimer < 1)
	{
		s_ctru.raceStarted = 0;
	}
	else if (!s_ctru.raceStarted)
	{
		/* once per race, during the countdown */
		if (!g_ctruNVerted && s_ctruShortcutless)
		{
			CTRU_ShortcutlessRaceStart();
		}
		if (g_ctruNVerted)
		{
			CTRU_NVertedRaceStart();
		}
		if (g_ctruItemChaos)
		{
			s_ctruChaosTimer = 0xa0;
			s_ctruChaosWarpMax = (gGT->gameMode1 & ADVENTURE_BOSS) ? 3 : 5;
		}
		if (s_ctruLightingOn && (s_ctru.lighting < 0x14) && (gGT->level1 != NULL))
		{
			CTRU_UdarkRaceStart(gGT->level1);
		}
		for (i = 0; i < (int)(sizeof(data.metaPhys[0].value) / sizeof(data.metaPhys[0].value[0])); i++)
		{
			data.metaPhys[0].value[i] = s_ctru.gravity;
		}
		for (i = 0; i < gGT->numPlyrCurrGame + gGT->numBotsNextGame; i++)
		{
			if (gGT->drivers[i] != NULL)
			{
				VehBirth_SetConsts(gGT->drivers[i]);
			}
		}
		/* the 1P HUD's Wumpa shine moves with the counter */
		data.hud_1P_P1[0xc].x = s_ctruMirror ? 0xaa : 0x11e;
		s_ctru.raceStarted = 1;
	}

	CTRU_RetroFueledFrame();
	if (!s_ctru.open)
	{
		CTRU_MirrorSteering(s_ctruMirror && ((gGT->gameMode1 & (END_OF_RACE | MAIN_MENU | PAUSE_1)) == 0));
	}
	if (!g_ctruNVerted && s_ctruShortcutless)
	{
		CTRU_ShortcutlessFrame();
	}
	if (g_ctruNVerted)
	{
		CTRU_NVertedFrame();
	}
	if (g_ctruItemChaos)
	{
		CTRU_ItemChaosFrame();
	}
	CTRU_DifficultyFrame();
	if (s_ctruLightingOn && (s_ctru.lighting < 0x14) && (gGT->level1 != NULL))
	{
		CTRU_UdarkFrame(gGT->level1);
	}
	if (s_ctruFly)
	{
		for (i = 0; i < gGT->numPlyrCurrGame; i++)
		{
			struct GamepadBuffer *pad = &pads->gamepad[i];
			struct Driver *d = gGT->drivers[i];
			if (((pad->buttonsHeldCurrFrame & (BTN_L1 | BTN_TRIANGLE)) == (BTN_L1 | BTN_TRIANGLE)) && (d != NULL))
			{
				pad->buttonsHeldCurrFrame |= BTN_CROSS;
				d->forcedJumpType = 2;
				d->jump_HighJumpTimerMS = 0x180;
				d->jump_InitialVelY = (s16)(d->const_JumpForce * 3);
			}
		}
	}
	if (gGT->gameMode1 & ADVENTURE_ARENA)
	{
		DecalFont_DrawLine("Press SELECT to toggle gamemode menu", 5, 200, FONT_SMALL, 0);
	}
}
