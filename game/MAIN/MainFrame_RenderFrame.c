#include <common.h>

#if defined(CTR_NATIVE) && defined(CTR_INTERNAL)
#include <platform/native_perf.h>
#define MAINFRAME_PERF_BEGIN(bucket) NativePerf_BeginScope(bucket)
#define MAINFRAME_PERF_END(bucket)   NativePerf_EndScope(bucket)
#else
#define MAINFRAME_PERF_BEGIN(bucket) ((void)0)
#define MAINFRAME_PERF_END(bucket)   ((void)0)
#endif

#ifdef CTR_INTERNAL
volatile int gCtrDebugSkipLevelGeometry = 0;
#endif

#ifdef CTR_NATIVE
extern const u8 *g_nativeLevelPrimStart;
extern const u8 *g_nativeLevelPrimEnd;
#endif

static void MainFrame_TraceLateRender(const char *step)
{
#ifdef CTR_NATIVE
#if defined(CTR_BEHOST) || defined(CTR_XSDK)
	/* Behost and console stage timing ([debug] stage_time), and the watchdog's stage name. */
	Platform_WatchStage(step);
#endif
	static int demoStart = -1;
	if (!Platform_TraceEnabled(CTR_TRACE_WATCH)) return;
	if (sdata->gGT->levelID == CRASH_COVE && sdata->Loading.stage == LOAD_IDLE)
	{
		int frame = (int)sdata->frameCounter;
		if (demoStart < 0) demoStart = frame;
		if (frame - demoStart <= 1200)
			Platform_Log("[probe] hb demo-render f=%d age=%d step=%s demo=%d\n", frame, frame - demoStart, step, (int)sdata->gGT->boolDemoMode);
	}
	if ((sdata->frameCounter >= 1708 && sdata->frameCounter <= 1722) ||
	    (sdata->frameCounter >= 3500 && sdata->frameCounter <= 3600))
		Platform_Log("[probe] hb render f=%d step=%s\n", (int)sdata->frameCounter, step);
#endif
}

#if defined(CTR_NATIVE)
#include <platform/native_renderer.h>

// Native still renders immediately through PsyCross, so keep the host GPU's
// active draw/display envs in step with the retail DB selected this frame.
static void RenderSubmit_DrawNative(struct GameTracker *gGT)
{
	PutDrawEnv(&gGT->backBuffer->drawEnv);
	gGT->frontBuffer = &gGT->db[1 - gGT->swapchainIndex];
	PutDispEnv(&gGT->frontBuffer->dispEnv);

	gGT->bool_DrawOTag_InProgress = 1;
	CTRU_MirrorOT(gGT);
	DrawOTag(&gGT->pushBuffer[0].ptrOT[0x3ff]);
}
#endif

void MainFrame_RenderFrame(struct GameTracker *gGT, struct GamepadSystem *gGamepads)
{
	struct Level *lev = gGT->level1;
	struct mesh_info *ptr_mesh_info = 0;
	MainFrame_TraceLateRender("enter");

	MAINFRAME_PERF_BEGIN(NATIVE_PERF_BUCKET_MAINFRAME_SETUP);
	DrawUnpluggedMsg(gGT, gGamepads);
	MainFrame_TraceLateRender("unplugged-exit");
	DrawFinalLap(gGT);
	MainFrame_TraceLateRender("final-lap-exit");

	ElimBG_HandleState(gGT);
	MainFrame_TraceLateRender("elim-bg-exit");

	if (lev != 0)
	{
		ptr_mesh_info = lev->ptr_mesh_info;
	}

	if ((gGT->renderFlags & RENDER_FLAG_VISMEM_REFRESH_MASK) != 0)
	{
		MainFrame_TraceLateRender("visibility-enter");
		MainFrame_VisMemFullFrame(gGT, gGT->level1);
		MainFrame_TraceLateRender("visibility-exit");
	}


	if ((gGT->renderFlags & RENDER_FLAG_DRAW_LEVEL) != 0)
	{
		if (gGT->visMem1 != 0)
		{
			if (lev != 0)
			{
				MainFrame_TraceLateRender("texture-cycle-enter");
				CTR_CycleTex_LEV(lev->ptr_anim_tex, gGT->timer);
				MainFrame_TraceLateRender("texture-cycle-exit");
			}
		}
	}

	if ((sdata->ptrActiveMenu != 0) || ((gGT->gameMode1 & END_OF_RACE) != 0))
	{
		RECTMENU_CollectInput();
	}

	if (sdata->ptrActiveMenu != 0)
	{
		if (sdata->Loading.stage == LOAD_IDLE)
		{
			RECTMENU_ProcessState();
		}
	}

	MainFrame_TraceLateRender("menu-exit");
	RainLogic(gGT);
	MainFrame_TraceLateRender("rain-exit");
	DropRain_MakeSound(gGT);
	MenuHighlight();
	MAINFRAME_PERF_END(NATIVE_PERF_BUCKET_MAINFRAME_SETUP);
	MainFrame_TraceLateRender("setup-exit");

	MAINFRAME_PERF_BEGIN(NATIVE_PERF_BUCKET_MAINFRAME_EFFECTS);
	RenderAllWeather(gGT);
	RenderAllConfetti(gGT);
	if (((gGT->renderFlags & RENDER_FLAG_STARS) != 0) && (gGT->stars.numStars != 0))
	{
		RenderStars(&gGT->pushBuffer[0], &gGT->backBuffer->primMem, &gGT->stars, gGT->numPlyrCurrGame);
	}

	if (((gGT->renderFlags & RENDER_FLAG_MULTIPLAYER_DECALS) != 0) && (gGT->numPlyrCurrGame > 1))
	{
		DecalMP_01(gGT);
	}
	MAINFRAME_PERF_END(NATIVE_PERF_BUCKET_MAINFRAME_EFFECTS);

	MAINFRAME_PERF_BEGIN(NATIVE_PERF_BUCKET_MAINFRAME_HUD);
	RenderAllHUD(gGT);
	MAINFRAME_PERF_END(NATIVE_PERF_BUCKET_MAINFRAME_HUD);

	MAINFRAME_PERF_BEGIN(NATIVE_PERF_BUCKET_MAINFRAME_EFFECTS);
	RenderAllBeakerRain(gGT);

	RenderAllBoxSceneSplitLines(gGT);
	MainFrame_TraceLateRender("effects-exit");
	MAINFRAME_PERF_END(NATIVE_PERF_BUCKET_MAINFRAME_EFFECTS);

	MAINFRAME_PERF_BEGIN(NATIVE_PERF_BUCKET_MAINFRAME_QUEUE_INSTANCES);
	RenderBucket_QueueAllInstances(gGT);
	MAINFRAME_PERF_END(NATIVE_PERF_BUCKET_MAINFRAME_QUEUE_INSTANCES);

	MAINFRAME_PERF_BEGIN(NATIVE_PERF_BUCKET_MAINFRAME_EFFECTS);
	RenderAllNormalParticles(gGT);

	RenderDispEnv_World(gGT); // == RenderDispEnv_World ==

	if (((gGT->renderFlags & RENDER_FLAG_MULTIPLAYER_DECALS) != 0) && (gGT->numPlyrCurrGame > 1))
	{
		DecalMP_02(gGT);
	}

	RenderAllFlag0x40(gGT); // I need a better name
	RenderAllTitleDPP(gGT);
	MAINFRAME_PERF_END(NATIVE_PERF_BUCKET_MAINFRAME_EFFECTS);

	MAINFRAME_PERF_BEGIN(NATIVE_PERF_BUCKET_MAINFRAME_EXECUTE_INSTANCES);
	RenderBucket_ExecuteAllInstances(gGT);
	MainFrame_TraceLateRender("instances-exit");
	MAINFRAME_PERF_END(NATIVE_PERF_BUCKET_MAINFRAME_EXECUTE_INSTANCES);

	MAINFRAME_PERF_BEGIN(NATIVE_PERF_BUCKET_MAINFRAME_EFFECTS);
	RenderAllTires(gGT);
	MainFrame_TraceLateRender("tires-exit");

	RenderAllShadows(gGT);
	MainFrame_TraceLateRender("shadows-exit");

	RenderAllHeatParticles(gGT);
	MainFrame_TraceLateRender("heat-exit");

	PushBuffer_FadeAllWindows();
	MainFrame_TraceLateRender("fade-exit");
	MAINFRAME_PERF_END(NATIVE_PERF_BUCKET_MAINFRAME_EFFECTS);

	if (((gGT->renderFlags & RENDER_FLAG_DRAW_LEVEL) != 0) && (ptr_mesh_info != 0))
	{
#ifdef CTR_INTERNAL
		if (gCtrDebugSkipLevelGeometry == 0)
#endif
		{
			MAINFRAME_PERF_BEGIN(NATIVE_PERF_BUCKET_MAINFRAME_LEVEL_GEOMETRY);
			MainFrame_TraceLateRender("geometry-enter");
			// [graphics] close_seams and near_geometry (native_gpu.c) act on the
			// polygons written here.
			g_nativeLevelPrimStart = (const u8 *)gGT->backBuffer->primMem.cursor;
			RenderAllLevelGeometry(gGT, lev, ptr_mesh_info);
			g_nativeLevelPrimEnd = (const u8 *)gGT->backBuffer->primMem.cursor;
			MainFrame_TraceLateRender("geometry-exit");
			MAINFRAME_PERF_END(NATIVE_PERF_BUCKET_MAINFRAME_LEVEL_GEOMETRY);
		}

		MAINFRAME_PERF_BEGIN(NATIVE_PERF_BUCKET_MAINFRAME_POST_LEVEL);
		RenderDispEnv_World(gGT); // == RenderDispEnv_World ==

		if (((gGT->hudFlags & HUD_FLAG_RACE_HUD) != 0) && (gGT->numPlyrCurrGame > 1))
		{
			UI_RenderFrame_Wumpa3D_2P3P4P(gGT);
		}

		if (((gGT->renderFlags & RENDER_FLAG_MULTIPLAYER_DECALS) != 0) && (gGT->numPlyrCurrGame > 1))
		{
			DecalMP_03(gGT);
		}

		int dotLightsLoadReady = sdata->Loading.stage != LOAD_REQUESTED;

		if (
		    // if not cutscene
		    // if not in adventure arena
		    // if not in main menu
		    ((gGT->gameMode1 & (GAME_CUTSCENE | ADVENTURE_ARENA | MAIN_MENU)) == 0) && dotLightsLoadReady)
		{
			DotLights_AudioAndVideo(gGT);
		}

		if ((gGT->renderFlags & RENDER_FLAG_SPLIT_SCREEN_LINES) != 0)
		{
			WindowBoxLines(gGT);

			WindowDivsionLines(gGT);
		}

		// if game is not loading
		if (sdata->Loading.stage == LOAD_IDLE)
		{
			// If game is not paused
			if ((gGT->gameMode1 & PAUSE_ALL) == 0)
			{
				PickupBots_Update();
			}

#if defined(CTR_NATIVE)
			// NOTE(aalhendi): Native menu/adventure-hub LEVs may publish no
			// restart table. Retail lap stats assume the table exists whenever
			// this caller reaches them; keep the retail lap path intact.
			if ((gGT->level1 != NULL) && (gGT->level1->ptr_restart_points != NULL) && (gGT->level1->cnt_restart_points != 0))
			{
				PlayLevel_UpdateLapStats();
			}
#else
			PlayLevel_UpdateLapStats();
#endif
		}
		MAINFRAME_PERF_END(NATIVE_PERF_BUCKET_MAINFRAME_POST_LEVEL);
	}

	MainFrame_TraceLateRender("level-exit");
	// If in main menu, or in adventure arena,
	// or in End-Of-Race menu
	if ((gGT->gameMode1 & (ADVENTURE_ARENA | END_OF_RACE | MAIN_MENU)) != 0)
	{
		MAINFRAME_PERF_BEGIN(NATIVE_PERF_BUCKET_MAINFRAME_REFRESHCARD);
		RefreshCard_Entry();
		MAINFRAME_PERF_END(NATIVE_PERF_BUCKET_MAINFRAME_REFRESHCARD);
	}

	// clear swapchain
	if (((gGT->renderFlags & RENDER_FLAG_CLEAR_BACK_BUFFER) != 0) && ((lev->clearColor[0].enable != 0) || (lev->clearColor[1].enable != 0)))
	{
		MAINFRAME_PERF_BEGIN(NATIVE_PERF_BUCKET_MAINFRAME_CLEAR_SCREEN);
		CAM_ClearScreen(gGT);
		MAINFRAME_PERF_END(NATIVE_PERF_BUCKET_MAINFRAME_CLEAR_SCREEN);
	}

	MAINFRAME_PERF_BEGIN(NATIVE_PERF_BUCKET_MAINFRAME_UI);
	if ((gGT->renderFlags & RENDER_FLAG_CHECKERED_FLAG) != 0)
	{
		RaceFlag_DrawSelf();
	}

	RenderDispEnv_UI(gGT);
	MAINFRAME_PERF_END(NATIVE_PERF_BUCKET_MAINFRAME_UI);

	MAINFRAME_PERF_BEGIN(NATIVE_PERF_BUCKET_MAINFRAME_RENDER_VSYNC);
#if defined(CTR_XSDK)
	// NOTE: The console draws the frame before its VBlank and gives the GPU
	// the scene then, to draw while the CPU waits; after the wait RenderSubmit
	// only flips. Drawn after the wait, as retail does, the GPU sat idle
	// through it.
	MainFrame_TraceLateRender("ui-exit");
	RenderSubmit_DrawNative(gGT);
	MainFrame_TraceLateRender("native-draw-exit");
	NativeRenderer_SubmitScene();
#endif
	MainFrame_TraceLateRender("vsync-enter");
	RenderVSYNC(gGT);
	MainFrame_TraceLateRender("vsync-exit");
	MAINFRAME_PERF_END(NATIVE_PERF_BUCKET_MAINFRAME_RENDER_VSYNC);

#ifndef CTR_NATIVE
	RenderFMV();
#endif

	RenderSubmit(gGT);
	MainFrame_TraceLateRender("submit-exit");
}

void DrawUnpluggedMsg(struct GameTracker *gGT, struct GamepadSystem *gGamepads)
{
	int posY;
	int lngArrStart;
	int skipMainMenuTopLevel;
	RECT window;
	int i;

	skipMainMenuTopLevel = 0;

	if (LOAD_IsOpen_MainMenu())
	{
		// if main menu is open, assume 230 loaded,
		// quit if menu is at highest level (no ptrNext to draw)
		// maybe a member of D230.c?
		if (sdata->ptrActiveMenu == (struct RectMenu *)0x800B4540)
		{
			skipMainMenuTopLevel = ((*(int *)0x800b4548 & 0x10) == 0);
		}
	}

	// dont draw error in cutscene, if no controllers are missing currently,
	// in demo mode, or at the highest main-menu level.
	if ((gGT->gameMode1 & GAME_CUTSCENE) != 0)
	{
		return;
	}

	if (MainFrame_HaveAllPads(gGT->numPlyrNextGame))
	{
		return;
	}

	if (gGT->boolDemoMode != 0)
	{
		return;
	}

	if (skipMainMenuTopLevel != 0)
	{
		return;
	}

	// position of error
	posY = data.errorPosY[sdata->errorMessagePosIndex];

	// "Controller 1" or "Controller 2"
	lngArrStart = 0;

	window.x = 0xffec;
	window.y = posY - 3;
	window.w = 0x228;
	window.h = 0;

	// if more than 2 players, or if multitap used
	if ((gGT->numPlyrNextGame > 2) || (gGamepads->slotBuffer[0].controllerData == (PAD_ID_MULTITAP << 4)))
	{
		// change to "1A", "1B", "1C", "1D",
		lngArrStart = 2;
	}

	for (i = 0; i < gGT->numPlyrNextGame; i++)
	{
		struct ControllerPacket *ptrControllerPacket = gGamepads->gamepad[i].ptrControllerPacket;

		if (ptrControllerPacket != 0)
		{
			if (ptrControllerPacket->plugged == PLUGGED)
			{
				continue;
			}
		}

		// if controller is unplugged

		DecalFont_DrawLine(sdata->lngStrings[data.lngIndex_gamepadUnplugged[lngArrStart + i]], 0x100, posY + window.h, FONT_SMALL, (JUSTIFY_CENTER | ORANGE));

		// add for each line
		window.h += 8;
	}

	DecalFont_DrawLine(sdata->lngStrings[LNG_PLEASE_INSERT_A_CONTROLLER], 0x100, posY + window.h, FONT_SMALL, (JUSTIFY_CENTER | ORANGE));

	// add for each line
	window.h += 8;

	// add 3 pixels above, 3 pixels bellow
	window.h += 6;

	RECTMENU_DrawInnerRect(&window, 1, gGT->backBuffer->otMem.uiOT);
}

void DrawFinalLap(struct GameTracker *gGT)
{
	int i;
	int textTimer;
	struct PushBuffer *pb;

	int startX;
	int endX;
	int posY;

	SVec2 resultPos;

	// number of players
	for (i = 0; i < 4; i++)
	{
		// time remaining in animation
		textTimer = sdata->finalLapTextTimer[i];

		// skip if not drawing "FINAL LAP"
		if (textTimer == 0)
		{
			continue;
		}

		// turn "time remaining" into "time elapsed",
		// 90 frames total in animation, 1.5 seconds
		textTimer = 90 - textTimer;

		// camera
		pb = &gGT->pushBuffer[i];

		// << 0x10, >> 0x12
		posY = pb->rect.h / 4;

		// fly from right to center
		if (textTimer <= 10)
		{
			startX = pb->rect.w + 100;
			endX = pb->rect.w / 2;

			goto DrawFinalLapString;
		}

		// sit in center
		if (textTimer <= 0x50)
		{
			startX = pb->rect.w / 2;
			endX = startX;

			// for duration
			textTimer -= 10;

			goto DrawFinalLapString;
		}

		// fly from center to left
		startX = pb->rect.w / 2;
		endX = -100;
		textTimer -= 0x50;

	DrawFinalLapString:

		UI_Lerp2D_Linear(CTR_VECTOR_DATA(&(resultPos)), (s16)startX, (s16)posY, (s16)endX, (s16)posY, textTimer, 10);

		// need to specify OT, or else "FINAL LAP" will draw on top of character icons,
		// and by doing this, "FINAL LAP" draws under the character icons instead
		DecalFont_DrawLineOT(sdata->lngStrings[LNG_FINAL_LAP], resultPos.x, resultPos.y, FONT_BIG, (JUSTIFY_CENTER | ORANGE), pb->ptrOT);

		sdata->finalLapTextTimer[i]--;
	}
}

void RainLogic(struct GameTracker *gGT)
{
	int i;
	struct QuadBlock *camQB;
	int numPlyrCurrGame;

	numPlyrCurrGame = gGT->numPlyrCurrGame;

	for (i = 0; i < numPlyrCurrGame; i++)
	{
		PushBuffer_UpdateFrustum(&gGT->pushBuffer[i]);

		camQB = gGT->cameraDC[i].ptrQuadBlock;

		// skip if camera isn't over quadblock
		if (camQB == 0)
		{
			continue;
		}

		// assume numPlayers is never zero,
		// assume weather_intensity is always valid

		gGT->rainBuffer[i].numParticles_max = (camQB->weather_intensity << 2) / numPlyrCurrGame;

		gGT->rainBuffer[i].vanishRate = (camQB->weather_vanishRate << 2) / numPlyrCurrGame;
	}
}

void MenuHighlight()
{
	int fc;
	int trig;

	fc = sdata->frameCounter << 7;
	trig = MATH_Sin(fc);

	trig = (trig << 6) >> 0xc;

	// sine curve of green, plus base color
	ColorCode_SetPacked(&sdata->menuRowHighlight_Normal, ((trig + 0x40) * 0x100) | 0x80);
	ColorCode_SetPacked(&sdata->menuRowHighlight_Green, ((trig + 0xA0) * 0x100) | 0x400040);
}

void RenderAllWeather(struct GameTracker *gGT)
{
	int numPlyrCurrGame = gGT->numPlyrCurrGame;

	// only if rain is enabled
	if ((gGT->renderFlags & RENDER_FLAG_RAIN) == 0)
	{
		return;
	}

	// only for single player,
	// probably Naughty Dog's last-minute hack
	if (numPlyrCurrGame > 1)
	{
		return;
	}

	RenderWeather(&gGT->pushBuffer[0], &gGT->backBuffer->primMem, &gGT->rainBuffer[0], numPlyrCurrGame, gGT->gameMode1 & PAUSE_ALL);
}

void RenderAllConfetti(struct GameTracker *gGT)
{
	int i;
	int numWinners = gGT->numWinners;

	// only if confetti is enabled
	if ((gGT->renderFlags & RENDER_FLAG_CONFETTI) == 0)
	{
		return;
	}

	// only if someone needs confetti
	if (numWinners == 0)
	{
		return;
	}

	for (i = 0; i < numWinners; i++)
	{
		DrawConfetti(&gGT->pushBuffer[gGT->winnerIndex[i]], &gGT->backBuffer->primMem, &gGT->confetti, gGT->frameTimer_Confetti, gGT->gameMode1 & PAUSE_ALL);
	}
}

void RenderAllHUD(struct GameTracker *gGT)
{
	int hudFlags;
	int gameMode1;

	hudFlags = gGT->hudFlags;
	gameMode1 = gGT->gameMode1;

	// if drawing intro-race title bars
	if ((gGT->numPlyrCurrGame == 1) && ((hudFlags & HUD_FLAG_INTRO_RACE_TITLE_BARS) != 0) && ((gameMode1 & START_OF_RACE) != 0))
	{
		UI_RaceStart_IntroText1P();
	}

	// if not drawing intro-race title bars
	else
	{
		// if no hud
		if ((hudFlags & HUD_FLAG_RACE_HUD) == 0)
		{
			// if standings
			if ((hudFlags & HUD_FLAG_CUP_STANDINGS) != 0)
			{
				UI_CupStandings_InputAndDraw();
			}
		}

		// if hud
		else
		{
			// if not adv hub
			if ((gameMode1 & ADVENTURE_ARENA) == 0)
			{
				// if not drawing end of race
				if (
				    // end of race is not reached
				    ((gameMode1 & END_OF_RACE) == 0) ||

				    // cooldown after end of race not expired
				    (gGT->timerEndOfRaceVS != 0))
				{
					// not crystal challenge
					if ((gameMode1 & CRYSTAL_CHALLENGE) == 0)
					{
						UI_RenderFrame_Racing();
					}

					// if crystal challenge
					else
					{
						UI_RenderFrame_CrystChall();
					}
				}

				// drawing end of race
				else
				{
					if ((u32)(sdata->Loading.stage + 5) > 1)
					{
						if ((gameMode1 & CRYSTAL_CHALLENGE) == 0)
						{
							if ((gameMode1 & TIME_TRIAL) == 0)
							{
								if ((gameMode1 & ARCADE_MODE) == 0)
								{
									if ((gameMode1 & RELIC_RACE) == 0)
									{
										if ((gameMode1 & ADVENTURE_MODE) != 0)
										{
											AA_EndEvent_DrawMenu();
										}
										else if ((gGT->gameMode2 & CUP_ANY_KIND) == 0)
										{
											VB_EndEvent_DrawMenu();
										}
										else
										{
											gGT->hudFlags = (hudFlags & HUD_FLAG_CLEAR_RACE_HUD_MASK) | HUD_FLAG_CUP_STANDINGS;
										}
									}
									else
									{
										RR_EndEvent_DrawMenu();
									}
								}
								else
								{
									AA_EndEvent_DrawMenu();
								}
							}
							else
							{
								TT_EndEvent_DrawMenu();
							}
						}
						else
						{
							CC_EndEvent_DrawMenu();
						}
					}

					return;
				}
			}

			// if adv hub
			else
			{
				// load on last frame of waiting to load 232,
				// leave transition at 1 (see later in func),
				// and load the 232 overlay
				if (gGT->overlayTransition > 1)
				{
					gGT->overlayTransition--;
					if (gGT->overlayTransition == 1)
					{
						LOAD_OvrThreads(2);
					}
				}

				// if 233 is still loaded
				if (!LOAD_IsOpen_AdvHub())
				{
					// if any transition is over
					if (gGT->pushBuffer_UI.fadeFromBlack_currentValue > 0xfff)
					{
						UI_RenderFrame_AdvHub();
					}
				}

				// if 232 overlay is loaded
				else
				{
					// if any transition is over
					if (gGT->pushBuffer_UI.fadeFromBlack_currentValue > 0xfff)
					{
						AH_Map_Main();

						if (sdata->AkuHint_RequestedHint != -1
#ifdef CTR_NATIVE
						    /* Keep the hint request pending until the existing batch
						     * releases the inactive pack. Starting the mask here
						     * could clear a hub preload and append behind its callback,
						     * which switches the allocator back to the current hub. */
						    && !sdata->load_inProgress && !sdata->queueLength && sdata->queueReady
#endif
						   )
						{
							AH_MaskHint_Start(sdata->AkuHint_RequestedHint, sdata->AkuHint_boolInterruptWarppad);

							// erase submitted request
							sdata->AkuHint_RequestedHint = -1;
							sdata->AkuHint_boolInterruptWarppad = 0;
						}
					}

					// if first frame of transition to 232
					if (gGT->overlayTransition != 0)
					{
						gGT->overlayTransition = 0;

						INSTANCE_LevDelayedLInBs(gGT->level1->ptrInstDefs, gGT->level1->numInstances);

						// allow instances again
						gGT->gameMode2 &= ~(NO_LEV_INSTANCE);

						// fade transition
						gGT->pushBuffer_UI.fadeFromBlack_desiredResult = 0x1000;
						gGT->pushBuffer_UI.fade_step = 0x2aa;
					}
				}
			}
		}
	}
}

void RenderAllBeakerRain(struct GameTracker *gGT)
{
	int numPlyrCurrGame = gGT->numPlyrCurrGame;

	// only if beaker rain is enabled
	if ((gGT->renderFlags & RENDER_FLAG_BEAKER_RAIN) == 0)
	{
		return;
	}

	// only for 1P/2P
	if (numPlyrCurrGame > 2)
	{
		return;
	}

	RedBeaker_RenderRain(&gGT->pushBuffer[0], &gGT->backBuffer->primMem, &gGT->JitPools.rain, numPlyrCurrGame, gGT->gameMode1 & PAUSE_ALL);
}

void RenderAllBoxSceneSplitLines(struct GameTracker *gGT)
{
	// Check 233 overlay, cause levelID is set and MainFrame_RenderFrame runs before 233 loads.
	if (LOAD_IsOpen_Podiums())
	{
		if (gGT->levelID == NAUGHTY_DOG_CRATE)
		{
			CS_BoxScene_InstanceSplitLines();
		}
	}
}

void RenderBucket_QueueAllInstances(struct GameTracker *gGT)
{
	int lod;
	int *RBI;
	int numPlyrCurrGame = gGT->numPlyrCurrGame;

	if ((gGT->renderFlags & RENDER_FLAG_RENDER_BUCKET) == 0)
	{
		return;
	}

	lod = numPlyrCurrGame - 1;
	if ((gGT->gameMode1 & RELIC_RACE) != 0)
	{
		lod |= 4;
	}

	RBI = RenderBucket_QueueLevInstances(&gGT->cameraDC[0], &gGT->backBuffer->otMem, gGT->ptrRenderBucketInstance, (u8)sdata->LOD[lod], numPlyrCurrGame,
	                                     gGT->gameMode1 & PAUSE_ALL);

	RBI = RenderBucket_QueueNonLevInstances(gGT->JitPools.instance.taken.first, &gGT->backBuffer->otMem, (void *)RBI, (u8)sdata->LOD[lod], numPlyrCurrGame,
	                                        gGT->gameMode1 & PAUSE_ALL);

	// null terminator at end of list
	*RBI = 0;

	{
		extern u32 g_ctr360_qdAtt;
		extern u32 g_ctr360_qdQueued;
		extern u32 g_ctr360_qdDrop[9];
		static u32 s_qall = 0;
		if ((s_qall++ % 30) == 0)
		{
			Platform_Log("[probe] qall att=%u q=%u d=%u,%u,%u,%u,%u,%u,%u,%u,%u lodm=%08x L=%08x,%08x,%08x,%08x,%08x\n",
			             (unsigned)g_ctr360_qdAtt, (unsigned)g_ctr360_qdQueued,
			             (unsigned)g_ctr360_qdDrop[0], (unsigned)g_ctr360_qdDrop[1],
			             (unsigned)g_ctr360_qdDrop[2], (unsigned)g_ctr360_qdDrop[3],
			             (unsigned)g_ctr360_qdDrop[4], (unsigned)g_ctr360_qdDrop[5],
			             (unsigned)g_ctr360_qdDrop[6], (unsigned)g_ctr360_qdDrop[7],
			             (unsigned)g_ctr360_qdDrop[8],
			             (unsigned)sdata->LOD[lod],
			             (unsigned)sdata->LOD[0], (unsigned)sdata->LOD[1],
			             (unsigned)sdata->LOD[2], (unsigned)sdata->LOD[3],
			             (unsigned)sdata->LOD[4]);
			g_ctr360_qdAtt = 0;
			g_ctr360_qdQueued = 0;
			g_ctr360_qdDrop[0] = 0;
			g_ctr360_qdDrop[1] = 0;
			g_ctr360_qdDrop[2] = 0;
			g_ctr360_qdDrop[3] = 0;
			g_ctr360_qdDrop[4] = 0;
			g_ctr360_qdDrop[5] = 0;
			g_ctr360_qdDrop[6] = 0;
			g_ctr360_qdDrop[7] = 0;
			g_ctr360_qdDrop[8] = 0;
		}
	}
}

void RenderAllNormalParticles(struct GameTracker *gGT)
{
	int i;

	if ((gGT->renderFlags & RENDER_FLAG_PARTICLES) == 0)
	{
		return;
	}

	for (i = 0; i < gGT->numPlyrCurrGame; i++)
	{
		Particle_RenderList(&gGT->pushBuffer[i], gGT->particleList_ordinary);
	}
}

void RenderDispEnv_World(struct GameTracker *gGT)
{
	int i;
	struct PushBuffer *pb;
	for (i = 0; i < gGT->numPlyrCurrGame; i++)
	{
		pb = &gGT->pushBuffer[i];
		PushBuffer_SetDrawEnv_Normal(&pb->ptrOT[0x3ff], pb, gGT->backBuffer, 0, 0);
	}
}

// I need a better name
void RenderAllFlag0x40(struct GameTracker *gGT)
{
	if ((gGT->renderFlags & RENDER_FLAG_EFFECT_BUCKETS) == 0)
	{
		return;
	}

	if (LOAD_IsOpen_RacingOrBattle())
	{
		RB_Player_ToggleInvisible();
		RB_Player_ToggleFlicker();
		RB_Burst_ProcessBucket(gGT->threadBuckets[BURST].thread);
		RB_Blowup_ProcessBucket(gGT->threadBuckets[BLOWUP].thread);

		RB_Spider_DrawWebs(gGT->threadBuckets[SPIDER].thread, &gGT->pushBuffer[0]);
		RB_Follower_ProcessBucket(gGT->threadBuckets[FOLLOWER].thread);
		RB_StartText_ProcessBucket(gGT->threadBuckets[STARTTEXT].thread);
	}

	if (LOAD_IsOpen_AdvHub())
	{
		if ((gGT->gameMode1 & ADVENTURE_ARENA) != 0)
		{
			AH_WarpPad_AllWarppadNum();
		}
	}

	VehTurbo_ProcessBucket(gGT->threadBuckets[TURBO].thread);

	int i;
	struct PushBuffer *pb;
	for (i = 0; i < gGT->numPlyrCurrGame; i++)
	{
		pb = &gGT->pushBuffer[i];
		VehGroundSkids_Main(gGT->threadBuckets[PLAYER].thread, pb);
		VehGroundSkids_Main(gGT->threadBuckets[ROBOT].thread, pb);
	}
}

void RenderAllTitleDPP(struct GameTracker *gGT)
{
	if ((gGT->gameMode1 & MAIN_MENU) == 0)
	{
		return;
	}
	if (!LOAD_IsOpen_MainMenu())
	{
		return;
	}
	MM_Title_SetTrophyDPP();
}

void RenderBucket_ExecuteAllInstances(struct GameTracker *gGT)
{
	if ((gGT->renderFlags & RENDER_FLAG_RENDER_BUCKET) == 0)
	{
		return;
	}

	RenderBucket_Execute(gGT->ptrRenderBucketInstance, &gGT->backBuffer->primMem);
}

void RenderAllTires(struct GameTracker *gGT)
{
	int numPlyrCurrGame;
	struct PrimMem *gGT_primMem;

	if ((gGT->renderFlags & RENDER_FLAG_TIRES) == 0)
	{
		return;
	}

	gGT_primMem = &gGT->backBuffer->primMem;
	numPlyrCurrGame = gGT->numPlyrCurrGame;

	if (gGT->threadBuckets[PLAYER].thread != 0)
	{
		DrawTires_Solid(gGT->threadBuckets[PLAYER].thread, gGT_primMem, numPlyrCurrGame);
		DrawTires_Reflection(gGT->threadBuckets[PLAYER].thread, gGT_primMem, numPlyrCurrGame);
	}

	if (gGT->numBotsNextGame != 0)
	{
		DrawTires_Solid(gGT->threadBuckets[ROBOT].thread, gGT_primMem, numPlyrCurrGame);
		DrawTires_Reflection(gGT->threadBuckets[ROBOT].thread, gGT_primMem, numPlyrCurrGame);
	}

	if (gGT->threadBuckets[GHOST].thread != 0)
	{
		DrawTires_Solid(gGT->threadBuckets[GHOST].thread, gGT_primMem, numPlyrCurrGame);
		DrawTires_Reflection(gGT->threadBuckets[GHOST].thread, gGT_primMem, numPlyrCurrGame);
	}
}

void RenderAllShadows(struct GameTracker *gGT)
{
	if ((gGT->renderFlags & RENDER_FLAG_SHADOWS) == 0)
	{
		return;
	}
	VehGroundShadow_Main();
}

void RenderAllHeatParticles(struct GameTracker *gGT)
{
	if ((gGT->renderFlags & RENDER_FLAG_HEAT_EFFECT) == 0)
	{
		return;
	}

	Torch_Main(gGT->particleList_heatWarp, &gGT->pushBuffer[0], &gGT->backBuffer->primMem, gGT->numPlyrCurrGame, gGT->swapchainIndex * 0x128);
}

static s32 RenderAllLevelGeometry_ScaleDistanceShift8(s32 distToScreen, s32 scale)
{
	s32 product = CTR_MipsMulLo(distToScreen, scale);

	if (product < 0)
	{
		product = CTR_MipsAddLo(product, 0xff);
	}

	return CTR_MipsSra(product, 8);
}

/* The visibility lists last from frame to frame: while a view's camera is over
 * no track (a jump off a ramp) and its kart's quadblock has no list, the view
 * keeps its last one. The 1P level files hold player 1's lists alone, and with
 * every view rebuilding those, such a view drew with the list the view before it
 * had left, another player's: track blinked out mid-jump. Players 2-4 keep lists
 * of their own here, swapped into slot 0 while their view is drawn. */
enum
{
	CTRU_VIEW_LIST_WORDS = 0x400, // 32,768 quadblocks, BSP nodes or animated vertices
};

static struct CtruViewLists
{
	int *src[4];
	int leaf[CTRU_VIEW_LIST_WORDS];
	int face[CTRU_VIEW_LIST_WORDS];
	int overt[CTRU_VIEW_LIST_WORDS];
	int scvert[CTRU_VIEW_LIST_WORDS];
} s_ctruViewLists[3];

/* A new level (MainInit_VisMem). */
void RenderAllLevelGeometry_ResetViewLists(void)
{
	memset(s_ctruViewLists, 0, sizeof(s_ctruViewLists));
}

static int RenderAllLevelGeometry_ViewListsFit(const struct Level *level1, const struct mesh_info *mesh)
{
	const int most = CTRU_VIEW_LIST_WORDS * 32;
	return (mesh->numBspNodes <= most) && (mesh->numQuadBlock <= most) && (level1->numWaterVertices <= most) && (level1->numSCVert <= most);
}

/* Trades slot 0's lists and their sources with a view's; again puts them back. */
static void RenderAllLevelGeometry_SwapViewLists(struct VisMem *visMem, struct CtruViewLists *view, int *lists[4])
{
	int **slotLists[4] = {&visMem->visLeafList[0], &visMem->visFaceList[0], &visMem->visOVertList[0], &visMem->visSCVertList[0]};
	int **slotSrcs[4] = {&visMem->visLeafSrc[0], &visMem->visFaceSrc[0], &visMem->visOVertSrc[0], &visMem->visSCVertSrc[0]};
	int k;
	for (k = 0; k < 4; k++)
	{
		int *list = *slotLists[k];
		int *src = *slotSrcs[k];
		*slotLists[k] = lists[k];
		*slotSrcs[k] = view->src[k];
		lists[k] = list;
		view->src[k] = src;
	}
}

/* CTR Unlimited's Multiplayer Maxed (CTR-ModSDK USE_HIGHMP, MainFrame_08_RenderFrame.c): every
 * split-screen view draws the level as the 1P view does, from the 1P level files, whose visibility
 * lists exist for one player only. Each view in turn stands in as player 1: its driver and camera
 * take slot 0, slot 0's visibility is rebuilt for it, and the level, sky and glow are drawn into
 * its own push buffer. The depth thresholds come from player 1's view, as the mod's do. */
static void RenderAllLevelGeometry_EachViewAs1P(struct GameTracker *gGT, struct Level *level1, struct mesh_info *ptr_mesh_info)
{
	int ownLists = (gGT->visMem1 != NULL) && RenderAllLevelGeometry_ViewListsFit(level1, ptr_mesh_info);
	struct MainRenderLevelGeometryScratch *scratch = CTR_SCRATCHPAD_PTR(struct MainRenderLevelGeometryScratch, 0);
	int numPlyrCurrGame = gGT->numPlyrCurrGame;
	struct Driver *d0 = gGT->drivers[0];
	struct CameraDC dc0;
	s32 distToScreen;
	int i;
#if defined(CTR_NATIVE) && (!defined(_XBOX) || defined(CTR_BEHOST))
	/* Test aids: CTR_TEST_SHAREDVIS=1 draws every view from player 1's lists,
	 * CTR_TEST_VISLOG=1 logs what each view has to draw. */
	static int s_visLog = -1, s_sharedVis;
	if (s_visLog < 0)
	{
		s_visLog = getenv("CTR_TEST_VISLOG") != NULL;
		s_sharedVis = getenv("CTR_TEST_SHAREDVIS") != NULL;
	}
	if (s_sharedVis) ownLists = 0;
#endif

	memcpy(&dc0, &gGT->cameraDC[0], sizeof(struct CameraDC));

	if ((level1->configFlags & 4) == 0)
	{
		/* The water any view shows, as retail's 2-4 player versions do. */
		int *own = gGT->visMem1->visOVertList[0];
		if (!ownLists || (numPlyrCurrGame < 2))
			AnimateWater1P(gGT->timer, level1->numWaterVertices, level1->ptr_water, level1->ptr_tex_waterEnvMap, own);
		else if (numPlyrCurrGame == 2)
			AnimateWater2P(gGT->timer, level1->numWaterVertices, level1->ptr_water, level1->ptr_tex_waterEnvMap, own, s_ctruViewLists[0].overt);
		else if (numPlyrCurrGame == 3)
			AnimateWater3P(gGT->timer, level1->numWaterVertices, level1->ptr_water, level1->ptr_tex_waterEnvMap, own, s_ctruViewLists[0].overt,
			               s_ctruViewLists[1].overt);
		else
			AnimateWater4P(gGT->timer, level1->numWaterVertices, level1->ptr_water, level1->ptr_tex_waterEnvMap, own, s_ctruViewLists[0].overt,
			               s_ctruViewLists[1].overt, s_ctruViewLists[2].overt);
	}
	else
	{
		AnimateQuad(gGT->timer << 7, level1->numSCVert, level1->ptrSCVert, gGT->visMem1->visSCVertList[0]);
		for (i = 1; ownLists && (i < numPlyrCurrGame); i++)
			AnimateQuad(gGT->timer << 7, level1->numSCVert, level1->ptrSCVert, s_ctruViewLists[i - 1].scvert);
	}

	if ((gGT->levelID == ADVENTURE_GARAGE) || (((gGT->gameMode1 & GAME_CUTSCENE) != 0) && (gGT->levelID != INTRO_CRASH)))
	{
		scratch->depthScale = 0x1e00;
		scratch->bspLodDistanceThreshold = 0x640;
		scratch->textureLodDepthThreshold0 = 0x640;
		scratch->textureLodDepthThreshold1 = 0x500;
		scratch->topLevelNearDepthThreshold = 0x280;
		scratch->recursiveNearDepthThreshold = 0x140;
		scratch->fullDynamicFadeDepthStart = scratch->bspLodDistanceThreshold + MAIN_RENDER_LEVEL_GEOMETRY_FULL_DYNAMIC_FADE_OFFSET;
	}
	else
	{
		distToScreen = gGT->pushBuffer[0].distanceToScreen_PREV;
		scratch->depthScale = RenderAllLevelGeometry_ScaleDistanceShift8(distToScreen, 0x2080);
		scratch->bspLodDistanceThreshold = CTR_MipsMulLo(distToScreen, 0x1a);
		scratch->textureLodDepthThreshold0 = CTR_MipsMulLo(distToScreen, 0x18);
		scratch->textureLodDepthThreshold1 = CTR_MipsMulLo(distToScreen, 0xc);
		scratch->topLevelNearDepthThreshold = CTR_MipsMulLo(distToScreen, 7);
		scratch->recursiveNearDepthThreshold = RenderAllLevelGeometry_ScaleDistanceShift8(distToScreen, 0x380);
		scratch->fullDynamicFadeDepthStart = CTR_MipsAddLo(scratch->bspLodDistanceThreshold, MAIN_RENDER_LEVEL_GEOMETRY_FULL_DYNAMIC_FADE_OFFSET);
	}

	gGT->bspLeafsDrawn = 0;
	for (i = 0; i < numPlyrCurrGame; i++)
	{
		struct PushBuffer *pushBuffer = &gGT->pushBuffer[i];
		struct CtruViewLists *view = (ownLists && (i != 0)) ? &s_ctruViewLists[i - 1] : NULL;
		int *lists[4] = {0};

		CTR_ClearRenderLists_1P2P(gGT, 1);
		RenderLists_PreInit();

		if (view != NULL)
		{
			lists[0] = view->leaf;
			lists[1] = view->face;
			lists[2] = view->overt;
			lists[3] = view->scvert;
			RenderAllLevelGeometry_SwapViewLists(gGT->visMem1, view, lists);
		}

		if (i != 0)
		{
			gGT->drivers[0] = gGT->drivers[i];
			memcpy(&gGT->cameraDC[0], &gGT->cameraDC[i], sizeof(struct CameraDC));
		}

		gGT->numPlyrCurrGame = 1;
		if ((gGT->renderFlags & RENDER_FLAG_VISMEM_REFRESH_MASK) != 0)
		{
			g_ctrUnlimitedViewVisibility = 1;
			MainFrame_VisMemFullFrame(gGT, level1);
			g_ctrUnlimitedViewVisibility = 0;
			/* What it noted for the frames that keep the list (whether the
			 * camera's list lacks the kart's quadblock, and the instances then used). */
			if (i == 0)
			{
				dc0.flags = gGT->cameraDC[0].flags;
				dc0.visInstSrc = gGT->cameraDC[0].visInstSrc;
			}
			else if (view != NULL)
			{
				gGT->cameraDC[i].flags = gGT->cameraDC[0].flags;
				gGT->cameraDC[i].visInstSrc = gGT->cameraDC[0].visInstSrc;
			}
		}
		gGT->numPlyrCurrGame = (u8)numPlyrCurrGame;
		MainFrame_TraceLateRender("ctru-vis-exit");
#if defined(CTR_NATIVE) && (!defined(_XBOX) || defined(CTR_BEHOST))
		if (s_visLog)
		{
			const struct QuadBlock *under = gGT->drivers[0]->underDriver;
			int faces = 0;
			for (int w = 0; w < (ptr_mesh_info->numQuadBlock + 0x1f) >> 5; w++)
				for (u32 bits = CTR_ReadU32LE(&gGT->visMem1->visFaceList[0][w]); bits != 0; bits &= bits - 1) faces++;
			Platform_Log("[vis] t=%d view=%d faces=%d camera-list=%d kart-list=%d y=%d\n", (int)gGT->timer, i, faces, gGT->cameraDC[0].visFaceSrc != NULL,
			             (under != NULL) && (under->pvs != NULL) && (under->pvs->visFaceSrc != NULL), (int)(gGT->drivers[0]->posCurr.y >> 8));
		}
#endif

		/* RenderLists_Walk1P2P keeps every leaf at full detail under CTR Unlimited. */
		gGT->bspLeafsDrawn += RenderLists_Init1P2P(ptr_mesh_info->bspRoot, gGT->visMem1->visLeafList[0], pushBuffer, (u32)&gGT->LevRenderLists[0],
		                                           gGT->visMem1->bspList[0], 1);
		MainFrame_TraceLateRender("ctru-lists-exit");
		DrawLevelOvr1P(&gGT->LevRenderLists[0], pushBuffer, (struct BSP *)ptr_mesh_info, &gGT->backBuffer->primMem, gGT->visMem1->visFaceList[0],
		               level1->ptr_tex_waterEnvMap);
		MainFrame_TraceLateRender("ctru-drawlevel-exit");
#ifdef CTR_BEHOST
		if (!getenv("BEHOST_NOSKY")) /* coverage tests: level geometry only */
#endif
		DrawSky_Full(level1->ptr_skybox, pushBuffer, &gGT->backBuffer->primMem);

		if ((level1->configFlags & 1) != 0
#ifdef CTR_BEHOST
		    && !getenv("BEHOST_NOSKY")
#endif
		)
		{
			CAM_SkyboxGlow(&level1->glowGradient[0], pushBuffer, &gGT->backBuffer->primMem, &pushBuffer->ptrOT[0x3ff]);
		}

		if (view != NULL)
			RenderAllLevelGeometry_SwapViewLists(gGT->visMem1, view, lists);
#if defined(CTR_NATIVE) && (!defined(_XBOX) || defined(CTR_BEHOST))
		if (s_visLog)
		{
			const struct PrimMem *pm = &gGT->backBuffer->primMem;
			Platform_Log("[visprim] t=%d view=%d used=%d left=%d\n", (int)gGT->timer, i, (int)((char *)pm->cursor - (char *)pm->start),
			             (int)((char *)pm->guardEnd - (char *)pm->cursor));
		}
#endif
	}

	gGT->drivers[0] = d0;
	memcpy(&gGT->cameraDC[0], &dc0, sizeof(struct CameraDC));
}

static void RenderAllLevelGeometry_Draw(struct GameTracker *gGT, struct Level *level1, struct mesh_info *ptr_mesh_info);

#ifdef CTR_NATIVE
/* [graphics] near_geometry (default 1): the level drawer sees where its
 * vertices really project (native_gte_core.c g_nativeGteWideSxy) instead of
 * the GTE's -1024..1023 screen limit. 0 keeps the original limit. */
int g_nativeNearGeometry = 1;
extern int g_nativeGteWideSxy;
#endif

void RenderAllLevelGeometry(struct GameTracker *gGT, struct Level *level1, struct mesh_info *ptr_mesh_info)
{
#ifdef CTR_NATIVE
#if !defined(_XBOX) || defined(CTR_BEHOST)
	/* PC/behost test switch: CTR_NEAR_GEOMETRY=0 turns near_geometry off. */
	static int s_env = -1;
	if (s_env < 0)
	{
		s_env = getenv("CTR_NEAR_GEOMETRY") != NULL;
		if (s_env) g_nativeNearGeometry = atoi(getenv("CTR_NEAR_GEOMETRY"));
		Platform_Log("[graphics] near_geometry=%d%s\n", g_nativeNearGeometry, s_env ? " (CTR_NEAR_GEOMETRY)" : "");
	}
#endif
	g_nativeGteWideSxy = g_nativeNearGeometry;
	RenderAllLevelGeometry_Draw(gGT, level1, ptr_mesh_info);
	g_nativeGteWideSxy = 0;
#else
	RenderAllLevelGeometry_Draw(gGT, level1, ptr_mesh_info);
#endif
}

static void RenderAllLevelGeometry_Draw(struct GameTracker *gGT, struct Level *level1, struct mesh_info *ptr_mesh_info)
{
	int i;
	s32 distToScreen;
	int numPlyrCurrGame;
	struct MainRenderLevelGeometryScratch *scratch;
	struct PushBuffer *pushBuffer;
	u32 geometryPrimStart;

	if (level1 == 0)
	{
		return;
	}

	if (ptr_mesh_info == 0)
	{
		return;
	}

	numPlyrCurrGame = gGT->numPlyrCurrGame;
#if defined(CTR_NATIVE) && !defined(_XBOX) && !defined(CTR_BEHOST)
	/* PC test aid: CTR_CAMBOT=1 puts player 1's camera on bot 1, to look around a track. */
	if (getenv("CTR_CAMBOT") && gGT->drivers[1])
		gGT->cameraDC[0].driverToFollow = gGT->drivers[1];
#endif

	if (g_ctrUnlimited)
	{
		RenderAllLevelGeometry_EachViewAs1P(gGT, level1, ptr_mesh_info);
		return;
	}

	if (numPlyrCurrGame == 1)
	{
		CTR_ClearRenderLists_1P2P(gGT, 1);
		MainFrame_TraceLateRender("clear-lists-exit");

		// === Temporary 60FPS macros ===
		// Emulate 30fps on 60fps for SCVert and OVert

		// if no SCVert
		if ((level1->configFlags & 4) == 0)
		{
			// assume OVert (no primitives generated here)
			AnimateWater1P(gGT->timer, level1->numWaterVertices, level1->ptr_water, level1->ptr_tex_waterEnvMap, gGT->visMem1->visOVertList[0]);
		}

		// if SCVert
		else
		{
			// draw SCVert (no primitives generated here
			AnimateQuad(gGT->timer << 7, level1->numSCVert, level1->ptrSCVert, gGT->visMem1->visSCVertList[0]);
		}

		MainFrame_TraceLateRender("animate-level-exit");
		// camera of player 1
		pushBuffer = &gGT->pushBuffer[0];
		scratch = CTR_SCRATCHPAD_PTR(struct MainRenderLevelGeometryScratch, 0);

		if (
		    // adv character selection screen
		    (gGT->levelID == ADVENTURE_GARAGE) ||

		    // cutscene that's not Crash Bandicoot intro
		    // where he's sleeping and snoring on a hill
		    (((gGT->gameMode1 & GAME_CUTSCENE) != 0) && (gGT->levelID != INTRO_CRASH)))
		{
			// relationship between near-clip and far-clip,
			// for each RenderList LOD set in the level
			scratch->depthScale = 0x1e00;
			scratch->bspLodDistanceThreshold = 0x640;
			scratch->textureLodDepthThreshold0 = 0x640;
			scratch->textureLodDepthThreshold1 = 0x500;
			scratch->topLevelNearDepthThreshold = 0x280;
			scratch->recursiveNearDepthThreshold = 0x140;
			scratch->fullDynamicFadeDepthStart = scratch->bspLodDistanceThreshold + MAIN_RENDER_LEVEL_GEOMETRY_FULL_DYNAMIC_FADE_OFFSET;
		}

		// every non-cutscene,
		// except for Crash Bandicoot intro
		else
		{
			// 0x1c2 in 1P mode
			distToScreen = pushBuffer->distanceToScreen_PREV;

			scratch->depthScale = RenderAllLevelGeometry_ScaleDistanceShift8(distToScreen, 0x2080);
			scratch->bspLodDistanceThreshold = CTR_MipsMulLo(distToScreen, 0x1a);
			scratch->textureLodDepthThreshold0 = CTR_MipsMulLo(distToScreen, 0x18);
			scratch->textureLodDepthThreshold1 = CTR_MipsMulLo(distToScreen, 0xc);
			scratch->topLevelNearDepthThreshold = CTR_MipsMulLo(distToScreen, 7);
			scratch->recursiveNearDepthThreshold = RenderAllLevelGeometry_ScaleDistanceShift8(distToScreen, 0x380);
			scratch->fullDynamicFadeDepthStart = CTR_MipsAddLo(scratch->bspLodDistanceThreshold, MAIN_RENDER_LEVEL_GEOMETRY_FULL_DYNAMIC_FADE_OFFSET);
		}

		RenderLists_PreInit();
		gGT->bspLeafsDrawn = 0;

		gGT->bspLeafsDrawn += RenderLists_Init1P2P(ptr_mesh_info->bspRoot, gGT->visMem1->visLeafList[0], pushBuffer, (u32)&gGT->LevRenderLists[0],
		                                           gGT->visMem1->bspList[0], numPlyrCurrGame);
		MainFrame_TraceLateRender("init-lists-exit");

		geometryPrimStart = (u32)gGT->backBuffer->primMem.cursor;
		// 226-229
		DrawLevelOvr1P(&gGT->LevRenderLists[0], pushBuffer, (struct BSP *)ptr_mesh_info, &gGT->backBuffer->primMem, gGT->visMem1->visFaceList[0],
		               level1->ptr_tex_waterEnvMap); // waterEnvMap?
		MainFrame_TraceLateRender("draw-level-exit");
		#ifdef CTR_NATIVE
		if ((sdata->frameCounter % 120) == 0 && (gGT->boolDemoMode || (u32)(gGT->levelID - INTRO_RACE_TODAY) < 9))
			Platform_Log("[probe] hb level-geom f=%d lvl=%d leaves=%d primBytes=%d vis=%08x bbox=%d,%d,%d/%d,%d,%d\n",
			             (int)sdata->frameCounter, (int)gGT->levelID, (int)gGT->bspLeafsDrawn,
			             (int)((u32)gGT->backBuffer->primMem.cursor - geometryPrimStart),
			             gGT->visMem1->visFaceList[0] ? (unsigned)CTR_ReadU32LE(gGT->visMem1->visFaceList[0]) : 0,
			             (int)pushBuffer->bbox.min.x, (int)pushBuffer->bbox.min.y, (int)pushBuffer->bbox.min.z,
			             (int)pushBuffer->bbox.max.x, (int)pushBuffer->bbox.max.y, (int)pushBuffer->bbox.max.z);
		#endif

		DrawSky_Full(level1->ptr_skybox, pushBuffer, &gGT->backBuffer->primMem);
		MainFrame_TraceLateRender("draw-sky-exit");

		// skybox gradient
		if ((level1->configFlags & 1) != 0)
		{
			goto SkyboxGlow;
		}

		return;
	}

	if (numPlyrCurrGame == 2)
	{
		CTR_ClearRenderLists_1P2P(gGT, 2);

		// if no SCVert
		if ((level1->configFlags & 4) == 0)
		{
			// assume OVert (no primitives generated here)
			AnimateWater2P(gGT->timer, level1->numWaterVertices, level1->ptr_water, level1->ptr_tex_waterEnvMap, gGT->visMem1->visOVertList[0],
			               gGT->visMem1->visOVertList[1]);
		}

		RenderLists_PreInit();
		gGT->bspLeafsDrawn = 0;

		for (i = 0; i < numPlyrCurrGame; i++)
		{
			gGT->bspLeafsDrawn += RenderLists_Init1P2P(ptr_mesh_info->bspRoot, gGT->visMem1->visLeafList[i], &gGT->pushBuffer[i], (u32)&gGT->LevRenderLists[i],
			                                           gGT->visMem1->bspList[i], numPlyrCurrGame);
		}

		// 226-229
		DrawLevelOvr2P(&gGT->LevRenderLists[0], &gGT->pushBuffer[0], (struct BSP *)ptr_mesh_info, &gGT->backBuffer->primMem, gGT->visMem1->visFaceList[0],
		               gGT->visMem1->visFaceList[1],
		               level1->ptr_tex_waterEnvMap); // waterEnvMap?

		goto SkyboxGlow;
	}

	// 3P or 4P
	CTR_ClearRenderLists_3P4P(gGT, numPlyrCurrGame);

	// if no SCVert
	if ((level1->configFlags & 4) == 0)
	{
		if (numPlyrCurrGame == 3)
		{
			// assume OVert (no primitives generated here)
			AnimateWater3P(gGT->timer, level1->numWaterVertices, level1->ptr_water, level1->ptr_tex_waterEnvMap, gGT->visMem1->visOVertList[0],
			               gGT->visMem1->visOVertList[1], gGT->visMem1->visOVertList[2]);
		}

		else // 4P mode
		{
			// assume OVert (no primitives generated here)
			AnimateWater4P(gGT->timer, level1->numWaterVertices, level1->ptr_water, level1->ptr_tex_waterEnvMap, gGT->visMem1->visOVertList[0],
			               gGT->visMem1->visOVertList[1], gGT->visMem1->visOVertList[2], gGT->visMem1->visOVertList[3]);
		}
	}

	RenderLists_PreInit();
	gGT->bspLeafsDrawn = 0;

	for (i = 0; i < numPlyrCurrGame; i++)
	{
		gGT->bspLeafsDrawn += RenderLists_Init3P4P(ptr_mesh_info->bspRoot, gGT->visMem1->visLeafList[i], &gGT->pushBuffer[i], (u32)&gGT->LevRenderLists[i],
		                                           gGT->visMem1->bspList[i]);
	}

	if (numPlyrCurrGame == 3)
	{
		// 226-229
		DrawLevelOvr3P(&gGT->LevRenderLists[0], &gGT->pushBuffer[0], (struct BSP *)ptr_mesh_info, &gGT->backBuffer->primMem, gGT->visMem1->visFaceList[0],
		               gGT->visMem1->visFaceList[1], gGT->visMem1->visFaceList[2],
		               level1->ptr_tex_waterEnvMap); // waterEnvMap?
	}

	else // 4P mode
	{
		// 226-229
		DrawLevelOvr4P(&gGT->LevRenderLists[0], &gGT->pushBuffer[0], (struct BSP *)ptr_mesh_info, &gGT->backBuffer->primMem, gGT->visMem1->visFaceList[0],
		               gGT->visMem1->visFaceList[1], gGT->visMem1->visFaceList[2], gGT->visMem1->visFaceList[3],
		               level1->ptr_tex_waterEnvMap); // waterEnvMap?
	}

SkyboxGlow:

	// skybox gradient
	for (i = 0; i < numPlyrCurrGame; i++)
	{
		pushBuffer = &gGT->pushBuffer[i];
		CAM_SkyboxGlow(&level1->glowGradient[0], pushBuffer, &gGT->backBuffer->primMem, &pushBuffer->ptrOT[0x3ff]);
	}

	return;
}

void WindowBoxLines(struct GameTracker *gGT)
{
	int i;

	// only battle and 3P4P mode allowed
	if ((gGT->gameMode1 & BATTLE_MODE) == 0)
	{
		return;
	}
	if (gGT->numPlyrCurrGame < 3)
	{
		return;
	}

	for (i = 0; i < gGT->numPlyrCurrGame; i++)
	{
		Color color;
		ColorCode_SetPacked(&color, *data.ptrColor[gGT->drivers[i]->BattleHUD.teamID + PLAYER_BLUE]);
		RECTMENU_DrawOuterRect_LowLevel(

		    // dimensions, thickness
		    &gGT->pushBuffer[i].rect, 4, 2,

		    // color data
		    &color,

		    0,

		    // pushBuffer_UI = 0x1388
		    &gGT->pushBuffer_UI.ptrOT[3]);
	}
}

#ifdef _XBOX
extern int g_nativeHDWidescreen;
#endif

void WindowDivsionLines(struct GameTracker *gGT)
{
	POLY_F4 *p;
	int numPlyrCurrGame;

	numPlyrCurrGame = gGT->numPlyrCurrGame;

#ifdef _XBOX
	// NOTE: Widescreen squeezes the UI pass to the middle 4:3, where these
	// bars and the empty 3-player corner fell short of the screen's sides and
	// the clear colour showed past them. They draw full width instead: the
	// UI environment again after them (linked first, so drawn last), and a
	// full-width one before them (linked last, so drawn first).
	int fullWidth = g_nativeHDWidescreen && numPlyrCurrGame > 1;
	if (fullWidth)
	{
		PushBuffer_SetDrawEnv_Pass(&gGT->pushBuffer_UI.ptrOT[3], &gGT->pushBuffer_UI, gGT->backBuffer, 1);
	}
#endif

	// horizontal bar (CTR Unlimited's side-by-side 2P has only the vertical one)
	if (numPlyrCurrGame > (g_ctrUnlimited ? 2 : 1))
	{
		p = gGT->backBuffer->primMem.cursor;

		// set R, G, B, CODE, all to zero,
		// this makes black color, and invalid CODE
		CtrGpu_WriteColorCode(&p->r0, 0);

		// this sets CODE to the proper value
		setPolyF4(p);

		// Make four (x,y) coordinates
		p->y0 = 0x6a;
		p->y1 = 0x6a;
		p->x0 = 0;
		p->x1 = 0x200;

		p->x2 = 0;
		p->y2 = 0x6e;
		p->x3 = 0x200;
		p->y3 = 0x6e;

		// Draw a bar from left to right,
		// dividing the screen in half on top and bottom
		AddPrim(&gGT->pushBuffer_UI.ptrOT[3], p);

		gGT->backBuffer->primMem.cursor = (void *)(p + 1);
	}

	// vertical bar
	if (numPlyrCurrGame > (g_ctrUnlimited ? 1 : 2))
	{
#if 0
		gGT->drivers[0]->numWumpas = DRIVER_WUMPA_JUICED_COUNT;
		gGT->drivers[0]->heldItemID = HELD_ITEM_TNT;
		gGT->drivers[1]->numWumpas = DRIVER_WUMPA_JUICED_COUNT;
		gGT->drivers[1]->heldItemID = HELD_ITEM_TNT;
#endif

		p = gGT->backBuffer->primMem.cursor;

		// set R, G, B, CODE, all to zero,
		// this makes black color, and invalid CODE
		CtrGpu_WriteColorCode(&p->r0, 0);

		// this sets CODE to the proper value
		setPolyF4(p);

		// Make four (x,y) coordinates
		p->x0 = 0xfd;
		p->x2 = 0xfd;
		p->y0 = 0;
		p->x1 = 0x103;

		p->y1 = 0;
		p->y2 = 0xd8;
		p->x3 = 0x103;
		p->y3 = 0xd8;

		// Draw a bar from left to right,
		// dividing the screen in half on top and bottom
		AddPrim(&gGT->pushBuffer_UI.ptrOT[3], p);

		// backBuffer->primMem.cursor
		gGT->backBuffer->primMem.cursor = (void *)(p + 1);
	}

	// if numPlyrCurrGame is 3
	if (numPlyrCurrGame == '\x03')
	{
		// This is useless, cause it gets cleared
		// to black anyway, even without this block,
		// at least it does it Crash Cove, does it always?

		p = gGT->backBuffer->primMem.cursor;

		// set R, G, B, CODE, all to zero,
		// this makes black color, and invalid CODE
		CtrGpu_WriteColorCode(&p->r0, 0);

		// this sets CODE to the proper value
		setPolyF4(p);

		// xy0
		p->x0 = 0x100;
		p->x2 = 0x100;
		p->y0 = 0x6c;
		p->y1 = 0x6c;
		p->x1 = 0x200;
		p->y2 = 0xd8;
		p->x3 = 0x200;
		p->y3 = 0xd8;

		// Draw a bar from left to right,
		// dividing the screen in half on top and bottom
		AddPrim(&gGT->pushBuffer_UI.ptrOT[3], p);

		// backBuffer->primMem.cursor
		gGT->backBuffer->primMem.cursor = (void *)(p + 1);
	}

#ifdef _XBOX
	if (fullWidth)
	{
		PushBuffer_SetDrawEnv_Pass(&gGT->pushBuffer_UI.ptrOT[3], &gGT->pushBuffer_UI, gGT->backBuffer, 0);
	}
#endif
}

void RenderDispEnv_UI(struct GameTracker *gGT)
{
	struct PushBuffer *pb = &gGT->pushBuffer_UI;

	PushBuffer_SetDrawEnv_Normal(&pb->ptrOT[4], pb, gGT->backBuffer, 0, 0);
}

int ReadyToFlip(struct GameTracker *gGT)
{
	return
	    // two VSYNCs passed, 30fps lock
	    (sdata->vsyncTillFlip < 1) &&

	    // if DrawOTag finished
	    (gGT->bool_DrawOTag_InProgress == 0);
}

int ReadyToBreak(struct GameTracker *gGT)
{
	return

	    // if more than 6 VSYNCs passed since
	    // the last successful draw, FPS < 10fps
	    gGT->vSync_between_drawSync > 6;
}

void RenderVSYNC(struct GameTracker *gGT)
{
	gGT->clockDurationStall = Timer_GetTime_Total();

	// render checkered flag
	if ((gGT->renderFlags & RENDER_FLAG_CHECKERED_FLAG) != 0)
	{
		// Wait until "next" vsync,
		// Main Menu at 45fps will cap to 30fps
		// Levels+RaceFlag at 25fps will cap to 20fps
		VSync(0);
	}


	while (1)
	{
#ifdef CTR_NATIVE
		// NOTE(aalhendi): Native host sync needs DrawSync polling here; retail
		// falls through to the BreakDraw guard below instead.
		// must be called in the loop,
		// or else it wont properly sync
		DrawSync(0);
		// NOTE: Retail's VBlank interrupt has counted the VBlanks that came
		// while the frame was drawn. Native emits them in VSync(), which then
		// waits for one more, so count them first or a late frame flips a
		// VBlank later still.
		Platform_CatchUpVBlanks();
#endif

		if (ReadyToFlip(gGT))
		{
			// quit, end of stall
			return;
		}

#ifdef CTR_NATIVE
		// NOTE(aalhendi): Retail waits on GPU/vblank hardware here. Native
		// owns that wait in VSync(), which also emits the VBlank callback.
		VSync(0);
#endif

#ifndef CTR_NATIVE
		if (ReadyToBreak(gGT))
		{
			// just quit and try the next frame
			BreakDraw();
			return;
		}
#endif
	}
}

#ifndef CTR_NATIVE
void RenderFMV()
{
	if (sdata->boolPlayVideoSTR == 1)
	{
		MM_Video_CheckIfFinished(1);

		MoveImage(&sdata->videoSTR_src_vramRect, sdata->videoSTR_dst_vramX, sdata->videoSTR_dst_vramY);

		DrawSync(0);
	}
}
#endif

void RenderSubmit(struct GameTracker *gGT)
{
	// 1 VSYNC = 60fps
	// 2 VSYNCs = 30fps

#if defined(CTR_NATIVE) && defined(CTR_INTERNAL)
	NativePerf_BeginScope(NATIVE_PERF_BUCKET_RENDER_SUBMIT);
#endif

	gGT->clockDurationStall = Timer_GetTime_Elapsed(gGT->clockDurationStall, 0);

#if defined(CTR_NATIVE)

	sdata->vsyncTillFlip = 2;

#if !defined(CTR_XSDK)
	// The console drew the frame before its VBlank wait (MainFrame_RenderFrame).
	RenderSubmit_DrawNative(gGT);
#endif

#else

	// do I need the "if"? will it ever be nullptr?
	if (gGT->frontBuffer != 0)
	{
		sdata->vsyncTillFlip = 2;
		gGT->unk1cc4[5] = gGT->unk1cc4[0];

		if ((sdata->boolDebugDispEnv & 1) != 0)
			PutDispEnv(&sdata->blank_debug_DispEnv);
		else
			PutDispEnv(&gGT->frontBuffer->dispEnv);
		PutDrawEnv(&gGT->frontBuffer->drawEnv);
		gGT->frontBuffer = 0;
	}

	// swap=0, get db[1]
	// swap=1, get db[0]
	gGT->frontBuffer = &gGT->db[1 - gGT->swapchainIndex];

	gGT->bool_DrawOTag_InProgress = 1;

	void *ot = &gGT->pushBuffer[0].ptrOT[0x3ff];

	DrawOTag(ot);
#endif

	gGT->frameTimer_notPaused = gGT->frameTimer_VsyncCallback;

#if defined(CTR_NATIVE) && defined(CTR_INTERNAL)
	NativePerf_EndScope(NATIVE_PERF_BUCKET_RENDER_SUBMIT);
#endif
}
