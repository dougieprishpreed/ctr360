#include <common.h>

#ifdef CTR_NATIVE
static void MainInit_InitVisMemBspListNodes(struct VisMem *visMem, struct mesh_info *mesh)
{
	if (mesh == NULL || mesh->bspRoot == NULL)
	{
		return;
	}

	for (int playerIndex = 0; playerIndex < 4; playerIndex++)
	{
		struct VisMemBspListNode *bspList = visMem->bspList[playerIndex];

		if (bspList == NULL)
		{
			continue;
		}

		for (int bspIndex = 0; bspIndex < mesh->numBspNodes; bspIndex++)
		{
			// NOTE(aalhendi): Native 226 reads the retained BSP pointer; RenderLists only rewrites the link word.
			bspList[bspIndex].next = NULL;
			bspList[bspIndex].bsp = &mesh->bspRoot[bspIndex];
		}
	}
}
#endif

void MainInit_VisMem(struct GameTracker *gGT)
{
	struct VisMem *visMem = gGT->level1->visMem;
	gGT->visMem1 = visMem;

#ifdef CTR_NATIVE
	extern void RenderAllLevelGeometry_ResetViewLists(void);
	RenderAllLevelGeometry_ResetViewLists();
#endif

	if (visMem == NULL)
	{
		return;
	}

	for (int i = 0; i < gGT->numPlyrCurrGame; i++)
	{
		visMem->visLeafSrc[i] = NULL;
		visMem->visFaceSrc[i] = NULL;
		visMem->visOVertSrc[i] = NULL;
		visMem->visSCVertSrc[i] = NULL;
	}

#ifdef CTR_NATIVE
	MainInit_InitVisMemBspListNodes(visMem, gGT->level1->ptr_mesh_info);
#endif
}

void MainInit_RainBuffer(struct GameTracker *gGT)
{
	u8 numPlyr = gGT->numPlyrCurrGame;

	if (numPlyr == 0)
	{
		return;
	}

	for (int i = 0; i < numPlyr; i++)
	{
		struct RainBuffer *dst = &gGT->rainBuffer[i];
		const u32 *srcWords = (const u32 *)(const void *)&gGT->level1->rainBuffer;
		u32 *dstWords = (u32 *)(void *)dst;

		for (int word = 0; word < (int)(sizeof(struct RainBuffer) / sizeof(u32)); word += 4)
		{
			dstWords[word + 0] = srcWords[word + 0];
			dstWords[word + 1] = srcWords[word + 1];
			dstWords[word + 2] = srcWords[word + 2];
			dstWords[word + 3] = srcWords[word + 3];
		}

		dst->numParticles_curr /= numPlyr;
		dst->numParticles_max = (s16)((u16)dst->numParticles_max / numPlyr);
	}
}

static int MainInit_GetPrimMemSize(struct GameTracker *gGT)
{
	int levelID;

	// adv garage
	if (gGT->levelID == ADVENTURE_GARAGE)
	{
		return 0x1b800;
	}

	// main menu
	if ((gGT->gameMode1 & MAIN_MENU) != 0)
	{
		return 0x17c00;
	}

	levelID = gGT->levelID;

	switch (gGT->numPlyrCurrGame)
	{
	case 0:
		return 0x25800;

	case 1:
		if ((gGT->gameMode1 & ADVENTURE_ARENA) != 0)
		{
			return 0x1c000;
		}

		if ((u32)(levelID - INTRO_RACE_TODAY) < 9)
		{
			return 0x1e000;
		}

		if (levelID < GEM_STONE_VALLEY)
		{
			return data.primMem_SizePerLEV_1P[levelID] << 10;
		}

		return 0x17c00;

	case 2:
		if (levelID < GEM_STONE_VALLEY)
		{
			return data.primMem_SizePerLEV_2P[levelID] << 10;
		}

		return 0x1e000;

	case 3:
	case 4:
		if (levelID < GEM_STONE_VALLEY)
		{
			return data.primMem_SizePerLEV_4P[levelID] << 10;
		}

		return 0x25800;

	default:
		return 0;
	}
}

void MainInit_PrimMem(struct GameTracker *gGT)
{
	int size = MainInit_GetPrimMemSize(gGT);

	/* CTR Unlimited fills the rest of its 8 MB with primitives once a track is in
	 * (CTR-ModSDK USE_MOREPRIM, stage 7). Here the buffers are made before the
	 * level loads, so they take a fixed 512 KB each instead: room for a 1P level
	 * in each of four views, inside the larger memory pack. */
	if (g_ctrUnlimited && (size != 0) && (gGT->levelID <= CITADEL_CITY) && (size < 0x80000))
	{
		size = 0x80000;
	}

	if (size == 0)
	{
		return;
	}

	MainDB_PrimMem(&gGT->db[0].primMem, size);
	MainDB_PrimMem(&gGT->db[1].primMem, size);
}

void MainInit_JitPoolsReset(struct GameTracker *gGT)
{
	JitPool_Clear(&gGT->JitPools.thread);
	JitPool_Clear(&gGT->JitPools.instance);
	JitPool_Clear(&gGT->JitPools.smallStack);
	JitPool_Clear(&gGT->JitPools.mediumStack);
	JitPool_Clear(&gGT->JitPools.largeStack);
	JitPool_Clear(&gGT->JitPools.particle);
	JitPool_Clear(&gGT->JitPools.oscillator);
	JitPool_Clear(&gGT->JitPools.rain);
}

void MainInit_OTMem(struct GameTracker *gGT)
{
	int size;
	u32 gameMode = gGT->gameMode1;

	if ((gameMode & MAIN_MENU) != 0)
	{
		size = 0x1800;
		goto EndFunc;
	}

	if ((gameMode & ADVENTURE_ARENA) != 0)
	{
		size = 0x2c00;
		goto EndFunc;
	}

	if ((gameMode & BATTLE_MODE) != 0)
	{
		size = 0x8000;
		goto EndFunc;
	}

	// 1P/2P mode
	if (gGT->numPlyrCurrGame < 3)
	{
		size = 0x2000;
		goto EndFunc;
	}

	// 3P/4P mode
	size = 0x3000;

EndFunc:

	/* CTR Unlimited (Multiplayer Maxed) */
	if (g_ctrUnlimited)
	{
		size = 0x20000;
	}

	MainDB_OTMem(&gGT->db[0].otMem, size);
	MainDB_OTMem(&gGT->db[1].otMem, size);

	// 0x1000 per player, plus 0x18 for linking
	size = ((gGT->numPlyrCurrGame) << 0xC) | 0x18;
	gGT->otSwapchainDB[0] = MEMPACK_AllocMem(size, NULL); // "ot1"
	gGT->otSwapchainDB[1] = MEMPACK_AllocMem(size, NULL); // "ot2"
}

void MainInit_JitPoolsNew(struct GameTracker *gGT)
{
	u32 gameMode = gGT->gameMode1;
	int poolScale = 0x800;
	if ((gameMode & ADVENTURE_ARENA) == 0)
	{
		poolScale = 0x1000;
		if ((gameMode & MAIN_MENU) != 0)
		{
			poolScale = 0x400;
		}
	}

	int renderBucketSize = 0x800;
	if ((gameMode & ADVENTURE_ARENA) == 0)
	{
		renderBucketSize = 0x1000;
		if ((gameMode & MAIN_MENU) != 0)
		{
			renderBucketSize = 0x400;
			if (gGT->levelID == ADVENTURE_GARAGE)
			{
				renderBucketSize = 0x800;
			}
		}
	}

	MEMPACK_PushState();

	JitPool_Init(&gGT->JitPools.thread, (renderBucketSize * 3) >> 7, sizeof(struct Thread), rdata.s_ThreadPool);
	JitPool_Init(&gGT->JitPools.instance, renderBucketSize >> 5, sizeof(struct Instance) + (sizeof(struct InstDrawPerPlayer) * gGT->numPlyrCurrGame),
	             rdata.s_InstancePool);
	JitPool_Init(&gGT->JitPools.smallStack, (poolScale * 0x19) >> 10, THREAD_SMALL_STACK_SIZE, rdata.s_SmallStackPool);
	JitPool_Init(&gGT->JitPools.mediumStack, poolScale >> 7, THREAD_MEDIUM_STACK_SIZE, rdata.s_MediumStackPool);

	int numDriver = poolScale >> 9;
	if ((gameMode & MAIN_MENU) != 0)
	{
		numDriver = 4;
	}
	JitPool_Init(&gGT->JitPools.largeStack, numDriver, THREAD_LARGE_STACK_SIZE, rdata.s_LargeStackPool);

	int numParticle = poolScale >> 5;
	JitPool_Init(&gGT->JitPools.particle, numParticle, sizeof(struct Particle), rdata.s_ParticlePool);
	JitPool_Init(&gGT->JitPools.oscillator, numParticle, 0x18, rdata.s_OscillatorPool);
	JitPool_Init(&gGT->JitPools.rain, poolScale >> 9, sizeof(struct RainLocal), rdata.s_RainPool);

#ifndef CTR_NATIVE
	gGT->ptrRenderBucketInstance = MEMPACK_AllocMem(renderBucketSize, NULL);
#else
	// NOTE(aalhendi): Native reuses static RDATA scratch for existing PC memory headroom.
	gGT->ptrRenderBucketInstance = (void *)((u32)&rdata.s_STATIC_GNORMALZ[0] + 148);
#endif

	for (int i = 0; i < 3; i++)
	{
		struct JitPool *pool = (struct JitPool *)((char *)&gGT->JitPools.smallStack + (sizeof(struct JitPool) * i));
		int *pointer = (int *)pool->free.first;
		while (pointer != (int *)0x0)
		{
			*(int **)(pointer + 2) = pointer + 2;
			pointer = (int *)*pointer;
		}
	}

#ifdef CTR_NATIVE
	{
		// Twice the largest retail need (garage 1P, 24000 words); see MainDB_GetNativeClipBytes.
		static u32 s_nativeClipBuffers[2 * 24000];
		u32 bytes = MainDB_GetNativeClipBytes(gGT->levelID, gGT->numPlyrCurrGame);
		u32 players = (gGT->numPlyrCurrGame > 0) ? (u32)gGT->numPlyrCurrGame : 1u;
		if (bytes * players > sizeof(s_nativeClipBuffers))
			Platform_LogError("[init] clip buffers need %u bytes, have %u\n", (unsigned)(bytes * players), (unsigned)sizeof(s_nativeClipBuffers));
		for (int i = 0; i < gGT->numPlyrCurrGame; i++)
		{
			data.PtrClipBuffer[i] = (bytes * players <= sizeof(s_nativeClipBuffers)) ? (void *)((u8 *)s_nativeClipBuffers + i * bytes)
			                                                                      : MEMPACK_AllocMem(bytes, NULL);
		}
	}
#else
	for (int i = 0; i < gGT->numPlyrCurrGame; i++)
	{
		data.PtrClipBuffer[i] = MEMPACK_AllocMem(MainDB_GetClipSize(gGT->levelID, gGT->numPlyrCurrGame) << 2, NULL);
	}
#endif

	// session 9: the boot freeze lands somewhere after the JitPool inits, which
	// have no probes of their own - this marker says the pool/clip-buffer tail
	// completed.
	Platform_Log("[trace] pi done free=%d\n", (int)MEMPACK_GetFreeBytes());
}

void MainInit_Drivers(struct GameTracker *gGT)
{
	u8 numPlyrCurrGame = gGT->numPlyrCurrGame;
	u8 numDrivers;
	int gameMode = gGT->gameMode1;

	for (int i = 0; i < 8; i++)
	{
		gGT->drivers[i] = NULL;
	}

	gGT->numBotsNextGame = 0;

	if ((gameMode & (GAME_CUTSCENE | ADVENTURE_ARENA | MAIN_MENU)) == 0)
	{
		BOTS_Adv_AdjustDifficulty();
	}

	GhostReplay_Init1();

	if (LOAD_IsOpen_RacingOrBattle())
	{
		RB_MinePool_Init();
	}

	// Spawn all players,
	// This MUST be in reverse order,
	// because of threadBucket linked list order
	for (int i = numPlyrCurrGame - 1; i >= 0; i--)
	{
		gGT->drivers[i] = VehBirth_Player(i);
	}

	// spawn all AIs
	if ((
	        // exclude cutscene, relic, Time Trial,
	        // Adventure Hub, Main Menu, Battle
	        ((gameMode & 0x2c122020) == 0) &&

	        // numPlyrCurrGame requires AIs
	        (numPlyrCurrGame < 3)) &&
	    (
	        // in Arcade or Adventure
	        (gameMode & (ARCADE_MODE | ADVENTURE_MODE)) != 0))
	{
		// If you're in Boss Mode
		// 0x80000000
		if (gameMode < 0)
		{
			numDrivers = numPlyrCurrGame + 1;
		}

		// Purple Gem Cup
		else if (

		    // If you are in Adventure cup
		    ((gameMode & ADVENTURE_CUP) != 0) &&

		    // purple gem cup
		    (gGT->cup.cupID == 4))
		{
			numDrivers = numPlyrCurrGame + 4;
		}

		else if (numPlyrCurrGame == 1)
		{
			numDrivers = 8;
		}

		else // if (numPlyrCurrGame == 2)
		{
			numDrivers = 6;
		}

		// Spawn AIs
		for (int i = numPlyrCurrGame; i < numDrivers; i++)
		{
			// spawn an AI at this character index
			// (CTR Unlimited's N-Verted races without them)
			if (!(g_ctrUnlimited && g_ctruNVerted))
			{
				BOTS_Driver_Init(i);
			}
		}
	}

	// If number of AIs is not zero
	if (gGT->numBotsNextGame != 0)
	{
		// Init AI engine sounds
		EngineAudio_InitOnce(0x10, HOWL_SFX_CENTER_NO_DISTORTION);
		EngineAudio_InitOnce(0x11, HOWL_SFX_CENTER_NO_DISTORTION);
	}

	// if this is main menu
	if ((gameMode & MAIN_MENU) != 0)
	{
		// fill up 4 players
		for (int i = numPlyrCurrGame; i < 4; i++)
		{
			gGT->drivers[i] = VehBirth_Player(i);
		}
	}

	// if you're in time trial, not main menu, not cutscene.
	// basically, if you're in time trial gameplay
	if ((gameMode & GAME_MODE_TIME_TRIAL_GAMEPLAY_MASK) == TIME_TRIAL)
	{
		GhostReplay_Init2();

		GhostTape_Start();

#if defined(CTR_NATIVE)
		struct Model **humanPlyrDriverModel = &gGT->threadBuckets[PLAYER].thread->inst->model;

		// that's characterIDs[1] from the MPK
		// humanGhost = *humanPlyrDriverModel,

		// then replace with intended P1 model
		*humanPlyrDriverModel = data.driverModelExtras[0].model;
#endif
	}
}

static void MainInit_TraceDemoInit(struct GameTracker *gGT, const char *step)
{
#ifdef CTR_NATIVE
	if (gGT->boolDemoMode && gGT->levelID == CRASH_COVE)
		Platform_Log("[probe] hb demo-init f=%d step=%s\n", (int)sdata->frameCounter, step);
#endif
}

void MainInit_FinalizeInit(struct GameTracker *gGT)
{
	int i;
	int numPlyr;
	struct Driver *d;
	struct Level *lev1;
	struct Instance *inst;

	// === Naughty Dog Bug ===
	// Quitting a race while heldItem is warpball,
	// never resets this flag, and then the game
	// can not give warpball again until you reboot
	gGT->gameMode1 &= ~(WARPBALL_HELD);

	// enable collisions with all temporary walls
	// (adv hub doors, tiger temple teeth, etc)
	sdata->doorAccessFlags = 0;

	// add a bookmark
	MEMPACK_PushState();

	gGT->pushBuffer[0].distanceToScreen_PREV = 0x100;
	gGT->pushBuffer[0].distanceToScreen_CURR = 0x100;

	memset(gGT->threadBuckets, 0, sizeof(gGT->threadBuckets));
	gGT->threadBuckets[STATIC].boolCantPause = 1;
	gGT->threadBuckets[WARPPAD].boolCantPause = 1;
	gGT->threadBuckets[CAMERA].boolCantPause = 1;
	gGT->threadBuckets[HUD].boolCantPause = 1;

	// particles
	gGT->particleList_ordinary = NULL;
	gGT->particleList_heatWarp = NULL;
	gGT->numParticles = 0;

	// deadc0ed, FUN_8006c684
	// RNG stuff
	gGT->deadcoed_struct.state0 = 0x30215400;
	gGT->deadcoed_struct.state1 = 0x493583fe;

	for (i = 0; i < 12; i++)
	{
		gGT->DecalMP[i].inst = NULL;
		*(s16 *)&gGT->DecalMP[i].data[0] = 1000;

		gGT->DecalMP[i].ptrOT1 = 0;
		gGT->DecalMP[i].ptrOT2 = 0;
	}

	MainInit_JitPoolsReset(gGT);

	lev1 = gGT->level1;

#if defined(CTR_NATIVE)
	// NOTE(aalhendi): Native menu LEVs may publish no restart table.
	if (lev1->ptr_restart_points != NULL)
#endif
	// 0x1d7c
	{
		gGT->trackLength_x_numLaps_x_8 = lev1->ptr_restart_points[0].distToFinish * gGT->numLaps * 8;
	}

	MainInit_TraceDemoInit(gGT, "drivers-enter");
	MainInit_Drivers(gGT);
	MainInit_TraceDemoInit(gGT, "drivers-exit");

	// assume 1P fov
	numPlyr = 1;

	// if you are not in main menu
	if ((gGT->gameMode1 & MAIN_MENU) == 0)
	{
		numPlyr = gGT->numPlyrCurrGame;
	}

	// Initialize four PushBuffer, 4 main screens
	PushBuffer_Init(&gGT->pushBuffer[0], 0, numPlyr);
	PushBuffer_Init(&gGT->pushBuffer[1], 1, numPlyr);
	PushBuffer_Init(&gGT->pushBuffer[2], 2, numPlyr);
	PushBuffer_Init(&gGT->pushBuffer[3], 3, numPlyr);

	struct PushBuffer *pb;

	pb = &gGT->pushBuffer_UI;
	PushBuffer_Init(pb, 0, 1);

	pb->rot.x = 0x800;
	PushBuffer_SetPsyqGeom(pb);
	PushBuffer_SetMatrixVP(pb);

	if ((gGT->hudFlags & HUD_FLAG_INIT_UI_INSTANCES) != 0)
	{
		UI_INSTANCE_InitAll();
	}

	gGT->unk1cac[4] = 2;

	for (i = 0; i < 8; i++)
	{
		// get pointer to player structure of each driver
		d = gGT->drivers[i];

		// if pointer is not nullptr
		if (d == NULL)
		{
			continue;
		}

		inst = d->instSelf;
		if (inst != 0)
		{
			inst->scale = (SVec3){0xccc, 0xccc, 0xccc};
		}

		if (i < gGT->numPlyrCurrGame)
		{
			CAM_Init(&gGT->cameraDC[i], i, d, &gGT->pushBuffer[i]);

			// freeze camera of P1, only in main menu
			if (((gGT->gameMode1 & MAIN_MENU) == 0) || (i < 1))
			{
				// remove frozen camera flag
				gGT->cameraDC[i].flags &= ~CAMERA_FLAG_FROZEN;
			}
			else
			{
				gGT->cameraDC[i].flags |= CAMERA_FLAG_FROZEN;
			}
		}
	}

	if (gGT->levelID == MAIN_MENU_LEVEL)
	{
		// 30 seconds
		gGT->demoCountdownTimer = 900;
	}

	// copy InstDef to InstancePool
	MainInit_TraceDemoInit(gGT, "lev-instances-enter");
	CTRU_Crates_BeforeInstances(lev1);
	INSTANCE_LevInitAll(lev1->ptrInstDefs, lev1->numInstances);
	CTRU_Crates_AfterInstances(lev1);
	MainInit_TraceDemoInit(gGT, "lev-instances-exit");

	// Debug_ToggleNormalSpawn == normal spawn
	if (gGT->Debug_ToggleNormalSpawn != 0)
	{
		MainInit_TraceDemoInit(gGT, "game-start-enter");
		MainGameStart_Initialize(gGT, 1);
		MainInit_TraceDemoInit(gGT, "game-start-exit");

		if (gGT->boolDemoMode != 0)
		{
			for (i = 0; i < gGT->numPlyrCurrGame; i++)
			{
				BOTS_Driver_Convert(gGT->drivers[i]);
			}
		}
	}

	// execute all camera thread update functions
	MainInit_TraceDemoInit(gGT, "camera-enter");
	ThTick_RunBucket(gGT->threadBuckets[CAMERA].thread);
	MainInit_TraceDemoInit(gGT, "camera-exit");

// dont write unused variables
#if 0
    // lev -> clearColor rgb
    sdata->LevClearColorRGB[0] = (u32)(char *)(lev1->clearColorRGBA)[0];
    sdata->LevClearColorRGB[1] = (u32)(char *)(lev1->clearColorRGBA)[1];
    sdata->LevClearColorRGB[2] = (u32)(char *)(lev1->clearColorRGBA)[2];
#endif

	// This level color remains a raw PSX byte image in the cooked disc.
	// The retail packed store spans isbg/r0/g0/b0; copy its RGB bytes.
	for (i = 0; i < 2; i++)
	{
		gGT->db[i].drawEnv.isbg = 0;
		gGT->db[i].drawEnv.r0 = ((const u8 *)&lev1->clearColorRGBA)[0];
		gGT->db[i].drawEnv.g0 = ((const u8 *)&lev1->clearColorRGBA)[1];
		gGT->db[i].drawEnv.b0 = ((const u8 *)&lev1->clearColorRGBA)[2];
	}

	if ((gGT->numPlyrCurrGame == 1) && (lev1->clearColor[0].enable != 0) && (lev1->clearColor[1].enable != 0))
	{
		// set isbg of both DBs to false
		gGT->db[0].drawEnv.isbg = 0;
		gGT->db[1].drawEnv.isbg = 0;
	}
	else
	{
		// set isbg of both DBs to true
		gGT->db[0].drawEnv.isbg = 1;
		gGT->db[1].drawEnv.isbg = 1;
	}

	if (lev1 != NULL)
	{
		if (lev1->ptr_mesh_info != NULL)
		{
			LevInstDef_UnPack(lev1->ptr_mesh_info);
		}
	}

	MainInit_VisMem(gGT);

	MainInit_RainBuffer(gGT);

	// animates water, 1P mode
	AnimateWater1P(gGT->timer, lev1->numWaterVertices, lev1->ptr_water, lev1->ptr_tex_waterEnvMap, lev1->visOVertSrc);

	gGT->pushBuffer_UI.fadeFromBlack_desiredResult = 0x1000;
	gGT->pushBuffer_UI.fade_step = 0x200;

	numPlyr = gGT->numPlyrCurrGame;

	// stars
	gGT->stars.numStars = (s16)(lev1->stars.numStars / numPlyr);
	gGT->stars.spread = lev1->stars.spread;
	gGT->stars.seed = lev1->stars.seed;
	gGT->stars.distance = lev1->stars.distance;

	// confetti
	gGT->confetti.numParticles_currWord = 0;
	gGT->confetti.numParticles_max = 0;
	gGT->confetti.vanishRate = 0;
	gGT->confetti.velY = -10;

	for (i = 0; i < 4; i++)
	{
		gGT->winnerIndex[i] = 0;
	}

#if 0
    BOTS_EmptyFunc();
#endif

	if ((gGT->gameMode1 & GAME_CUTSCENE) != 0)
	{
		// freecam mode
		gGT->cameraDC[0].cameraMode = CAMERA_MODE_FREECAM;

		// disable all HUD flags
		gGT->hudFlags = 0;

		CS_Cutscene_Start();
	}

	if ((gGT->gameMode1 & ADVENTURE_ARENA) != 0)
	{
		// 0
		if (gGT->podiumRewardID != NOFUNC)
		{
			CS_Podium_FullScene_Init();
		}
	}

	PickupBots_Init();
}

int MainInit_StringToLevID(char *str)
{
	for (int levelID = 0; levelID < 0x41; levelID++)
	{
		char *debugName = data.metaDataLEV[levelID].name_Debug;

		if (strncmp(debugName, str, strlen(debugName)) == 0)
		{
			return levelID;
		}
	}

	return 0;
}

void MainInit_VRAMClear()
{
	DRAWENV drawEnv;

	struct
	{
		int a;
		u32 fill; // GPU FILL, black: the PSX command word 0x02000000
		s16 c, d, e, f;
	} commands;

	SetDefDrawEnv(&drawEnv, 0, 0, 0x400, 0x200);
	drawEnv.dfe = '\x01';
	PutDrawEnv(&drawEnv);

	commands.a = 0x3ffffff;
	// One control word, so the opcode is P_TAG.code in either byte order (two s16 halves put it in the
	// wrong byte on the console, which then skipped both clears).
	CtrGpu_WriteControlWord(&commands.fill, 0x02000000);
	commands.c = 0;
	commands.d = 0;
	commands.e = 0x3ff;
	commands.f = 0x1ff;
	DrawOTag(&commands);

	commands.d = 0x1ff;
	commands.f = 1;
	DrawOTag(&commands);
}

// Native wraps the VRAM page moves in a platform frame for presentation.
void MainInit_VRAMDisplay()
{
	RECT r;
	DR_MOVE move;

	s16 x[2];
	s16 y[2];

	x[0] = 0;
	x[1] = 0x100;

	y[0] = 0;
	y[1] = 0x128;

	for (int i = 0; i < 2; i++)
	{
		for (int j = 0; j < 2; j++)
		{
			r.x = x[i] + 0x200;
			r.y = 0x10c;
			r.w = 0x100;
			r.h = 0xd8;

			SetDrawMove(&move, &r, x[i], y[j]);

			move.tag |= 0xffffff;

			DrawOTag(&move);
			DrawSync(0);
		}
	}

#ifdef CTR_NATIVE
	Platform_PresentVRAMDisplay();
#endif
}
