/* Item boxes on CTR Unlimited's seven custom tracks (the arena slots outside
 * battle mode). Their LEVs place no instances and carry no crate model, so the
 * port lays them out the way retail tracks do: a row of three or four boxes
 * across one or two wide stretches of the lap, and a single box on a narrow
 * stretch where the track has one (Crash Cove: four rows of four, two
 * singles). The box is retail's own: the crate_question model, its hitbox and
 * its texels come from a retail LEV and VRAM file read at load (Skull Rock's
 * arena, the smallest; Crash Cove if that has none). Its texels go to VRAM no
 * texture of the custom track uses (every custom track's VRAM file fills the
 * level area, but its icons reference 15-55% of it), and the copied model's
 * texture layouts are moved there. Retail sets its boxes on the ground (InstDef
 * y within 16 units of the ground below, behost) with the hitbox 48 above.
 * [gameplay] custom_track_item_boxes = 0 leaves the tracks as the mod has them. */

#include <stdlib.h>
#include <string.h>
#include <stdio.h>

enum
{
	CTRU_CRATE_MAX = 12,
	CTRU_CRATE_LAYOUTS = 96,
	CTRU_CRATE_REGIONS = 8,
	CTRU_CRATE_SPACING = 420,     /* Crash Cove's rows: 416-429 apart */
	CTRU_CRATE_SPACING_MIN = 300, /* a row squeezed onto a narrower road */
	CTRU_CRATE_ROW4_HALF = 1000,  /* half the road's width for four in a row */
	CTRU_CRATE_ROW3_HALF = 780,
	CTRU_CRATE_ROW_HALF_MIN = 600,
	CTRU_CRATE_NARROW_HALF = 560, /* a single box's stretch is narrower than this */
	CTRU_CRATE_GROUND_STEP = 160, /* a row's ground may differ this much from its middle */
	CTRU_CRATE_CLEAR = 3,         /* spline points each side that must be on the ground */
};

int g_ctruCustomTrackItemBoxes = 1;

/* the source: a relocated retail LEV kept for the model, and its box's texels */
static int s_crateState; /* 0 not read, 1 ready, -1 none */
static void *s_crateLevBuf;
static u32 s_crateLevSize;
static struct Model *s_crateModel;
static struct InstDef s_crateDef;
static struct BSP s_crateBox;
static SVec3 s_crateBoxOffset, s_crateBoxMin, s_crateBoxMax; /* hitbox centre from the InstDef; box from the centre */

struct CtruCrateRegion
{
	u16 pageBits; /* tpage bits 0-4 and 7-8 of the layouts sharing it */
	u16 clut;
	u8 umin, umax, vmin, vmax;
	s16 srcX, srcY, w, h, clutW; /* VRAM units */
	u16 *texels, *clutTexels;
	s16 dstX, dstY, dstClutX, dstClutY;
};
static struct CtruCrateRegion s_crateRegion[CTRU_CRATE_REGIONS];
static int s_crateRegions;
static struct TextureLayout *s_crateLayout[CTRU_CRATE_LAYOUTS];
static struct TextureLayout s_crateLayoutOrig[CTRU_CRATE_LAYOUTS];
static u8 s_crateLayoutRegion[CTRU_CRATE_LAYOUTS];
static int s_crateLayouts;

/* this level's boxes */
static const struct Level *s_crateLevel;
static struct InstDef *s_crateDefs;
static int s_crateCount;
static struct BSP *s_crateBoxes;
static struct BSP *s_crateLeafArrays[64];
static int s_crateLeafArrayCount;
static struct Instance *s_crateVis[CTRU_CRATE_MAX + 1];
struct Instance **g_ctruCrateVis; /* drawn with each camera's PVS list (RenderBucket) */

static int CtruCrates_Custom(const struct GameTracker *gGT)
{
	return g_ctrUnlimited && g_ctruCustomTrackItemBoxes && ((u32)(gGT->levelID - NITRO_COURT) < 7) &&
	       ((gGT->gameMode1 & (BATTLE_MODE | TIME_TRIAL | ADVENTURE_MODE)) == 0);
}

/* A BIGFILE entry read the way the level loader reads one (cooked as it is),
 * into host memory; the load queue's slot is left as it was. */
static void *CtruCrates_ReadEntry(int entry, u32 *size)
{
	struct BigHeader *big = sdata->ptrBigfile1;
	struct LoadQueueSlot saved = data.currSlot;
	void (*savedCallback)(struct LoadQueueSlot *) = sdata->callbackCdReadSuccess;
	void *buf, *read;
	u32 bytes;

	if ((big == NULL) || (entry < 0) || (entry >= big->numEntry))
		return NULL;
	bytes = (u32)(BIG_GETENTRY(big))[entry].size;
	buf = malloc((bytes + 0x7ff) & ~0x7ffu);
	if (buf == NULL)
		return NULL;
	read = LOAD_ReadFile_ex(big, LT_GETADDR, entry, buf, size, NULL);
	data.currSlot = saved;
	sdata->callbackCdReadSuccess = savedCallback;
	if (read == NULL)
	{
		free(buf);
		return NULL;
	}
	return buf;
}

static int CtruCrates_PageX(u16 tpage) { return (tpage & 0xf) * 64; }
static int CtruCrates_PageY(u16 tpage) { return ((tpage >> 4) & 1) * 256; }
static int CtruCrates_TexelsPerUnit(u16 tpage)
{
	int depth = (tpage >> 7) & 3;
	return depth == 0 ? 4 : depth == 1 ? 2 : 1;
}

/* Copies a VRAM rectangle out of a level VRAM file (one TIM or a 0x20 pack). */
static u16 *CtruCrates_CopyRect(const int *vramBuf, int x, int y, int w, int h)
{
	const struct VramHeader *vh;
	const int *p = vramBuf;
	int size;
	u16 *out;

	if (vramBuf[0] != 0x20)
	{
		vh = (const struct VramHeader *)vramBuf;
		size = 0;
		goto test;
	}
	p++;
	size = p[0];
	while (size != 0)
	{
		vh = (const struct VramHeader *)&p[1];
	test:
		if ((x >= vh->rect.x) && (y >= vh->rect.y) && (x + w <= vh->rect.x + vh->rect.w) && (y + h <= vh->rect.y + vh->rect.h))
		{
			const u16 *pix = (const u16 *)VRAMHEADER_GETPIXLES(vh);
			out = (u16 *)malloc(sizeof(u16) * (size_t)(w * h));
			if (out == NULL)
				return NULL;
			for (int r = 0; r < h; r++)
				memcpy(&out[r * w], &pix[(y + r - vh->rect.y) * vh->rect.w + (x - vh->rect.x)], sizeof(u16) * (size_t)w);
			return out;
		}
		if (vramBuf[0] != 0x20)
			return NULL;
		p = (const int *)((const u8 *)vh + (size & ~3));
		size = p[0];
	}
	return NULL;
}

static int CtruCrates_InLev(const void *p)
{
	return ((const u8 *)p >= (const u8 *)s_crateLevBuf) && ((const u8 *)p < (const u8 *)s_crateLevBuf + s_crateLevSize);
}

/* Reads the box from one retail level: its model, hitbox and texels. */
static int CtruCrates_ReadSource(int levelID)
{
	u32 size = 0, vramSize = 0;
	int mapOffset, *vram;
	struct Level *src;
	struct mesh_info *mesh;

	s_crateLevBuf = CtruCrates_ReadEntry(levelID * LOAD_TRACK_FILES_PER_LOD_GROUP + LVI_LEV, &size);
	if (s_crateLevBuf == NULL)
		return 0;
	mapOffset = *(int *)s_crateLevBuf;
	if ((mapOffset < 0) || ((u32)mapOffset + 8 > size))
		goto fail;
	{
		char *origin = (char *)s_crateLevBuf + 4;
		struct DramPointerMap *dpm = (struct DramPointerMap *)&origin[mapOffset];
		LOAD_RunPtrMap(origin, DRAM_GETOFFSETS(dpm), dpm->numBytes >> 2);
		src = (struct Level *)origin;
		s_crateLevSize = size;
	}

	s_crateModel = NULL;
	for (u32 i = 0; (i < src->numModels) && (src->ptrModelsPtrArray != NULL); i++)
		if ((src->ptrModelsPtrArray[i] != NULL) && (src->ptrModelsPtrArray[i]->id == PU_RANDOM_CRATE))
			s_crateModel = src->ptrModelsPtrArray[i];
	mesh = src->ptr_mesh_info;
	if ((s_crateModel == NULL) || (mesh == NULL) || (mesh->bspRoot == NULL))
		goto fail;

	/* the hitbox a box of this level carries, and its InstDef */
	s_crateBox.flag = 0;
	for (int i = 0; (i < mesh->numBspNodes) && (s_crateBox.flag == 0); i++)
	{
		const struct BSP *leaf = &mesh->bspRoot[i];
		if (((leaf->flag & BSP_NODE_FLAG_LEAF) == 0) || (leaf->data.leaf.bspHitboxArray == NULL))
			continue;
		for (const struct BSP *h = leaf->data.leaf.bspHitboxArray; h->flag != 0; h++)
		{
			const struct InstDef *def = h->data.hitbox.instDef;
			if ((def != NULL) && CtruCrates_InLev(def) && (def->modelID == PU_RANDOM_CRATE))
			{
				s_crateBox = *h;
				s_crateDef = *def;
				s_crateBoxOffset = (SVec3){.x = (s16)(h->data.hitbox.center.x - def->pos.x), .y = (s16)(h->data.hitbox.center.y - def->pos.y),
				                           .z = (s16)(h->data.hitbox.center.z - def->pos.z)};
				s_crateBoxMin = (SVec3){.x = (s16)(h->box.min.x - h->data.hitbox.center.x), .y = (s16)(h->box.min.y - h->data.hitbox.center.y),
				                        .z = (s16)(h->box.min.z - h->data.hitbox.center.z)};
				s_crateBoxMax = (SVec3){.x = (s16)(h->box.max.x - h->data.hitbox.center.x), .y = (s16)(h->box.max.y - h->data.hitbox.center.y),
				                        .z = (s16)(h->box.max.z - h->data.hitbox.center.z)};
				break;
			}
		}
	}
	if (s_crateBox.flag == 0)
		goto fail;

	/* its texture layouts, grouped by page and palette */
	s_crateLayouts = s_crateRegions = 0;
	for (int hIndex = 0; hIndex < s_crateModel->numHeaders; hIndex++)
	{
		struct TextureLayout **tl = s_crateModel->headers[hIndex].ptrTexLayout;
		for (int n = 0; (tl != NULL) && CtruCrates_InLev(&tl[n]) && (n < 64); n++)
		{
			struct TextureLayout *t = tl[n];
			u16 tpage, clut;
			int r, dup = 0;
			if ((t == NULL) || !CtruCrates_InLev(t) || (((u32)(uintptr_t)t & 3) != 0))
				break;
			for (int k = 0; k < s_crateLayouts; k++)
				dup |= (s_crateLayout[k] == t);
			if (dup)
				continue;
			if (s_crateLayouts == CTRU_CRATE_LAYOUTS)
				goto fail;
			tpage = CTR_ReadU16LE(&t->tpage);
			clut = CTR_ReadU16LE(&t->clut);
			for (r = 0; r < s_crateRegions; r++)
				if ((s_crateRegion[r].pageBits == (tpage & 0x19f)) && (s_crateRegion[r].clut == clut))
					break;
			if (r == s_crateRegions)
			{
				if (r == CTRU_CRATE_REGIONS)
					goto fail;
				s_crateRegions++;
				memset(&s_crateRegion[r], 0, sizeof(s_crateRegion[r]));
				s_crateRegion[r].pageBits = tpage & 0x19f;
				s_crateRegion[r].clut = clut;
				s_crateRegion[r].umin = s_crateRegion[r].vmin = 0xff;
			}
			{
				u8 us[4] = {t->u0, t->u1, t->u2, t->u3}, vs[4] = {t->v0, t->v1, t->v2, t->v3};
				for (int c = 0; c < 4; c++)
				{
					struct CtruCrateRegion *g = &s_crateRegion[r];
					g->umin = us[c] < g->umin ? us[c] : g->umin;
					g->umax = us[c] > g->umax ? us[c] : g->umax;
					g->vmin = vs[c] < g->vmin ? vs[c] : g->vmin;
					g->vmax = vs[c] > g->vmax ? vs[c] : g->vmax;
				}
			}
			s_crateLayout[s_crateLayouts] = t;
			s_crateLayoutOrig[s_crateLayouts] = *t;
			s_crateLayoutRegion[s_crateLayouts] = (u8)r;
			s_crateLayouts++;
		}
	}
	if (s_crateLayouts == 0)
		goto fail;

	/* their texels and palettes, from the level's VRAM file (even widths and
	 * places keep the file's 32-bit words whole) */
	vram = (int *)CtruCrates_ReadEntry(levelID * LOAD_TRACK_FILES_PER_LOD_GROUP + LVI_VRAM, &vramSize);
	if (vram == NULL)
		goto fail;
	for (int r = 0; r < s_crateRegions; r++)
	{
		struct CtruCrateRegion *g = &s_crateRegion[r];
		int k = CtruCrates_TexelsPerUnit(g->pageBits);
		int x0 = CtruCrates_PageX(g->pageBits) + g->umin / k, x1 = CtruCrates_PageX(g->pageBits) + g->umax / k;
		g->srcX = (s16)(x0 & ~1);
		g->w = (s16)(((x1 + 1 - g->srcX) + 1) & ~1);
		g->srcY = (s16)(CtruCrates_PageY(g->pageBits) + g->vmin);
		g->h = (s16)(g->vmax - g->vmin + 1);
		g->clutW = (s16)(((g->pageBits >> 7) & 3) == 0 ? 16 : ((g->pageBits >> 7) & 3) == 1 ? 256 : 0);
		g->texels = CtruCrates_CopyRect(vram, g->srcX, g->srcY, g->w, g->h);
		g->clutTexels = g->clutW ? CtruCrates_CopyRect(vram, (g->clut & 0x3f) * 16, (g->clut >> 6) & 0x1ff, g->clutW, 1) : NULL;
		if ((g->texels == NULL) || (g->clutW && (g->clutTexels == NULL)))
		{
			free(vram);
			goto fail;
		}
	}
	free(vram);
	Platform_Log("[ctru] item boxes: retail model from level %d (%d texture layouts in %d texture regions)\n", levelID, s_crateLayouts, s_crateRegions);
	return 1;

fail:
	for (int r = 0; r < s_crateRegions; r++)
	{
		free(s_crateRegion[r].texels);
		free(s_crateRegion[r].clutTexels);
		s_crateRegion[r].texels = s_crateRegion[r].clutTexels = NULL;
	}
	s_crateRegions = s_crateLayouts = 0;
	free(s_crateLevBuf);
	s_crateLevBuf = NULL;
	s_crateModel = NULL;
	return 0;
}

/* --- the custom track's VRAM use: one bit per 16-bit unit of x 512-1023 --- */
static u8 s_crateUsed[512][64];

static void CtruCrates_Mark(int x, int y, int w, int h)
{
	for (int yy = (y < 0 ? 0 : y); (yy < y + h) && (yy < 512); yy++)
		for (int xx = (x < 512 ? 512 : x); (xx < x + w) && (xx < 1024); xx++)
			s_crateUsed[yy][(xx - 512) >> 3] |= (u8)(1 << ((xx - 512) & 7));
}

static int CtruCrates_Free(int x, int y, int w, int h)
{
	if ((x < 512) || (x + w > 1024) || (y < 0) || (y + h > 512) || ((x + w > 896) && (y < 256)))
		return 0;
	for (int yy = y; yy < y + h; yy++)
		for (int xx = x; xx < x + w; xx++)
			if (s_crateUsed[yy][(xx - 512) >> 3] & (1 << ((xx - 512) & 7)))
				return 0;
	return 1;
}

static void CtruCrates_MarkLayout(const struct TextureLayout *t)
{
	u16 tpage, clut;
	int k, umin, umax, vmin, vmax, depth;
	if (t == NULL)
		return;
	tpage = CTR_ReadU16LE(&t->tpage);
	clut = CTR_ReadU16LE(&t->clut);
	k = CtruCrates_TexelsPerUnit(tpage);
	depth = (tpage >> 7) & 3;
	umin = umax = t->u0;
	vmin = vmax = t->v0;
	{
		u8 us[3] = {t->u1, t->u2, t->u3}, vs[3] = {t->v1, t->v2, t->v3};
		for (int c = 0; c < 3; c++)
		{
			umin = us[c] < umin ? us[c] : umin;
			umax = us[c] > umax ? us[c] : umax;
			vmin = vs[c] < vmin ? vs[c] : vmin;
			vmax = vs[c] > vmax ? vs[c] : vmax;
		}
	}
	CtruCrates_Mark(CtruCrates_PageX(tpage) + umin / k, CtruCrates_PageY(tpage) + vmin, umax / k - umin / k + 1, vmax - vmin + 1);
	if (depth < 2)
		CtruCrates_Mark((clut & 0x3f) * 16, (clut >> 6) & 0x1ff, depth == 0 ? 16 : 256, 1);
}

static void CtruCrates_MarkGroup(const void *p)
{
	/* an IconGroup4 (far, middle, near, mosaic); animated ones (bit 0) come from the AnimTex list */
	if ((p == NULL) || (((u32)(uintptr_t)p & 1) != 0))
		return;
	for (int k = 0; k < 4; k++)
		CtruCrates_MarkLayout((const struct TextureLayout *)p + k);
}

static void CtruCrates_MarkLevel(const struct Level *lev)
{
	const struct mesh_info *mesh = lev->ptr_mesh_info;
	memset(s_crateUsed, 0, sizeof(s_crateUsed));
	for (int q = 0; q < mesh->numQuadBlock; q++)
	{
		const struct QuadBlock *b = &mesh->ptrQuadBlockArray[q];
		for (int m = 0; m < 4; m++)
			CtruCrates_MarkGroup(b->ptr_texture_mid[m]);
		CtruCrates_MarkGroup(b->ptr_texture_low);
	}
	if (lev->ptr_anim_tex != NULL)
	{
		/* the walk CTR_CycleTex_LEV makes */
		const struct AnimTex *first = lev->ptr_anim_tex, *cur = first;
		for (int guard = 0; (*(const u32 *)cur != (u32)(uintptr_t)first) && (guard < 4096); guard++)
		{
			struct IconGroup4 **frames = ANIMTEX_GETARRAY(cur);
			for (int f = 0; f < cur->numFrames; f++)
				CtruCrates_MarkGroup(frames[f]);
			cur = (const struct AnimTex *)&frames[cur->numFrames];
		}
	}
	if (lev->levTexLookup != NULL)
	{
		const struct LevTexLookup *ltl = lev->levTexLookup;
		for (int i = 0; i < ltl->numIcon; i++)
			CtruCrates_MarkLayout(&ltl->firstIcon[i].texLayout);
		for (int g = 0; g < ltl->numIconGroup; g++)
		{
			struct IconGroup *group = ltl->firstIconGroupPtr[g];
			struct Icon **icons = ICONGROUP_GETICONS(group);
			for (int i = 0; i < group->numIcons; i++)
				if (icons[i] != NULL)
					CtruCrates_MarkLayout(&icons[i]->texLayout);
		}
	}
	for (u32 i = 0; (i < lev->numModels) && (lev->ptrModelsPtrArray != NULL); i++)
	{
		const struct Model *m = lev->ptrModelsPtrArray[i];
		for (int h = 0; (m != NULL) && (h < m->numHeaders); h++)
		{
			struct TextureLayout **tl = m->headers[h].ptrTexLayout;
			for (int n = 0; (tl != NULL) && (n < 64) && (tl[n] != NULL) && (((u32)(uintptr_t)tl[n] & 3) == 0); n++)
				CtruCrates_MarkLayout(tl[n]);
		}
	}
}

/* Places the box's texels and palettes where this track's textures aren't,
 * and moves the copied model's texture layouts there. */
static int CtruCrates_PlaceTexels(const struct Level *lev)
{
	CtruCrates_MarkLevel(lev);
	for (int r = 0; r < s_crateRegions; r++)
	{
		struct CtruCrateRegion *g = &s_crateRegion[r];
		int found = 0;
		for (int y = 0; (y + g->h <= 512) && !found; y++)
		{
			if ((y >> 8) != ((y + g->h - 1) >> 8))
				continue;
			for (int x = 512; (x + g->w <= 1024) && !found; x += 2)
			{
				if (((x - 512) >> 6) != ((x + g->w - 1 - 512) >> 6))
					continue;
				if (CtruCrates_Free(x, y, g->w, g->h))
				{
					g->dstX = (s16)x;
					g->dstY = (s16)y;
					CtruCrates_Mark(x, y, g->w, g->h);
					found = 1;
				}
			}
		}
		for (int y = 0; (y < 512) && g->clutW && (found == 1); y++)
			for (int x = 512; (x + g->clutW <= 1024) && (found == 1); x += 16)
				if (CtruCrates_Free(x, y, g->clutW, 1))
				{
					g->dstClutX = (s16)x;
					g->dstClutY = (s16)y;
					CtruCrates_Mark(x, y, g->clutW, 1);
					found = 2;
				}
		if (found != (g->clutW ? 2 : 1))
		{
			Platform_Log("[ctru] item boxes: no free VRAM for texture region %d (%dx%d)\n", r, g->w, g->h);
			return 0;
		}
	}
	for (int r = 0; r < s_crateRegions; r++)
	{
		struct CtruCrateRegion *g = &s_crateRegion[r];
		RECT rect = {.x = g->dstX, .y = g->dstY, .w = g->w, .h = g->h};
		LoadImage(&rect, g->texels);
		if (g->clutW)
		{
			RECT clutRect = {.x = g->dstClutX, .y = g->dstClutY, .w = g->clutW, .h = 1};
			LoadImage(&clutRect, g->clutTexels);
		}
	}
	for (int i = 0; i < s_crateLayouts; i++)
	{
		const struct CtruCrateRegion *g = &s_crateRegion[s_crateLayoutRegion[i]];
		const struct TextureLayout *o = &s_crateLayoutOrig[i];
		struct TextureLayout *t = s_crateLayout[i];
		u16 tpage = CTR_ReadU16LE(&o->tpage);
		int k = CtruCrates_TexelsPerUnit(tpage);
		int du = (g->dstX - ((g->dstX - 512) & ~63) - 512 - (g->srcX - CtruCrates_PageX(tpage))) * k;
		int dv = (g->dstY & 255) - (g->srcY - CtruCrates_PageY(tpage));
		*t = *o;
		t->u0 = (u8)(o->u0 + du);
		t->u1 = (u8)(o->u1 + du);
		t->u2 = (u8)(o->u2 + du);
		t->u3 = (u8)(o->u3 + du);
		t->v0 = (u8)(o->v0 + dv);
		t->v1 = (u8)(o->v1 + dv);
		t->v2 = (u8)(o->v2 + dv);
		t->v3 = (u8)(o->v3 + dv);
		CTR_WriteU16LE(&t->tpage, (u16)((tpage & ~0x1f) | (((g->dstX - 512) >> 6) + 8) | ((g->dstY >> 8) << 4)));
		if (g->clutW)
			CTR_WriteU16LE(&t->clut, (u16)((g->dstClutY << 6) | (g->dstClutX >> 4)));
	}
	for (int r = 0; r < s_crateRegions; r++)
		Platform_Log("[ctru] item boxes: texture region %d %dx%d at %d,%d (palette %d,%d)\n", r, s_crateRegion[r].w, s_crateRegion[r].h, s_crateRegion[r].dstX,
		             s_crateRegion[r].dstY, s_crateRegion[r].dstClutX, s_crateRegion[r].dstClutY);
	return 1;
}

static void CtruCrates_Reset(void)
{
	g_ctruCrateVis = NULL;
	s_crateLevel = NULL;
	free(s_crateDefs);
	s_crateDefs = NULL;
	free(s_crateBoxes);
	s_crateBoxes = NULL;
	for (int i = 0; i < s_crateLeafArrayCount; i++)
		free(s_crateLeafArrays[i]);
	s_crateLeafArrayCount = 0;
	s_crateCount = 0;
}

/* Loading stage 7 (CTRU_OnLevelLoaded): the level's VRAM is in, the queue idle. */
void CTRU_Crates_OnLevelLoaded(struct Level *lev)
{
	struct GameTracker *gGT = sdata->gGT;
	CtruCrates_Reset();
	if (!CtruCrates_Custom(gGT) || (lev->ptr_mesh_info == NULL))
		return;
	if (lev->numInstances != 0)
	{
		Platform_Log("[ctru] level %d places %u instances of its own: no item boxes added\n", (int)gGT->levelID, (unsigned)lev->numInstances);
		return;
	}
	if (s_crateState == 0)
		s_crateState = (CtruCrates_ReadSource(SKULL_ROCK) || CtruCrates_ReadSource(CRASH_COVE)) ? 1 : -1;
	if (s_crateState != 1)
		return;
	if (CtruCrates_PlaceTexels(lev))
		s_crateLevel = lev;
}

static int CtruCrates_Clear(int i, int samples)
{
	for (int j = i - CTRU_CRATE_CLEAR; j <= i + CTRU_CRATE_CLEAR; j++)
	{
		int k = (j + samples) % samples;
		if (!s_ctruNavGrounded[k] || (s_ctruNavHalf[k] < 0))
			return 0;
		for (int p = 0; p < 3; p++)
			if (s_ctruNav[p].frame[k].flags & CTRU_NAV_FLAG_JUMP)
				return 0;
	}
	return 1;
}

/* A row of count boxes across spline point i (count 1: a single on the
 * middle); fills pos[] and returns 1 when every box has road under it. */
static int CtruCrates_Row(int i, int samples, int count, s32 spacing, SVec3 *pos)
{
	const SVec3 *c = &s_ctruNavCentre[i], *prev = &s_ctruNavCentre[(i + samples - 1) % samples], *next = &s_ctruNavCentre[(i + 1) % samples];
	s32 tx = next->x - prev->x, tz = next->z - prev->z, tl = CtruNav_Length(tx, 0, tz);
	s16 cy, gy;
	SVec3 n;
	struct QuadBlock *q;
	int roadSlow;
	if ((tl == 0) || !CtruNav_Ground(c->x, c->y, c->z, &cy, &n, &q, 0))
		return 0;
	roadSlow = CtruNav_Slow(q->terrain_type);
	for (int k = 0; k < count; k++)
	{
		s32 off = (2 * k - (count - 1)) * spacing / 2;
		s16 x = (s16)(c->x - (s32)((s64)off * tz / tl)), z = (s16)(c->z + (s32)((s64)off * tx / tl));
		if (!CtruNav_Ground(x, cy, z, &gy, &n, &q, 0) || (CtruNav_Slow(q->terrain_type) && !roadSlow) || (gy - cy > CTRU_CRATE_GROUND_STEP) ||
		    (cy - gy > CTRU_CRATE_GROUND_STEP))
			return 0;
		pos[k] = (SVec3){.x = x, .y = gy, .z = z};
	}
	return 1;
}

static int CtruCrates_MinHalf(int i, int samples, int span)
{
	int m = 0x7fff;
	for (int j = i - span; j <= i + span; j++)
	{
		int h = s_ctruNavHalf[(j + samples) % samples];
		if (h < 0)
			return -1;
		m = h < m ? h : m;
	}
	return m;
}

static int CtruCrates_MaxHalf(int i, int samples, int span)
{
	int m = 0;
	for (int j = i - span; j <= i + span; j++)
	{
		int h = s_ctruNavHalf[(j + samples) % samples];
		m = h > m ? h : m;
	}
	return m;
}

/* Before INSTANCE_LevInitAll (MainInit): the rows and singles, as InstDefs. */
void CTRU_Crates_BeforeInstances(struct Level *lev)
{
	struct GameTracker *gGT = sdata->gGT;
	static s32 dist[CTRU_NAV_MAX + 1];
	SVec3 pos[CTRU_CRATE_MAX];
	int count = 0, samples, rowAt[2] = {-1, -1}, singleAt[2] = {-1, -1};
	s32 total;
	char report[160];
	int reportLen = 0;

	if ((s_crateLevel != lev) || !CtruCrates_Custom(gGT))
		return;
	if (s_ctruNavLevel != lev)
	{
		s_ctruNavReady = CtruNav_Build(lev);
		s_ctruNavLevel = lev;
	}
	samples = s_ctruNavSamples;
	if (!s_ctruNavReady || (samples < 40))
		return;
	dist[0] = 0;
	for (int i = 0; i < samples; i++)
	{
		const SVec3 *a = &s_ctruNavCentre[i], *b = &s_ctruNavCentre[(i + 1) % samples];
		dist[i + 1] = dist[i] + CtruNav_Length(b->x - a->x, 0, b->z - a->z);
	}
	total = dist[samples];
	if (total <= 0)
		return;

	/* rows: the widest stretch in each of two windows of the lap */
	for (int r = 0; r < 2; r++)
	{
		static const int window[2][2] = {{15, 45}, {55, 88}}; /* percent of the lap */
		int best = -1, bestHalf = CTRU_CRATE_ROW_HALF_MIN - 1, rowCount = 0;
		s32 spacing = CTRU_CRATE_SPACING;
		SVec3 rowPos[4];
		for (int i = 0; i < samples; i++)
		{
			s32 at = (s32)((s64)dist[i] * 100 / total);
			int h = CtruCrates_MinHalf(i, samples, 2);
			if ((at < window[r][0]) || (at >= window[r][1]) || (h <= bestHalf) || !CtruCrates_Clear(i, samples))
				continue;
			{
				int n = h >= CTRU_CRATE_ROW4_HALF ? 4 : 3;
				s32 sp = h >= CTRU_CRATE_ROW3_HALF ? CTRU_CRATE_SPACING : (2 * h - 240) / 2;
				if ((sp < CTRU_CRATE_SPACING_MIN) || !CtruCrates_Row(i, samples, n, sp, rowPos))
					continue;
				best = i;
				bestHalf = h;
				rowCount = n;
				spacing = sp;
			}
		}
		if (best < 0)
			continue;
		CtruCrates_Row(best, samples, rowCount, spacing, rowPos);
		for (int k = 0; k < rowCount; k++)
			pos[count++] = rowPos[k];
		rowAt[r] = best;
		reportLen += snprintf(report + reportLen, sizeof(report) - (size_t)reportLen, " row of %d at %d%% (road %d wide)", rowCount,
		                      (int)((s64)dist[best] * 100 / total), 2 * bestHalf);
	}

	/* singles: the narrowest stretches, well apart from the rows and each other */
	for (int s = 0; s < 2; s++)
	{
		int best = -1, bestHalf = CTRU_CRATE_NARROW_HALF;
		for (int i = 0; i < samples; i++)
		{
			s32 at = (s32)((s64)dist[i] * 100 / total), apart = 1;
			int h = CtruCrates_MaxHalf(i, samples, 3);
			int others[3] = {rowAt[0], rowAt[1], singleAt[0]};
			if ((at < 10) || (at >= 95) || (h >= bestHalf) || (CtruCrates_MinHalf(i, samples, 3) < 0) || !CtruCrates_Clear(i, samples))
				continue;
			for (int o = 0; o < 3; o++)
			{
				s32 d;
				if (others[o] < 0)
					continue;
				d = dist[i] > dist[others[o]] ? dist[i] - dist[others[o]] : dist[others[o]] - dist[i];
				d = d < total - d ? d : total - d;
				apart &= (d * 100 / total) >= 15;
			}
			if (!apart || !CtruCrates_Row(i, samples, 1, 0, &pos[count]))
				continue;
			best = i;
			bestHalf = h;
		}
		if ((best < 0) || (count >= CTRU_CRATE_MAX))
			break;
		CtruCrates_Row(best, samples, 1, 0, &pos[count++]);
		singleAt[s] = best;
		reportLen += snprintf(report + reportLen, sizeof(report) - (size_t)reportLen, " single at %d%% (road %d wide)", (int)((s64)dist[best] * 100 / total), 2 * bestHalf);
	}
	if (count == 0)
	{
		Platform_Log("[ctru] level %d: no stretch fits an item box\n", (int)gGT->levelID);
		return;
	}

	s_crateDefs = (struct InstDef *)calloc((size_t)count, sizeof(struct InstDef));
	if (s_crateDefs == NULL)
		return;
	for (int c = 0; c < count; c++)
	{
		struct InstDef *d = &s_crateDefs[c];
		*d = s_crateDef;
		d->model = s_crateModel;
		d->modelID = PU_RANDOM_CRATE;
		d->ptrInstance = NULL;
		d->pos = pos[c];
		d->rot = (SVec3){.x = 0, .y = 0, .z = 0};
	}
	s_crateCount = count;
	lev->ptrInstDefs = s_crateDefs;
	lev->numInstances = (u32)count;
	gGT->modelPtr[PU_RANDOM_CRATE] = s_crateModel;
	Platform_Log("[ctru] level %d: %d item boxes:%s\n", (int)gGT->levelID, count, report);
}

/* After INSTANCE_LevInitAll: the boxes' hitboxes in the BSP leaves around
 * them, and the list the renderer draws them from (the custom tracks' PVS
 * lists name no instances). */
void CTRU_Crates_AfterInstances(struct Level *lev)
{
	struct mesh_info *mesh = lev->ptr_mesh_info;
	int live = 0, leaves = 0;

	if ((s_crateDefs == NULL) || (lev->ptrInstDefs != s_crateDefs) || (mesh == NULL) || (mesh->bspRoot == NULL))
		return;
	s_crateBoxes = (struct BSP *)calloc((size_t)s_crateCount + 1, sizeof(struct BSP));
	if (s_crateBoxes == NULL)
		return;
	for (int c = 0; c < s_crateCount; c++)
	{
		struct InstDef *d = &s_crateDefs[c];
		struct BSP *b = &s_crateBoxes[live];
		if (d->ptrInstance == NULL)
			continue; /* the instance pool ran out: no hitbox without an instance */
		s_crateVis[live] = d->ptrInstance;
		*b = s_crateBox;
		b->data.hitbox.instDef = d;
		b->data.hitbox.center = (SVec3){.x = (s16)(d->pos.x + s_crateBoxOffset.x), .y = (s16)(d->pos.y + s_crateBoxOffset.y), .z = (s16)(d->pos.z + s_crateBoxOffset.z)};
		b->box.min = (SVec3){.x = (s16)(b->data.hitbox.center.x + s_crateBoxMin.x), .y = (s16)(b->data.hitbox.center.y + s_crateBoxMin.y),
		                     .z = (s16)(b->data.hitbox.center.z + s_crateBoxMin.z)};
		b->box.max = (SVec3){.x = (s16)(b->data.hitbox.center.x + s_crateBoxMax.x), .y = (s16)(b->data.hitbox.center.y + s_crateBoxMax.y),
		                     .z = (s16)(b->data.hitbox.center.z + s_crateBoxMax.z)};
		live++;
	}
	s_crateVis[live] = NULL;
	if (live == 0)
		return;
	for (int i = 0; i < mesh->numBspNodes; i++)
	{
		struct BSP *leaf = &mesh->bspRoot[i];
		int touches = 0;
		if ((leaf->flag & BSP_NODE_FLAG_LEAF) == 0)
			continue;
		for (int c = 0; c < live; c++)
		{
			const struct BoundingBox *a = &leaf->box, *b = &s_crateBoxes[c].box;
			touches |= (a->min.x <= b->max.x) && (b->min.x <= a->max.x) && (a->min.y <= b->max.y) && (b->min.y <= a->max.y) && (a->min.z <= b->max.z) &&
			           (b->min.z <= a->max.z);
		}
		if (!touches)
			continue;
		if (leaf->data.leaf.bspHitboxArray == NULL)
		{
			/* every box in one shared list: a search meets each box once */
			leaf->data.leaf.bspHitboxArray = s_crateBoxes;
		}
		else
		{
			int own = 0;
			struct BSP *joined;
			while (leaf->data.leaf.bspHitboxArray[own].flag != 0)
				own++;
			if (s_crateLeafArrayCount == (int)(sizeof(s_crateLeafArrays) / sizeof(s_crateLeafArrays[0])))
				continue;
			joined = (struct BSP *)calloc((size_t)(own + live + 1), sizeof(struct BSP));
			if (joined == NULL)
				continue;
			memcpy(joined, leaf->data.leaf.bspHitboxArray, sizeof(struct BSP) * (size_t)own);
			memcpy(&joined[own], s_crateBoxes, sizeof(struct BSP) * (size_t)live);
			s_crateLeafArrays[s_crateLeafArrayCount++] = joined;
			leaf->data.leaf.bspHitboxArray = joined;
		}
		leaves++;
	}
	g_ctruCrateVis = s_crateVis;
	Platform_Log("[ctru] level %d: %d item boxes placed, hitboxes in %d BSP leaves\n", (int)sdata->gGT->levelID, live, leaves);
}

/* The renderer's extra list for this frame, or NULL. */
struct Instance **CTRU_Crates_VisList(void)
{
	const struct GameTracker *gGT = sdata->gGT;
	if ((g_ctruCrateVis == NULL) || (gGT->level1 != s_crateLevel) || ((gGT->gameMode1 & LOADING) != 0))
		return NULL;
	return g_ctruCrateVis;
}
