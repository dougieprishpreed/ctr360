/* Pickups on CTR Unlimited's seven custom tracks (the arena slots outside
 * battle mode). Their LEVs place no instances and carry no pickup models, so
 * the port lays them out the way retail tracks do:
 * - item boxes: a row of three or four across one or two wide stretches of the
 *   lap, and a single box on a narrow stretch where the track has one (Crash
 *   Cove: four rows of four, two singles);
 * - two fruit crates (retail tracks place 2-13);
 * - five single Wumpa fruit spread over the lap (six retail tracks place 6-16,
 *   in short lines).
 * The pickups are retail's own: the crate_question, crate_fruit and fruit
 * models, their hitboxes and their texels come from a retail LEV and VRAM file
 * read at load (Coco Park, the smallest track with all three). The texels and
 * palettes are packed into one block on the 8-pixel grid, put where no texture
 * of the custom track is (its VRAM file fills the level area, but its icons
 * reference 15-55% of it) and uploaded in one LoadImage; the copied models'
 * texture layouts are moved there. (Candidate 24 uploaded each region and each
 * one-row palette on its own at odd places: the PC drew the boxes right, the
 * console with wrong palettes.) Retail sets pickups on the ground (InstDef y
 * within 16 units of the ground below, behost), the hitbox above.
 * [gameplay] custom_track_item_boxes = 0 leaves the tracks as the mod has them. */

#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#if defined(CTR_XSDK) && !defined(CTR_BEHOST)
#include "platform/native_renderer.h"
#endif

enum
{
	CTRU_PICKUP_MAX = 24,
	CTRU_CRATE_LAYOUTS = 128,
	CTRU_CRATE_REGIONS = 12,
	CTRU_CRATE_SPACING = 420,     /* Crash Cove's rows: 416-429 apart */
	CTRU_CRATE_SPACING_MIN = 300, /* a row squeezed onto a narrower road */
	CTRU_CRATE_ROW4_HALF = 1000,  /* half the road's width for four in a row */
	CTRU_CRATE_ROW3_HALF = 780,
	CTRU_CRATE_ROW_HALF_MIN = 600,
	CTRU_CRATE_NARROW_HALF = 560, /* a single box's stretch is narrower than this */
	CTRU_CRATE_GROUND_STEP = 160, /* a pickup's ground may differ this much from the road's middle */
	CTRU_CRATE_CLEAR = 3,         /* spline points each side that must be on the ground */
	CTRU_FRUIT_CRATES = 2,
	CTRU_FRUITS = 5,
	CTRU_PACK_W = 64, /* the packed block stays inside one texture page */
	CTRU_PACK_H = 256,
};

enum
{
	CTRU_KIND_BOX,
	CTRU_KIND_FRUIT_CRATE,
	CTRU_KIND_FRUIT,
	CTRU_KINDS
};
static const s16 s_ctruKindModel[CTRU_KINDS] = {PU_RANDOM_CRATE, PU_FRUIT_CRATE, PU_WUMPA_FRUIT};
static const char *const s_ctruKindName[CTRU_KINDS] = {"item box", "fruit crate", "fruit"};

int g_ctruCustomTrackItemBoxes = 1;
int g_ctruPickupVramCheck = 1; /* [debug] pickup_vram_check: read the block back once a level (on the 360 from the GPU, ~0.1 s) */

struct CtruPickupKind
{
	struct Model *model;
	struct InstDef def;
	struct BSP box;
	SVec3 boxOffset, boxMin, boxMax; /* hitbox centre from the InstDef; box from the centre */
};

/* the source: a relocated retail LEV kept for the models, and their texels */
static int s_crateState; /* 0 not read, 1 ready, -1 none */
static void *s_crateLevBuf;
static u32 s_crateLevSize;
static int s_crateSourceLevel;
static struct CtruPickupKind s_kind[CTRU_KINDS];

struct CtruCrateRegion
{
	u16 pageBits; /* tpage bits 0-4 and 7-8 of the layouts sharing it */
	u16 clut;
	u8 umin, umax, vmin, vmax;
	s16 srcX, srcY, w, h, clutW; /* VRAM units */
	u16 *texels, *clutTexels;
	s16 packX, packY, packClutX, packClutY; /* in the packed block */
	s16 dstX, dstY, dstClutX, dstClutY;     /* in VRAM */
};
static struct CtruCrateRegion s_crateRegion[CTRU_CRATE_REGIONS];
static int s_crateRegions;
static struct TextureLayout *s_crateLayout[CTRU_CRATE_LAYOUTS];
static struct TextureLayout s_crateLayoutOrig[CTRU_CRATE_LAYOUTS];
static u8 s_crateLayoutRegion[CTRU_CRATE_LAYOUTS];
static int s_crateLayouts;
static u16 *s_cratePack; /* the packed block, CTRU_PACK_W wide */
static int s_cratePackW, s_cratePackH;

/* this level's pickups */
static const struct Level *s_crateLevel;
static RECT s_crateBlock;
static struct InstDef *s_crateDefs;
static int s_crateCount;
static struct BSP *s_crateBoxes;
static struct BSP *s_crateLeafArrays[64];
static int s_crateLeafArrayCount;
static struct Instance *s_crateVis[CTRU_PICKUP_MAX + 1];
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

static void CtruCrates_FreeSource(void)
{
	for (int r = 0; r < s_crateRegions; r++)
	{
		free(s_crateRegion[r].texels);
		free(s_crateRegion[r].clutTexels);
		s_crateRegion[r].texels = s_crateRegion[r].clutTexels = NULL;
	}
	s_crateRegions = s_crateLayouts = 0;
	free(s_cratePack);
	s_cratePack = NULL;
	free(s_crateLevBuf);
	s_crateLevBuf = NULL;
	memset(s_kind, 0, sizeof(s_kind));
}

/* The texture layouts a model header draws with: its table has no end mark;
 * the commands index it (command & 0x1ff, 1-based; RenderBucket_GetCommandTexture). */
static int CtruCrates_LayoutCount(const struct ModelHeader *mh)
{
	const u32 *cmd = (const u32 *)(uintptr_t)mh->ptrCommandList;
	int count = 0;
	if ((cmd == NULL) || (((u32)(uintptr_t)cmd & 3) != 0))
		return 0;
	for (int i = 1; (cmd[i] != 0xffffffff) && (i < 0x10000); i++)
		if (((cmd[i] >> 16) != 0) && ((int)(cmd[i] & 0x1ff) > count))
			count = (int)(cmd[i] & 0x1ff);
	return count;
}

/* Adds a model's texture layouts, grouped by page and palette; 0 when full. */
static int CtruCrates_AddLayouts(struct Model *model)
{
	for (int hIndex = 0; hIndex < model->numHeaders; hIndex++)
	{
		struct TextureLayout **tl = model->headers[hIndex].ptrTexLayout;
		int layouts = CtruCrates_LayoutCount(&model->headers[hIndex]);
		for (int n = 0; (tl != NULL) && (n < layouts); n++)
		{
			struct TextureLayout *t = tl[n];
			u16 tpage, clut;
			int r, dup = 0;
			if ((t == NULL) || !CtruCrates_InLev(&tl[n]) || !CtruCrates_InLev(t))
				continue;
			for (int k = 0; k < s_crateLayouts; k++)
				dup |= (s_crateLayout[k] == t);
			if (dup)
				continue;
			if (s_crateLayouts == CTRU_CRATE_LAYOUTS)
				return 0;
			tpage = CTR_ReadU16LE(&t->tpage);
			clut = CTR_ReadU16LE(&t->clut);
			for (r = 0; r < s_crateRegions; r++)
				if ((s_crateRegion[r].pageBits == (tpage & 0x19f)) && (s_crateRegion[r].clut == clut))
					break;
			if (r == s_crateRegions)
			{
				if (r == CTRU_CRATE_REGIONS)
					return 0;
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
	return 1;
}

/* Packs the regions' texels and palettes into one block CTRU_PACK_W wide:
 * texels on even columns, 16-entry palettes on columns that are multiples of
 * 16, so the block keeps both once placed on a multiple of 16. */
static int CtruCrates_Pack(void)
{
	static u8 used[CTRU_PACK_H][CTRU_PACK_W];
	int order[CTRU_CRATE_REGIONS * 2], items = 0, maxX = 0, maxY = 0;
	memset(used, 0, sizeof(used));
	for (int r = 0; r < s_crateRegions; r++)
	{
		order[items++] = r * 2;
		if (s_crateRegion[r].clutW)
			order[items++] = r * 2 + 1;
	}
	/* tallest first; palettes (one row) last */
	for (int a = 1; a < items; a++)
		for (int b = a; b > 0; b--)
		{
			int ha = (order[b] & 1) ? 1 : s_crateRegion[order[b] >> 1].h, hb = (order[b - 1] & 1) ? 1 : s_crateRegion[order[b - 1] >> 1].h;
			if (ha <= hb)
				break;
			int t = order[b];
			order[b] = order[b - 1];
			order[b - 1] = t;
		}
	for (int i = 0; i < items; i++)
	{
		struct CtruCrateRegion *g = &s_crateRegion[order[i] >> 1];
		int clut = order[i] & 1, w = clut ? g->clutW : g->w, h = clut ? 1 : g->h, step = clut ? 16 : 2, placed = 0;
		if ((w > CTRU_PACK_W) || (h > CTRU_PACK_H))
			return 0;
		for (int y = 0; (y + h <= CTRU_PACK_H) && !placed; y++)
			for (int x = 0; (x + w <= CTRU_PACK_W) && !placed; x += step)
			{
				int clear = 1;
				for (int yy = y; (yy < y + h) && clear; yy++)
					for (int xx = x; (xx < x + w) && clear; xx++)
						clear = !used[yy][xx];
				if (!clear)
					continue;
				for (int yy = y; yy < y + h; yy++)
					memset(&used[yy][x], 1, (size_t)w);
				if (clut)
				{
					g->packClutX = (s16)x;
					g->packClutY = (s16)y;
				}
				else
				{
					g->packX = (s16)x;
					g->packY = (s16)y;
				}
				maxX = x + w > maxX ? x + w : maxX;
				maxY = y + h > maxY ? y + h : maxY;
				placed = 1;
			}
		if (!placed)
			return 0;
	}
	s_cratePackW = (maxX + 15) & ~15;
	s_cratePackH = (maxY + 7) & ~7;
	s_cratePack = (u16 *)calloc((size_t)(s_cratePackW * s_cratePackH), sizeof(u16));
	if (s_cratePack == NULL)
		return 0;
	for (int r = 0; r < s_crateRegions; r++)
	{
		const struct CtruCrateRegion *g = &s_crateRegion[r];
		for (int y = 0; y < g->h; y++)
			memcpy(&s_cratePack[(g->packY + y) * s_cratePackW + g->packX], &g->texels[y * g->w], sizeof(u16) * (size_t)g->w);
		if (g->clutW)
			memcpy(&s_cratePack[g->packClutY * s_cratePackW + g->packClutX], g->clutTexels, sizeof(u16) * (size_t)g->clutW);
	}
	return 1;
}

/* Reads the pickups from one retail level: models, hitboxes and texels. The
 * item box is required; the fruit crate and the fruit come along when there. */
static int CtruCrates_ReadSource(int levelID, int need)
{
	u32 size = 0, vramSize = 0;
	int mapOffset, *vram, kinds = 0;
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
	mesh = src->ptr_mesh_info;
	if ((mesh == NULL) || (mesh->bspRoot == NULL) || (src->ptrModelsPtrArray == NULL))
		goto fail;

	for (int k = 0; k < CTRU_KINDS; k++)
	{
		struct CtruPickupKind *kind = &s_kind[k];
		for (u32 i = 0; i < src->numModels; i++)
			if ((src->ptrModelsPtrArray[i] != NULL) && (src->ptrModelsPtrArray[i]->id == s_ctruKindModel[k]))
				kind->model = src->ptrModelsPtrArray[i];
		if (kind->model == NULL)
			continue;
		/* the hitbox one of this level's pickups carries, and its InstDef */
		for (int i = 0; (i < mesh->numBspNodes) && (kind->box.flag == 0); i++)
		{
			const struct BSP *leaf = &mesh->bspRoot[i];
			if (((leaf->flag & BSP_NODE_FLAG_LEAF) == 0) || (leaf->data.leaf.bspHitboxArray == NULL))
				continue;
			for (const struct BSP *h = leaf->data.leaf.bspHitboxArray; h->flag != 0; h++)
			{
				const struct InstDef *def = h->data.hitbox.instDef;
				if ((def != NULL) && CtruCrates_InLev(def) && (def->modelID == s_ctruKindModel[k]))
				{
					kind->box = *h;
					kind->def = *def;
					kind->boxOffset = (SVec3){.x = (s16)(h->data.hitbox.center.x - def->pos.x), .y = (s16)(h->data.hitbox.center.y - def->pos.y),
					                          .z = (s16)(h->data.hitbox.center.z - def->pos.z)};
					kind->boxMin = (SVec3){.x = (s16)(h->box.min.x - h->data.hitbox.center.x), .y = (s16)(h->box.min.y - h->data.hitbox.center.y),
					                       .z = (s16)(h->box.min.z - h->data.hitbox.center.z)};
					kind->boxMax = (SVec3){.x = (s16)(h->box.max.x - h->data.hitbox.center.x), .y = (s16)(h->box.max.y - h->data.hitbox.center.y),
					                       .z = (s16)(h->box.max.z - h->data.hitbox.center.z)};
					break;
				}
			}
		}
		if ((kind->box.flag == 0) || !CtruCrates_AddLayouts(kind->model))
		{
			kind->model = NULL;
			if (k == CTRU_KIND_BOX)
				goto fail;
			continue;
		}
		kinds |= 1 << k;
	}
	if (((kinds & need) != need) || (s_crateLayouts == 0))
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
	if (!CtruCrates_Pack())
		goto fail;
	s_crateSourceLevel = levelID;
	Platform_Log("[ctru] pickups: retail models from level %d:%s%s%s (%d texture layouts in %d regions, packed %dx%d)\n", levelID,
	             (kinds & 1) ? " item box" : "", (kinds & 2) ? " fruit crate" : "", (kinds & 4) ? " fruit" : "", s_crateLayouts, s_crateRegions,
	             s_cratePackW, s_cratePackH);
	return 1;

fail:
	CtruCrates_FreeSource();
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

static void CtruCrates_MarkModel(const struct Model *m)
{
	for (int h = 0; (m != NULL) && (h < m->numHeaders); h++)
	{
		struct TextureLayout **tl = m->headers[h].ptrTexLayout;
		int layouts = CtruCrates_LayoutCount(&m->headers[h]);
		for (int n = 0; (tl != NULL) && (n < layouts); n++)
			CtruCrates_MarkLayout(tl[n]);
	}
}

static void CtruCrates_MarkIcons(const struct LevTexLookup *ltl)
{
	if (ltl == NULL)
		return;
	for (int i = 0; i < ltl->numIcon; i++)
		CtruCrates_MarkLayout(&ltl->firstIcon[i].texLayout);
	for (int g = 0; (g < ltl->numIconGroup) && (ltl->firstIconGroupPtr != NULL); g++)
	{
		struct IconGroup *group = ltl->firstIconGroupPtr[g];
		struct Icon **icons;
		if (group == NULL)
			continue;
		icons = ICONGROUP_GETICONS(group);
		for (int i = 0; i < group->numIcons; i++)
			if (icons[i] != NULL)
				CtruCrates_MarkLayout(&icons[i]->texLayout);
	}
}

static void CtruCrates_MarkLevel(const struct Level *lev)
{
	const struct GameTracker *gGT = sdata->gGT;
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
	CtruCrates_MarkIcons(lev->levTexLookup);
	for (u32 i = 0; (i < lev->numModels) && (lev->ptrModelsPtrArray != NULL); i++)
		CtruCrates_MarkModel(lev->ptrModelsPtrArray[i]);
	/* what the game holds besides the track: the racers' and weapons' models,
	 * the HUD's icons (most sit in the shared area, skipped anyway) */
	for (int m = 0; m < (int)(sizeof(gGT->modelPtr) / sizeof(gGT->modelPtr[0])); m++)
		CtruCrates_MarkModel(gGT->modelPtr[m]);
	for (int i = 0; i < (int)(sizeof(gGT->ptrIcons) / sizeof(gGT->ptrIcons[0])); i++)
		if (gGT->ptrIcons[i] != NULL)
			CtruCrates_MarkLayout(&gGT->ptrIcons[i]->texLayout);
	if (gGT->mpkIcons != 0)
		CtruCrates_MarkIcons((const struct LevTexLookup *)(uintptr_t)gGT->mpkIcons);
}

/* Places the packed block where this track's textures aren't (on the 8-pixel
 * grid, inside one texture page), uploads it in one LoadImage, and moves the
 * copied models' texture layouts there. */
static int CtruCrates_PlaceTexels(const struct Level *lev)
{
	int bx = -1, by = -1;
	CtruCrates_MarkLevel(lev);
	for (int y = 0; (y + s_cratePackH <= 512) && (bx < 0); y += 8)
	{
		if ((y & 255) + s_cratePackH > 256)
			continue;
		for (int x = 512; (x + s_cratePackW <= 1024) && (bx < 0); x += 16)
			if ((((x - 512) & 63) + s_cratePackW <= 64) && CtruCrates_Free(x, y, s_cratePackW, s_cratePackH))
			{
				bx = x;
				by = y;
			}
	}
	if (bx < 0)
	{
		Platform_Log("[ctru] pickups: no free %dx%d block of VRAM on level %d\n", s_cratePackW, s_cratePackH, (int)sdata->gGT->levelID);
		return 0;
	}
	s_crateBlock = (RECT){.x = (s16)bx, .y = (s16)by, .w = (s16)s_cratePackW, .h = (s16)s_cratePackH};
	LoadImage(&s_crateBlock, s_cratePack);
	for (int r = 0; r < s_crateRegions; r++)
	{
		struct CtruCrateRegion *g = &s_crateRegion[r];
		g->dstX = (s16)(bx + g->packX);
		g->dstY = (s16)(by + g->packY);
		g->dstClutX = (s16)(bx + g->packClutX);
		g->dstClutY = (s16)(by + g->packClutY);
	}
	for (int i = 0; i < s_crateLayouts; i++)
	{
		const struct CtruCrateRegion *g = &s_crateRegion[s_crateLayoutRegion[i]];
		const struct TextureLayout *o = &s_crateLayoutOrig[i];
		struct TextureLayout *t = s_crateLayout[i];
		u16 tpage = CTR_ReadU16LE(&o->tpage);
		int k = CtruCrates_TexelsPerUnit(tpage);
		int du = (((g->dstX - 512) & 63) - (g->srcX - CtruCrates_PageX(tpage))) * k;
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
	{
		u32 hash = 2166136261u; /* of the values: the same on either byte order */
		for (int i = 0; i < s_cratePackW * s_cratePackH; i++)
			hash = (hash ^ s_cratePack[i]) * 16777619u;
		Platform_Log("[ctru] pickups: texels and palettes in one %dx%d block at %d,%d (values %08x)\n", s_cratePackW, s_cratePackH, bx, by, (unsigned)hash);
	}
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
	/* the smallest LEVs first; those with single fruit (6 of 18 tracks), then any with item boxes */
	static const int sources[] = {COCO_PARK, DINGO_CANYON, SLIDE_COLISEUM, PAPU_PYRAMID, BLIZZARD_BLUFF, TURBO_TRACK, SKULL_ROCK, CRASH_COVE};
	static const int sourceNeeds[] = {7, 7, 7, 7, 7, 7, 1, 1};
	struct GameTracker *gGT = sdata->gGT;
	CtruCrates_Reset();
	if (!CtruCrates_Custom(gGT) || (lev->ptr_mesh_info == NULL))
		return;
	if (lev->numInstances != 0)
	{
		Platform_Log("[ctru] level %d places %u instances of its own: no pickups added\n", (int)gGT->levelID, (unsigned)lev->numInstances);
		return;
	}
	if (s_crateState == 0)
	{
		s_crateState = -1;
		for (int i = 0; (i < (int)(sizeof(sources) / sizeof(sources[0]))) && (s_crateState < 0); i++)
			if (CtruCrates_ReadSource(sources[i], sourceNeeds[i]))
				s_crateState = 1;
	}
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

/* count pickups across spline point i, spacing apart, centred lateral units to
 * the right of the middle; fills pos[] and returns 1 when each has road under it. */
static int CtruCrates_Row(int i, int samples, int count, s32 spacing, s32 lateral, SVec3 *pos)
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
		s32 off = lateral + (2 * k - (count - 1)) * spacing / 2;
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

/* lap percent between two spline points, the short way round */
static s32 CtruCrates_Apart(const s32 *dist, s32 total, int a, int b)
{
	s32 d = dist[a] > dist[b] ? dist[a] - dist[b] : dist[b] - dist[a];
	d = d < total - d ? d : total - d;
	return (s32)((s64)d * 100 / total);
}

/* Before INSTANCE_LevInitAll (MainInit): the pickups, as InstDefs. */
void CTRU_Crates_BeforeInstances(struct Level *lev)
{
	struct GameTracker *gGT = sdata->gGT;
	static s32 dist[CTRU_NAV_MAX + 1];
	SVec3 pos[CTRU_PICKUP_MAX];
	u8 kindOf[CTRU_PICKUP_MAX];
	int taken[16], takenCount = 0;
	int count = 0, samples, made[CTRU_KINDS] = {0};
	s32 total;
	char report[256];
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
	report[0] = 0;

	/* item box rows: the widest stretch in each of two windows of the lap */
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
				if ((sp < CTRU_CRATE_SPACING_MIN) || !CtruCrates_Row(i, samples, n, sp, 0, rowPos))
					continue;
				best = i;
				bestHalf = h;
				rowCount = n;
				spacing = sp;
			}
		}
		if (best < 0)
			continue;
		CtruCrates_Row(best, samples, rowCount, spacing, 0, rowPos);
		for (int k = 0; k < rowCount; k++)
		{
			kindOf[count] = CTRU_KIND_BOX;
			pos[count++] = rowPos[k];
		}
		made[CTRU_KIND_BOX] += rowCount;
		taken[takenCount++] = best;
		reportLen += snprintf(report + reportLen, sizeof(report) - (size_t)reportLen, " box row of %d at %d%%;", rowCount, (int)((s64)dist[best] * 100 / total));
	}

	/* single item boxes: the narrowest stretches, well apart from the rows and each other */
	for (int s = 0; s < 2; s++)
	{
		int best = -1, bestHalf = CTRU_CRATE_NARROW_HALF;
		for (int i = 0; i < samples; i++)
		{
			s32 at = (s32)((s64)dist[i] * 100 / total);
			int h = CtruCrates_MaxHalf(i, samples, 3), apart = 1;
			SVec3 p;
			if ((at < 10) || (at >= 95) || (h >= bestHalf) || (CtruCrates_MinHalf(i, samples, 3) < 0) || !CtruCrates_Clear(i, samples))
				continue;
			for (int o = 0; o < takenCount; o++)
				apart &= CtruCrates_Apart(dist, total, i, taken[o]) >= 15;
			if (!apart || !CtruCrates_Row(i, samples, 1, 0, 0, &p))
				continue;
			best = i;
			bestHalf = h;
		}
		if ((best < 0) || (count >= CTRU_PICKUP_MAX))
			break;
		CtruCrates_Row(best, samples, 1, 0, 0, &pos[count]);
		kindOf[count++] = CTRU_KIND_BOX;
		made[CTRU_KIND_BOX]++;
		taken[takenCount++] = best;
		reportLen += snprintf(report + reportLen, sizeof(report) - (size_t)reportLen, " single box at %d%%;", (int)((s64)dist[best] * 100 / total));
	}

	/* fruit crates, then single fruit: each at the usable point nearest its
	 * place in the lap, apart from the other pickups. A fruit crate stands a
	 * third of the way to one side, alternately; fruit on the racing middle. */
	for (int kind = CTRU_KIND_FRUIT_CRATE; kind <= CTRU_KIND_FRUIT; kind++)
	{
		static const int crateAt[CTRU_FRUIT_CRATES] = {27, 70}, fruitAt[CTRU_FRUITS] = {8, 24, 48, 62, 80};
		const int *targets = kind == CTRU_KIND_FRUIT_CRATE ? crateAt : fruitAt;
		int wanted = kind == CTRU_KIND_FRUIT_CRATE ? CTRU_FRUIT_CRATES : CTRU_FRUITS, minApart = kind == CTRU_KIND_FRUIT_CRATE ? 8 : 5;
		if (s_kind[kind].model == NULL)
			continue;
		for (int t = 0; (t < wanted) && (count < CTRU_PICKUP_MAX) && (takenCount < (int)(sizeof(taken) / sizeof(taken[0]))); t++)
		{
			int best = -1;
			s32 bestOff = 0x7fffffff, lateral = 0;
			SVec3 p;
			for (int i = 0; i < samples; i++)
			{
				s32 at = (s32)((s64)dist[i] * 100 / total), off = at > targets[t] ? at - targets[t] : targets[t] - at, side;
				int apart = 1, h = CtruCrates_MinHalf(i, samples, 2);
				if ((off > 9) || (off >= bestOff) || (h < 200) || !CtruCrates_Clear(i, samples))
					continue;
				for (int o = 0; o < takenCount; o++)
					apart &= CtruCrates_Apart(dist, total, i, taken[o]) >= minApart;
				side = kind == CTRU_KIND_FRUIT_CRATE ? ((t & 1) ? -1 : 1) * (h / 3 < 360 ? h / 3 : 360) : 0;
				if (!apart || !CtruCrates_Row(i, samples, 1, 0, side, &p))
					continue;
				best = i;
				bestOff = off;
				lateral = side;
			}
			if (best < 0)
				continue;
			CtruCrates_Row(best, samples, 1, 0, lateral, &pos[count]);
			kindOf[count++] = (u8)kind;
			made[kind]++;
			taken[takenCount++] = best;
			reportLen += snprintf(report + reportLen, sizeof(report) - (size_t)reportLen, " %s at %d%%;", s_ctruKindName[kind], (int)((s64)dist[best] * 100 / total));
		}
	}
	if (count == 0)
	{
		Platform_Log("[ctru] level %d: no stretch fits a pickup\n", (int)gGT->levelID);
		return;
	}

	s_crateDefs = (struct InstDef *)calloc((size_t)count, sizeof(struct InstDef));
	if (s_crateDefs == NULL)
		return;
	for (int c = 0; c < count; c++)
	{
		const struct CtruPickupKind *kind = &s_kind[kindOf[c]];
		struct InstDef *d = &s_crateDefs[c];
		*d = kind->def;
		snprintf(d->name, sizeof(d->name), "%s#%d", kindOf[c] == CTRU_KIND_BOX ? "crate_question" : kindOf[c] == CTRU_KIND_FRUIT_CRATE ? "crate_fruit" : "fruit", c + 1);
		d->model = kind->model;
		d->modelID = s_ctruKindModel[kindOf[c]];
		d->ptrInstance = NULL;
		d->pos = pos[c];
		d->rot = (SVec3){.x = 0, .y = 0, .z = 0};
	}
	s_crateCount = count;
	lev->ptrInstDefs = s_crateDefs;
	lev->numInstances = (u32)count;
	for (int k = 0; k < CTRU_KINDS; k++)
		if ((s_kind[k].model != NULL) && (gGT->modelPtr[s_ctruKindModel[k]] == NULL))
			gGT->modelPtr[s_ctruKindModel[k]] = s_kind[k].model;
	Platform_Log("[ctru] level %d: %d item boxes, %d fruit crates, %d fruit:%s\n", (int)gGT->levelID, made[CTRU_KIND_BOX], made[CTRU_KIND_FRUIT_CRATE],
	             made[CTRU_KIND_FRUIT], report);
}

/* The block as the GPU holds it, read back once while the level loads (on the
 * console one whole-VRAM copy back from the GPU's image, ~0.1 s; elsewhere the
 * renderer's VRAM): what the pickups will be drawn with. */
static void CtruCrates_CheckBlock(void)
{
	u16 *back;
	int differ = 0, first = -1;
	if (!g_ctruPickupVramCheck || (s_cratePack == NULL))
		return;
	back = (u16 *)malloc(sizeof(u16) * (size_t)(s_cratePackW * s_cratePackH));
	if (back == NULL)
		return;
#if defined(CTR_XSDK) && !defined(CTR_BEHOST)
	if (!NativeRenderer_ReadVRAMFromGPU(back, s_crateBlock.x, s_crateBlock.y, s_cratePackW, s_cratePackH))
	{
		free(back);
		return;
	}
#else
	StoreImage(&s_crateBlock, (u32 *)back);
#endif
	for (int i = 0; i < s_cratePackW * s_cratePackH; i++)
		if (back[i] != s_cratePack[i])
		{
			if (first < 0)
				first = i;
			differ++;
		}
	if (differ == 0)
		Platform_Log("[ctru] pickups: VRAM block %d,%d %dx%d reads back as uploaded\n", s_crateBlock.x, s_crateBlock.y, s_cratePackW, s_cratePackH);
	else
		Platform_Log("[ctru] pickups: VRAM block %d,%d %dx%d: %d of %d pixels differ (first at %d,%d: %04x, uploaded %04x)\n", s_crateBlock.x,
		             s_crateBlock.y, s_cratePackW, s_cratePackH, differ, s_cratePackW * s_cratePackH, s_crateBlock.x + first % s_cratePackW,
		             s_crateBlock.y + first / s_cratePackW, back[first], s_cratePack[first]);
	free(back);
}

/* After INSTANCE_LevInitAll: the pickups' hitboxes in the BSP leaves around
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
		const struct CtruPickupKind *kind = NULL;
		struct BSP *b = &s_crateBoxes[live];
		for (int k = 0; k < CTRU_KINDS; k++)
			if (s_ctruKindModel[k] == d->modelID)
				kind = &s_kind[k];
		if ((d->ptrInstance == NULL) || (kind == NULL))
			continue; /* the instance pool ran out: no hitbox without an instance */
		s_crateVis[live] = d->ptrInstance;
		*b = kind->box;
		b->data.hitbox.instDef = d;
		b->data.hitbox.center = (SVec3){.x = (s16)(d->pos.x + kind->boxOffset.x), .y = (s16)(d->pos.y + kind->boxOffset.y), .z = (s16)(d->pos.z + kind->boxOffset.z)};
		b->box.min = (SVec3){.x = (s16)(b->data.hitbox.center.x + kind->boxMin.x), .y = (s16)(b->data.hitbox.center.y + kind->boxMin.y),
		                     .z = (s16)(b->data.hitbox.center.z + kind->boxMin.z)};
		b->box.max = (SVec3){.x = (s16)(b->data.hitbox.center.x + kind->boxMax.x), .y = (s16)(b->data.hitbox.center.y + kind->boxMax.y),
		                     .z = (s16)(b->data.hitbox.center.z + kind->boxMax.z)};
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
			/* every pickup in one shared list: a search meets each once */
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
	Platform_Log("[ctru] level %d: %d pickups placed, hitboxes in %d BSP leaves\n", (int)sdata->gGT->levelID, live, leaves);
	CtruCrates_CheckBlock();
}

/* The renderer's extra list for this frame, or NULL. */
struct Instance **CTRU_Crates_VisList(void)
{
	const struct GameTracker *gGT = sdata->gGT;
	if ((g_ctruCrateVis == NULL) || (gGT->level1 != s_crateLevel) || ((gGT->gameMode1 & LOADING) != 0))
		return NULL;
	return g_ctruCrateVis;
}
