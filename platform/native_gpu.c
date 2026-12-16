/*
 * Derived from REDRIVER2/PsyCross MIT source:
 * externals/PsyCross/src/gpu/PsyX_GPU.cpp
 * See THIRD_PARTY_NOTICES.md for copyright and license details.
 */

#include <macros.h>
#include <common.h>
#include "platform/native_gpu.h"

#include <platform.h>

#include <SDL3/SDL.h>

#include "platform/native_log.h"
#include "platform/native_perf.h"
#include "platform/native_renderer.h"

#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void Platform_PollHostEvents(void);
extern int g_cfg_bilinearFiltering;
#ifdef _XBOX
void NativeRenderer_SetUIPass(int enabled);
/* The pass a DR_OFFSET marks (PushBuffer_SetDrawEnv_Normal): 1 the authored
 * 4:3 UI, 2 a menu window's world view squeezed with it, 0 the world. */
static int s_nativeUIPass;
#endif
extern int g_dbg_emulatorPaused;
extern int g_dbg_polygonSelected;

#define NATIVE_GPU_LOG(fmt, ...)   Platform_Log("[CTR GPU] " fmt, __VA_ARGS__)
/* Malformed effects can otherwise generate hundreds of durable reports per
 * frame. Keep independent samples for walker, primitive, tagless and length
 * faults so a flood of opcode errors cannot hide the useful packet dump. */
static int NativeGpu_PacketReportBudget(unsigned kind)
{
	static u32 windowStart;
	static unsigned emitted[4], suppressed[4];
	u32 now = (u32)Platform_GetVBlankCount();
	unsigned i;
	if (now - windowStart >= 60)
	{
		for (i = 0; i < 4; i++)
		{
			if (suppressed[i] != 0)
				Platform_Log("[CTR GPU] packet reports kind=%u suppressed=%u\n", i, suppressed[i]);
			emitted[i] = suppressed[i] = 0;
		}
		windowStart = now;
	}
	if (emitted[kind] < 2)
	{
		emitted[kind]++;
		return 1;
	}
	if (suppressed[kind] != 0xffffffffu) suppressed[kind]++;
	return 0;
}

#define NATIVE_GPU_ERROR_AT(kind, fmt, ...) do { if (NativeGpu_PacketReportBudget(kind)) Platform_LogError("[CTR GPU] [%s] - " fmt, __func__, __VA_ARGS__); } while (0)
#define NATIVE_GPU_ERROR(fmt, ...) NATIVE_GPU_ERROR_AT(0, fmt, __VA_ARGS__)
#define NATIVE_GPU_ERROR_PLAIN(text) Platform_LogError("[CTR GPU] " text)

/* The XDK CRT's _vsnprintf does not handle the 'z' length modifier ('%zx',
 * '%zu'): the character class falls through to CH_OTHER. On the console that
 * made the frame-13 error reporter vanish with the walk wedged inside the
 * print path, so a diagnostic that could not print made a cosmetic overshoot
 * fatal. All error-path formatting now goes through ConvertFormat, which
 * checks the return value and substitutes plain text if the conversion ever
 * fails again - a broken diagnostic must never block the walk. */
#define NATIVE_GPU_FORMAT_CHECK_LOCKUP_TRACE 0

// NOTE(aalhendi): Little-endian tag `CTRG` = CTR native GPU snapshot.
#define NATIVE_GPU_STATE_MAGIC     0x47525443
#define NATIVE_GPU_STATE_VERSION   1

#define GET_TPAGE_BLEND(tpage)     ((BlendMode)(((tpage >> 5) & 3) + 1))

#define GET_TPAGE_DITHER(tpage)    ((tpage >> 9) & 0x1)

#define GET_CLUT_X(clut)           ((clut & 0x3F) << 4)
#define GET_CLUT_Y(clut)           (clut >> 6)

internal TexFormat GetTPageFormat(int tpage)
{
	const int mode = (tpage >> 7) & 0x3;

	// NOTE(aalhendi): ctr-native local divergence from upstream PsyCross. PS1
	// mode 3 is reserved; TF_32_BIT_RGBA is only for explicit native override
	// textures, not raw retail TPAGE mode bits.
	return mode == 3 ? TF_16_BIT : (TexFormat)mode;
}

internal short GetTPageBase(int tpage)
{
	const u16 page = (u16)tpage;

	// NOTE(aalhendi): ctr-native local divergence for CTR retail emitters. The
	// shader wants xPage + yPage * 16, not raw draw-mode bits.
	return (s16)((page & 0xf) | ((page & 0x10) ? 0x10 : 0));
}

internal s16 NativeGpu_SignExtend11(u32 value)
{
	value &= 0x7ff;
	return (s16)((value ^ 0x400) - 0x400);
}

DISPENV activeDispEnv;
DRAWENV activeDrawEnv;
int g_GPUDisabledState = 0;

typedef struct
{
	DRAWENV drawenv;
	DISPENV dispenv;

	BlendMode blendMode;

	TexFormat texFormat;
	TextureID textureId;

	int drawPrimMode;
	bool psxTexturedSemiTrans;
	bool psxTextureOutputSTP;
	bool psxDrawMaskSet;

	u16 startVertex;
	u16 numVerts;

	const char *debugText;
#ifdef _XBOX
    int uiPass;
#endif
} GPUDrawSplit;

#define MAX_DRAW_SPLITS 4096

#ifdef _XBOX
/* Reuse the last authored UI on a render-only midpoint. This copies decoded
 * vertices/state, never retail packets or game/menu state, so UI timers and
 * input are processed once per simulation update. */
#define NATIVE_HD_HUD_VERTICES 24576
#define NATIVE_HD_HUD_SPLITS 1024
static GrVertex s_hdHUDVertices[NATIVE_HD_HUD_VERTICES];
static GPUDrawSplit s_hdHUDSplits[NATIVE_HD_HUD_SPLITS];
static int s_hdHUDVertexCount, s_hdHUDSplitCount;
static int s_hdHUDCaptureEnabled, s_hdHUDValid;

void NativeGpu_BeginHUDCapture(void)
{
    s_hdHUDVertexCount = s_hdHUDSplitCount = 0;
    s_hdHUDCaptureEnabled = s_hdHUDValid = 1;
}

void NativeGpu_SetHUDCapture(int enabled)
{
    s_hdHUDCaptureEnabled = enabled != 0;
}

int NativeGpu_HasHUDCapture(void)
{
    return s_hdHUDValid;
}

static void NativeGpu_CaptureHUD(const GPUDrawSplit *split, const GrVertex *vertices)
{
    GPUDrawSplit *cached;
    if (!s_hdHUDCaptureEnabled || !s_hdHUDValid || split->uiPass != 1 || !split->drawenv.dfe || split->numVerts == 0) return;
    if (s_hdHUDSplitCount >= NATIVE_HD_HUD_SPLITS || s_hdHUDVertexCount + split->numVerts > NATIVE_HD_HUD_VERTICES)
    {
        s_hdHUDValid = 0;
        return;
    }
    cached = &s_hdHUDSplits[s_hdHUDSplitCount++];
    *cached = *split;
    cached->startVertex = (u16)s_hdHUDVertexCount;
    memcpy(&s_hdHUDVertices[s_hdHUDVertexCount], &vertices[split->startVertex], split->numVerts * sizeof(GrVertex));
    s_hdHUDVertexCount += split->numVerts;
}
#endif

typedef struct
{
	const char *currentSplitDebugText;
	TextureID overrideTexture;
	int overrideTextureWidth;
	int overrideTextureHeight;

	int drawPrimMode;
	bool psxDrawMaskSet;
	bool framebufferFeedbackRunActive;

	GrVertex vertexBuffer[MAX_VERTEX_BUFFER_SIZE];
	GPUDrawSplit splits[MAX_DRAW_SPLITS];
	int vertexIndex;
	int splitIndex;
} NativeGpuState;

global_variable NativeGpuState s_gpu;

struct NativeGpuSnapshot
{
	u32 magic;
	u32 version;
	u32 size;
	DRAWENV drawEnv;
	DISPENV dispEnv;
	s32 gpuDisabledState;
	s32 psxDrawMaskSet;
	u16 vram[VRAM_WIDTH * VRAM_HEIGHT];
};

int NativeGpu_HasPendingSplits(void)
{
	return s_gpu.splitIndex > 0;
}

void ClearSplits(void)
{
	s_gpu.currentSplitDebugText = NULL;
	s_gpu.vertexIndex = 0;
	s_gpu.splitIndex = 0;
	s_gpu.splits[0].texFormat = (TexFormat)0xFFFF;
	s_gpu.splits[0].psxTexturedSemiTrans = false;
	s_gpu.splits[0].psxTextureOutputSTP = false;
	s_gpu.splits[0].psxDrawMaskSet = false;
	s_gpu.framebufferFeedbackRunActive = false;
}

int NativeGpu_GetStateSize(void)
{
	return (int)sizeof(struct NativeGpuSnapshot);
}

int NativeGpu_CaptureState(void *dst, int dstSize)
{
	struct NativeGpuSnapshot *snapshot = (struct NativeGpuSnapshot *)dst;

	if ((dst == NULL) || (dstSize < (int)sizeof(*snapshot)))
	{
		return 0;
	}
	if (NativeRenderer_GetVRAMStateSize() != (int)sizeof(snapshot->vram))
	{
		return 0;
	}

	memset(snapshot, 0, sizeof(*snapshot));
	snapshot->magic = NATIVE_GPU_STATE_MAGIC;
	snapshot->version = NATIVE_GPU_STATE_VERSION;
	snapshot->size = sizeof(*snapshot);
	snapshot->drawEnv = activeDrawEnv;
	snapshot->dispEnv = activeDispEnv;
	snapshot->gpuDisabledState = g_GPUDisabledState;
	snapshot->psxDrawMaskSet = s_gpu.psxDrawMaskSet;

	return NativeRenderer_CaptureVRAMState(snapshot->vram, sizeof(snapshot->vram));
}

int NativeGpu_RestoreState(const void *src, int srcSize)
{
	const struct NativeGpuSnapshot *snapshot = (const struct NativeGpuSnapshot *)src;

	if ((src == NULL) || (srcSize < (int)sizeof(*snapshot)))
	{
		return 0;
	}
	if ((snapshot->magic != NATIVE_GPU_STATE_MAGIC) || (snapshot->version != NATIVE_GPU_STATE_VERSION) || (snapshot->size != sizeof(*snapshot)))
	{
		return 0;
	}
	if ((snapshot->gpuDisabledState < 0) || (snapshot->gpuDisabledState > 1) || (snapshot->psxDrawMaskSet < 0) || (snapshot->psxDrawMaskSet > 1))
	{
		return 0;
	}
	if (NativeRenderer_GetVRAMStateSize() != (int)sizeof(snapshot->vram))
	{
		return 0;
	}
	if (!NativeRenderer_RestoreVRAMState(snapshot->vram, sizeof(snapshot->vram)))
	{
		return 0;
	}

	activeDrawEnv = snapshot->drawEnv;
	activeDispEnv = snapshot->dispEnv;
	g_GPUDisabledState = snapshot->gpuDisabledState;
	s_gpu.psxDrawMaskSet = snapshot->psxDrawMaskSet;
	ClearSplits();
	return 1;
}

internal void DrawEnvDimensionsInt(int *width, int *height)
{
	if (activeDrawEnv.dfe)
	{
		*width = activeDispEnv.disp.w;
		*height = activeDispEnv.disp.h;
	}
	else
	{
		*width = activeDrawEnv.clip.w;
		*height = activeDrawEnv.clip.h;
	}
}

/* Whole PlayStation pixels: both offsets are differences of halfword
 * coordinates. In float, each vertex of each polygon went from integer to
 * float and back through memory, two load-hit-stores a coordinate on the
 * console (MakeVertexQuad had 8). */
void DrawEnvOffset(int *ofsX, int *ofsY)
{
	if (activeDrawEnv.dfe)
	{
		int w, h;
		DrawEnvDimensionsInt(&w, &h);

		if (w <= 0)
		{
			w = 1;
		}

		// NOTE(aalhendi): Convert PS1 VRAM-page draw offsets into display-relative host-screen offsets.
		// CTR alternates draw pages at y=0 and y=0x128; using raw modulo VRAM offsets shifts every other native frame vertically.
		*ofsX = activeDrawEnv.ofs[0] - activeDispEnv.disp.x;
		*ofsY = activeDrawEnv.ofs[1] - activeDispEnv.disp.y;
	}
	else
	{
		*ofsX = activeDrawEnv.ofs[0] - activeDrawEnv.clip.x;
		*ofsY = activeDrawEnv.ofs[1] - activeDrawEnv.clip.y;
	}
}

void LineSwapSourceVerts(VERTTYPE **p0, VERTTYPE **p1, u8 **c0, u8 **c1)
{
	// swap line coordinates for left-to-right and up-to-bottom direction
	if (((*p0)[0] > (*p1)[0]) || ((*p0)[1] > (*p1)[1] && (*p0)[0] == (*p1)[0]))
	{
		VERTTYPE *tmp = *p0;
		*p0 = *p1;
		*p1 = tmp;

		u8 *tmpCol = *c0;
		*c0 = *c1;
		*c1 = tmpCol;
	}
}

void MakeLineArray(GrVertex *vertex, VERTTYPE *p0, VERTTYPE *p1)
{
	const VERTTYPE dx = p1[0] - p0[0];
	const VERTTYPE dy = p1[1] - p0[1];

	int ofsX, ofsY;
	DrawEnvOffset(&ofsX, &ofsY);

	memset(vertex, 0, sizeof(GrVertex) * 4);

	if (dx > abs((s16)dy))
	{ // horizontal
		vertex[0].x = p0[0] + ofsX;
		vertex[0].y = p0[1] + ofsY;

		vertex[1].x = p1[0] + ofsX + 1;
		vertex[1].y = p1[1] + ofsY;

		vertex[2].x = vertex[1].x;
		vertex[2].y = vertex[1].y + 1;

		vertex[3].x = vertex[0].x;
		vertex[3].y = vertex[0].y + 1;
	}
	else
	{ // vertical
		vertex[0].x = p0[0] + ofsX;
		vertex[0].y = p0[1] + ofsY;

		vertex[1].x = p1[0] + ofsX;
		vertex[1].y = p1[1] + ofsY + 1;

		vertex[2].x = vertex[1].x + 1;
		vertex[2].y = vertex[1].y;

		vertex[3].x = vertex[0].x + 1;
		vertex[3].y = vertex[0].y;
	} // TODO diagonal line alignment
}

/* Level drawer output this frame (MainFrame_RenderFrame, MainHD midpoints). */
const u8 *g_nativeLevelPrimStart;
const u8 *g_nativeLevelPrimEnd;
#if defined(_XBOX)
#include <math.h>

/* [graphics] close_seams: the level drawer splits nearby ground blocks up to
 * twice and clips them at the near plane, so neighbours meet at corners one
 * side has and the other does not (T-junctions); each corner snaps to whole
 * PlayStation pixels on its own and hairline gaps open, black against the
 * cleared screen. Each opaque on-screen polygon the level drawer wrote this
 * frame (its prim lies in the range MainFrame_RenderFrame records around
 * RenderAllLevelGeometry) is grown by half a PlayStation pixel along every
 * edge, in the lanes the shader adds (1/64 pixel): neighbours overlap and
 * gaps up to a pixel close. Translucent ones (water), objects, the UI and
 * off-screen draws keep their edges, and so do small ones (distant track):
 * their cracks are under a pixel, and growing them stretches their texture
 * most. The first version cost the console about a millisecond a frame
 * (square roots, divisions and floorf at every corner, each conversion a
 * round trip through memory); this one tests the area in integers and needs
 * one square root an edge and one division a corner. */
int g_nativeCloseSeams = 1;
// Set by AddSplit: the polygon blends with no opaque texels (untextured or an
// override texture). Textured semi-transparent ones blend only STP texels, in
// their own pass, which psx.vert draws without the growth.
static bool s_gpuPolyBlendsWhole;
#define NATIVE_GPU_SEAM_GROWTH 0.5f
// Twice the area, in square PlayStation pixels, below which a polygon keeps
// its corners: smaller than 8 by 8, a third of a race's track polygons.
#define NATIVE_GPU_SEAM_MIN_AREA2 128
// That floor; CTR Unlimited lowers it to NATIVE_GPU_SEAM_MIN_AREA2_CTRU
// (CTRU_OnLevelLoaded). Its render loop draws every leaf at full detail, so
// distant track is ~3x as many polygons under 8 by 8 (slot 24: ~1,250 triangles
// a frame, retail tracks 320-440), and their cracks show at 720p, where a
// PlayStation pixel is 2.5 to 3.3 wide.
#define NATIVE_GPU_SEAM_MIN_AREA2_CTRU 16
int g_nativeCloseSeamsMinArea2 = NATIVE_GPU_SEAM_MIN_AREA2;
// Large polygons (twice the area at least g_nativeSeamBigArea2: the nearby
// ground the level drawer splits) grow by g_nativeSeamBigGrowth64 (1/64 pixel)
// instead. The drawer projects each split point on its own and the GTE drops
// the fraction, so a point on the neighbour's straight edge lands up to 1.4
// pixels off it: wider than two half-pixel growths close (thin cracks behind
// the kart on CTR Unlimited's Crow Forest).
int g_nativeSeamBigArea2 = 2048, g_nativeSeamBigGrowth64 = 64; /* [debug] seam_big = 0: half a pixel throughout */
// Corners further out than this (well off screen) keep the area in range.
#define NATIVE_GPU_SEAM_COORD_LIMIT 4096

static s8 NativeGpu_SeamLane(float offset)
{
	int lane = (int)(offset + ((offset >= 0.0f) ? 0.5f : -0.5f));
	return (s8)((lane > 127) ? 127 : ((lane < -127) ? -127 : lane));
}

static void NativeGpu_CloseSeams(GrVertex *vertex, int count, const VERTTYPE *prim)
{
	int area2 = 0;
	float x[4], y[4], nx[4], ny[4], side, growth64;

	if (!g_nativeCloseSeams || (s_nativeUIPass != 0) || !activeDrawEnv.dfe || s_gpuPolyBlendsWhole ||
	    ((const u8 *)prim < g_nativeLevelPrimStart) || ((const u8 *)prim >= g_nativeLevelPrimEnd))
	{
		return;
	}

	for (int i = 0; i < count; i++)
	{
		const GrVertex *a = &vertex[i], *c = &vertex[(i + 1 == count) ? 0 : i + 1];
		if ((unsigned)(a->x + NATIVE_GPU_SEAM_COORD_LIMIT) > 2u * NATIVE_GPU_SEAM_COORD_LIMIT ||
		    (unsigned)(a->y + NATIVE_GPU_SEAM_COORD_LIMIT) > 2u * NATIVE_GPU_SEAM_COORD_LIMIT)
		{
			return;
		}
		area2 += a->x * c->y - c->x * a->y;
	}
	// Null polygons (the texture-page hack), slivers and distant ones keep
	// their corners.
	if ((area2 > -g_nativeCloseSeamsMinArea2) && (area2 < g_nativeCloseSeamsMinArea2))
	{
		return;
	}
	side = (area2 > 0) ? 1.0f : -1.0f;
#ifdef CTR_BEHOST
	{
		static int s_env = -1; /* BEHOST_SEAMBIG=area2:growth64 */
		if (s_env < 0)
		{
			s_env = getenv("BEHOST_SEAMBIG") != NULL;
			if (s_env)
				sscanf(getenv("BEHOST_SEAMBIG"), "%d:%d", &g_nativeSeamBigArea2, &g_nativeSeamBigGrowth64);
		}
	}
#endif /* CTR_BEHOST */
	growth64 = ((area2 >= g_nativeSeamBigArea2) || (area2 <= -g_nativeSeamBigArea2)) ? (float)g_nativeSeamBigGrowth64 : NATIVE_GPU_SEAM_GROWTH * 64.0f;

	for (int i = 0; i < count; i++)
	{
		x[i] = vertex[i].x;
		y[i] = vertex[i].y;
	}
	// Edge i runs from corner i to the next; its outward unit normal. A
	// repeated corner's empty edge has none, and its neighbours bevel it.
	for (int i = 0; i < count; i++)
	{
		int next = (i + 1 == count) ? 0 : i + 1;
		float ex = x[next] - x[i], ey = y[next] - y[i];
		float length2 = ex * ex + ey * ey;
		float scale = (length2 > 0.0f) ? side / sqrtf(length2) : 0.0f;
		nx[i] = ey * scale;
		ny[i] = -ex * scale;
	}
	// A corner moving by g (n0 + n1) / (1 + n0.n1) pushes both its edges out
	// by g (a 45-degree corner of a split quad too). At a sliver's tip, where
	// 1 + n0.n1 nears 0, the floor of 1/8 keeps the move under four times g.
	for (int i = 0; i < count; i++)
	{
		int prev = (i == 0) ? count - 1 : i - 1;
		float sx = nx[prev] + nx[i], sy = ny[prev] + ny[i];
		float d = 1.0f + nx[prev] * nx[i] + ny[prev] * ny[i];
		float reach = growth64 / ((d > 0.125f) ? d : 0.125f);
		vertex[i]._p0 = NativeGpu_SeamLane(sx * reach);
		vertex[i]._p1 = NativeGpu_SeamLane(sy * reach);
	}
}
#endif

/* [graphics] psx_poly_limit (default 1). The PlayStation GPU does not draw a
 * triangle 1024 or more pixels wide or 512 or more tall (a quad is two
 * triangles, 0-1-2 and 1-2-3, each tested on its own). A polygon reaching
 * close to the camera projects to the GTE's saturated -1024/+1023 range and
 * hits that limit, so the original never showed it. Drawing it stretched one
 * texture across the view (the green triangles on CTR Unlimited tracks).
 * Since near_geometry gives level polygons their real corners, only triangles
 * with a corner pinned at the limit are dropped.
 * Seams lanes and all, an over-limit triangle becomes three copies of its
 * first vertex: zero area. */
int g_nativePsxPolyLimit = 1;
unsigned g_nativePsxPolyLimitCulls;

extern int g_nativeNearGeometry;
static void NativeGpu_ApplyPsxPolyLimit(GrVertex *vertex, int triangles, const void *prim)
{
#if !defined(_XBOX)
	static int s_env = -1; /* test runs: CTR_PSX_POLY_LIMIT=0 turns it off */
	if (s_env < 0)
	{
		s_env = getenv("CTR_PSX_POLY_LIMIT") != NULL;
		if (s_env) g_nativePsxPolyLimit = atoi(getenv("CTR_PSX_POLY_LIMIT"));
	}
#endif
	/* The level drawer's polygons have their real corners (near_geometry), so
	 * drawn whole they are right: the limit there only made holes in the near
	 * track (seen on every track since candidate 22). */
	if (g_nativeNearGeometry && (const u8 *)prim >= g_nativeLevelPrimStart && (const u8 *)prim < g_nativeLevelPrimEnd)
		return;
	for (int t = 0; t < triangles; t++, vertex += 3)
	{
		int minX = vertex[0].x, maxX = vertex[0].x, minY = vertex[0].y, maxY = vertex[0].y;
		for (int i = 1; i < 3; i++)
		{
			if (vertex[i].x < minX) minX = vertex[i].x;
			if (vertex[i].x > maxX) maxX = vertex[i].x;
			if (vertex[i].y < minY) minY = vertex[i].y;
			if (vertex[i].y > maxY) maxY = vertex[i].y;
		}
		if (maxX - minX >= 1024 || maxY - minY >= 512)
		{
#if !defined(_XBOX)
			if (s_env && g_nativePsxPolyLimitCulls < 4000)
				Platform_Log("[polylimit] %s %d,%d %d,%d %d,%d page=%d\n", g_nativePsxPolyLimit ? "cull" : "over", vertex[0].x, vertex[0].y, vertex[1].x, vertex[1].y, vertex[2].x, vertex[2].y, vertex[0].page);
#endif
			g_nativePsxPolyLimitCulls++;
			if (!g_nativePsxPolyLimit)
				continue;
			vertex[1] = vertex[0];
			vertex[2] = vertex[0];
		}
	}
}

void MakeVertexTriangle(GrVertex *vertex, VERTTYPE *p0, VERTTYPE *p1, VERTTYPE *p2)
{
	assert(p0);
	assert(p1);
	assert(p2);

	int ofsX, ofsY;
	DrawEnvOffset(&ofsX, &ofsY);

	memset(vertex, 0, sizeof(GrVertex) * 3);

	vertex[0].x = p0[0] + ofsX;
	vertex[0].y = p0[1] + ofsY;

	vertex[1].x = p1[0] + ofsX;
	vertex[1].y = p1[1] + ofsY;

	vertex[2].x = p2[0] + ofsX;
	vertex[2].y = p2[1] + ofsY;
#if defined(_XBOX)
	NativeGpu_CloseSeams(vertex, 3, p0);
#endif
}

void MakeVertexQuad(GrVertex *vertex, VERTTYPE *p0, VERTTYPE *p1, VERTTYPE *p2, VERTTYPE *p3)
{
	assert(p0);
	assert(p1);
	assert(p2);
	assert(p3);

	int ofsX, ofsY;
	DrawEnvOffset(&ofsX, &ofsY);

	memset(vertex, 0, sizeof(GrVertex) * 4);

	vertex[0].x = p0[0] + ofsX;
	vertex[0].y = p0[1] + ofsY;

	vertex[1].x = p1[0] + ofsX;
	vertex[1].y = p1[1] + ofsY;

	vertex[2].x = p2[0] + ofsX;
	vertex[2].y = p2[1] + ofsY;

	vertex[3].x = p3[0] + ofsX;
	vertex[3].y = p3[1] + ofsY;
#if defined(_XBOX)
	// Called with the corners in perimeter order (0, 1, 3, 2).
	NativeGpu_CloseSeams(vertex, 4, p0);
#endif
}

void MakeVertexRect(GrVertex *vertex, VERTTYPE *p0, s16 w, s16 h)
{
	assert(p0);

	int ofsX, ofsY;
	DrawEnvOffset(&ofsX, &ofsY);

	memset(vertex, 0, sizeof(GrVertex) * 4);

	vertex[0].x = p0[0] + ofsX;
	vertex[0].y = p0[1] + ofsY;

	vertex[1].x = vertex[0].x;
	vertex[1].y = vertex[0].y + h;

	vertex[2].x = vertex[0].x + w;
	vertex[2].y = vertex[0].y + h;

	vertex[3].x = vertex[0].x + w;
	vertex[3].y = vertex[0].y;
}

void MakeTexcoordQuad(GrVertex *vertex, u8 *uv0, u8 *uv1, u8 *uv2, u8 *uv3, s16 page, s16 clut, u8 dither)
{
	assert(uv0);
	assert(uv1);
	assert(uv2);
	assert(uv3);

	const u8 bright = 2;
	const short texPage = GetTPageBase(page);

	vertex[0].u = uv0[0];
	vertex[0].v = uv0[1];
	vertex[0].bright = bright;
	vertex[0].dither = dither;
	vertex[0].page = texPage;
	vertex[0].clut = clut;

	vertex[1].u = uv1[0];
	vertex[1].v = uv1[1];
	vertex[1].bright = bright;
	vertex[1].dither = dither;
	vertex[1].page = texPage;
	vertex[1].clut = clut;

	vertex[2].u = uv2[0];
	vertex[2].v = uv2[1];
	vertex[2].bright = bright;
	vertex[2].dither = dither;
	vertex[2].page = texPage;
	vertex[2].clut = clut;

	vertex[3].u = uv3[0];
	vertex[3].v = uv3[1];
	vertex[3].bright = bright;
	vertex[3].dither = dither;
	vertex[3].page = texPage;
	vertex[3].clut = clut;
	/*
	if (g_cfg_bilinearFiltering)
	{
	    vertex[0].tcx = -1;
	    vertex[0].tcy = -1;

	    vertex[1].tcx = -1;
	    vertex[1].tcy = -1;

	    vertex[2].tcx = -1;
	    vertex[2].tcy = -1;

	    vertex[3].tcx = -1;
	    vertex[3].tcy = -1;
	}*/
}

void MakeTexcoordTriangle(GrVertex *vertex, u8 *uv0, u8 *uv1, u8 *uv2, s16 page, s16 clut, u8 dither)
{
	assert(uv0);
	assert(uv1);
	assert(uv2);

	const u8 bright = 2;
	const short texPage = GetTPageBase(page);

	vertex[0].u = uv0[0];
	vertex[0].v = uv0[1];
	vertex[0].bright = bright;
	vertex[0].dither = dither;
	vertex[0].page = texPage;
	vertex[0].clut = clut;

	vertex[1].u = uv1[0];
	vertex[1].v = uv1[1];
	vertex[1].bright = bright;
	vertex[1].dither = dither;
	vertex[1].page = texPage;
	vertex[1].clut = clut;

	vertex[2].u = uv2[0];
	vertex[2].v = uv2[1];
	vertex[2].bright = bright;
	vertex[2].dither = dither;
	vertex[2].page = texPage;
	vertex[2].clut = clut;
	/*
	if (g_cfg_bilinearFiltering)
	{
	    vertex[0].tcx = -1;
	    vertex[0].tcy = -1;

	    vertex[1].tcx = -1;
	    vertex[1].tcy = -1;

	    vertex[2].tcx = -1;
	    vertex[2].tcy = -1;

	    vertex[3].tcx = -1;
	    vertex[3].tcy = -1;
	}*/
}

void MakeTexcoordRect(GrVertex *vertex, u8 *uv, s16 page, s16 clut, s16 w, s16 h)
{
	assert(uv);

	// sim overflow
	if ((int)uv[0] + w > 255)
	{
		w = 255 - uv[0];
	}
	if ((int)uv[1] + h > 255)
	{
		h = 255 - uv[1];
	}

	const u8 bright = 2;
	const u8 dither = 0;
	const short texPage = GetTPageBase(page);

	vertex[0].u = uv[0];
	vertex[0].v = uv[1];
	vertex[0].bright = bright;
	vertex[0].dither = dither;
	vertex[0].page = texPage;
	vertex[0].clut = clut;

	vertex[1].u = uv[0];
	vertex[1].v = uv[1] + h;
	vertex[1].bright = bright;
	vertex[1].dither = dither;
	vertex[1].page = texPage;
	vertex[1].clut = clut;

	vertex[2].u = uv[0] + w;
	vertex[2].v = uv[1] + h;
	vertex[2].bright = bright;
	vertex[2].dither = dither;
	vertex[2].page = texPage;
	vertex[2].clut = clut;

	vertex[3].u = uv[0] + w;
	vertex[3].v = uv[1];
	vertex[3].bright = bright;
	vertex[3].dither = dither;
	vertex[3].page = texPage;
	vertex[3].clut = clut;

	if (g_cfg_bilinearFiltering)
	{
		vertex[0].tcx = -1;
		vertex[0].tcy = -1;

		vertex[1].tcx = -1;
		vertex[1].tcy = -1;

		vertex[2].tcx = -1;
		vertex[2].tcy = -1;

		vertex[3].tcx = -1;
		vertex[3].tcy = -1;
	}
}

void MakeTexcoordLineZero(GrVertex *vertex, u8 dither)
{
	const u8 bright = 1;

	vertex[0].u = 0;
	vertex[0].v = 0;
	vertex[0].bright = bright;
	vertex[0].dither = dither;
	vertex[0].page = 0;
	vertex[0].clut = 0;

	vertex[1].u = 0;
	vertex[1].v = 0;
	vertex[1].bright = bright;
	vertex[1].dither = dither;
	vertex[1].page = 0;
	vertex[1].clut = 0;

	vertex[2].u = 0;
	vertex[2].v = 0;
	vertex[2].bright = bright;
	vertex[2].dither = dither;
	vertex[2].page = 0;
	vertex[2].clut = 0;

	vertex[3].u = 0;
	vertex[3].v = 0;
	vertex[3].bright = bright;
	vertex[3].dither = dither;
	vertex[3].page = 0;
	vertex[3].clut = 0;
}

void MakeTexcoordTriangleZero(GrVertex *vertex, u8 dither)
{
	const u8 bright = 1;

	vertex[0].u = 0;
	vertex[0].v = 0;
	vertex[0].bright = bright;
	vertex[0].dither = dither;
	vertex[0].page = 0;
	vertex[0].clut = 0;

	vertex[1].u = 0;
	vertex[1].v = 0;
	vertex[1].bright = bright;
	vertex[1].dither = dither;
	vertex[1].page = 0;
	vertex[1].clut = 0;

	vertex[2].u = 0;
	vertex[2].v = 0;
	vertex[2].bright = bright;
	vertex[2].dither = dither;
	vertex[2].page = 0;
	vertex[2].clut = 0;
}

void MakeTexcoordQuadZero(GrVertex *vertex, u8 dither)
{
	const u8 bright = 1;

	vertex[0].u = 0;
	vertex[0].v = 0;
	vertex[0].bright = bright;
	vertex[0].dither = dither;
	vertex[0].page = 0;
	vertex[0].clut = 0;

	vertex[1].u = 0;
	vertex[1].v = 0;
	vertex[1].bright = bright;
	vertex[1].dither = dither;
	vertex[1].page = 0;
	vertex[1].clut = 0;

	vertex[2].u = 0;
	vertex[2].v = 0;
	vertex[2].bright = bright;
	vertex[2].dither = dither;
	vertex[2].page = 0;
	vertex[2].clut = 0;

	vertex[3].u = 0;
	vertex[3].v = 0;
	vertex[3].bright = bright;
	vertex[3].dither = dither;
	vertex[3].page = 0;
	vertex[3].clut = 0;
}

void MakeColourNoShade(GrVertex *vertex, int n)
{
	--n;
	while (n >= 0)
	{
		vertex[n].r = 128;
		vertex[n].g = 128;
		vertex[n].b = 128;
		vertex[n].a = 255;
		--n;
	}
}

void MakeColourLine(GrVertex *vertex, bool shadeTexOn, u8 *col0, u8 *col1)
{
	if (!shadeTexOn)
	{
		MakeColourNoShade(vertex, 4);
		return;
	}
	assert(col0);
	assert(col1);

	vertex[0].r = col0[0];
	vertex[0].g = col0[1];
	vertex[0].b = col0[2];
	vertex[0].a = 255;

	vertex[1].r = col1[0];
	vertex[1].g = col1[1];
	vertex[1].b = col1[2];
	vertex[1].a = 255;

	vertex[2].r = col1[0];
	vertex[2].g = col1[1];
	vertex[2].b = col1[2];
	vertex[2].a = 255;

	vertex[3].r = col0[0];
	vertex[3].g = col0[1];
	vertex[3].b = col0[2];
	vertex[3].a = 255;
}

void MakeColourTriangle(GrVertex *vertex, bool shadeTexOn, u8 *col0, u8 *col1, u8 *col2)
{
	if (!shadeTexOn)
	{
		MakeColourNoShade(vertex, 3);
		return;
	}

	assert(col0);
	assert(col1);
	assert(col2);

	vertex[0].r = col0[0];
	vertex[0].g = col0[1];
	vertex[0].b = col0[2];
	vertex[0].a = 255;

	vertex[1].r = col1[0];
	vertex[1].g = col1[1];
	vertex[1].b = col1[2];
	vertex[1].a = 255;

	vertex[2].r = col2[0];
	vertex[2].g = col2[1];
	vertex[2].b = col2[2];
	vertex[2].a = 255;
}

void MakeColourQuad(GrVertex *vertex, bool shadeTexOn, u8 *col0, u8 *col1, u8 *col2, u8 *col3)
{
	if (!shadeTexOn)
	{
		MakeColourNoShade(vertex, 4);
		return;
	}

	assert(col0);
	assert(col1);
	assert(col2);
	assert(col3);

	vertex[0].r = col0[0];
	vertex[0].g = col0[1];
	vertex[0].b = col0[2];
	vertex[0].a = 255;

	vertex[1].r = col1[0];
	vertex[1].g = col1[1];
	vertex[1].b = col1[2];
	vertex[1].a = 255;

	vertex[2].r = col2[0];
	vertex[2].g = col2[1];
	vertex[2].b = col2[2];
	vertex[2].a = 255;

	vertex[3].r = col3[0];
	vertex[3].g = col3[1];
	vertex[3].b = col3[2];
	vertex[3].a = 255;
}

void TriangulateQuad()
{
	/*
	Triangulate like this:

	v0--v1
	|  / |
	| /  |
	v2--v3

	NOTE: v2 swapped with v3 during primitive parsing but it not shown here
	*/

	s_gpu.vertexBuffer[s_gpu.vertexIndex + 4] = s_gpu.vertexBuffer[s_gpu.vertexIndex + 3];

	s_gpu.vertexBuffer[s_gpu.vertexIndex + 5] = s_gpu.vertexBuffer[s_gpu.vertexIndex + 2];
	s_gpu.vertexBuffer[s_gpu.vertexIndex + 2] = s_gpu.vertexBuffer[s_gpu.vertexIndex + 3];
	s_gpu.vertexBuffer[s_gpu.vertexIndex + 3] = s_gpu.vertexBuffer[s_gpu.vertexIndex + 1];
}

//------------------------------------------------------------------------------------------------------------------------

internal bool NativeGpu_RectOverlaps(int ax, int ay, int aw, int ah, int bx, int by, int bw, int bh)
{
	return (aw > 0) && (ah > 0) && (bw > 0) && (bh > 0) && (ax < bx + bw) && (bx < ax + aw) && (ay < by + bh) && (by < ay + ah);
}

internal bool NativeGpu_TPageOverlapsActiveDrawPage(int tpage)
{
	const int pageX = (tpage & 0xf) << 6;
	const int pageY = (tpage & 0x10) ? 0x100 : 0;
	const int pageW = 0x100;
	const int pageH = 0x100;

	if (!activeDrawEnv.dfe)
	{
		return false;
	}

	if (GetTPageFormat(tpage) != TF_16_BIT)
	{
		return false;
	}

	return NativeGpu_RectOverlaps(pageX, pageY, pageW, pageH, activeDrawEnv.clip.x, activeDrawEnv.clip.y, activeDrawEnv.clip.w, activeDrawEnv.clip.h);
}

internal void NativeGpu_PrepareFramebufferFeedback(int tpage)
{
	if (!NativeGpu_TPageOverlapsActiveDrawPage(tpage))
	{
		return;
	}

	if (s_gpu.framebufferFeedbackRunActive)
	{
		return;
	}

	// NOTE(aalhendi): PS1 can draw into VRAM and immediately texture from that
	// same draw page. Native batches primitives, so screen-feedback effects
	// like heat warp need an explicit barrier before their framebuffer-sampling
	// polygons consume the VRAM texture.
	if (NativeGpu_HasPendingSplits())
	{
		DrawAllSplits();
	}

#ifdef CTR_XSDK
	/* Count feedback separately from the final presentation copy. */
	{
		extern void NativeRenderer_StoreFeedback(int x, int y, int w, int h);
		NativeRenderer_StoreFeedback(activeDrawEnv.clip.x, activeDrawEnv.clip.y, activeDrawEnv.clip.w, activeDrawEnv.clip.h);
	}
#else
	NativeRenderer_StoreFrameBuffer(activeDrawEnv.clip.x, activeDrawEnv.clip.y, activeDrawEnv.clip.w, activeDrawEnv.clip.h);
#endif
	s_gpu.framebufferFeedbackRunActive = true;
}

internal void AddSplit(bool semiTrans, bool textured, bool framebufferFeedback)
{
	int tpage = activeDrawEnv.tpage;

	if (framebufferFeedback)
	{
		NativeGpu_PrepareFramebufferFeedback(tpage);
	}
	else
	{
		s_gpu.framebufferFeedbackRunActive = false;
	}

	GPUDrawSplit *curSplit = &s_gpu.splits[s_gpu.splitIndex];

	BlendMode blendMode = semiTrans ? GET_TPAGE_BLEND(tpage) : BM_NONE;
	TexFormat texFormat = GetTPageFormat(tpage);
	TextureID textureId = textured ? NativeRenderer_GetVRAMTexture() : NativeRenderer_GetWhiteTexture();
	bool psxTexturedSemiTrans = semiTrans && textured && s_gpu.overrideTexture == 0;
	// NOTE(aalhendi): PS1 framebuffer bit 15 follows sampled texture STP for
	// textured draws unless E6 forces it. Recursive screen-copy effects depend
	// on this bit surviving after the blended textured pass.
	bool psxTextureOutputSTP = textured && s_gpu.overrideTexture == 0;

	if (textured && s_gpu.overrideTexture != 0)
	{
		// override texture format, zero tpage
		texFormat = TF_32_BIT_RGBA;
		textureId = s_gpu.overrideTexture;
		psxTexturedSemiTrans = false;
	}
#if defined(_XBOX)
	// Every polygon adds its split before its vertices: close_seams reads this. CTR
	// Unlimited's custom tracks give nearly every face a semi-transparent code (their
	// texture pages lack the blend setting retail uses for opaque faces), so skipping
	// all of those left their near seams open.
	s_gpuPolyBlendsWhole = semiTrans && !psxTexturedSemiTrans;
#endif

	// FIXME: compare drawing environment too?
	if (!psxTexturedSemiTrans && curSplit->blendMode == blendMode && curSplit->texFormat == texFormat && curSplit->textureId == textureId &&
	    curSplit->drawPrimMode == s_gpu.drawPrimMode && curSplit->psxTexturedSemiTrans == psxTexturedSemiTrans &&
	    curSplit->psxTextureOutputSTP == psxTextureOutputSTP && curSplit->psxDrawMaskSet == s_gpu.psxDrawMaskSet &&
	    curSplit->drawenv.clip.x == activeDrawEnv.clip.x && curSplit->drawenv.clip.y == activeDrawEnv.clip.y &&
	    curSplit->drawenv.clip.w == activeDrawEnv.clip.w && curSplit->drawenv.clip.h == activeDrawEnv.clip.h && curSplit->drawenv.dfe == activeDrawEnv.dfe &&
	    curSplit->debugText == s_gpu.currentSplitDebugText
#ifdef _XBOX
        && curSplit->uiPass == s_nativeUIPass
#endif
    )
	{
		return;
	}

	curSplit->numVerts = s_gpu.vertexIndex - curSplit->startVertex;

	if (s_gpu.splitIndex + 1 >= MAX_DRAW_SPLITS)
	{
		NATIVE_GPU_ERROR("%s\n", "MAX_DRAW_SPLITS reached (too many blend modes, texture formats, drawEnv clip rects, dfe switches), expect rendering errors");
		return;
	}

	GPUDrawSplit *split = &s_gpu.splits[++s_gpu.splitIndex];
	split->blendMode = blendMode;
	split->texFormat = texFormat;
	split->textureId = textureId;
	split->drawPrimMode = s_gpu.drawPrimMode;
	split->psxTexturedSemiTrans = psxTexturedSemiTrans;
	split->psxTextureOutputSTP = psxTextureOutputSTP;
	split->psxDrawMaskSet = s_gpu.psxDrawMaskSet;
	split->drawenv = activeDrawEnv;
	split->dispenv = activeDispEnv;
	split->debugText = s_gpu.currentSplitDebugText;
#ifdef _XBOX
    split->uiPass = s_nativeUIPass;
#endif

	split->drawenv.tw.w = s_gpu.overrideTextureWidth;
	split->drawenv.tw.h = s_gpu.overrideTextureHeight;

	split->startVertex = s_gpu.vertexIndex;
	split->numVerts = 0;
}

/* stpPasses for textured semi-transparent splits: 1 the opaque texels, 2 the STP
 * texels blended, 3 both in that order. numVerts may cover a run of splits. */
static void DrawSplitRange(const GPUDrawSplit *split, int numVerts, int stpPasses);
void DrawSplit(const GPUDrawSplit *split)
{
	DrawSplitRange(split, split->numVerts, split->psxTexturedSemiTrans ? 3 : 0);
}

/* Textured semi-transparent polygons draw one primitive per split, twice, because
 * PS1 blends only their STP texels. Where every palette in a run of such splits
 * holds only opaque texels (or only STP ones) one of the two passes draws nothing,
 * so the run draws as one batch of the other pass, in the same order. CTR
 * Unlimited's custom tracks mark nearly every face semi-transparent: ~1,500 splits
 * a frame on its slot 24. */
int g_nativeCombinedSTP = 1;
static int NativeGpu_SameSplitState(const GPUDrawSplit *a, const GPUDrawSplit *b)
{
	return a->blendMode == b->blendMode && a->texFormat == b->texFormat && a->textureId == b->textureId &&
	       a->drawPrimMode == b->drawPrimMode && a->psxTexturedSemiTrans == b->psxTexturedSemiTrans &&
	       a->psxTextureOutputSTP == b->psxTextureOutputSTP && a->psxDrawMaskSet == b->psxDrawMaskSet &&
	       a->drawenv.clip.x == b->drawenv.clip.x && a->drawenv.clip.y == b->drawenv.clip.y &&
	       a->drawenv.clip.w == b->drawenv.clip.w && a->drawenv.clip.h == b->drawenv.clip.h &&
	       a->drawenv.dfe == b->drawenv.dfe && a->drawenv.tw.w == b->drawenv.tw.w && a->drawenv.tw.h == b->drawenv.tw.h &&
	       memcmp(&a->dispenv, &b->dispenv, sizeof(a->dispenv)) == 0 && a->debugText == b->debugText
#ifdef _XBOX
	       && a->uiPass == b->uiPass
#endif
	    ;
}

#if defined(CTR_XSDK)
/* A split that draws every texel opaque: not semi-transparent, or textured
 * semi-transparent with only opaque texels (PS1 blends only STP texels). */
static int NativeGpu_OpaqueSplit(const GPUDrawSplit *s, int kind)
{
	return s->numVerts > 0 && (s->psxTexturedSemiTrans ? (kind == 1) : (s->blendMode == BM_NONE));
}
static int NativeGpu_SameOpaqueState(const GPUDrawSplit *a, const GPUDrawSplit *b)
{
	GPUDrawSplit t = *b;
	t.blendMode = a->blendMode;
	t.psxTexturedSemiTrans = a->psxTexturedSemiTrans;
	return NativeGpu_SameSplitState(a, &t);
}
#endif

static void DrawSplitRange(const GPUDrawSplit *split, int numVerts, int stpPasses)
{
	if ((int)sdata->frameCounter == 60)
	{
		Platform_Log("[probe] split60 start=%d n=%d onscreen=%d clip=%d,%d,%d,%d disp=%d,%d,%d,%d fmt=%d blend=%d semi=%d\n",
		             split->startVertex, split->numVerts, split->drawenv.dfe,
		             split->drawenv.clip.x, split->drawenv.clip.y, split->drawenv.clip.w, split->drawenv.clip.h,
		             split->dispenv.disp.x, split->dispenv.disp.y, split->dispenv.disp.w, split->dispenv.disp.h,
		             split->texFormat, split->blendMode, split->psxTexturedSemiTrans);
	}
	if (split->debugText)
	{
		NativeRenderer_PushDebugLabel(split->debugText);
	}

	const bool drawOnScreen = split->drawenv.dfe;
#ifdef _XBOX
    NativeRenderer_SetUIPass(drawOnScreen ? split->uiPass : 0);
#endif
	if ((split->drawenv.clip.w <= 0) || (split->drawenv.clip.h <= 0))
	{
		// NOTE(aalhendi): VS/Battle end previews can shrink a losing viewport
		// into an empty retail draw area. Empty clips should consume no pixels,
		// and must not leak stale native offscreen/scissor state.
		NativeRenderer_SetupClipMode(&split->drawenv.clip, &split->dispenv, drawOnScreen);
		NativeRenderer_SetOffscreenState(&split->drawenv.clip, 0);
		if (split->debugText)
		{
			NativeRenderer_PopDebugLabel();
		}
		return;
	}

	NativeRenderer_SetupClipMode(&split->drawenv.clip, &split->dispenv, drawOnScreen);
	NativeRenderer_SetOffscreenState(&split->drawenv.clip, !drawOnScreen);

	// The offscreen bridge uses its own shader, texture, and shader constants.
	// Apply the primitive state only after that bridge has completed.
	NativeRenderer_SetStencilMode(split->drawPrimMode); // draw with mask 0x16
	NativeRenderer_SetTexture(split->textureId, split->texFormat);

	if (split->texFormat == TF_32_BIT_RGBA)
	{
		NativeRenderer_SetOverrideTextureSize(split->drawenv.tw.w, split->drawenv.tw.h);
	}

	NativeRenderer_SetPSXDrawMaskSet(split->psxDrawMaskSet);
	NativeRenderer_SetPSXTextureOutputSTP(split->psxTextureOutputSTP);

	NativeRenderer_SetProjection(&split->drawenv.clip, &split->dispenv, !drawOnScreen);

	if (split->psxTexturedSemiTrans)
	{
		// NOTE(aalhendi): CTR native renderer divergence from upstream PsyCross.
		// PS1 textured ABE only blends texels whose sampled 16-bit color has STP
		// set; non-STP texels remain opaque. Native split state is per draw,
		// so draw this primitive-sized split twice with shader-side STP masks.
#ifdef CTR_BEHOST
		{ extern unsigned g_bhSplitStats[16]; g_bhSplitStats[13] += ((stpPasses & 1) != 0) + ((stpPasses & 2) != 0) + ((stpPasses & 4) != 0); }
#endif
		if (stpPasses & 1)
		{
			NativeRenderer_SetBlendMode(BM_NONE);
			NativeRenderer_SetPSXTextureSemiTransPass(1);
			NativeRenderer_DrawTriangles(split->startVertex, numVerts / 3);
		}
		if (stpPasses & 2)
		{
			NativeRenderer_SetBlendMode(split->blendMode);
			NativeRenderer_SetPSXTextureSemiTransPass(2);
			NativeRenderer_DrawTriangles(split->startVertex, numVerts / 3);
		}
#if defined(CTR_XSDK)
		if (stpPasses & 4)
		{
			/* The whole run once more in its own order, each texel replacing or
			 * blending (psx.frag passes 3-5), without the seam growth. */
			NativeRenderer_SetBlendMode(split->blendMode);
			NativeRenderer_SetPSXTextureSemiTransPass(split->blendMode == BM_AVERAGE ? 3 : (split->blendMode == BM_ADD ? 4 : 5));
			NativeRenderer_DrawTriangles(split->startVertex, numVerts / 3);
		}
#endif

		NativeRenderer_SetPSXTextureSemiTransPass(0);
	}
	else
	{
#ifdef CTR_BEHOST
		{ extern unsigned g_bhSplitStats[16]; g_bhSplitStats[13]++; }
#endif
		NativeRenderer_SetBlendMode(split->blendMode);
		NativeRenderer_SetPSXTextureSemiTransPass(0);
		NativeRenderer_DrawTriangles(split->startVertex, numVerts / 3);
	}

	if (split->debugText)
	{
		NativeRenderer_PopDebugLabel();
	}
}

internal void SetPSXMaskState(u32 code)
{
	s_gpu.psxDrawMaskSet = (code & 1) != 0;
}

//
// Draws all polygons after AggregatePTAG
//
void DrawAllSplits()
{
	NativePerf_BeginScope(NATIVE_PERF_BUCKET_DRAW_ALL_SPLITS);
	// CPU-originated LoadImage, MoveImage, and fill commands are GPU-visible
	// before the next draw batch, matching PS1 command ordering.
	NativeRenderer_UpdateVRAM();
	Platform_Log("[trace] DrawAllSplits: %d split(s) at %d verts\n", s_gpu.splitIndex, s_gpu.vertexIndex);
	if (sdata->gGT->boolDemoMode && sdata->gGT->levelID == CRASH_COVE && (sdata->frameCounter % 120) == 0)
	{
		static int reports = 0;
		if (reports++ < 24)
		{
			int count = s_gpu.vertexIndex, colored = 0, inWindow = 0;
			int minX = 32767, minY = 32767, maxX = -32768, maxY = -32768;
			for (int i = 0; i < count; i++)
			{
				const GrVertex *v = &s_gpu.vertexBuffer[i];
				if (v->r || v->g || v->b) colored++;
				if (v->x >= 0 && v->x < 512 && v->y >= 0 && v->y < 512) inWindow++;
				if (v->x < minX) minX = v->x;
				if (v->y < minY) minY = v->y;
				if (v->x > maxX) maxX = v->x;
				if (v->y > maxY) maxY = v->y;
			}
			Platform_Log("[probe] hb demo-gpu f=%d verts=%d splits=%d colored=%d inWindow=%d bounds=%d,%d/%d,%d\n",
			 (int)sdata->frameCounter, count, s_gpu.splitIndex, colored, inWindow, minX, minY, maxX, maxY);
		}
	}
#ifdef CTR_INTERNAL
	if (g_dbg_emulatorPaused)
	{
		for (int i = 0; i < 3; i++)
		{
			GrVertex *vert = &s_gpu.vertexBuffer[g_dbg_polygonSelected + i];
			vert->r = 255;
			vert->g = 0;
			vert->b = 0;

			NATIVE_GPU_LOG("%s\n", "==========================================");
			NATIVE_GPU_LOG("POLYGON: %d\n", g_dbg_polygonSelected);
			NATIVE_GPU_LOG("X: %d Y: %d\n", vert->x, vert->y);
			NATIVE_GPU_LOG("U: %d V: %d\n", vert->u, vert->v);
			NATIVE_GPU_LOG("TP: %d CLT: %d\n", vert->page, vert->clut);

			NATIVE_GPU_LOG("%s\n", "==========================================");
		}

		Platform_PollHostEvents();
	}
#endif

	// next code ideally should be called before EndScene
	NativeRenderer_UpdateVertexBuffer(s_gpu.vertexBuffer, s_gpu.vertexIndex);
	Platform_Log("[trace] DrawAllSplits: vertex upload returned\n");

#ifdef CTR_BEHOST
	{
		static int s_env = -1; /* CTR_COMBINED_STP=0: the per-polygon passes */
		if (s_env < 0) { s_env = getenv("CTR_COMBINED_STP") != NULL; if (s_env) g_nativeCombinedSTP = atoi(getenv("CTR_COMBINED_STP")); }
	}
#endif
#ifdef CTR_BEHOST
	{
		extern unsigned g_bhSplitStats[16];
		for (int i = 1; i <= s_gpu.splitIndex; i++)
		{
			const GPUDrawSplit *a = &s_gpu.splits[i];
			if (a->numVerts <= 0) continue;
			if (a->psxTexturedSemiTrans && a->blendMode != BM_SUBTRACT && !a->psxDrawMaskSet)
			{
				while (i < s_gpu.splitIndex && s_gpu.splits[i + 1].startVertex == a->startVertex + a->numVerts && NativeGpu_SameSplitState(a, &s_gpu.splits[i + 1]))
					a = &s_gpu.splits[++i];
				g_bhSplitStats[14]++;
			}
			else
				g_bhSplitStats[14] += a->psxTexturedSemiTrans ? 2 : 1;
		}
	}
#endif
	for (int i = 1; i <= s_gpu.splitIndex; i++)
	{
		const GPUDrawSplit *split = &s_gpu.splits[i];
#ifdef _XBOX
        NativeGpu_CaptureHUD(split, s_gpu.vertexBuffer);
#endif
		int kind = split->psxTexturedSemiTrans && split->numVerts > 0 ?
		           NativeRenderer_PSXTexelKind(s_gpu.vertexBuffer + split->startVertex, split->numVerts, split->texFormat) : 0;
#ifdef CTR_BEHOST
		{
			/* BEHOST_SPLITCENSUS: splits per frame by textured-semi kind and blend mode,
			 * and what ends each run (index 0..3 kinds, [4+blend] for mixed ones). */
			extern unsigned g_bhSplitStats[16];
			g_bhSplitStats[split->psxTexturedSemiTrans ? (kind & 3) : 3 + 0]++;
			if (split->psxTexturedSemiTrans && kind == 0) g_bhSplitStats[4 + (split->blendMode & 7)]++;
			if (!split->psxTexturedSemiTrans) g_bhSplitStats[12]++;
		}
#endif
#if defined(CTR_XSDK)
		/* [debug] combined_stp (default 1), part one: opaque and semi-transparent
		 * faces whose texels are all opaque draw alike, so a run of them is one
		 * draw. CTR Unlimited's Lost City marks ~450 such faces semi-transparent a
		 * frame, between its opaque ones. */
		if (g_nativeCombinedSTP && NativeGpu_OpaqueSplit(split, kind))
		{
			int numVerts = split->numVerts, merged = 0;
			while (i < s_gpu.splitIndex)
			{
				const GPUDrawSplit *next = &s_gpu.splits[i + 1];
				if (next->startVertex != split->startVertex + numVerts || !NativeGpu_SameOpaqueState(split, next) ||
				    !NativeGpu_OpaqueSplit(next, next->psxTexturedSemiTrans ? NativeRenderer_PSXTexelKind(s_gpu.vertexBuffer + next->startVertex, next->numVerts, next->texFormat) : 0))
				{
					break;
				}
				i++;
				merged = 1;
#ifdef _XBOX
				NativeGpu_CaptureHUD(next, s_gpu.vertexBuffer);
#endif
				numVerts += next->numVerts;
			}
			if (merged || split->psxTexturedSemiTrans)
			{
				GPUDrawSplit opaque = *split;
				opaque.psxTexturedSemiTrans = false;
				opaque.blendMode = BM_NONE;
				DrawSplitRange(&opaque, numVerts, 0);
			}
			else
			{
				DrawSplitRange(split, numVerts, 0);
			}
			continue;
		}
		/* part two: a run of textured semi-transparent
		 * polygons with mixed texels draws in two draws, not two a polygon (CTR
		 * Unlimited's Crow Forest: ~300 such polygons a frame, ~900 draws). The
		 * opaque texels first, grown over the seams as before; then every texel in
		 * the original order, each replacing or blending. The second draw repeats
		 * the first's opaque texels, so a later polygon still covers an earlier
		 * one's blended texels; only the seam growth band can differ. */
		if (g_nativeCombinedSTP && split->psxTexturedSemiTrans && split->numVerts > 0 && split->blendMode != BM_SUBTRACT &&
		    !split->psxDrawMaskSet && split->psxTextureOutputSTP)
		{
			/* Texel kinds present in the run: 1 opaque, 2 STP (0, mixed or not
			 * known, counts as both). A run of one kind needs only its pass. */
			int numVerts = split->numVerts, kinds = (kind == 0) ? 3 : kind;
			while (i < s_gpu.splitIndex)
			{
				const GPUDrawSplit *next = &s_gpu.splits[i + 1];
				int nextKind;
				if (next->startVertex != split->startVertex + numVerts || next->numVerts <= 0 || !NativeGpu_SameSplitState(split, next))
				{
					break;
				}
				nextKind = NativeRenderer_PSXTexelKind(s_gpu.vertexBuffer + next->startVertex, next->numVerts, next->texFormat);
				kinds |= (nextKind == 0) ? 3 : nextKind;
				i++;
#ifdef _XBOX
				NativeGpu_CaptureHUD(next, s_gpu.vertexBuffer);
#endif
				numVerts += next->numVerts;
			}
			DrawSplitRange(split, numVerts, (kinds == 3) ? (1 | 4) : kinds);
			continue;
		}
#endif
		if (kind == 0)
		{
			DrawSplit(split);
			continue;
		}
		int numVerts = split->numVerts;
		while (i < s_gpu.splitIndex)
		{
			const GPUDrawSplit *next = &s_gpu.splits[i + 1];
			if (next->startVertex != split->startVertex + numVerts || next->numVerts <= 0 || !NativeGpu_SameSplitState(split, next) ||
			    NativeRenderer_PSXTexelKind(s_gpu.vertexBuffer + next->startVertex, next->numVerts, next->texFormat) != kind)
			{
				break;
			}
			i++;
#ifdef _XBOX
			NativeGpu_CaptureHUD(next, s_gpu.vertexBuffer);
#endif
			numVerts += next->numVerts;
		}
		DrawSplitRange(split, numVerts, kind);
	}
	Platform_Log("[trace] DrawAllSplits: splits drawn\n");

	ClearSplits();
	Platform_Log("[trace] DrawAllSplits: cleared, leaving\n");
	NativePerf_EndScope(NATIVE_PERF_BUCKET_DRAW_ALL_SPLITS);
}

#ifdef _XBOX
void NativeGpu_ReplayHUD(void)
{
    int i;
    if (!s_hdHUDValid || s_hdHUDVertexCount == 0) return;
    NativeRenderer_UpdateVertexBuffer(s_hdHUDVertices, s_hdHUDVertexCount);
    for (i = 0; i < s_hdHUDSplitCount; i++) DrawSplit(&s_hdHUDSplits[i]);
}
#endif

// forward declarations
int ParsePrimitive(P_TAG *polyTag);
int ParseTaglessPrimitive(u32 *command);

internal bool NativeGpu_IsValidOTLink(uintptr_t link)
{
	if (NativeGpuLinks_IsRegisteredHostPointer((const void *)link))
	{
		return (link & (sizeof(u32) - 1)) == 0;
	}

	return false;
}

internal u32 NativeGpu_ReadPacketWordForLog(uintptr_t packet, int wordIndex)
{
	const struct PlatformMempackArena *arena = Platform_GetMempackArena();
	const uintptr_t word = packet + (uintptr_t)wordIndex * sizeof(u32);
	const uintptr_t end = word + sizeof(u32);

	if ((NativeGpuLinks_IsRegisteredHostRange((const void *)word, sizeof(u32))) && ((word & (sizeof(u32) - 1)) == 0))
	{
		return *(const u32 *)word;
	}

	if ((word < (uintptr_t)arena->base) || (end > (uintptr_t)arena->endOfMemory) || ((word & (sizeof(u32) - 1)) != 0))
	{
		return 0xffffffffu;
	}

	return *(const u32 *)word;
}

/* Formats into dst and validates the conversion. If the CRT refuses the
 * format (the frame-13 '%zx' incident), dst is filled with plain text so the
 * caller's report still goes out. Returns the snprintf result for callers
 * that want to know. */
internal int NativeGpu_ConvertFormat(char *dst, size_t dstSize, const char *fmt, unsigned value)
{
	const int written = snprintf(dst, dstSize, fmt, value);

	if ((written < 0) || ((size_t)written >= dstSize))
	{
		snprintf(dst, dstSize, "fmt-fail");
	}

	return written;
}

/* Two-argument variant for "name%d+0x%08x" region strings. */
internal int NativeGpu_ConvertFormatIndexed(char *dst, size_t dstSize, const char *fmt, unsigned index, unsigned value)
{
	const int written = snprintf(dst, dstSize, fmt, index, value);

	if ((written < 0) || ((size_t)written >= dstSize))
	{
		snprintf(dst, dstSize, "fmt-fail");
	}

	return written;
}

/* One-shot plain-specifier trace for diagnosing a print-path lockup: if a
 * reporter never lands, the last DIAG line in the log localizes the stall.
 * One print per distinct stage string (call site), so each stage of a
 * multi-step error path gets exactly one line. */
internal void NativeGpu_DiagTraceOnce(const char *stage, const void *packet, int extra)
{
	static const char *s_diagStages[16];
	static int s_diagStageCount = 0;
	int i;

	for (i = 0; i < s_diagStageCount; i++)
	{
		if (s_diagStages[i] == stage)
		{
			return;
		}
	}

	if (s_diagStageCount < 16)
	{
		s_diagStages[s_diagStageCount] = stage;
		s_diagStageCount++;
	}

	Platform_Log("[trace] GPU diag %s packet=%p extra=%d\n", stage, packet, extra);
}

internal void NativeGpu_FormatPointerRegion(char *dst, size_t dstSize, uintptr_t ptr)
{
	NativeGpu_DiagTraceOnce("region-enter", (const void *)ptr, 0);

	if ((sdata == NULL) || (sdata->gGT == NULL))
	{
		snprintf(dst, dstSize, "no-gGT");
		return;
	}

	struct GameTracker *gGT = sdata->gGT;
	NativeGpu_DiagTraceOnce("region-gGT", (const void *)gGT, 0);

	for (int playerIndex = 0; playerIndex < 4; playerIndex++)
	{
		struct PushBuffer *pb = &gGT->pushBuffer[playerIndex];
		const uintptr_t start = (uintptr_t)pb->ptrOT;
		const uintptr_t end = (uintptr_t)pb->renderBucketOTRangeEnd;
		if ((start != 0) && (end != 0) && (ptr >= start) && (ptr <= end))
		{
			NativeGpu_ConvertFormatIndexed(dst, dstSize, "pb%d.ot+0x%08x", (unsigned)playerIndex, (unsigned)(ptr - start));
			NativeGpu_DiagTraceOnce("region-pb", dst, 0);
			return;
		}
	}
	NativeGpu_DiagTraceOnce("region-players-done", (const void *)ptr, 0);

	struct PushBuffer *uiPB = &gGT->pushBuffer_UI;
	const uintptr_t uiStart = (uintptr_t)uiPB->ptrOT;
	const uintptr_t uiEnd = (uintptr_t)uiPB->renderBucketOTRangeEnd;
	if ((uiStart != 0) && (uiEnd != 0) && (ptr >= uiStart) && (ptr <= uiEnd))
	{
		NativeGpu_ConvertFormat(dst, dstSize, "ui.ot+0x%08x", (unsigned)(ptr - uiStart));
		NativeGpu_DiagTraceOnce("region-ui", dst, 0);
		return;
	}

	for (int dbIndex = 0; dbIndex < 2; dbIndex++)
	{
		struct DB *db = &gGT->db[dbIndex];
		const uintptr_t primStart = (uintptr_t)db->primMem.start;
		const uintptr_t primEnd = (uintptr_t)db->primMem.end;
		if ((primStart != 0) && (ptr >= primStart) && (ptr < primEnd))
		{
			NativeGpu_ConvertFormatIndexed(dst, dstSize, "db%d.prim+0x%08x", (unsigned)dbIndex, (unsigned)(ptr - primStart));
			NativeGpu_DiagTraceOnce("region-dbprim", dst, 0);
			return;
		}

		const uintptr_t otStart = (uintptr_t)db->otMem.start;
		const uintptr_t otEnd = (uintptr_t)db->otMem.end;
		if ((otStart != 0) && (ptr >= otStart) && (ptr < otEnd))
		{
			NativeGpu_ConvertFormatIndexed(dst, dstSize, "db%d.ot+0x%08x", (unsigned)dbIndex, (unsigned)(ptr - otStart));
			NativeGpu_DiagTraceOnce("region-dbot", dst, 0);
			return;
		}
	}

	snprintf(dst, dstSize, "unknown");
	NativeGpu_DiagTraceOnce("region-unknown", dst, 0);
}

/* Trace budget for the packet walker. A heavy OT is thousands of packets and
 * every Platform_Log line is a synchronous host write, so an uncapped
 * per-packet trace can dominate frame time (measured: ~2k lines/frame turned a
 * 60 Hz loop into a 2.5 Hz one). Budget LINES, not walks. */
internal b32 NativeGpu_WalkTraceBudget(void)
{
	static int s_walkTraceLines = 0;

	if (s_walkTraceLines >= 15000)
	{
		return 0;
	}
	s_walkTraceLines++;
	return 1;
}

void ParsePrimitivesLinkedList(u32 *p, int singlePrimitive)
{
	if (!p)
	{
		return;
	}

	NativePerf_BeginScope(NATIVE_PERF_BUCKET_DRAW_OTAG_PARSE);

#ifdef CTR_NATIVE
	if (!singlePrimitive && !NativeGpuLinks_IsRegisteredHostPointer(p) && !isendprim(p))
	{
		char packetRegion[64];
		NativeGpu_FormatPointerRegion(packetRegion, sizeof(packetRegion), (uintptr_t)p);
		NATIVE_GPU_ERROR("unregistered linked DrawOTag packet: packet=%p region=%s addr=%06x len=%d code=%02x words=%08x %08x %08x %08x\n", (void *)p,
		                 packetRegion, getaddr(p), getlen(p), getcode(p), NativeGpu_ReadPacketWordForLog((uintptr_t)p, 0),
		                 NativeGpu_ReadPacketWordForLog((uintptr_t)p, 1), NativeGpu_ReadPacketWordForLog((uintptr_t)p, 2),
		                 NativeGpu_ReadPacketWordForLog((uintptr_t)p, 3));
		NativePerf_EndScope(NATIVE_PERF_BUCKET_DRAW_OTAG_PARSE);
		return;
	}
#endif

	// setup single primitive flag (needed for AddSplits)
	s_gpu.drawPrimMode = singlePrimitive;

	if (singlePrimitive)
	{
		P_TAG *polyTag = (P_TAG *)p;
		ParsePrimitive(polyTag);

		GPUDrawSplit *lastSplit = &s_gpu.splits[s_gpu.splitIndex];
		lastSplit->numVerts = s_gpu.vertexIndex - lastSplit->startVertex;
	}
	else
	{
		// walk OT_TAG linked list
		u8 *basePacket = (u8 *)p;
		static int s_walkTrace = 0;
		const int walkTraceOn = (s_walkTrace < 120);
		if (walkTraceOn)
		{
			s_walkTrace++;
		}
		while (true)
		{
			const int tagLength = getlen(basePacket);
			if (walkTraceOn && NativeGpu_WalkTraceBudget())
			{
				Platform_Log("[trace] walk#%d pkt=%p len=%d code=%02x tag=%08x\n", s_walkTrace, (void *)basePacket, tagLength, getcode(basePacket), (unsigned)CTR_GPU_ReadTagWord(basePacket));
			}
			if (tagLength > 0)
			{
				if (tagLength > 32)
				{
					char packetRegion[64];
					NativeGpu_FormatPointerRegion(packetRegion, sizeof(packetRegion), (uintptr_t)basePacket);
					NATIVE_GPU_ERROR("got invalid tag length %d, code %d packet=%p region=%s words=%08x %08x %08x %08x\n", tagLength,
					                 ((P_TAG *)basePacket)->code, (void *)basePacket, packetRegion, NativeGpu_ReadPacketWordForLog((uintptr_t)basePacket, 0),
					                 NativeGpu_ReadPacketWordForLog((uintptr_t)basePacket, 1), NativeGpu_ReadPacketWordForLog((uintptr_t)basePacket, 2),
					                 NativeGpu_ReadPacketWordForLog((uintptr_t)basePacket, 3));
					break;
				}

				u8 *currentPacket = basePacket;
				u8 *endPacket = basePacket + (tagLength + P_LEN) * sizeof(u32);
				int primLength = 0;
				if (currentPacket < endPacket)
				{
					primLength = ParsePrimitive((P_TAG *)currentPacket);
					if (walkTraceOn && NativeGpu_WalkTraceBudget())
					{
						Platform_Log("[trace] walk#%d   prim code=%02x len=%d primLength=%d\n", s_walkTrace, getcode(currentPacket), getlen(currentPacket), primLength);
					}
					currentPacket += (primLength + P_LEN) * sizeof(u32);
				}

				while (currentPacket < endPacket)
				{
					primLength = ParseTaglessPrimitive((u32 *)currentPacket);
					if (walkTraceOn && NativeGpu_WalkTraceBudget())
					{
						Platform_Log("[trace] walk#%d   tagless cmd=%08x primLength=%d\n", s_walkTrace, (unsigned)CTR_GPU_ReadTagWord(currentPacket), primLength);
					}
					currentPacket += primLength * sizeof(u32);
				}

				if (currentPacket != endPacket && NativeGpu_PacketReportBudget(3))
				{
					char packetRegion[64];
					u32 w0, w1, w2, w3;
					w0 = NativeGpu_ReadPacketWordForLog((uintptr_t)basePacket, 0);
					w1 = NativeGpu_ReadPacketWordForLog((uintptr_t)basePacket, 1);
					w2 = NativeGpu_ReadPacketWordForLog((uintptr_t)basePacket, 2);
					w3 = NativeGpu_ReadPacketWordForLog((uintptr_t)basePacket, 3);
					NativeGpu_FormatPointerRegion(packetRegion, sizeof(packetRegion), (uintptr_t)basePacket);
					/* One essential report retains the bytes and region even with
					 * tracing off, without duplicate immediate flushes per packet. */
					Platform_Log("[CTR GPU] invalid packet length diff=%d packet=%p region=%s words=%08x %08x %08x %08x\n",
					             (int)(endPacket - currentPacket), (void *)basePacket, packetRegion, (unsigned)w0, (unsigned)w1, (unsigned)w2,
					             (unsigned)w3);
				}
			}

			GPUDrawSplit *lastSplit = &s_gpu.splits[s_gpu.splitIndex];
			lastSplit->numVerts = s_gpu.vertexIndex - lastSplit->startVertex;

			if (walkTraceOn && NativeGpu_WalkTraceBudget())
			{
				Platform_Log("[trace] walk#%d   packet done: splits=%d verts=%d end=%d\n", s_walkTrace, s_gpu.splitIndex, s_gpu.vertexIndex, (int)isendprim(basePacket));
			}

			if (isendprim(basePacket))
			{
				break;
			}

			u8 *nextPacket = nextPrim(basePacket);
			if (!NativeGpu_IsValidOTLink((uintptr_t)nextPacket))
			{
				char packetRegion[64];
				char nextRegion[64];
				NativeGpu_FormatPointerRegion(packetRegion, sizeof(packetRegion), (uintptr_t)basePacket);
				NativeGpu_FormatPointerRegion(nextRegion, sizeof(nextRegion), (uintptr_t)nextPacket);
				NATIVE_GPU_ERROR("invalid OT link: packet=%p region=%s addr=%06x next=%p nextRegion=%s len=%d code=%02x words=%08x %08x %08x %08x\n",
				                 (void *)basePacket, packetRegion, getaddr(basePacket), (void *)nextPacket, nextRegion, getlen(basePacket), getcode(basePacket),
				                 NativeGpu_ReadPacketWordForLog((uintptr_t)basePacket, 0), NativeGpu_ReadPacketWordForLog((uintptr_t)basePacket, 1),
				                 NativeGpu_ReadPacketWordForLog((uintptr_t)basePacket, 2), NativeGpu_ReadPacketWordForLog((uintptr_t)basePacket, 3));
				break;
			}

			basePacket = nextPacket;
		}
	}

	NativePerf_EndScope(NATIVE_PERF_BUCKET_DRAW_OTAG_PARSE);
}

internal inline int IsNull(POLY_FT3 *poly)
{
	return poly->x0 == -1 && poly->y0 == -1 && poly->x1 == -1 && poly->y1 == -1 && poly->x2 == -1 && poly->y2 == -1;
}

internal int ProcessFlatLines(P_TAG *polyTag)
{
	const bool shadeTexOn = true;
	const bool semiTrans = (polyTag->code & 2);
	const int primSubType = polyTag->code & 0x0C;

	switch (primSubType)
	{
	case 0x0:
	{
		LINE_F2 *poly = (LINE_F2 *)polyTag;

		AddSplit(semiTrans, false, false);

		VERTTYPE *p0 = &poly->x0;
		VERTTYPE *p1 = &poly->x1;
		u8 *c0 = &poly->r0;
		u8 *c1 = c0;

		GrVertex *firstVertex = &s_gpu.vertexBuffer[s_gpu.vertexIndex];
		LineSwapSourceVerts(&p0, &p1, &c0, &c1);
		MakeLineArray(firstVertex, p0, p1);
		MakeTexcoordLineZero(firstVertex, 0);
		MakeColourLine(firstVertex, shadeTexOn, c0, c1);

		TriangulateQuad();

		s_gpu.vertexIndex += 6;

		return 3;
	}
	case 0x8: // TODO (unused)
	{
		LINE_F3 *poly = (LINE_F3 *)polyTag;

		AddSplit(semiTrans, false, false);

		{
			VERTTYPE *p0 = &poly->x0;
			VERTTYPE *p1 = &poly->x1;
			u8 *c0 = &poly->r0;
			u8 *c1 = c0;

			GrVertex *firstVertex = &s_gpu.vertexBuffer[s_gpu.vertexIndex];
			LineSwapSourceVerts(&p0, &p1, &c0, &c1);
			MakeLineArray(firstVertex, p0, p1);
			MakeTexcoordLineZero(firstVertex, 0);
			MakeColourLine(firstVertex, shadeTexOn, c0, c1);

			TriangulateQuad();

			s_gpu.vertexIndex += 6;
		}

		{
			VERTTYPE *p0 = &poly->x1;
			VERTTYPE *p1 = &poly->x2;
			u8 *c0 = &poly->r0;
			u8 *c1 = c0;

			GrVertex *firstVertex = &s_gpu.vertexBuffer[s_gpu.vertexIndex];
			LineSwapSourceVerts(&p0, &p1, &c0, &c1);
			MakeLineArray(firstVertex, p0, p1);
			MakeTexcoordLineZero(firstVertex, 0);
			MakeColourLine(firstVertex, shadeTexOn, c0, c1);

			TriangulateQuad();

			s_gpu.vertexIndex += 6;
		}

		return 5;
	}
	case 0xc:
	{
		LINE_F4 *poly = (LINE_F4 *)polyTag;

		AddSplit(semiTrans, false, false);

		{
			VERTTYPE *p0 = &poly->x0;
			VERTTYPE *p1 = &poly->x1;
			u8 *c0 = &poly->r0;
			u8 *c1 = c0;

			GrVertex *firstVertex = &s_gpu.vertexBuffer[s_gpu.vertexIndex];
			LineSwapSourceVerts(&p0, &p1, &c0, &c1);
			MakeLineArray(firstVertex, p0, p1);
			MakeTexcoordLineZero(firstVertex, 0);
			MakeColourLine(firstVertex, shadeTexOn, c0, c1);

			TriangulateQuad();

			s_gpu.vertexIndex += 6;
		}

		{
			VERTTYPE *p0 = &poly->x1;
			VERTTYPE *p1 = &poly->x2;
			u8 *c0 = &poly->r0;
			u8 *c1 = c0;

			GrVertex *firstVertex = &s_gpu.vertexBuffer[s_gpu.vertexIndex];
			LineSwapSourceVerts(&p0, &p1, &c0, &c1);
			MakeLineArray(firstVertex, p0, p1);
			MakeTexcoordLineZero(firstVertex, 0);
			MakeColourLine(firstVertex, shadeTexOn, c0, c1);

			TriangulateQuad();

			s_gpu.vertexIndex += 6;
		}

		{
			VERTTYPE *p0 = &poly->x2;
			VERTTYPE *p1 = &poly->x3;
			u8 *c0 = &poly->r0;
			u8 *c1 = c0;

			GrVertex *firstVertex = &s_gpu.vertexBuffer[s_gpu.vertexIndex];
			LineSwapSourceVerts(&p0, &p1, &c0, &c1);
			MakeLineArray(firstVertex, p0, p1);
			MakeTexcoordLineZero(firstVertex, 0);
			MakeColourLine(firstVertex, shadeTexOn, c0, c1);

			TriangulateQuad();

			s_gpu.vertexIndex += 6;
		}

		return 6;
	}
	}
	return 0;
}

internal int ProcessGouraudLines(P_TAG *polyTag)
{
	const bool shadeTexOn = true;
	const bool semiTrans = (polyTag->code & 2);
	const int primSubType = polyTag->code & 0x0C;

	switch (primSubType)
	{
	case 0x0:
	{
		LINE_G2 *poly = (LINE_G2 *)polyTag;

		AddSplit(semiTrans, false, false);

		VERTTYPE *p0 = &poly->x0;
		VERTTYPE *p1 = &poly->x1;
		u8 *c0 = &poly->r0;
		u8 *c1 = &poly->r1;

		GrVertex *firstVertex = &s_gpu.vertexBuffer[s_gpu.vertexIndex];
		LineSwapSourceVerts(&p0, &p1, &c0, &c1);
		MakeLineArray(firstVertex, p0, p1);
		MakeTexcoordLineZero(firstVertex, 0);
		MakeColourLine(firstVertex, shadeTexOn, c0, c1);

		TriangulateQuad();

		s_gpu.vertexIndex += 6;

		return 4;
	}
	case 0x8:
	{
		// TODO: LINE_G3
		return 7;
	}
	case 0xC:
	{
		// TODO: LINE_G4
		return 9;
	}
	}
	return 0;
}

internal int ProcessFlatPoly(P_TAG *polyTag)
{
	const bool shadeTexOn = (polyTag->code & 1) == 0;
	const bool semiTrans = (polyTag->code & 2);
	const int primSubType = polyTag->code & 0x0C;

	switch (primSubType)
	{
	case 0x0:
	{
		POLY_F3 *poly = (POLY_F3 *)polyTag;

		AddSplit(semiTrans, false, false);

		GrVertex *firstVertex = &s_gpu.vertexBuffer[s_gpu.vertexIndex];
		MakeVertexTriangle(firstVertex, &poly->x0, &poly->x1, &poly->x2);
		MakeTexcoordTriangleZero(firstVertex, 0);
		MakeColourTriangle(firstVertex, shadeTexOn, &poly->r0, &poly->r0, &poly->r0);

		NativeGpu_ApplyPsxPolyLimit(firstVertex, 1, polyTag);
		s_gpu.vertexIndex += 3;

		return 4;
	}
	case 0x4:
	{
		POLY_FT3 *poly = (POLY_FT3 *)polyTag;
		activeDrawEnv.tpage = poly->tpage;

		// It is an official hack from SCE devs to not use DR_TPAGE and instead use null polygon
		if (!IsNull(poly))
		{
			AddSplit(semiTrans, true, NativeGpu_TPageOverlapsActiveDrawPage(poly->tpage));

			GrVertex *firstVertex = &s_gpu.vertexBuffer[s_gpu.vertexIndex];
			MakeVertexTriangle(firstVertex, &poly->x0, &poly->x1, &poly->x2);
			MakeTexcoordTriangle(firstVertex, &poly->u0, &poly->u1, &poly->u2, poly->tpage, poly->clut,
			                     GET_TPAGE_DITHER(activeDrawEnv.tpage) || activeDrawEnv.dtd);
			MakeColourTriangle(firstVertex, shadeTexOn, &poly->r0, &poly->r0, &poly->r0);

			NativeGpu_ApplyPsxPolyLimit(firstVertex, 1, polyTag);
			s_gpu.vertexIndex += 3;
		}
		return 7;
	}
	case 0x8:
	{
		POLY_F4 *poly = (POLY_F4 *)polyTag;

		AddSplit(semiTrans, false, false);

		GrVertex *firstVertex = &s_gpu.vertexBuffer[s_gpu.vertexIndex];
		MakeVertexQuad(firstVertex, &poly->x0, &poly->x1, &poly->x3, &poly->x2);
		MakeTexcoordQuadZero(firstVertex, 0);
		MakeColourQuad(firstVertex, shadeTexOn, &poly->r0, &poly->r0, &poly->r0, &poly->r0);

		TriangulateQuad();
		NativeGpu_ApplyPsxPolyLimit(firstVertex, 2, polyTag);

		s_gpu.vertexIndex += 6;
		return 5;
	}
	case 0xC:
	{
		POLY_FT4 *poly = (POLY_FT4 *)polyTag;
		activeDrawEnv.tpage = poly->tpage;

		AddSplit(semiTrans, true, NativeGpu_TPageOverlapsActiveDrawPage(poly->tpage));

		GrVertex *firstVertex = &s_gpu.vertexBuffer[s_gpu.vertexIndex];
		MakeVertexQuad(firstVertex, &poly->x0, &poly->x1, &poly->x3, &poly->x2);
		MakeTexcoordQuad(firstVertex, &poly->u0, &poly->u1, &poly->u3, &poly->u2, poly->tpage, poly->clut,
		                 GET_TPAGE_DITHER(activeDrawEnv.tpage) || activeDrawEnv.dtd);
		MakeColourQuad(firstVertex, shadeTexOn, &poly->r0, &poly->r0, &poly->r0, &poly->r0);

		TriangulateQuad();
		NativeGpu_ApplyPsxPolyLimit(firstVertex, 2, polyTag);

		s_gpu.vertexIndex += 6;

		return 9;
	}
	}
	return 0;
}

internal int ProcessGouraudPoly(P_TAG *polyTag)
{
	const bool shadeTexOn = true;
	const bool semiTrans = (polyTag->code & 2);
	const int primSubType = polyTag->code & 0x0C;

	switch (primSubType)
	{
	case 0x0:
	{
		POLY_G3 *poly = (POLY_G3 *)polyTag;

		AddSplit(semiTrans, false, false);

		GrVertex *firstVertex = &s_gpu.vertexBuffer[s_gpu.vertexIndex];
		MakeVertexTriangle(firstVertex, &poly->x0, &poly->x1, &poly->x2);
		MakeTexcoordTriangleZero(firstVertex, 1);
		MakeColourTriangle(firstVertex, shadeTexOn, &poly->r0, &poly->r1, &poly->r2);

		NativeGpu_ApplyPsxPolyLimit(firstVertex, 1, polyTag);
		s_gpu.vertexIndex += 3;

		return 6;
	}
	case 0x4:
	{
		POLY_GT3 *poly = (POLY_GT3 *)polyTag;
		activeDrawEnv.tpage = poly->tpage;

		AddSplit(semiTrans, true, NativeGpu_TPageOverlapsActiveDrawPage(poly->tpage));

		GrVertex *firstVertex = &s_gpu.vertexBuffer[s_gpu.vertexIndex];
		MakeVertexTriangle(firstVertex, &poly->x0, &poly->x1, &poly->x2);
		MakeTexcoordTriangle(firstVertex, &poly->u0, &poly->u1, &poly->u2, poly->tpage, poly->clut, GET_TPAGE_DITHER(activeDrawEnv.tpage) || activeDrawEnv.dtd);
		MakeColourTriangle(firstVertex, shadeTexOn, &poly->r0, &poly->r1, &poly->r2);

		NativeGpu_ApplyPsxPolyLimit(firstVertex, 1, polyTag);
		s_gpu.vertexIndex += 3;

		return 9;
	}
	case 0x8:
	{
		POLY_G4 *poly = (POLY_G4 *)polyTag;

		AddSplit(semiTrans, false, false);

		GrVertex *firstVertex = &s_gpu.vertexBuffer[s_gpu.vertexIndex];
		MakeVertexQuad(firstVertex, &poly->x0, &poly->x1, &poly->x3, &poly->x2);
		MakeTexcoordQuadZero(firstVertex, 1);
		MakeColourQuad(firstVertex, shadeTexOn, &poly->r0, &poly->r1, &poly->r3, &poly->r2);

		TriangulateQuad();
		NativeGpu_ApplyPsxPolyLimit(firstVertex, 2, polyTag);

		s_gpu.vertexIndex += 6;

		return 8;
	}
	case 0xC:
	{
		POLY_GT4 *poly = (POLY_GT4 *)polyTag;
		activeDrawEnv.tpage = poly->tpage;

		AddSplit(semiTrans, true, NativeGpu_TPageOverlapsActiveDrawPage(poly->tpage));

		GrVertex *firstVertex = &s_gpu.vertexBuffer[s_gpu.vertexIndex];
		MakeVertexQuad(firstVertex, &poly->x0, &poly->x1, &poly->x3, &poly->x2);
		MakeTexcoordQuad(firstVertex, &poly->u0, &poly->u1, &poly->u3, &poly->u2, poly->tpage, poly->clut,
		                 GET_TPAGE_DITHER(activeDrawEnv.tpage) || activeDrawEnv.dtd);
		MakeColourQuad(firstVertex, shadeTexOn, &poly->r0, &poly->r1, &poly->r3, &poly->r2);

		TriangulateQuad();
		NativeGpu_ApplyPsxPolyLimit(firstVertex, 2, polyTag);

		s_gpu.vertexIndex += 6;

		return 12;
	}
	}
	return 0;
}

internal int ProcessTileAndSprt(P_TAG *polyTag)
{
	// NOTE: TILE does not support switching shadeTex on real PSX
	const bool shadeTexOn = (polyTag->code & 1) == 0;
	const bool semiTrans = (polyTag->code & 2);

	switch (polyTag->code & 0xFD)
	{
	case 0x60:
	{
		TILE *poly = (TILE *)polyTag;

		AddSplit(semiTrans, false, false);

		GrVertex *firstVertex = &s_gpu.vertexBuffer[s_gpu.vertexIndex];
		MakeVertexRect(firstVertex, &poly->x0, poly->w, poly->h);
		MakeTexcoordQuadZero(firstVertex, 0);
		MakeColourQuad(firstVertex, shadeTexOn, &poly->r0, &poly->r0, &poly->r0, &poly->r0);

		TriangulateQuad();

		s_gpu.vertexIndex += 6;

		return 3;
	}
	case 0x64:
	{
		SPRT *poly = (SPRT *)polyTag;

		AddSplit(semiTrans, true, NativeGpu_TPageOverlapsActiveDrawPage(activeDrawEnv.tpage));

		GrVertex *firstVertex = &s_gpu.vertexBuffer[s_gpu.vertexIndex];
		MakeVertexRect(firstVertex, &poly->x0, poly->w, poly->h);
		MakeTexcoordRect(firstVertex, &poly->u0, activeDrawEnv.tpage, poly->clut, poly->w, poly->h);
		MakeColourQuad(firstVertex, shadeTexOn, &poly->r0, &poly->r0, &poly->r0, &poly->r0);

		TriangulateQuad();

		s_gpu.vertexIndex += 6;

		return 4;
	}
	case 0x68:
	{
		TILE_1 *poly = (TILE_1 *)polyTag;

		AddSplit(semiTrans, false, false);

		GrVertex *firstVertex = &s_gpu.vertexBuffer[s_gpu.vertexIndex];
		MakeVertexRect(firstVertex, &poly->x0, 1, 1);
		MakeTexcoordQuadZero(firstVertex, 0);
		MakeColourQuad(firstVertex, true, &poly->r0, &poly->r0, &poly->r0, &poly->r0);

		TriangulateQuad();

		s_gpu.vertexIndex += 6;

		return 2;
	}
	case 0x70:
	{
		TILE_8 *poly = (TILE_8 *)polyTag;

		AddSplit(semiTrans, false, false);

		GrVertex *firstVertex = &s_gpu.vertexBuffer[s_gpu.vertexIndex];
		MakeVertexRect(firstVertex, &poly->x0, 8, 8);
		MakeTexcoordQuadZero(firstVertex, 0);
		MakeColourQuad(firstVertex, true, &poly->r0, &poly->r0, &poly->r0, &poly->r0);

		TriangulateQuad();

		s_gpu.vertexIndex += 6;

		return 2;
	}
	case 0x74:
	{
		SPRT_8 *poly = (SPRT_8 *)polyTag;

		AddSplit(semiTrans, true, NativeGpu_TPageOverlapsActiveDrawPage(activeDrawEnv.tpage));

		GrVertex *firstVertex = &s_gpu.vertexBuffer[s_gpu.vertexIndex];
		MakeVertexRect(firstVertex, &poly->x0, 8, 8);
		MakeTexcoordRect(firstVertex, &poly->u0, activeDrawEnv.tpage, poly->clut, 8, 8);
		MakeColourQuad(firstVertex, shadeTexOn, &poly->r0, &poly->r0, &poly->r0, &poly->r0);

		TriangulateQuad();

		s_gpu.vertexIndex += 6;

		return 3;
	}
	case 0x78:
	{
		TILE_16 *poly = (TILE_16 *)polyTag;

		AddSplit(semiTrans, false, false);

		GrVertex *firstVertex = &s_gpu.vertexBuffer[s_gpu.vertexIndex];
		MakeVertexRect(firstVertex, &poly->x0, 16, 16);
		MakeTexcoordQuadZero(firstVertex, 0);
		MakeColourQuad(firstVertex, true, &poly->r0, &poly->r0, &poly->r0, &poly->r0);

		TriangulateQuad();

		s_gpu.vertexIndex += 6;

		return 2;
	}
	case 0x7C:
	{
		SPRT_16 *poly = (SPRT_16 *)polyTag;

		AddSplit(semiTrans, true, NativeGpu_TPageOverlapsActiveDrawPage(activeDrawEnv.tpage));

		GrVertex *firstVertex = &s_gpu.vertexBuffer[s_gpu.vertexIndex];
		MakeVertexRect(firstVertex, &poly->x0, 16, 16);
		MakeTexcoordRect(firstVertex, &poly->u0, activeDrawEnv.tpage, poly->clut, 16, 16);
		MakeColourQuad(firstVertex, shadeTexOn, &poly->r0, &poly->r0, &poly->r0, &poly->r0);

		TriangulateQuad();

		s_gpu.vertexIndex += 6;

		return 3;
	}
	}
	return 0;
}

internal int ProcessDrawEnv(P_TAG *polyTag)
{
	const u32 *codePtr = (u32 *)&polyTag->pad0;
	int processedLongs = 0;
	bool fullDrawEnvPacket = false;
	for (int i = 0; i < getlen(polyTag); ++i)
	{
		const u32 code = CTR_ReadU32LE(&codePtr[i]);
		const int primType = code >> 24 & 0xF0;
		const int primSubType = code >> 24 & 0x0F;

		// NOTE(aalhendi): CTR can pack draw-env commands, tagless geometry,
		// and more draw-env commands into one OT entry. Stop at the first
		// non-E command so ParseTaglessPrimitive owns the geometry payload.
		if (primType != 0xE0)
		{
			return processedLongs;
		}

		switch (primSubType)
		{
		case 0x1:
		{
			// DR_TPAGE
			activeDrawEnv.tpage = (code & 0x1FF);
			activeDrawEnv.dtd = (code >> 9) & 1;
			// NOTE(aalhendi): Standalone DR_TPAGE packets use the same E1 word
			// for blend changes; only full DRAWENV packets retarget native
			// on-screen/offscreen rendering.
			if (fullDrawEnvPacket)
			{
				activeDrawEnv.dfe = (code >> 10) & 1;
			}
			break;
		}
		case 0x2:
		{
			// DR_TWIN
			activeDrawEnv.tw.w = (code & 0x1F);
			activeDrawEnv.tw.h = ((code >> 5) & 0x1F);
			activeDrawEnv.tw.x = ((code >> 10) & 0x1F);
			activeDrawEnv.tw.y = ((code >> 15) & 0x1F);
			break;
		}
		case 0x3:
		{
			// DR_AREA
			activeDrawEnv.clip.x = code & 1023;
			activeDrawEnv.clip.y = (code >> 10) & 1023;
			fullDrawEnvPacket = true;
			break;
		}
		case 0x4:
		{
			// DR_AREA (second part)
			activeDrawEnv.clip.w = code & 1023;
			activeDrawEnv.clip.h = (code >> 10) & 1023;

			activeDrawEnv.clip.w = activeDrawEnv.clip.w - activeDrawEnv.clip.x + 1;
			activeDrawEnv.clip.h = activeDrawEnv.clip.h - activeDrawEnv.clip.y + 1;
			fullDrawEnvPacket = true;
			break;
		}
		case 0x5:
		{
			// DR_OFFSET
#ifdef _XBOX
            s_nativeUIPass = (code & 0x00800000u) ? 1 : (code & 0x00400000u) ? 2 : 0;
#endif
			activeDrawEnv.ofs[0] = NativeGpu_SignExtend11(code);
			activeDrawEnv.ofs[1] = NativeGpu_SignExtend11(code >> 11);
			fullDrawEnvPacket = true;
			break;
		}
		case 0x6:
		{
			SetPSXMaskState(code);
			break;
		}
		case 0:
			// NOTE(aalhendi): ctr-native local divergence for CTR OTs. A zero
			// word can be terminal draw-env padding, or the tag word for the
			// next primitive packed into the same OT entry.
			// return processedLongs;
			if (i + 1 != getlen(polyTag))
			{
				return processedLongs;
			}
			break;
		}
		++processedLongs;
	}

	return processedLongs;
}

internal void ProcessDrawEnvCommand(u32 code)
{
	const int primSubType = code >> 24 & 0x0F;

	switch (primSubType)
	{
	case 0x1:
		activeDrawEnv.tpage = (code & 0x1FF);
		activeDrawEnv.dtd = (code >> 9) & 1;
		break;
	case 0x2:
		activeDrawEnv.tw.w = (code & 0x1F);
		activeDrawEnv.tw.h = ((code >> 5) & 0x1F);
		activeDrawEnv.tw.x = ((code >> 10) & 0x1F);
		activeDrawEnv.tw.y = ((code >> 15) & 0x1F);
		break;
	case 0x3:
		activeDrawEnv.clip.x = code & 1023;
		activeDrawEnv.clip.y = (code >> 10) & 1023;
		break;
	case 0x4:
		activeDrawEnv.clip.w = code & 1023;
		activeDrawEnv.clip.h = (code >> 10) & 1023;
		activeDrawEnv.clip.w = activeDrawEnv.clip.w - activeDrawEnv.clip.x + 1;
		activeDrawEnv.clip.h = activeDrawEnv.clip.h - activeDrawEnv.clip.y + 1;
		break;
	case 0x5:
#ifdef _XBOX
        s_nativeUIPass = (code & 0x00800000u) ? 1 : (code & 0x00400000u) ? 2 : 0;
#endif
		activeDrawEnv.ofs[0] = NativeGpu_SignExtend11(code);
		activeDrawEnv.ofs[1] = NativeGpu_SignExtend11(code >> 11);
		break;
	case 0x6:
		SetPSXMaskState(code);
		break;
	}
}

internal int ProcessPsyXPrims(P_TAG *polyTag)
{
	const int primSubType = polyTag->code & 0x0F;

	switch (primSubType)
	{
	case 0x01:
	{
		DR_PSYX_TEX *psytex = (DR_PSYX_TEX *)polyTag;
		s_gpu.overrideTexture = psytex->code[0] & 0xFFFFFF;
		s_gpu.overrideTextureWidth = psytex->code[1] & 0xFFF;
		s_gpu.overrideTextureHeight = psytex->code[1] >> 16 & 0xFFF;
		return 2;
	}
	case 0x02:
	{
		// [A] Psy-X custom debug marker packet
		DR_PSYX_DBGMARKER *psydbg = (DR_PSYX_DBGMARKER *)polyTag;
		s_gpu.currentSplitDebugText = psydbg->text;
		return 2;
	}
	}

	return 0;
}

// Processes primitive
// returns processed primitive primLength in longs
#ifdef CTR_BEHOST
void Behost_NotePacket(const void *packet);
#endif
int ParsePrimitive(P_TAG *polyTag)
{
	const int primType = polyTag->code & 0xF0;
#ifdef CTR_BEHOST
	Behost_NotePacket(polyTag); /* tools/behost: packet log of dumped frames */
#endif

	/* A batch can outgrow the split and vertex buffers: CTR Unlimited draws every
	 * split-screen view at 1P detail (Crow Forest 4P measured 10,364 splits and
	 * 56,835 vertices in one batch; retail 4P 273 and 4,938). Draw what is queued
	 * first, in OT order as DR_MOVE does, rather than drop state changes or write
	 * past the vertex buffer. 64 vertices covers any one primitive. */
	if ((s_gpu.splitIndex + 2 >= MAX_DRAW_SPLITS) || (s_gpu.vertexIndex + 64 > (int)MAX_VERTEX_BUFFER_SIZE))
	{
		DrawAllSplits();
	}

	int primLength = 0;
	bool handledZeroLength = false;

	switch (primType)
	{
	case 0x00:
	{
		const int primSubType = polyTag->code & 0x0F;
		const u32 *codePtr = (u32 *)&polyTag->pad0;
		// NOTE(aalhendi): ctr-native local divergence. CTR RenderWeather can
		// emit a retail length-2 zero packet when weather is enabled but the
		// level has no fill-mode payload. The PSX consumes it by tag length;
		// the native parser must advance past it too.
		if (getlen(polyTag) == 2 && codePtr[0] == 0 && codePtr[1] == 0)
		{
			primLength = 2;
		}
		else if (getlen(polyTag) == 0 && *(u32 *)polyTag == 0)
		{
			// CTR ghost transparency packets include raw GPU NOP words between
			// draw-mode changes and triangle commands. They consume exactly one
			// command word; ParsePrimitivesLinkedList adds P_LEN to the return.
			handledZeroLength = true;
		}
		else if (primSubType == 0x0)
		{
			primLength = 3;
		}
		else if (primSubType == 0x1)
		{
			DR_MOVE *drmove = (DR_MOVE *)polyTag;
			const u32 rectPos = drmove->code[2];
			const u32 rectSize = drmove->code[4];

			const int y = drmove->code[3] >> 0x10 & 0xFFFF;
			const int x = drmove->code[3] & 0xFFFF;

			RECT16 rect;
			rect.x = (s16)(rectPos & 0xffff);
			rect.y = (s16)(rectPos >> 16);
			rect.w = (s16)(rectSize & 0xffff);
			rect.h = (s16)(rectSize >> 16);

			if (NativeGpu_HasPendingSplits())
			{
				DrawAllSplits();
			}
			Platform_Log("[trace] DR_MOVE rect=%d,%d %dx%d dest=%d,%d\n", (int)rect.x, (int)rect.y, (int)rect.w, (int)rect.h, x, y);
			MoveImage(&rect, x, y);
			primLength = 5;
		}
		else if (primSubType == 0x2)
		{
			// NOTE(aalhendi): ctr-native local divergence. CTR emits retail
			// FILL packets in OTs; the old PsyCross parser did not consume them, which caused
			// zero-length primitive spam.
			TILE *fill = (TILE *)polyTag;
			RECT16 rect;

			rect.x = fill->x0;
			rect.y = fill->y0;
			rect.w = fill->w;
			rect.h = fill->h;

			if (NativeGpu_HasPendingSplits())
			{
				DrawAllSplits();
			}
			ClearImage(&rect, fill->r0, fill->g0, fill->b0);
			primLength = 3;
		}
		break;
	}
	case 0x20:
		// Flat polygons
		primLength = ProcessFlatPoly(polyTag);
		break;
	case 0x30:
		// Gouraud shaded polygons
		primLength = ProcessGouraudPoly(polyTag);
		break;
	case 0x40:
		// Flat (single colour) Lines
		primLength = ProcessFlatLines(polyTag);
		break;
	case 0x50:
		// Gouraud lines
		primLength = ProcessGouraudLines(polyTag);
		break;
	case 0x60:
	case 0x70:
		// TILE and SPRT
		primLength = ProcessTileAndSprt(polyTag);
		break;
	case 0xA0:
		// DR_LOAD
		{
			DR_LOAD *drload = (DR_LOAD *)polyTag;
			const u32 rectPos = drload->code[1];
			const u32 rectSize = drload->code[2];

			RECT16 rect;
			rect.x = (s16)(rectPos & 0xffff);
			rect.y = (s16)(rectPos >> 16);
			rect.w = (s16)(rectSize & 0xffff);
			rect.h = (s16)(rectSize >> 16);

			LoadImage(&rect, (uint32_t *)drload->p);

			// TODO(aalhendi): Audit whether CTR ever appends additional GPU
			// commands after a DR_LOAD payload in the same packet.
		}
		primLength = getlen(polyTag);
		break;
	case 0xB0:
		// [A] Psy-X custom primitives
		primLength = ProcessPsyXPrims(polyTag);
		break;
	case 0xE0:
		// Draw Env setup
		primLength = ProcessDrawEnv(polyTag);
		break;
		// default:
		//	NATIVE_GPU_ERROR("got %0x primitive\n", primType);
	}

	if (primLength == 0 && !handledZeroLength)
	{
		NATIVE_GPU_ERROR_AT(1, "Unhandled zero length %0x primitive\n", primType);
	}

	return primLength;
}

int ParseTaglessPrimitive(u32 *command)
{
	const u32 code = CTR_ReadU32LE(command);
	const int primType = (code >> 24) & 0xF0;

	if (code == 0)
	{
		return 1;
	}

	if (primType == 0xE0)
	{
		ProcessDrawEnvCommand(code);
		return 1;
	}

	P_TAG *polyTag = (P_TAG *)(command - P_LEN);
	int primLength = ParsePrimitive(polyTag);

	if (primLength == 0)
	{
		NATIVE_GPU_ERROR_AT(2, "Unhandled tagless primitive %08x\n", code);
		return 1;
	}

	return primLength;
}
