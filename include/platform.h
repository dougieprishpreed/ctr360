#ifndef PLATFORM_H
#define PLATFORM_H

struct PlatformMempackArena
{
	void *base;
	void *start;
	void *endOfMemory;
	int size;
	int backingSize;
};

void Platform_Init(const char *title, int width, int height);
void Platform_Shutdown(void);
// Does not return. Xbox explicitly launches the dashboard; CRT exit bugchecks.
void Platform_Exit(int status);
void Platform_InitScratchpad(void);
const struct PlatformMempackArena *Platform_InitMempackArena(void);
const struct PlatformMempackArena *Platform_GetMempackArena(void);
void Platform_BeginFrame(void);
int Platform_BeginScene(void);
void Platform_EndScene(void);
void Platform_EndFrame(void);
void Platform_PresentVRAMDisplay(void);
void Platform_PinVRAMDisplayFrames(int frameCount);
void Platform_PinVRAMDisplayRect(int x, int y, int w, int h, int frameCount);
int Platform_GetVBlankCount(void);
void Platform_WaitUntilVBlank(int targetVBlank);
/* Emits the VBlanks already due without waiting for another (the console's
 * clock; a no-op on the PC, whose replays count its VSync calls). */
void Platform_CatchUpVBlanks(void);
/* A BIGFILE entry just read into bytes: the console fixes the few entries
 * that images converted before 1.0.4.0 kept as on the disc (a no-op on the
 * PC, which reads the disc's own byte order). */
void Platform_FixLoadedFile(int entry, void *bytes, int length);
void Platform_PollHostEvents(void);
/* Nonzero when the disc image is CTR Unlimited (its HOOKSC.BIN is on the disc):
 * the game then plays as that mod does. Set before the game starts. */
extern int g_ctrUnlimited;
/* Set while a CTR Unlimited view rebuilds player 1's visibility for itself. */
extern int g_ctrUnlimitedViewVisibility;
/* The real player count while CTR Unlimited runs driver stages as 1P, else 0. */
extern unsigned char g_ctrUnlimitedStagePlayers;
/* A CTR Unlimited custom track's name (game/CTRU/CTRU.c), or NULL. */
const char *CTRU_TrackName(int levelID);
struct Level;
void CTRU_OnLevelLoaded(struct Level *level);
/* AI path index 0-2 generated for a CTR Unlimited track without its own (game/CTRU/CTRU_NavGen.c), or NULL. */
struct NavHeader;
struct NavHeader *CTRU_NavGen_Path(int index);
/* Item boxes on the custom tracks (game/CTRU/CTRU_Crates.c): loading stage 7,
 * around INSTANCE_LevInitAll, and the extra instance list the renderer draws. */
void CTRU_Crates_OnLevelLoaded(struct Level *lev);
void CTRU_Crates_BeforeInstances(struct Level *lev);
void CTRU_Crates_AfterInstances(struct Level *lev);
struct Instance **CTRU_Crates_VisList(void);
/* CTR Unlimited's game-mode menu and modes (game/CTRU/CTRU_Modes.c). */
struct GameTracker;
void CTRU_ModesFrame(void);
void CTRU_UnlockOxide(void);
void CTRU_MirrorOT(struct GameTracker *gGT);
void CTRU_ModeMenuOpenFromTrackSelect(void);
int CTRU_ModeMenuIsOpenFromTrackSelect(void);
int CTRU_ModeMenuTrackSelectPoll(void);
void CTRU_ModeMenuOpenFromNewLoad(void);
int CTRU_ModeMenuNewLoadPoll(void);
void MM_MenuFlow_CtruStartTitleExit(void);
int MM_MenuFlow_CtruTitleShown(void);
extern unsigned char g_ctruRetroFueled, g_ctruNVerted, g_ctruItemChaos, g_ctruBossChallenge;
extern short g_ctruBotDifficulty;
extern unsigned char g_ctruBotDifficultyPatched;
int Platform_PollInput(void);

#if defined(CTR_NATIVE)
int NikoGetEnterKey(void);
#endif

#endif
