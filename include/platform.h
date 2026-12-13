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
int Platform_PollInput(void);

#if defined(CTR_NATIVE)
int NikoGetEnterKey(void);
#endif

#endif
