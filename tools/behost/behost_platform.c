/* Byte-order test host (tools/behost): the platform layer the console's
 * platform/xsdk + platform/xbox360 files provide, for a Linux process that
 * runs the console's game code headless. Built twice from the same prepared
 * sources: big-endian (powerpc-linux-gnu, run under qemu-ppc) reading the
 * console's converted image, little-endian (i686) reading the original disc.
 * Each presented frame writes one line of hashes to BEHOST_TRACE: every draw
 * call with its vertices, the VRAM, and each kart's place. Where the two runs
 * first part, the console reads something the conversion or the code got in
 * the wrong byte order.
 *
 * Time is the frame count, not the clock: VSync(n) emits exactly n vblanks,
 * so the two runs see the same frames whatever the host's speed.
 *
 * Environment: BEHOST_ROOT (game:\), BEHOST_TRACE, BEHOST_LOG, BEHOST_FRAMES
 * (stop after so many presented frames), BEHOST_DUMP=first-last (write every
 * draw of those frames to BEHOST_DUMPFILE). Input comes from the console's
 * own pad script, game:\assets\ctr360_pad_script.txt. */
#include <stdarg.h>
#include <time.h>
#include <string.h>
#include <signal.h>
#include <execinfo.h>
#include <ucontext.h>

global_variable int s_platformInitialized = 0;
global_variable int s_platformBeginScene = 0;
global_variable int s_nativeVBlankCount = 0;
global_variable int s_pinnedVramDisplayFrames = 0;

/* ------------------------------------------------------------------ hashes */
typedef struct { u32 h; } BehostHash;
static inline void Bh_Byte(BehostHash *s, u32 b) { s->h = (s->h ^ (b & 0xffu)) * 16777619u; }
static inline void Bh_U16(BehostHash *s, u32 v) { Bh_Byte(s, v); Bh_Byte(s, v >> 8); }
static inline void Bh_U32(BehostHash *s, u32 v) { Bh_U16(s, v); Bh_U16(s, v >> 16); }
static inline void Bh_Init(BehostHash *s) { s->h = 2166136261u; }

static BehostHash s_bhCmd;      /* this frame's draw calls and state */
static u32 s_bhCalls;
static int s_bhVramDirty = 1;
static u32 s_bhVramHash;
static FILE *s_bhTrace;
static FILE *s_bhDump;
static int s_bhDumpFirst = -1, s_bhDumpLast = -2;
static int s_bhFrame;
static int s_bhFrameLimit;
static const GrVertex *s_bhVertices;
static int s_bhVertexCount;

static int Bh_Dumping(void) { return s_bhDump != NULL && s_bhFrame >= s_bhDumpFirst && s_bhFrame <= s_bhDumpLast; }

static void Bh_Call(const char *name, int n, const int *args)
{
	int i;
	const char *c;
	for (c = name; *c; c++)
		Bh_Byte(&s_bhCmd, (u8)*c);
	for (i = 0; i < n; i++)
		Bh_U32(&s_bhCmd, (u32)args[i]);
	s_bhCalls++;
	if (Bh_Dumping())
	{
		fprintf(s_bhDump, "%s", name);
		for (i = 0; i < n; i++)
			fprintf(s_bhDump, " %d", args[i]);
		fputc('\n', s_bhDump);
	}
}
#define BH_CALL(name, ...) do { const int bhArgs_[] = {__VA_ARGS__}; Bh_Call(name, (int)(sizeof(bhArgs_) / sizeof(int)), bhArgs_); } while (0)

/* --------------------------------------------------------------------- log */
static FILE *s_bhLog;
int Platform_LogSetPath(const char *p) { (void)p; return 0; }
const char *Platform_LogGetPath(void) { return "behost.log"; }
void Platform_LogInit(const char *name)
{
	const char *path = getenv("BEHOST_LOG");
	(void)name;
	if (s_bhLog == NULL)
		s_bhLog = path ? fopen(path, "w") : stderr;
	if (s_bhLog == NULL)
		s_bhLog = stderr;
}
static void Bh_LogV(const char *fmt, va_list args)
{
	char text[2048];
	unsigned category;
	vsnprintf(text, sizeof(text), fmt, args);
	category = Platform_TraceClassify(text);
	if (category && !Platform_TraceEnabled(category))
		return;
	if (s_bhLog == NULL)
		Platform_LogInit(NULL);
	fputs(text, s_bhLog);
}
void Platform_LogFlush(void) { if (s_bhLog) fflush(s_bhLog); if (s_bhTrace) fflush(s_bhTrace); }
void Platform_LogShutdown(void) { Platform_LogFlush(); }
void Platform_Log(const char *fmt, ...) { va_list a; va_start(a, fmt); Bh_LogV(fmt, a); va_end(a); }
void Platform_LogWarn(const char *fmt, ...) { va_list a; va_start(a, fmt); Bh_LogV(fmt, a); va_end(a); }
void Platform_LogError(const char *fmt, ...) { va_list a; va_start(a, fmt); Bh_LogV(fmt, a); va_end(a); }
void Platform_FreezeTraceOpen(const char *why, unsigned frames, unsigned closeFrames) { (void)why; (void)frames; (void)closeFrames; }
void Platform_FreezeTrace(const char *fmt, ...) { (void)fmt; }
static const char *s_bhStage = "boot";
static int Bh_Dumping(void);
int Behost_Dumping(void) { return Bh_Dumping(); }

#define BH_WRITER_SLOTS 65536
static struct { const void *dst; const void *here; const void *caller; } s_bhWriters[BH_WRITER_SLOTS];
static void Bh_WatchQuadBlock(const char *where, const void *tick);
static const void *s_bhLastWriter;
void Behost_NoteWriter(const void *dst, const void *here, const void *caller)
{
	Bh_WatchQuadBlock("writer", s_bhLastWriter);
	s_bhLastWriter = caller;
	unsigned slot = ((unsigned)(uintptr_t)dst >> 2) & (BH_WRITER_SLOTS - 1);
	s_bhWriters[slot].dst = dst;
	s_bhWriters[slot].here = here;
	s_bhWriters[slot].caller = caller;
}
static void Bh_PrintWriter(const void *dst)
{
	unsigned slot = ((unsigned)(uintptr_t)dst >> 2) & (BH_WRITER_SLOTS - 1);
	if (s_bhWriters[slot].dst == dst)
		fprintf(s_bhDump, " by %08x %08x", (unsigned)(uintptr_t)s_bhWriters[slot].here, (unsigned)(uintptr_t)s_bhWriters[slot].caller);
}

static int Bh_EnvSet(const char *name)
{
	const char *value = getenv(name);
	return value != NULL && value[0] != 0;
}

int Behost_TourIndex(int demoIndex)
{
	const char *start = getenv("BEHOST_TOUR_START");
	if (!Bh_EnvSet("BEHOST_TOUR"))
		return -1;
	return demoIndex + ((start && *start) ? atoi(start) : 0);
}
int Behost_TourPlayers(void)
{
	const char *players = getenv("BEHOST_TOUR_PLAYERS");
	int n = (players && *players) ? atoi(players) : 1;
	return (n >= 1 && n <= 4) ? n : 1;
}

/* CTR_TEST_DRIVE=1: a pad per player (CTR_TEST_PLAYERS), read through the
 * console's own input code. Each steers its kart for the checkpoint two ahead,
 * uses its items, backs off a wall it is stuck on, and taps A once the race is
 * over, so races, results and whole cups (CTR_TEST_CUP) play through with the
 * players' physics. Player 2 parks for 1 s in 8, so the places change. */
int Behost_TestPad(unsigned user, unsigned short *buttons, short *lx)
{
	static int s_stuck[4], s_back[4], s_best[4], s_same[4], s_level[4];
	const char *players = getenv("CTR_TEST_PLAYERS");
	struct GameTracker *g = sdata ? sdata->gGT : NULL;
	struct Driver *d;
	int n = players ? atoi(players) : 1, t = s_bhFrame;
	if (!Bh_EnvSet("CTR_TEST_DRIVE") || (int)user >= n)
		return 0;
	if (g == NULL || g->level1 == NULL || sdata->Loading.stage != LOAD_IDLE || g->levelID == MAIN_MENU_LEVEL)
		return 1;
	d = g->drivers[user];
	if ((g->gameMode1 & END_OF_RACE) || g->levelID > 24 || d == NULL || (d->actionsFlagSet & ACTION_BOT))
	{
		/* every player: the Versus results wait for all of them */
		if ((t + (int)user * 9) % 40 < 3) *buttons |= XINPUT_GAMEPAD_A;
		return 1;
	}
	if (g->level1->cnt_restart_points > 0 && d->checkpoint.currentIndex < g->level1->cnt_restart_points)
	{
		struct CheckpointNode *cp = g->level1->ptr_restart_points;
		struct CheckpointNode *to = &cp[cp[cp[d->checkpoint.currentIndex].nextIndex_forward].nextIndex_forward];
		int want = ratan2(to->pos.x - (d->posCurr.x >> 8), to->pos.z - (d->posCurr.z >> 8));
		int off = ((want - d->angle + 0x800) & 0xfff) - 0x800;
		int steer = off * 160;
		*lx = (short)(steer > 32000 ? 32000 : steer < -32000 ? -32000 : steer);
		*lx = (short)-*lx;
	}
	s_stuck[user] = (d->speedApprox < 0x200 && d->speedApprox > -0x200 && g->trafficLightsTimer <= 0) ? s_stuck[user] + 1 : 0;
	if (s_stuck[user] > 45) { s_back[user] = 40; s_stuck[user] = 0; }
	if (s_back[user] > 0) { s_back[user]--; *buttons |= XINPUT_GAMEPAD_X | XINPUT_GAMEPAD_DPAD_DOWN; *lx = (short)-*lx; }
	else if (!(user == 1 && (t % 240) < 30)) *buttons |= XINPUT_GAMEPAD_A;
	if ((t + (int)user * 17) % 50 < 2) *buttons |= XINPUT_GAMEPAD_B;
	/* 600 frames without getting further: a ramp these drivers cannot clear. The AI finishes the race. */
	{
		int track = g->level1->cnt_restart_points > 0 ? g->level1->ptr_restart_points[0].distToFinish * 8 : 0;
		int done = (d->lapIndex - ((d->actionsFlagSet & ACTION_BEHIND_START_LINE) != 0)) * track + track - d->distanceToFinish_curr;
		if (s_level[user] != g->levelID || g->trafficLightsTimer > 0 || done > s_best[user] + 64)
			s_same[user] = 0, s_best[user] = done, s_level[user] = g->levelID;
	}
	if (++s_same[user] > 600)
	{
		s_same[user] = 0;
		Platform_Log("[behost] player %u gave up at checkpoint %d of level %d\n", user, d->checkpoint.currentIndex, (int)g->levelID);
		BOTS_Driver_Convert(d);
	}
	return 1;
}

static void Bh_WatchList(const char *where)
{
	static int **s_list;
	static int *s_first;
	if (sdata == NULL || sdata->PLYROBJECTLIST == NULL)
		return;
	if (sdata->PLYROBJECTLIST != s_list)
	{
		s_list = sdata->PLYROBJECTLIST;
		s_first = s_list[0];
		return;
	}
	if (s_list[0] != s_first)
	{
		Platform_Log("[behost] PLYROBJECTLIST[0] %08x -> %08x at frame %d, %s (after stage %s) level %d\n", (unsigned)(uintptr_t)s_first,
		             (unsigned)(uintptr_t)s_list[0], s_bhFrame, where, s_bhStage, (sdata->gGT) ? (int)sdata->gGT->levelID : -1);
		s_first = s_list[0];
	}
}
// BEHOST_WATCHQB=<quadblock>: log each change of that level quadblock's
// index[6..7] word and draw_order_low, with the stage or thread tick it
// changed across (the byte-order host has no data watchpoints under qemu).
static void Bh_WatchQuadBlock(const char *where, const void *tick)
{
	static int s_qb = -2;
	static const void *s_mesh;
	static u32 s_word, s_order;
	if (s_qb == -2)
	{
		const char *v = getenv("BEHOST_WATCHQB");
		s_qb = (v && *v) ? atoi(v) : -1;
	}
	if (s_qb < 0 || sdata == NULL || sdata->gGT == NULL || sdata->gGT->level1 == NULL || sdata->gGT->level1->ptr_mesh_info == NULL)
		return;
	struct mesh_info *mesh = sdata->gGT->level1->ptr_mesh_info;
	if (mesh->ptrQuadBlockArray == NULL || s_qb >= mesh->numQuadBlock)
		return;
	const u8 *q = (const u8 *)&mesh->ptrQuadBlockArray[s_qb];
	u32 word, order;
	memcpy(&word, q + 12, 4);
	memcpy(&order, q + 0x14, 4);
	if (mesh != s_mesh)
	{
		s_mesh = mesh;
		s_word = word;
		s_order = order;
		Platform_Log("[behost] watchqb %d at %p start %08x %08x frame %d level %d %s\n", s_qb, (const void *)q, word, order, s_bhFrame, (int)sdata->gGT->levelID, where ? where : "tick");
		return;
	}
	if (word != s_word || order != s_order)
	{
		Platform_Log("[behost] watchqb %d %08x %08x -> %08x %08x frame %d %s %p (after stage %s)\n", s_qb, s_word, s_order, word, order, s_bhFrame,
		             where ? where : "tick", tick, s_bhStage);
		s_word = word;
		s_order = order;
	}
}
/* BEHOST_DRAWLOG counters (NativeRenderer_UpdateVertexBuffer / DrawTriangles). */
static unsigned s_bhKindCount[4], s_bhKindVerts[4];
static unsigned s_bhSeam[4], s_bhSeamTiny[6]; static int s_bhSeamPass;
static unsigned s_bhFrameVerts, s_bhFrameDraws, s_bhMaxVerts, s_bhMaxDraws, s_bhSumVerts, s_bhSumDraws, s_bhDrawFrames;
/* BEHOST_RACELOG: every driver's lap, path frame and place every 600 frames. */
static void Bh_RaceReport(void)
{
	static int s_last;
	if (s_bhFrame - s_last < 600)
		return;
	s_last = s_bhFrame;
	if (getenv("BEHOST_DRAWLOG") && s_bhDrawFrames)
	{
		Platform_Log("[draws] frame %d level %d verts avg %u max %u draws avg %u max %u semi-trans texels none %u opaque %u stp %u both %u\n", s_bhFrame, (sdata && sdata->gGT) ? (int)sdata->gGT->levelID : -1,
		             s_bhSumVerts / s_bhDrawFrames, s_bhMaxVerts, s_bhSumDraws / s_bhDrawFrames, s_bhMaxDraws,
		             s_bhKindCount[0] / s_bhDrawFrames, s_bhKindCount[1] / s_bhDrawFrames, s_bhKindCount[2] / s_bhDrawFrames, s_bhKindCount[3] / s_bhDrawFrames);
		memset(s_bhKindCount, 0, sizeof(s_bhKindCount));
		if (getenv("BEHOST_SEAMCENSUS"))
			Platform_Log("[seams] triangles/frame grown %u ungrown: tiny(<32 px) %u small(<128) %u larger %u\n", s_bhSeam[0] / s_bhDrawFrames, s_bhSeam[1] / s_bhDrawFrames, s_bhSeam[2] / s_bhDrawFrames, s_bhSeam[3] / s_bhDrawFrames);
		if (getenv("BEHOST_SEAMCENSUS"))
			Platform_Log("[seams] ungrown by twice-area: 0 %u, 1-7 %u, 8-15 %u, 16-31 %u, 32-63 %u\n", s_bhSeamTiny[0] / s_bhDrawFrames, s_bhSeamTiny[1] / s_bhDrawFrames,
			             s_bhSeamTiny[2] / s_bhDrawFrames, s_bhSeamTiny[3] / s_bhDrawFrames, s_bhSeamTiny[4] / s_bhDrawFrames);
		memset(s_bhSeam, 0, sizeof(s_bhSeam)); memset(s_bhSeamTiny, 0, sizeof(s_bhSeamTiny));
		s_bhMaxVerts = s_bhMaxDraws = s_bhSumVerts = s_bhSumDraws = s_bhDrawFrames = 0;
	}
	if (getenv("BEHOST_RACELOG") && sdata && sdata->gGT && sdata->gGT->level1)
	{
		struct GameTracker *g = sdata->gGT;
		for (int i = 0; i < 8; i++)
		{
			struct Driver *d = g->drivers[i];
			if (d == NULL)
				continue;
			Platform_Log("[race] frame %d level %d driver %d bot %d path %d navframe %d lap %d dist %d pos %d %d %d speed %d place %d\n", s_bhFrame, (int)g->levelID, i,
			             (d->actionsFlagSet & ACTION_BOT) != 0, (int)d->botData.botPath,
			             (d->actionsFlagSet & ACTION_BOT) ? (int)(d->botData.botNavFrame - sdata->NavPath_ptrNavFrameArray[d->botData.botPath]) : -1, (int)d->lapIndex,
			             (int)d->distanceToFinish_curr, (int)(d->posCurr.x >> 8), (int)(d->posCurr.y >> 8), (int)(d->posCurr.z >> 8), (int)d->speedApprox, (int)d->driverRank);
		}
	}
}
/* BEHOST_SAMPLE=<file>: SIGPROF samples of the program counter (1 ms of CPU)
 * from frame BEHOST_SAMPLE_FROM (default 2400) to the end, written as offsets
 * from the image base for addr2line -f -i -e ctr360-le. */
#include <sys/time.h>
static unsigned long *s_bhSamples;
static unsigned s_bhSampleCount;
#define BH_SAMPLE_MAX (1u << 21)
static void Bh_SampleSignal(int sig, siginfo_t *info, void *context)
{
	ucontext_t *uc = (ucontext_t *)context;
	(void)sig; (void)info;
	if (s_bhSampleCount < BH_SAMPLE_MAX)
		s_bhSamples[s_bhSampleCount++] = 
#if defined(__i386__)
			(unsigned long)uc->uc_mcontext.gregs[14]; /* REG_EIP */
#elif defined(__x86_64__)
			(unsigned long)uc->uc_mcontext.gregs[16]; /* REG_RIP */
#else
			0;
#endif
}
unsigned g_bhSplitStats[16];
static void Bh_SampleWrite(void)
{
	FILE *f;
	unsigned i;
	unsigned long base = 0;
	if (!s_bhSamples || !(f = fopen(getenv("BEHOST_SAMPLE"), "w"))) return;
	for (i = 0; i < s_bhSampleCount; i++) fprintf(f, "%lx\n", s_bhSamples[i] - base);
	fclose(f);
}
static void Bh_SampleFrame(void)
{
	static int frames, from = -1;
	struct sigaction sa;
	struct itimerval t;
	if (from < 0) from = getenv("BEHOST_SAMPLE") ? (getenv("BEHOST_SAMPLE_FROM") ? atoi(getenv("BEHOST_SAMPLE_FROM")) : 2400) : 0;
	if (!from || ++frames != from) return;
	s_bhSamples = (unsigned long *)malloc(BH_SAMPLE_MAX * sizeof(unsigned long));
	memset(&sa, 0, sizeof(sa));
	sa.sa_sigaction = Bh_SampleSignal;
	sa.sa_flags = SA_SIGINFO | SA_RESTART;
	sigaction(SIGPROF, &sa, NULL);
	t.it_interval.tv_sec = 0; t.it_interval.tv_usec = 1000; t.it_value = t.it_interval;
	setitimer(ITIMER_PROF, &t, NULL);
	atexit(Bh_SampleWrite);
}

/* BEHOST_STAGETIME=1: host time from each stage marker to the next, per
 * rendered frame, every 600 frames (CPU share by phase; x86, not Xenon). */
static void Bh_StageTime(const char *stage)
{
	static int on = -1;
	static const char *names[96];
	static double total[96];
	static double last;
	static const char *prev;
	static unsigned frames;
	struct timespec ts;
	double now;
	int i;
	if (on < 0) on = getenv("BEHOST_STAGETIME") != NULL;
	if (!on) return;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	now = ts.tv_sec * 1000.0 + ts.tv_nsec / 1e6;
	if (prev)
	{
		for (i = 0; i < 96 && names[i] && names[i] != prev; i++) {}
		if (i < 96) { names[i] = prev; total[i] += now - last; }
	}
	prev = stage; last = now;
	if (strcmp(stage, "render-frame") != 0 || ++frames < 600) return;
	{
		double sum = 0;
		for (i = 0; i < 96 && names[i]; i++) sum += total[i];
		Platform_Log("[stagetime] level %d ms/frame %.3f:", (int)sdata->gGT->levelID, sum / frames);
		for (i = 0; i < 96 && names[i]; i++)
			if (total[i] / frames >= 0.02) Platform_Log(" %s=%.3f", names[i], total[i] / frames);
		Platform_Log("\n");
		memset(total, 0, sizeof(total));
		frames = 0;
	}
}

void Platform_WatchStage(const char *stage) { if (!strcmp(stage, "render-frame")) Bh_SampleFrame(); Bh_StageTime(stage); Bh_WatchList(stage); Bh_WatchQuadBlock(stage, NULL); Bh_RaceReport(); s_bhStage = stage; }
void Platform_WatchTick(const void *tick) { Bh_WatchQuadBlock(NULL, tick); }
void Platform_WatchBeat(void) {}

/* ------------------------------------------------------------------- fault */
static void Bh_Fault(int sig, siginfo_t *info, void *context)
{
	void *frames[32];
	int n;
	char line[256];
	int len;
	len = snprintf(line, sizeof(line), "[fault] signal %d at %p frame %d stage %s level %d\n", sig, info ? info->si_addr : NULL,
	               s_bhFrame, s_bhStage, (sdata && sdata->gGT) ? (int)sdata->gGT->levelID : -1);
	if (s_bhLog) { fputs(line, s_bhLog); fflush(s_bhLog); }
	if (s_bhTrace) { fputs(line, s_bhTrace); fflush(s_bhTrace); }
	(void)len;
#if defined(__powerpc__)
	{
		/* glibc's backtrace() faults here: print the PC, LR and the stack's back chain. */
		const ucontext_t *uc = (const ucontext_t *)context;
		const unsigned long *g = uc->uc_mcontext.uc_regs->gregs;
		u32 sp = (u32)g[1];
		int depth;
		FILE *out = s_bhLog ? s_bhLog : stderr;
		fprintf(out, "[fault] pc %08lx lr %08lx sp %08x\n", g[32], g[36], sp);
		for (depth = 0; depth < 24 && sp != 0 && (sp & 3) == 0; depth++)
		{
			u32 next = *(const u32 *)(uintptr_t)sp;
			if (next == 0 || next <= sp)
				break;
			fprintf(out, "[fault] frame %08x\n", *(const u32 *)(uintptr_t)(next + 4));
			sp = next;
		}
		fflush(out);
	}
#else
	{
		const ucontext_t *uc = (const ucontext_t *)context;
		if (s_bhLog)
			fprintf(s_bhLog, "[fault] pc %08x\n", (unsigned)uc->uc_mcontext.gregs[14]);
	}
	n = backtrace(frames, 32);
	if (s_bhLog && s_bhLog != stderr)
		backtrace_symbols_fd(frames, n, fileno(s_bhLog));
#endif
	if (s_bhLog) fflush(s_bhLog);
	_exit(3);
}
void Platform_InstallFaultHandler(void)
{
	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_sigaction = Bh_Fault;
	sa.sa_flags = SA_SIGINFO;
	sigaction(SIGSEGV, &sa, NULL);
	sigaction(SIGBUS, &sa, NULL);
	sigaction(SIGILL, &sa, NULL);
	sigaction(SIGFPE, &sa, NULL);
	sigaction(SIGABRT, &sa, NULL);
}

/* ------------------------------------------------------------------- audio */
int SDL_InitSubSystem(u32 flags) { (void)flags; return 1; }
void SDL_QuitSubSystem(u32 flags) { (void)flags; }
SDL_AudioStream *SDL_OpenAudioDeviceStream(SDL_AudioDeviceID d, const SDL_AudioSpec *s, SDL_AudioStreamCallback c, void *u) { (void)d; (void)s; (void)c; (void)u; return NULL; }
int SDL_ResumeAudioStreamDevice(SDL_AudioStream *s) { (void)s; return 0; }
void SDL_DestroyAudioStream(SDL_AudioStream *s) { (void)s; }
int SDL_PutAudioStreamData(SDL_AudioStream *s, const void *d, int b) { (void)s; (void)d; (void)b; return 0; }
int SDL_GetAudioStreamQueued(SDL_AudioStream *s) { (void)s; return 0; }
int SDL_ClearAudioStream(SDL_AudioStream *s) { (void)s; return 1; }
int SDL_LockAudioStream(SDL_AudioStream *s) { (void)s; return 1; }
int SDL_UnlockAudioStream(SDL_AudioStream *s) { (void)s; return 1; }
SDL_AudioDeviceID SDL_GetAudioStreamDevice(SDL_AudioStream *s) { (void)s; return 0; }
int SDL_GetAudioDeviceFormat(SDL_AudioDeviceID id, SDL_AudioSpec *spec, int *frames) { (void)id; (void)spec; (void)frames; return 0; }
int SDL_GetAudioStreamFormat(SDL_AudioStream *s, SDL_AudioSpec *a, SDL_AudioSpec *b) { (void)s; (void)a; (void)b; return 0; }
const char *SDL_GetCurrentAudioDriver(void) { return "behost"; }
const char *SDL_GetError(void) { return "no audio in the byte-order test host"; }
const char *SDL_GetHint(const char *name) { (void)name; return NULL; }
int SDL_SetHint(const char *name, const char *value) { (void)name; (void)value; return 1; }

/* -------------------------------------------------------------------- disc */
int NativeXsdk_PrepareDisc(void) { return 0; }
void Platform_FixLoadedFile(int entry, void *bytes, int length) { (void)entry; (void)bytes; (void)length; }

/* ---------------------------------------------------------------- renderer */
static u16 s_bhVram[VRAM_WIDTH * VRAM_HEIGHT];
static unsigned s_bhVramGeneration = 1; /* bumped by every VRAM write (texel-kind cell maps) */
int g_windowWidth = 1280, g_windowHeight = 720;
int g_dbg_wireframeMode = 0, g_dbg_texturelessMode = 0, g_cfg_bilinearFiltering = 1;
extern int g_nativeCloseSeams;
static void Bh_Config(const char *section, const char *key, const char *value, void *context)
{
	int enabled;
	(void)context;
	if (strcmp(section, "graphics"))
		return;
	if (!strcmp(key, "interpolation") && !strcmp(value, "2")) { g_nativeHDEnableInterpolation = 2; return; }
	if (strcmp(value, "0") && strcmp(value, "1"))
		return;
	enabled = value[0] == '1';
	if (!strcmp(key, "interpolation")) g_nativeHDEnableInterpolation = enabled;
	if (!strcmp(key, "texture_filter")) g_cfg_bilinearFiltering = enabled;
	if (!strcmp(key, "widescreen")) g_nativeHDWidescreen = enabled;
	if (!strcmp(key, "close_seams")) g_nativeCloseSeams = enabled;
}
int NativeRenderer_InitialiseRender(char *name, int width, int height, int fullscreen)
{
	(void)name; (void)width; (void)height; (void)fullscreen;
	NativeConfig_Read("game:/ctr360.ini", Bh_Config, NULL);
	NativeHD_WidenSplitScreenHud();
	Platform_Log("[behost] interpolation=%d widescreen=%d close_seams=%d\n", g_nativeHDEnableInterpolation, g_nativeHDWidescreen, g_nativeCloseSeams);
	return 1;
}
int NativeRenderer_InitialisePSX(void) { return 1; }
void NativeRenderer_Shutdown(void) {}
void NativeRenderer_ResetDevice(void) {}
void NativeRenderer_BeginScene(void) { BH_CALL("begin", 0); }
void NativeRenderer_EndScene(void) {}
void NativeRenderer_SubmitScene(void) { BH_CALL("submit", 0); }
void NativeRenderer_EndGpuFrame(void) {}
void NativeRenderer_FinishGpuMeasurements(void) {}
void NativeRenderer_UpdateSwapIntervalState(int swapInterval) { (void)swapInterval; }
void NativeRenderer_SwapWindow(void) {}
void NativeRenderer_StoreFrameBuffer(int x, int y, int w, int h) { BH_CALL("store", x, y, w, h); }
void NativeRenderer_StoreFeedback(int x, int y, int w, int h) { BH_CALL("feedback", x, y, w, h); }
void NativeRenderer_DebugDumpVRAM(int x, int y, int w, int h, const char *tag) { (void)x; (void)y; (void)w; (void)h; (void)tag; }
void NativeRenderer_DebugDumpVRAMRaw(const char *tag) { (void)tag; }
void NativeRenderer_PresentVRAMDisplay(void) { BH_CALL("present-display", 0); }
void NativeRenderer_PresentVRAMRect(int x, int y, int w, int h) { BH_CALL("present", x, y, w, h); }
void NativeRenderer_SaveVRAM(const char *f, int x, int y, int w, int h, int fb) { (void)f; (void)x; (void)y; (void)w; (void)h; (void)fb; }
void NativeRenderer_RequestCapture(void) {}
int NativeRenderer_MidpointsFit(void) { return 1; }
void NativeRenderer_SetUIPass(int pass) { BH_CALL("uipass", pass); }
static int Bh_ValidRect(int x, int y, int w, int h) { return x >= 0 && y >= 0 && w > 0 && h > 0 && x <= VRAM_WIDTH - w && y <= VRAM_HEIGHT - h; }
void NativeRenderer_ClearVRAM(int x, int y, int w, int h, u8 r, u8 g, u8 b) { BH_CALL("clearvram", x, y, w, h, r, g, b); }
void NativeRenderer_Clear(int x, int y, int w, int h, u8 r, u8 g, u8 b) { BH_CALL("clear", x, y, w, h, r, g, b); }
void NativeRenderer_CopyVRAM(u16 *src, int x, int y, int w, int h, int dst_x, int dst_y)
{
	s64 sx = x, sy = y, dx = dst_x, dy = dst_y, width = w, height = h;
	int fromVRAM = src == NULL;
	int sourceWidth = fromVRAM ? VRAM_WIDTH : w;
	int sourceHeight = fromVRAM ? VRAM_HEIGHT : h;
	int stride = sourceWidth;
	int firstRow, endRow, rowStep, row;
	BH_CALL(fromVRAM ? "movevram" : "loadvram", x, y, w, h, dst_x, dst_y);
	if (width <= 0 || height <= 0) return;
	if (sx < 0) { width += sx; dx -= sx; sx = 0; }
	if (sy < 0) { height += sy; dy -= sy; sy = 0; }
	if (dx < 0) { width += dx; sx -= dx; dx = 0; }
	if (dy < 0) { height += dy; sy -= dy; dy = 0; }
	if (width > sourceWidth - sx) width = sourceWidth - sx;
	if (height > sourceHeight - sy) height = sourceHeight - sy;
	if (width > VRAM_WIDTH - dx) width = VRAM_WIDTH - dx;
	if (height > VRAM_HEIGHT - dy) height = VRAM_HEIGHT - dy;
	if (width <= 0 || height <= 0) return;
	x = (int)sx; y = (int)sy; dst_x = (int)dx; dst_y = (int)dy; w = (int)width; h = (int)height;
	if (fromVRAM)
		src = s_bhVram;
	firstRow = 0; endRow = h; rowStep = 1;
	if (fromVRAM && dst_y > y && dst_y < y + h) { firstRow = h - 1; endRow = -1; rowStep = -1; }
	for (row = firstRow; row != endRow; row += rowStep)
		memmove(s_bhVram + (dst_y + row) * VRAM_WIDTH + dst_x, src + (y + row) * stride + x, w * sizeof(u16));
	s_bhVramDirty = 1; s_bhVramGeneration++;
	if (Bh_Dumping() && !fromVRAM)
	{
		BehostHash rect;
		Bh_Init(&rect);
		for (row = 0; row < h; row++)
		{
			int i;
			for (i = 0; i < w; i++)
				Bh_U16(&rect, s_bhVram[(dst_y + row) * VRAM_WIDTH + dst_x + i]);
		}
		fprintf(s_bhDump, "  pixels %08x\n", rect.h);
	}
}
void NativeRenderer_ReadVRAM(u16 *dst, int x, int y, int w, int h)
{
	int row;
	if (!dst || !Bh_ValidRect(x, y, w, h)) return;
	for (row = 0; row < h; row++)
		memcpy(dst + row * w, s_bhVram + (y + row) * VRAM_WIDTH + x, w * 2);
}
void NativeRenderer_UpdateVRAM(void) {}
int NativeRenderer_GetVRAMStateSize(void) { return sizeof(s_bhVram); }
int NativeRenderer_CaptureVRAMState(void *dst, int size) { if (!dst || size < (int)sizeof(s_bhVram)) return 0; memcpy(dst, s_bhVram, sizeof(s_bhVram)); return 1; }
int NativeRenderer_RestoreVRAMState(const void *src, int size) { if (!src || size < (int)sizeof(s_bhVram)) return 0; memcpy(s_bhVram, src, sizeof(s_bhVram)); s_bhVramDirty = 1; s_bhVramGeneration++; return 1; }
TextureID NativeRenderer_GetVRAMTexture(void) { return 1; }
TextureID NativeRenderer_GetWhiteTexture(void) { return 2; }
void NativeRenderer_SetBlendMode(BlendMode m) { BH_CALL("blend", (int)m); }
void NativeRenderer_SetStencilMode(int drawPrim) { BH_CALL("stencil", drawPrim); }
void NativeRenderer_SetOffscreenState(const RECT16 *r, int enable) { BH_CALL("offscreen", r ? r->x : 0, r ? r->y : 0, r ? r->w : 0, r ? r->h : 0, enable); }
void NativeRenderer_SetProjection(const RECT16 *d, const DISPENV *e, int offscreen)
{
	BH_CALL("projection", d->x, d->y, d->w, d->h, e->disp.x, e->disp.y, e->disp.w, e->disp.h, offscreen);
}
void NativeRenderer_SetupClipMode(const RECT16 *c, const DISPENV *e, int enable)
{
	BH_CALL("clip", c->x, c->y, c->w, c->h, e->disp.x, e->disp.y, e->disp.w, e->disp.h, enable);
}
/* 15-bit pages ignore the CLUT (psx.frag XV_FORMAT 2): the game leaves that halfword
 * unwritten there (UI_RenderFrame_Wumpa3D_2P3P4P), so it holds stale, host-dependent bytes. */
static int s_bhTexFormat;
void NativeRenderer_SetTexture(TextureID t, TexFormat f) { BH_CALL("texture", (int)t, (int)f); s_bhTexFormat = (int)f; }
void NativeRenderer_SetOverrideTextureSize(int w, int h) { BH_CALL("texsize", w, h); }
void NativeRenderer_SetPSXTextureSemiTransPass(int pass) { BH_CALL("stpass", pass); s_bhSeamPass = pass; }
#include "platform/native_texel_kind.h"
/* As the console renderer, without its cache or GPU-written checks (nothing here
 * draws into VRAM). */
int NativeRenderer_PSXTexelKind(const GrVertex *vertices, int count, TexFormat texFormat)
{
	static int exactEnv = -1, checkEnv = -1;
	unsigned page, clut, rect[4], kind;
	int whole;
	if (texFormat > TF_8_BIT || count <= 0) return 0;
	if (!NativeTexel_PrimitiveRect(vertices, count, &page, &clut, rect)) return 0;
	if (exactEnv < 0) { exactEnv = getenv("BEHOST_EXACT_TEXELS") != NULL; checkEnv = getenv("BEHOST_TEXEL_CHECK") != NULL; }
	whole = (rect[2] - rect[0] + 1) * (rect[3] - rect[1] + 1) > NATIVE_TEXEL_RECT_MAX;
	if (whole)
		kind = NativeTexel_PaletteKind(s_bhVram, clut, texFormat);
	else if (exactEnv)
		kind = NativeTexel_RectKind(s_bhVram, page, clut, texFormat, rect[0], rect[1], rect[2], rect[3]);
	else
		kind = NativeTexel_RectKindFast(s_bhVram, s_bhVramGeneration, page, clut, texFormat, rect[0], rect[1], rect[2], rect[3]);
	if (checkEnv && !whole)
	{
		/* BEHOST_TEXEL_CHECK: fast vs exact draw the same passes (no visible texel = either). */
		static unsigned checks, differ;
		unsigned exact = NativeTexel_RectKind(s_bhVram, page, clut, texFormat, rect[0], rect[1], rect[2], rect[3]);
		if (exact != 0 && NativeTexel_Classify(exact) != NativeTexel_Classify(kind)) differ++;
		if (++checks % 200000 == 0)
			Platform_Log("[texelcheck] %u checks, %u differ, cell scans %u, exact scans %u\n", checks, differ, g_nativeTexelCellScans, g_nativeTexelExactScans);
	}
	s_bhKindCount[kind]++; s_bhKindVerts[kind] += (unsigned)count;
	return NativeTexel_Classify(kind);
}
void NativeRenderer_SetPSXTextureOutputSTP(int enabled) { BH_CALL("stpout", enabled); }
void NativeRenderer_SetPSXDrawMaskSet(int maskSet) { BH_CALL("mask", maskSet); }
/* BEHOST_DRAWLOG: vertices uploaded and draws per frame (the console renderer's per-frame rings). */
void NativeRenderer_UpdateVertexBuffer(const GrVertex *v, int count) { s_bhVertices = v; s_bhVertexCount = count; s_bhFrameVerts += (unsigned)count; }
/* BEHOST_COVERAGE: every triangle drawn is filled into a VRAM-sized mask; at the
 * end of each frame the drawn 512x216 view counts the pixels nothing covered
 * (where the console shows the clear colour). */
static u8 s_bhCov[512][1024];
static unsigned s_bhCovFrames, s_bhCovHoleFrames, s_bhCovMax, s_bhCovSaved;
static unsigned long s_bhCovSum;
/* BEHOST_COVSCALE=n (with BEHOST_COVERAGE): coverage at n times the PlayStation
 * resolution, corners moved by close_seams' growth lanes where psx.vert applies
 * them (passes 0 and 1), as the console rasterises at 720p: hairline cracks
 * between polygons show here and not at 1x. Rows 130-215 of the drawn buffer
 * (the ground in front of the camera with BEHOST_NOSKY). */
#define BH_COVHI_MAX 4
static u8 s_bhCovHi[2][216 * BH_COVHI_MAX][512 * BH_COVHI_MAX];
static int s_bhCovScale = -1;
static unsigned s_bhCovHiFrames, s_bhCovHiHoleFrames, s_bhCovHiSaved; static unsigned long s_bhCovHiSum;
/* BEHOST_CRACKLOG=n: for n frames with cracks, the triangles whose edges pass
 * within 2 PlayStation pixels of the crack pixel nearest the camera. */
#define BH_TRILOG_MAX 32768
static struct { GrVertex v[3]; int pass; } s_bhTriLog[BH_TRILOG_MAX];
static int s_bhTriLogCount, s_bhCrackLogs = -1;
static void Bh_CovTriangleHi(const GrVertex *a)
{
	int S = s_bhCovScale, grown = s_bhSeamPass <= 1, r, i, minx, maxx, miny, maxy, x, y;
	float X[3], Y[3], area;
	if (s_bhCrackLogs < 0) s_bhCrackLogs = getenv("BEHOST_CRACKLOG") ? atoi(getenv("BEHOST_CRACKLOG")) : 0;
	if (s_bhCrackLogs > 0 && s_bhTriLogCount < BH_TRILOG_MAX)
	{
		memcpy(s_bhTriLog[s_bhTriLogCount].v, a, sizeof(GrVertex) * 3);
		s_bhTriLog[s_bhTriLogCount++].pass = s_bhSeamPass;
	}
	for (i = 0; i < 3; i++)
	{
		X[i] = (float)a[i].x + (grown ? a[i]._p0 / 64.0f : 0.0f);
		Y[i] = (float)a[i].y + (grown ? a[i]._p1 / 64.0f : 0.0f);
	}
	area = (X[1] - X[0]) * (Y[2] - Y[0]) - (X[2] - X[0]) * (Y[1] - Y[0]);
	if (area == 0.0f) return;
	for (r = 0; r < 2; r++)
	{
		float top = r * 256.0f;
		float lx = X[0], hx = X[0], ly = Y[0], hy = Y[0];
		for (i = 1; i < 3; i++) { if (X[i] < lx) lx = X[i]; if (X[i] > hx) hx = X[i]; if (Y[i] < ly) ly = Y[i]; if (Y[i] > hy) hy = Y[i]; }
		minx = (int)((lx) * S) - 1; maxx = (int)((hx) * S) + 1; miny = (int)((ly - top) * S) - 1; maxy = (int)((hy - top) * S) + 1;
		if (minx < 0) minx = 0;
		if (miny < 130 * S) miny = 130 * S;
		if (maxx > 512 * S - 1) maxx = 512 * S - 1;
		if (maxy > 216 * S - 1) maxy = 216 * S - 1;
		for (y = miny; y <= maxy; y++)
			for (x = minx; x <= maxx; x++)
			{
				float px = (x + 0.5f) / S, py = (y + 0.5f) / S + top;
				float e0 = (X[1] - X[0]) * (py - Y[0]) - (Y[1] - Y[0]) * (px - X[0]);
				float e1 = (X[2] - X[1]) * (py - Y[1]) - (Y[2] - Y[1]) * (px - X[1]);
				float e2 = (X[0] - X[2]) * (py - Y[2]) - (Y[0] - Y[2]) * (px - X[2]);
				if ((e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0))
					s_bhCovHi[r][y][x] = 1;
			}
	}
}
static void Bh_CovHiFrameEnd(int r, int counted)
{
	int S = s_bhCovScale, x, y;
	unsigned holes = 0;
	if (S <= 0) return;
	for (y = 130 * S; y < 216 * S; y++)
		for (x = 0; x < 512 * S; x++)
			holes += !s_bhCovHi[r][y][x];
	if (counted && holes >= 4 && holes < 3000 && s_bhCrackLogs > 0)
	{
		/* the crack pixel nearest the camera (lowest on screen) */
		int hx = -1, hy = -1, t;
		for (y = 216 * S - 1; y >= 130 * S && hx < 0; y--)
			for (x = 0; x < 512 * S; x++)
				if (!s_bhCovHi[r][y][x]) { hx = x; hy = y; break; }
		if (hx >= 0)
		{
			float px = (hx + 0.5f) / S, py = (hy + 0.5f) / S + r * 256;
			s_bhCrackLogs--;
			Platform_Log("[crack] frame %d holes %u pixel %.2f,%.2f (psx, buffer %d)\n", s_bhFrame, holes, px, py - r * 256, r);
			for (t = 0; t < s_bhTriLogCount; t++)
			{
				const GrVertex *v = s_bhTriLog[t].v;
				float best = 1e9f;
				int e;
				for (e = 0; e < 3; e++)
				{
					float ax = v[e].x, ay = v[e].y, bx = v[(e + 1) % 3].x, by = v[(e + 1) % 3].y;
					float dx = bx - ax, dy = by - ay, l2 = dx * dx + dy * dy, u = l2 > 0 ? ((px - ax) * dx + (py - ay) * dy) / l2 : 0, d;
					if (u < 0) u = 0;
					if (u > 1) u = 1;
					d = (ax + u * dx - px) * (ax + u * dx - px) + (ay + u * dy - py) * (ay + u * dy - py);
					if (d < best) best = d;
				}
				if (best < 4.0f)
					fprintf(s_bhLog ? s_bhLog : stderr, "[crack]   tri %d pass %d dist %.2f: (%d,%d g%d,%d uv%d,%d) (%d,%d g%d,%d uv%d,%d) (%d,%d g%d,%d uv%d,%d) page %d clut %d\n", t, s_bhTriLog[t].pass, best,
					        v[0].x, v[0].y, v[0]._p0, v[0]._p1, v[0].u, v[0].v, v[1].x, v[1].y, v[1]._p0, v[1]._p1, v[1].u, v[1].v, v[2].x, v[2].y, v[2]._p0, v[2]._p1, v[2].u, v[2].v, v[0].page, v[0].clut);
			}
		}
	}
	s_bhTriLogCount = 0;
	if (counted)
	{
		s_bhCovHiFrames++;
		s_bhCovHiSum += holes;
		if (holes >= 4) s_bhCovHiHoleFrames++;
		if (holes >= 8 && s_bhCovHiSaved < 16 && (s_bhFrame % (getenv("BEHOST_COVEVERY") ? atoi(getenv("BEHOST_COVEVERY")) : 20)) == 0)
		{
			char path[512];
			FILE *f;
			snprintf(path, sizeof(path), "%s/covhi_%05d.pgm", getenv("BEHOST_ROOT") ? getenv("BEHOST_ROOT") : ".", s_bhFrame);
			if ((f = fopen(path, "wb")) != NULL)
			{
				fprintf(f, "P5 %d %d 255\n", 512 * S, 86 * S);
				for (y = 130 * S; y < 216 * S; y++)
					for (x = 0; x < 512 * S; x++)
						fputc(s_bhCovHi[r][y][x] ? 40 : 255, f);
				fclose(f);
				s_bhCovHiSaved++;
				Platform_Log("[covhi] frame %d holes %u saved %s\n", s_bhFrame, holes, path);
			}
		}
		if (s_bhCovHiFrames == 600)
		{
			Platform_Log("[covhi] level %d scale %d frames %u with cracks(>=4 px) %u avg uncovered %lu\n", (int)sdata->gGT->levelID, S, s_bhCovHiFrames, s_bhCovHiHoleFrames, s_bhCovHiSum / s_bhCovHiFrames);
			s_bhCovHiFrames = s_bhCovHiHoleFrames = 0;
			s_bhCovHiSum = 0;
		}
	}
	memset(s_bhCovHi, 0, sizeof(s_bhCovHi));
}
static void Bh_CovTriangle(const GrVertex *a)
{
	if (s_bhCovScale < 0) { s_bhCovScale = getenv("BEHOST_COVSCALE") ? atoi(getenv("BEHOST_COVSCALE")) : 0; if (s_bhCovScale > BH_COVHI_MAX) s_bhCovScale = BH_COVHI_MAX; }
	if (s_bhCovScale > 0) Bh_CovTriangleHi(a);
	{
	int x0 = a[0].x, y0 = a[0].y, x1 = a[1].x, y1 = a[1].y, x2 = a[2].x, y2 = a[2].y;
	int minx = x0 < x1 ? (x0 < x2 ? x0 : x2) : (x1 < x2 ? x1 : x2), maxx = x0 > x1 ? (x0 > x2 ? x0 : x2) : (x1 > x2 ? x1 : x2);
	int miny = y0 < y1 ? (y0 < y2 ? y0 : y2) : (y1 < y2 ? y1 : y2), maxy = y0 > y1 ? (y0 > y2 ? y0 : y2) : (y1 > y2 ? y1 : y2);
	long long area = (long long)(x1 - x0) * (y2 - y0) - (long long)(x2 - x0) * (y1 - y0);
	int x, y;
	if (area == 0) return;
	if (minx < 0) minx = 0;
	if (miny < 0) miny = 0;
	if (maxx > 1023) maxx = 1023;
	if (maxy > 511) maxy = 511;
	for (y = miny; y <= maxy; y++)
		for (x = minx; x <= maxx; x++)
		{
			/* pixel centres, both windings; edges count as covered */
			long long px = 2 * x + 1, py = 2 * y + 1;
			long long e0 = (long long)(2 * x1 - 2 * x0) * (py - 2 * y0) - (long long)(2 * y1 - 2 * y0) * (px - 2 * x0);
			long long e1 = (long long)(2 * x2 - 2 * x1) * (py - 2 * y1) - (long long)(2 * y2 - 2 * y1) * (px - 2 * x1);
			long long e2 = (long long)(2 * x0 - 2 * x2) * (py - 2 * y2) - (long long)(2 * y0 - 2 * y2) * (px - 2 * x2);
			if ((e0 >= 0 && e1 >= 0 && e2 >= 0) || (e0 <= 0 && e1 <= 0 && e2 <= 0))
				s_bhCov[y][x] = 1;
		}
	}
}
/* BEHOST_PROBE (226_00 DrawLevelOvr1P_Probe): this frame's notes on faces
 * over the probe pixel, printed when nothing covered it. */
static char s_bhProbeLines[48][400];
static int s_bhProbeCount, s_bhProbePrinted;
void Bh_ProbeNote(const char *line)
{
	if (s_bhProbeCount < 48)
		snprintf(s_bhProbeLines[s_bhProbeCount++], sizeof(s_bhProbeLines[0]), "%s", line);
}
static void Bh_CovFrameEnd(void)
{
	static int s_on = -1;
	unsigned holes[2] = {0, 0}, best;
	int r, x, y, base;
	if (s_on < 0) s_on = getenv("BEHOST_COVERAGE") != NULL;
	if (!s_on) return;
	if (getenv("BEHOST_CAMBOT") && sdata && sdata->gGT && sdata->gGT->drivers[1])
		sdata->gGT->cameraDC[0].driverToFollow = sdata->gGT->drivers[1];
	/* BEHOST_NOSKY (no sky drawn): only the bottom 40% of the view counts, where
	 * track, walls and karts fill the view behind a kart. */
	{
		int top = getenv("BEHOST_NOSKY") ? 130 : 0;
		for (r = 0; r < 2; r++)
			for (y = r * 256 + top; y < r * 256 + 216; y++)
				for (x = 0; x < 512; x++)
					holes[r] += !s_bhCov[y][x];
		/* the drawn buffer is the one with level geometry over its top rows too */
		if (top)
		{
			unsigned topFill[2] = {0, 0};
			for (r = 0; r < 2; r++)
				for (y = r * 256; y < r * 256 + 130; y++)
					for (x = 0; x < 512; x += 4)
						topFill[r] += s_bhCov[y][x];
			r = topFill[0] >= topFill[1] ? 0 : 1;
			holes[1 - r] = 0xffffffffu;
		}
	}
	r = holes[0] < holes[1] ? 0 : 1;
	best = holes[r];
	base = r * 256;
	{
		static int px = -2, py;
		if (px == -2) { px = -1; if (getenv("BEHOST_PROBE")) sscanf(getenv("BEHOST_PROBE"), "%d,%d", &px, &py); }
		if (px >= 0 && !s_bhCov[base + py][px] && best < 512 * 216 / 4 && s_bhProbePrinted < 6)
		{
			int i;
			s_bhProbePrinted++;
			Platform_Log("[probe] frame %d pixel %d,%d uncovered; %d notes\n", s_bhFrame, px, py, s_bhProbeCount);
			for (i = 0; i < s_bhProbeCount; i++)
				fprintf(s_bhLog ? s_bhLog : stderr, "[probe]   %s\n", s_bhProbeLines[i]); /* past the trace filter */
		}
		s_bhProbeCount = 0;
	}
	Bh_CovHiFrameEnd(r, sdata && sdata->gGT && sdata->gGT->levelID < 25 && best < 512 * 216 / 4);
	/* only race frames with a drawn view (a mostly empty buffer is a load or fade) */
	if (sdata && sdata->gGT && sdata->gGT->levelID < 25 && best < 512 * 216 / 4)
	{
		s_bhCovFrames++;
		s_bhCovSum += best;
		if (best >= 16) s_bhCovHoleFrames++;
		if (best > s_bhCovMax) s_bhCovMax = best;
		if (best >= 64 && s_bhCovSaved < 12 && (s_bhFrame % (getenv("BEHOST_COVEVERY") ? atoi(getenv("BEHOST_COVEVERY")) : 20)) == 0)
		{
			char path[512];
			FILE *f;
			snprintf(path, sizeof(path), "%s/cov_%05d.pgm", getenv("BEHOST_ROOT") ? getenv("BEHOST_ROOT") : ".", s_bhFrame);
			f = fopen(path, "wb");
			if (f)
			{
				fprintf(f, "P5 512 216 255\n");
				for (y = 0; y < 216; y++)
					for (x = 0; x < 512; x++)
						fputc(s_bhCov[base + y][x] ? 40 : 255, f);
				fclose(f);
				s_bhCovSaved++;
				{
					struct Driver *d = sdata->gGT->cameraDC[0].driverToFollow;
					Platform_Log("[cov] frame %d holes %u saved %s camera-driver pos %d %d %d\n", s_bhFrame, best, path, d ? d->posCurr.x >> 8 : 0, d ? d->posCurr.y >> 8 : 0, d ? d->posCurr.z >> 8 : 0);
				}
			}
		}
		if (s_bhCovFrames == 600)
		{
			Platform_Log("[cov] level %d frames %u with holes(>=16 px) %u avg uncovered %lu max %u\n", (int)sdata->gGT->levelID, s_bhCovFrames, s_bhCovHoleFrames, s_bhCovSum / s_bhCovFrames, s_bhCovMax);
			s_bhCovFrames = s_bhCovHoleFrames = s_bhCovMax = 0;
			s_bhCovSum = 0;
		}
	}
	memset(s_bhCov, 0, sizeof(s_bhCov));
}
void NativeRenderer_DrawTriangles(int first, int triangles)
{
	int i, end = first + triangles * 3;
	s_bhFrameDraws++;
	if (getenv("BEHOST_COVERAGE") && s_bhVertices && first >= 0 && first + triangles * 3 <= s_bhVertexCount)
	{
		int t;
		for (t = 0; t < triangles; t++)
			Bh_CovTriangle(&s_bhVertices[first + t * 3]);
	}
	if (getenv("BEHOST_SEAMCENSUS") && s_bhVertices && first >= 0 && first + triangles * 3 <= s_bhVertexCount && s_bhSeamPass != 2)
	{
		int t;
		for (t = 0; t < triangles; t++)
		{
			const GrVertex *a = &s_bhVertices[first + t * 3];
			int area2 = (a[1].x - a[0].x) * (a[2].y - a[0].y) - (a[2].x - a[0].x) * (a[1].y - a[0].y);
			int grown = a[0]._p0 | a[0]._p1 | a[1]._p0 | a[1]._p1 | a[2]._p0 | a[2]._p1;
			if (area2 < 0) area2 = -area2;
			s_bhSeam[grown ? 0 : area2 < 64 ? 1 : area2 < 256 ? 2 : 3]++;
			if (!grown) s_bhSeamTiny[area2 == 0 ? 0 : area2 < 8 ? 1 : area2 < 16 ? 2 : area2 < 32 ? 3 : area2 < 64 ? 4 : 5]++;
		}
	}
	BH_CALL("draw", first, triangles);
	if (s_bhVertices == NULL || first < 0 || end > s_bhVertexCount)
	{
		BH_CALL("draw-outside", s_bhVertexCount);
		return;
	}
	for (i = first; i < end; i++)
	{
		const GrVertex *v = &s_bhVertices[i];
		Bh_U16(&s_bhCmd, (u16)v->x); Bh_U16(&s_bhCmd, (u16)v->y); Bh_U16(&s_bhCmd, (u16)v->page); Bh_U16(&s_bhCmd, (s_bhTexFormat < 2) ? (u16)v->clut : 0);
		Bh_Byte(&s_bhCmd, v->u); Bh_Byte(&s_bhCmd, v->v); Bh_Byte(&s_bhCmd, v->bright); Bh_Byte(&s_bhCmd, v->dither);
		Bh_Byte(&s_bhCmd, v->r); Bh_Byte(&s_bhCmd, v->g); Bh_Byte(&s_bhCmd, v->b); Bh_Byte(&s_bhCmd, v->a);
		Bh_Byte(&s_bhCmd, (u8)v->tcx); Bh_Byte(&s_bhCmd, (u8)v->tcy);
		if (Bh_Dumping())
			fprintf(s_bhDump, "  v %d %d page %d clut %d uv %d %d br %d di %d rgba %d %d %d %d tc %d %d\n", v->x, v->y, v->page, v->clut, v->u, v->v,
			        v->bright, v->dither, v->r, v->g, v->b, v->a, v->tcx, v->tcy);
	}
}
static void Bh_PrintWriter(const void *dst);
void Behost_NotePacket(const void *packet)
{
	const u32 *w = (const u32 *)packet;
	int i, len;
	if (!Bh_Dumping())
		return;
	len = getlen(packet);
	fprintf(s_bhDump, "pkt code=%02x len=%d", getcode(packet), len);
	for (i = 1; i <= len && i <= 16; i++)
		fprintf(s_bhDump, " %08x", w[i]);
	Bh_PrintWriter(&w[1]);
	fputc('\n', s_bhDump);
}
void NativeRenderer_PushDebugLabel(const char *label) { (void)label; }
void NativeRenderer_PopDebugLabel(void) {}

/* ---------------------------------------------------------------- frames */
static u32 Bh_StateHash(void)
{
	BehostHash s;
	struct GameTracker *gGT = sdata ? sdata->gGT : NULL;
	int i;
	Bh_Init(&s);
	if (gGT == NULL)
		return 0;
	Bh_U32(&s, (u32)gGT->levelID);
	Bh_U32(&s, (u32)gGT->gameMode1);
	Bh_U32(&s, (u32)gGT->gameMode2);
	for (i = 0; i < 8; i++)
	{
		struct Driver *d = gGT->drivers[i];
		if (d == NULL)
		{
			Bh_U32(&s, 0xffffffffu);
			continue;
		}
		Bh_U32(&s, (u32)d->posCurr.x);
		Bh_U32(&s, (u32)d->posCurr.y);
		Bh_U32(&s, (u32)d->posCurr.z);
		Bh_U16(&s, (u16)d->angle);
		Bh_U16(&s, (u16)d->speedApprox);
	}
	return s.h;
}

/* Both random number generators: the game's and the particles'. */
static u32 Bh_RngHash(void)
{
	BehostHash s;
	struct GameTracker *gGT = sdata ? sdata->gGT : NULL;
	Bh_Init(&s);
	Bh_U32(&s, (u32)sdata->randomNumber);
	if (gGT != NULL)
	{
		Bh_U32(&s, (u32)gGT->deadcoed_struct.state0);
		Bh_U32(&s, (u32)gGT->deadcoed_struct.state1);
	}
	return s.h;
}

/* Level instances (not in the instance pool): position, scale and flags. */
static u32 Bh_LevelInstanceHash(void)
{
	BehostHash s;
	struct GameTracker *gGT = sdata ? sdata->gGT : NULL;
	u32 i;
	Bh_Init(&s);
	if (gGT == NULL || gGT->level1 == NULL || gGT->level1->ptrInstDefs == NULL)
		return 0;
	for (i = 0; i < gGT->level1->numInstances && i < 4096; i++)
	{
		struct Instance *inst = gGT->level1->ptrInstDefs[i].ptrInstance;
		if (inst == NULL)
			continue;
		Bh_U32(&s, (u32)inst->matrix.t[0]);
		Bh_U32(&s, (u32)inst->matrix.t[1]);
		Bh_U32(&s, (u32)inst->matrix.t[2]);
		Bh_U32(&s, (u32)inst->flags);
		Bh_U16(&s, (u16)inst->scale.x);
		Bh_U16(&s, (u16)inst->animFrame);
	}
	return s.h;
}

static void Bh_EndFrame(void)
{
	struct GameTracker *gGT = sdata ? sdata->gGT : NULL;
	if (s_bhVramDirty)
	{
		BehostHash v;
		int i;
		Bh_Init(&v);
		for (i = 0; i < VRAM_WIDTH * VRAM_HEIGHT; i++)
			Bh_U16(&v, s_bhVram[i]);
		s_bhVramHash = v.h;
		s_bhVramDirty = 0;
	}
	{
		static int s_lastLevel = -2;
		static void *s_lastList = (void *)1;
		if (gGT && ((int)gGT->levelID != s_lastLevel || (void *)sdata->PLYROBJECTLIST != s_lastList))
		{
			s_lastLevel = gGT->levelID;
			s_lastList = (void *)sdata->PLYROBJECTLIST;
			Platform_Log("[behost] frame %d level %d mpk %08x plyrobjectlist %08x first %08x\n", s_bhFrame, s_lastLevel, (unsigned)sdata->ptrMPK,
			             (unsigned)(uintptr_t)s_lastList, s_lastList ? (unsigned)(uintptr_t)sdata->PLYROBJECTLIST[0] : 0u);
		}
	}
	if (s_bhTrace)
		fprintf(s_bhTrace, "f=%d vb=%d lvl=%d m1=%08x lf=%d calls=%u cmd=%08x vram=%08x st=%08x lev=%08x rng=%08x\n", s_bhFrame, s_nativeVBlankCount,
		        gGT ? (int)gGT->levelID : -1, gGT ? (unsigned)gGT->gameMode1 : 0u, gGT ? gGT->framesInThisLEV : -1, s_bhCalls, s_bhCmd.h,
		        s_bhVramHash, Bh_StateHash(), Bh_LevelInstanceHash(), Bh_RngHash());
	if (Bh_Dumping() && gGT && Bh_EnvSet("BEHOST_DUMPST"))
	{
		int k;
		for (k = 0; k < 8; k++)
		{
			struct Driver *d = gGT->drivers[k];
			if (d == NULL)
				fprintf(s_bhDump, "st %d null\n", k);
			else
				fprintf(s_bhDump, "st %d %08x pos %d %d %d ang %d spd %d rev %d fbx %d meter %d warn %d ks %d act %08x\n", k, (unsigned)(uintptr_t)d,
				        (int)d->posCurr.x, (int)d->posCurr.y, (int)d->posCurr.z, (int)(u16)d->angle, (int)(u16)d->speedApprox, (int)d->revEngineState,
				        (int)d->failedBoostExhaustTimer, (int)d->turbo_MeterRoomLeft, (int)d->const_turboLowRoomWarning, (int)d->kartState,
				        (unsigned)d->actionsFlagSet);
		}
	}
	if (Bh_Dumping() && gGT && Bh_EnvSet("BEHOST_DUMPDRV"))
	{
		int i;
		for (i = 0; i < 8; i++)
		{
			struct Driver *d = gGT->drivers[i];
			if (d)
				fprintf(s_bhDump, "driver %d pos %d %d %d angle %d speed %d\n", i, d->posCurr.x, d->posCurr.y, d->posCurr.z, d->angle, d->speedApprox);
			if (d)
			{
				const struct NavFrame *nf = d->botData.botNavFrame;
				fprintf(s_bhDump, "driver %d phys spd %d base %d fire %d res %d ks %d ter %d act %08x vel %d %d %d turn %d drift %d item %d wump %d\n", i, d->speed,
				        d->baseSpeed, d->fireSpeed, d->reserves, d->kartState, d->currentTerrain, (unsigned)d->actionsFlagSet, d->xSpeed, d->ySpeed,
				        d->zSpeed, d->turnAngleCurr, d->multDrift, (int)d->heldItemID, (int)d->numWumpas);
				fprintf(s_bhDump, "driver %d bot fl %08x acc %d path %d prog %d dmg %d nav %d %d %d d %d %d f %d op %d ai %d %d %d %d %d %d\n", i,
				        (unsigned)d->botData.botFlags, d->botData.botAccel, d->botData.botPath, d->botData.navProgressRemainder, d->botData.aiDamageState,
				        nf ? nf->pos.x : 0, nf ? nf->pos.y : 0, nf ? nf->pos.z : 0, nf ? nf->distToNextNavXYZ : 0, nf ? nf->distToNextNavXZ : 0,
				        nf ? nf->flags : 0, nf ? nf->pathChangeOpcode : 0, d->botData.aiPhysics.rotXZ, d->botData.aiPhysics.driftTarget,
				        d->botData.aiPhysics.mulDrift, d->botData.aiPhysics.simpTurnState, d->botData.aiPhysics.turboMeter, d->botData.aiPhysics.fireLevel);
				fprintf(s_bhDump, "driver %d lap cpi %d dist %u chk %u back %u mdir %d %d %d nav %d %d %d\n", i, (int)d->botData.ai_quadblock_checkpointIndex,
				        (unsigned)d->distanceToFinish_curr, (unsigned)d->distanceToFinish_checkpoint, (unsigned)d->distanceDrivenBackwards,
				        (int)(s16)CTR_ReadU16LE(&d->matrixMovingDir.m[0][2]), (int)(s16)CTR_ReadU16LE(&d->matrixMovingDir.m[1][2]),
				        (int)(s16)CTR_ReadU16LE(&d->matrixMovingDir.m[2][2]), nf ? (int)nf->goBackCount : -1, nf ? (int)nf->rot[0] : -1, nf ? (int)nf->rot[1] : -1);
			}
		}
	}
	if (Bh_Dumping() && gGT && Bh_EnvSet("BEHOST_DUMPINST"))
	{
		struct Instance *inst = (struct Instance *)gGT->JitPools.instance.taken.first;
		int guard = 0;
		int levIndex = 0;
		for (;; guard++)
		{
			if (inst == NULL || guard >= 512)
			{
				/* then the level's own instances (not in the pool) */
				if (gGT->level1 == NULL || levIndex >= gGT->level1->numInstances)
					break;
				inst = gGT->level1->ptrInstDefs[levIndex++].ptrInstance;
				if (inst == NULL)
					continue;
			}
			const s16 *m = &inst->matrix.m[0][0];
			fprintf(s_bhDump, "inst %.16s fl %08x sc %d %d %d a %d f %d m %d %d %d %d %d %d %d %d %d t %d %d %d\n", inst->name, (unsigned)inst->flags,
			        inst->scale.x, inst->scale.y, inst->scale.z, inst->animIndex, inst->animFrame, (s16)CTR_ReadU16LE(&m[0]), (s16)CTR_ReadU16LE(&m[1]),
			        (s16)CTR_ReadU16LE(&m[2]), (s16)CTR_ReadU16LE(&m[3]), (s16)CTR_ReadU16LE(&m[4]), (s16)CTR_ReadU16LE(&m[5]), (s16)CTR_ReadU16LE(&m[6]),
			        (s16)CTR_ReadU16LE(&m[7]), (s16)CTR_ReadU16LE(&m[8]), (int)inst->matrix.t[0], (int)inst->matrix.t[1], (int)inst->matrix.t[2]);
			inst = (levIndex == 0) ? inst->next : NULL;
		}
	}
	if (Bh_Dumping() && gGT && Bh_EnvSet("BEHOST_DUMPPART"))
	{
		struct Particle *lists[2];
		int l;
		lists[0] = gGT->particleList_ordinary;
		lists[1] = gGT->particleList_heatWarp;
		for (l = 0; l < 2; l++)
		{
			struct Particle *pt = lists[l];
			int guard = 0;
			for (; pt && guard < 512; pt = pt->next, guard++)
			{
				int k;
				fprintf(s_bhDump, "part %d %.16s life %d fc %04x fa %04x fo %04x", l, pt->ptrIconGroup ? pt->ptrIconGroup->name : "-", pt->framesLeftInLife, pt->flagsSetColor, pt->flagsAxis, pt->flagsOscillatorAxis);
				for (k = 0; k < 11; k++)
					if (pt->flagsAxis & (1u << k))
						fprintf(s_bhDump, " | %d %d %d", pt->axis[k].startVal, pt->axis[k].velocity, pt->axis[k].accel);
					else
						fprintf(s_bhDump, " | -");
				fprintf(s_bhDump, "\n");
			}
		}
	}
	if (Bh_Dumping())
		fprintf(s_bhDump, "=== end of frame %d\n", s_bhFrame);
	s_bhFrame++;
	if (s_bhFrameVerts > s_bhMaxVerts) s_bhMaxVerts = s_bhFrameVerts;
	if (s_bhFrameDraws > s_bhMaxDraws) s_bhMaxDraws = s_bhFrameDraws;
	s_bhSumVerts += s_bhFrameVerts; s_bhSumDraws += s_bhFrameDraws; s_bhDrawFrames++;
	s_bhFrameVerts = s_bhFrameDraws = 0;
	Bh_CovFrameEnd();
	Bh_Init(&s_bhCmd);
	s_bhCalls = 0;
	if (s_bhFrameLimit > 0 && s_bhFrame >= s_bhFrameLimit)
	{
		Platform_Log("[behost] frame limit %d reached\n", s_bhFrameLimit); Bh_SampleWrite();
		Platform_LogFlush();
		if (s_bhDump) fclose(s_bhDump);
		exit(0);
	}
	if (Bh_Dumping())
		fprintf(s_bhDump, "=== frame %d\n", s_bhFrame);
}

/* -------------------------------------------------------------- platform */

static void Bh_OpenOutputs(void)
{
	const char *trace = getenv("BEHOST_TRACE");
	const char *dump = getenv("BEHOST_DUMP");
	const char *dumpFile = getenv("BEHOST_DUMPFILE");
	const char *limit = getenv("BEHOST_FRAMES");
	Bh_Init(&s_bhCmd);
	if (trace)
		s_bhTrace = fopen(trace, "w");
	if (limit)
		s_bhFrameLimit = atoi(limit);
	if (dump && dumpFile && sscanf(dump, "%d-%d", &s_bhDumpFirst, &s_bhDumpLast) == 2)
		s_bhDump = fopen(dumpFile, "w");
}

void Platform_Init(const char *title, int width, int height)
{
	Platform_LogInit(title);
	Bh_OpenOutputs();
	Platform_Log("[CTR Native] Initialising platform (byte-order test host)\n");
	if (!NativeRenderer_InitialiseRender((char *)title, width, height, 0) || !NativeRenderer_InitialisePSX())
		return;
	s_platformInitialized = 1;
	Platform_InputInit();
}
void Platform_Exit(int status)
{
	Platform_Log("[CTR Native] exit status=%d at frame %d\n", status, s_bhFrame);
	Platform_LogFlush();
	if (s_bhDump) fclose(s_bhDump);
	exit(status);
}
void Platform_Shutdown(void) {}
void Platform_BeginFrame(void) {}
int Platform_BeginScene(void)
{
	if (s_platformBeginScene)
		return 0;
	NativeRenderer_BeginScene();
	if (activeDrawEnv.isbg)
	{
		const RECT16 clipenv = activeDrawEnv.clip;
		NativeRenderer_Clear(clipenv.x, clipenv.y, clipenv.w, clipenv.h, activeDrawEnv.r0, activeDrawEnv.g0, activeDrawEnv.b0);
	}
	s_platformBeginScene = 1;
	return 1;
}
void Platform_EndScene(void)
{
	if (!s_platformBeginScene)
		return;
	s_platformBeginScene = 0;
	NativeRenderer_EndScene();
	if (s_pinnedVramDisplayFrames > 0)
		s_pinnedVramDisplayFrames--;
	NativeRenderer_StoreFrameBuffer(activeDispEnv.disp.x, activeDispEnv.disp.y, activeDispEnv.disp.w, activeDispEnv.disp.h);
	NativeRenderer_PresentVRAMRect(activeDispEnv.disp.x, activeDispEnv.disp.y, activeDispEnv.disp.w, activeDispEnv.disp.h);
	Bh_EndFrame();
}
void Platform_EndFrame(void) { Platform_EndScene(); }
void Platform_PresentVRAMDisplay(void)
{
	Platform_PinVRAMDisplayFrames(1);
	Platform_BeginScene();
	Platform_EndFrame();
}
void Platform_PinVRAMDisplayFrames(int frameCount) { if (frameCount > 0) s_pinnedVramDisplayFrames = frameCount; }
void Platform_PinVRAMDisplayRect(int x, int y, int w, int h, int frameCount) { (void)x; (void)y; (void)w; (void)h; Platform_PinVRAMDisplayFrames(frameCount); }
void Platform_PollHostEvents(void) {}
int Platform_PollInput(void)
{
	Platform_PollHostEvents();
	Platform_InputUpdate();
	return 1;
}
int NikoGetEnterKey(void) { return 0; }

static void Bh_EmitVBlank(void)
{
	NativeRCnt_EmitVBlank();
	if (vsync_callback != NULL)
		vsync_callback();
	Bh_WatchList("vblank callback");
	NativeAudio_StepVBlank();
	s_nativeVBlankCount++;
}
int VSync(int mode)
{
	int i, n;
	if (mode < 0)
		return s_nativeVBlankCount;
	n = (mode == 0) ? 1 : mode;
	for (i = 0; i < n; i++)
		Bh_EmitVBlank();
	return s_nativeVBlankCount;
}
int Platform_GetVBlankCount(void) { return s_nativeVBlankCount; }
void Platform_CatchUpVBlanks(void) {}
void Platform_WaitUntilVBlank(int targetVBlank)
{
	while (s_nativeVBlankCount < targetVBlank)
		Bh_EmitVBlank();
}
