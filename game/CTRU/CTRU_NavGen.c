#include <common.h>

/* AI paths for CTR Unlimited's custom tracks. Their levels (slots 18-24 outside
 * battle) carry a nav table with no paths, so an arcade race had no opponents.
 * Retail's three paths per track run along its respawn checkpoints: the middle
 * one on them (median 80-150 units off), the other two about 350 units to
 * either side (path 0 on the left as the track runs, path 2 on the right), one
 * frame about every 256 units. These follow the same layout: a Catmull-Rom
 * spline through the checkpoint loop, sampled the same way, each frame set on
 * the ground below it with that ground's slope, terrain and checkpoint. Frame 0
 * lies just past the pole position, where retail's start. Generated once per
 * level, only when the level has no path of its own. */

enum
{
	CTRU_NAV_STEP = 256,       /* retail mean frame spacing 258 */
	CTRU_NAV_MAX = 1000,       /* a path change addresses frames with 10 bits */
	CTRU_NAV_SIDE = 350,       /* retail side paths, median 300-450 off */
	CTRU_NAV_LEAD = 1200,      /* frame 0 this far past the pole */
	CTRU_NAV_MAGIC = -0x1303,
	/* Drift corners, measured on retail's 54 paths: a frame turning between
	 * 0.15 and 0.6 radians per 1000 units (over 3 frames each way) is a drift
	 * frame 45% of the time, under 0.1 7%, sharper 13%; drift runs a median 7
	 * frames; 92% of drift frames carry both skid bits; right drifts turn the
	 * way ratan2(dx, dz) grows (98%). BOTS charges and fires its turbo only
	 * on frames with a drift and the front skid bit. */
	CTRU_NAV_DRIFT_SPAN = 3,
	CTRU_NAV_DRIFT_MIN = 250,  /* milliradians per 1000 units */
	CTRU_NAV_DRIFT_MAX = 600,
	/* Shorter runs are left out. With 150 and 3 the generated paths drifted on
	 * 19-46% of their frames (retail Crash Cove 11-17%, Tiger Temple 25-28%),
	 * and every drift frame is a turbo: bots ran ahead of retail's pace. */
	CTRU_NAV_DRIFT_RUN = 5,
	CTRU_NAV_FLAG_SKIDS = 0x6,
	CTRU_NAV_FLAG_DRIFT_LEFT = 0x800,
	CTRU_NAV_FLAG_DRIFT_RIGHT = 0x1000,
};

struct CtruNavPath
{
	struct NavHeader header;
	struct NavFrame frame[CTRU_NAV_MAX + 1];
};
CTR_STATIC_ASSERT(offsetof(struct CtruNavPath, frame) == sizeof(struct NavHeader));

static struct CtruNavPath s_ctruNav[3];
static int s_ctruNavReady;
static SVec3 s_ctruNavCentre[CTRU_NAV_MAX];
static u8 s_ctruNavSegment[CTRU_NAV_MAX];
static SVec3 s_ctruNavNormal[CTRU_NAV_MAX];

static u32 CtruNav_Sqrt(u64 value)
{
	u64 root = 0, bit = (u64)1 << 62;
	while (bit > value)
		bit >>= 2;
	while (bit != 0)
	{
		if (value >= root + bit)
		{
			value -= root + bit;
			root = (root >> 1) + bit;
		}
		else
		{
			root >>= 1;
		}
		bit >>= 2;
	}
	return (u32)root;
}

static s32 CtruNav_Length(s32 dx, s32 dy, s32 dz)
{
	return (s32)CtruNav_Sqrt((u64)((s64)dx * dx + (s64)dy * dy + (s64)dz * dz));
}

/* Catmull-Rom between p1 and p2 at t/4096. */
static s16 CtruNav_Spline(s32 p0, s32 p1, s32 p2, s32 p3, s32 t)
{
	s64 t2 = ((s64)t * t) >> 12, t3 = (t2 * t) >> 12;
	s64 v = 2 * (s64)p1 * 4096 + (s64)(p2 - p0) * t + (s64)(2 * p0 - 5 * p1 + 4 * p2 - p3) * t2 + (s64)(3 * p1 - p0 - 3 * p2 + p3) * t3;
	return (s16)(v / 8192);
}

/* The ground below (x, z) near height y: its height, normal and quadblock.
 * reachIndex 0 looks just around y, 1 up to 1024 units either way. */
static int CtruNav_Ground(s16 x, s16 y, s16 z, s16 *groundY, SVec3 *normal, struct QuadBlock **quad, int reachIndex)
{
	static const s16 reach[2][2] = {{0x100, 0x80}, {0x400, 0x400}};
	struct ScratchpadStruct *sps = CTR_SCRATCHPAD_PTR(struct ScratchpadStruct, 0x108);
	for (int i = reachIndex; i == reachIndex; i++)
	{
		SVec3 top = {.x = x, .y = (s16)(y - reach[i][0]), .z = z};
		SVec3 bottom = {.x = x, .y = (s16)(y + reach[i][1]), .z = z};
		sps->ptr_mesh_info = sdata->gGT->level1->ptr_mesh_info;
		sps->Union.QuadBlockColl.quadFlagsWanted = QUADBLOCK_FLAG_GROUND;
		sps->Union.QuadBlockColl.quadFlagsIgnored = QUADBLOCK_FLAG_NO_COLLISION_RESPONSE;
		sps->Union.QuadBlockColl.searchFlags = COLL_SEARCH_HIGH_LOD;
		COLL_SearchBSP_CallbackQUADBLK(&top, &bottom, sps, 0);
		if (sps->boolDidTouchQuadblock != 0 && sps->hit.ptrQuadblock != NULL && (sps->hit.ptrQuadblock->quadFlags & QUADBLOCK_FLAG_KILL_PLANE) == 0)
		{
			*groundY = sps->Union.QuadBlockColl.hitPos.y;
			*normal = sps->hit.plane.normal;
			*quad = sps->hit.ptrQuadblock;
			return 1;
		}
	}
	return 0;
}

static s32 CtruNav_UpDot(s32 pitch, s32 yaw, s32 roll, const SVec3 *normal)
{
	SVec3 rot = {.x = (s16)(pitch << 4), .y = (s16)(yaw << 4), .z = (s16)(roll << 4)};
	MATRIX m;
	ConvertRotToMatrix(&m, &rot);
	return (s16)CTR_ReadU16LE(&m.m[0][1]) * normal->x + (s16)CTR_ReadU16LE(&m.m[1][1]) * normal->y + (s16)CTR_ReadU16LE(&m.m[2][1]) * normal->z;
}

/* The pitch and roll bytes that stand a kart facing yaw on the ground's normal. */
static void CtruNav_Tilt(struct NavFrame *f, const SVec3 *normal)
{
	SVec3 flat = {.x = 0, .y = (s16)(f->rot[1] << 4), .z = 0};
	MATRIX m;
	s32 local[3], bestDot = -0x7fffffff, bestPitch = 0, bestRoll = 0;
	ConvertRotToMatrix(&m, &flat);
	/* The normal in the kart's yaw-only frame (the matrix's transpose). */
	for (int j = 0; j < 3; j++)
		local[j] = ((s16)CTR_ReadU16LE(&m.m[0][j]) * normal->x + (s16)CTR_ReadU16LE(&m.m[1][j]) * normal->y + (s16)CTR_ReadU16LE(&m.m[2][j]) * normal->z) >> 12;
	for (int sign = 0; sign < 4; sign++)
	{
		s32 pitch = ratan2((sign & 1) ? -local[2] : local[2], local[1]) >> 4;
		s32 roll = ratan2((sign & 2) ? -local[0] : local[0], local[1]) >> 4;
		s32 dot = CtruNav_UpDot(pitch, f->rot[1], roll, normal);
		if (dot > bestDot)
		{
			bestDot = dot;
			bestPitch = pitch;
			bestRoll = roll;
		}
	}
	for (int step = 0; step < 9; step++)
	{
		s32 pitch = bestPitch + step / 3 - 1, roll = bestRoll + step % 3 - 1;
		s32 dot = CtruNav_UpDot(pitch, f->rot[1], roll, normal);
		if (dot > bestDot)
		{
			bestDot = dot;
			bestPitch = pitch;
			bestRoll = roll;
		}
	}
	f->rot[0] = (u8)bestPitch;
	f->rot[2] = (u8)bestRoll;
}

/* Marks a path's drift corners (see CTRU_NAV_DRIFT_*). */
static void CtruNav_Drifts(struct NavFrame *frame, int samples)
{
	static u16 s_turn[CTRU_NAV_MAX];
	int run = 0;
	if (samples <= 2 * CTRU_NAV_DRIFT_SPAN)
		return;
	for (int n = 0; n < samples; n++)
	{
		const struct NavFrame *a = &frame[(n + samples - CTRU_NAV_DRIFT_SPAN) % samples], *b = &frame[n];
		const struct NavFrame *c = &frame[(n + CTRU_NAV_DRIFT_SPAN) % samples];
		s32 h1 = ratan2(b->pos.x - a->pos.x, b->pos.z - a->pos.z), h2 = ratan2(c->pos.x - b->pos.x, c->pos.z - b->pos.z);
		s32 d = ((h2 - h1 + 0x800) & 0xfff) - 0x800, ad = d < 0 ? -d : d;
		s32 span = CtruNav_Length(c->pos.x - a->pos.x, 0, c->pos.z - a->pos.z);
		/* 1/4096 of a turn is 1.534 milliradians. */
		s32 milli = span > 0 ? (s32)((s64)ad * 1534 / span) : 0;
		s_turn[n] = (u16)((milli >= CTRU_NAV_DRIFT_MIN && milli <= CTRU_NAV_DRIFT_MAX) ? (d > 0 ? CTRU_NAV_FLAG_DRIFT_RIGHT : CTRU_NAV_FLAG_DRIFT_LEFT) : 0);
	}
	for (int n = 0; n <= samples; n++)
	{
		if (n < samples && s_turn[n] != 0 && (run == 0 || s_turn[n] == s_turn[n - 1]))
		{
			run++;
			continue;
		}
		if (run >= CTRU_NAV_DRIFT_RUN)
			for (int k = n - run; k < n; k++)
				frame[k].flags = (s16)(frame[k].flags | s_turn[k] | CTRU_NAV_FLAG_SKIDS);
		run = (n < samples && s_turn[n] != 0) ? 1 : 0;
	}
}

static int CtruNav_Build(const struct Level *lev)
{
	const struct CheckpointNode *cp = lev->ptr_restart_points;
	u8 order[256];
	s32 seen[8] = {0}, count = 0, total = 0, step, samples = 0, start = 0, best;

	if (cp == NULL || lev->cnt_restart_points < 3 || lev->cnt_restart_points > 255)
		return 0;
	/* The forward loop from checkpoint 0; branches (shortcuts) are left out. */
	for (int i = 0; i != 0xff && i < lev->cnt_restart_points && !(seen[i >> 5] & (1 << (i & 31)));)
	{
		seen[i >> 5] |= 1 << (i & 31);
		order[count++] = (u8)i;
		i = cp[i].nextIndex_forward;
	}
	if (count < 3)
		return 0;
	for (int i = 0; i < count; i++)
	{
		const SVec3 *a = &cp[order[i]].pos, *b = &cp[order[(i + 1) % count]].pos;
		total += CtruNav_Length(b->x - a->x, b->y - a->y, b->z - a->z);
	}
	step = (total / CTRU_NAV_STEP < CTRU_NAV_MAX - count) ? CTRU_NAV_STEP : total / (CTRU_NAV_MAX - count) + 1;

	for (int i = 0; i < count; i++)
	{
		const SVec3 *p0 = &cp[order[(i + count - 1) % count]].pos, *p1 = &cp[order[i]].pos;
		const SVec3 *p2 = &cp[order[(i + 1) % count]].pos, *p3 = &cp[order[(i + 2) % count]].pos;
		s32 pieces = (CtruNav_Length(p2->x - p1->x, p2->y - p1->y, p2->z - p1->z) + step / 2) / step;
		if (pieces < 1)
			pieces = 1;
		for (int k = 0; k < pieces && samples < CTRU_NAV_MAX; k++, samples++)
		{
			s32 t = (k << 12) / pieces;
			s_ctruNavCentre[samples].x = CtruNav_Spline(p0->x, p1->x, p2->x, p3->x, t);
			s_ctruNavCentre[samples].y = CtruNav_Spline(p0->y, p1->y, p2->y, p3->y, t);
			s_ctruNavCentre[samples].z = CtruNav_Spline(p0->z, p1->z, p2->z, p3->z, t);
			s_ctruNavSegment[samples] = order[i];
		}
	}
	if (samples < 3)
		return 0;

	/* Frame 0 a little past the pole position. */
	best = 0x7fffffff;
	for (int i = 0; i < samples; i++)
	{
		s32 d = CtruNav_Length(s_ctruNavCentre[i].x - lev->DriverSpawn[0].pos.x, 0, s_ctruNavCentre[i].z - lev->DriverSpawn[0].pos.z);
		if (d < best)
		{
			best = d;
			start = i;
		}
	}
	start = (start + (CTRU_NAV_LEAD + step - 1) / step) % samples;

	for (int path = 0; path < 3; path++)
	{
		struct CtruNavPath *nav = &s_ctruNav[path];
		memset(&nav->header, 0, sizeof(nav->header));
		for (int n = 0; n < samples; n++)
		{
			int i = (start + n) % samples;
			const SVec3 *prev = &s_ctruNavCentre[(i + samples - 1) % samples], *next = &s_ctruNavCentre[(i + 1) % samples];
			s32 tx = next->x - prev->x, tz = next->z - prev->z, tl = CtruNav_Length(tx, 0, tz);
			struct NavFrame *f = &nav->frame[n];
			s16 x = s_ctruNavCentre[i].x, y = s_ctruNavCentre[i].y, z = s_ctruNavCentre[i].z, groundY = y;
			SVec3 normal = {.x = 0, .y = 0x1000, .z = 0};
			struct QuadBlock *quad = NULL;
			int found = 0;

			memset(f, 0, sizeof(*f));
			/* Side paths step aside on the track; half as far, then the middle, where the ground runs out.
			 * Every step looks near the track's height first: the far reach at a step off a
			 * bridge or ledge found the floor below (Dark Ruins: frames dropping 500-1100
			 * units and back, bots moving impossibly). */
			f->pos.x = x;
			f->pos.z = z;
			for (int reachIndex = 0; reachIndex < 2 && !found; reachIndex++)
			{
				for (s32 side = (path - 1) * CTRU_NAV_SIDE;; side /= 2)
				{
					s16 sx = x, sz = z;
					if (tl != 0)
					{
						sx = (s16)(x - (s32)((s64)side * tz / tl));
						sz = (s16)(z + (s32)((s64)side * tx / tl));
					}
					found = CtruNav_Ground(sx, y, sz, &groundY, &normal, &quad, reachIndex);
					if (found)
					{
						f->pos.x = sx;
						f->pos.z = sz;
					}
					if (found || side == 0)
						break;
				}
			}
			f->pos.y = found ? groundY : y;
			/* Bots take their speed decay from the frame's terrain: ice keeps 1/8 of
			 * asphalt's (TERRAIN_ICE botFrictionScale 0x20). Retail paths are ice on
			 * about 7% of their frames (Blizzard Bluff runs on icy road, 0x80); on
			 * Frozen Depths, ice on two thirds of the frames, bots ran 40% faster than
			 * on any retail track. Their frames on ice take the icy road's. */
			{
				int terrain = found ? (quad->terrain_type & 0xf) : TERRAIN_ASPHALT;
				if (terrain == TERRAIN_ICE)
					terrain = TERRAIN_ICY_ROAD;
				f->flags = (s16)(terrain << 3);
			}
			f->goBackCount = found ? quad->checkpointIndex : s_ctruNavSegment[i];
			f->pathChangeOpcode = (s16)((((path + 1) % 3) << 10) | n);
			f->specialBits = 0;
			s_ctruNavNormal[n] = normal;
		}
		/* A jump's gap: no ground near the path's height, and the far reach found the
		 * floor below, so one to three frames dip into the pit and come back up (Dark
		 * Ruins, 1,091 units down and 847 up). Those frames follow the line between
		 * their neighbours instead, through the air as over retail's jumps. */
		for (int n = 1; n + 1 < samples; n++)
		{
			for (int k = 1; k <= 3 && n + k < samples; k++)
			{
				s32 y0 = nav->frame[n - 1].pos.y, y1 = nav->frame[n + k].pos.y, j, dips = 1;
				if (y1 - y0 > 300 || y0 - y1 > 300)
					continue;
				for (j = 0; j < k && dips; j++)
				{
					s32 line = y0 + (y1 - y0) * (j + 1) / (k + 1), d = nav->frame[n + j].pos.y - line;
					dips = d > 300 || d < -300;
				}
				if (!dips)
					continue;
				for (j = 0; j < k; j++)
				{
					nav->frame[n + j].pos.y = (s16)(y0 + (y1 - y0) * (j + 1) / (k + 1));
					s_ctruNavNormal[n + j] = (SVec3){.x = 0, .y = 0x1000, .z = 0};
				}
				n += k - 1;
				break;
			}
		}
		/* Distances, heading and slope to the next frame, then the tilt that heading needs. */
		for (int n = 0; n < samples; n++)
		{
			struct NavFrame *cur = &nav->frame[n], *nxt = &nav->frame[(n + 1) % samples];
			s32 dx = nxt->pos.x - cur->pos.x, dy = nxt->pos.y - cur->pos.y, dz = nxt->pos.z - cur->pos.z;
			cur->distToNextNavXZ = (s16)CtruNav_Length(dx, 0, dz);
			cur->distToNextNavXYZ = (s16)CtruNav_Length(dx, dy, dz);
			cur->rot[1] = (u8)((ratan2(-dx, -dz) + 0x800) >> 4);
			cur->rot[3] = (u8)(ratan2(dy << 12, cur->distToNextNavXZ << 12) >> 4);
			CtruNav_Tilt(cur, &s_ctruNavNormal[n]);
		}
		CtruNav_Drifts(nav->frame, samples);
		memset(&nav->frame[CTRU_NAV_MAX], 0, sizeof(nav->frame[CTRU_NAV_MAX]));
		nav->header.magicNumber = CTRU_NAV_MAGIC;
		nav->header.numPoints = (s16)samples;
		nav->header.posY_firstNode = nav->frame[0].pos.y;
	}
	Platform_Log("[ctru] level %d: generated AI paths, %d frames from %d checkpoints\n", (int)sdata->gGT->levelID, (int)samples, (int)count);
	return 1;
}

/* A generated path for this level, or NULL. */
struct NavHeader *CTRU_NavGen_Path(int index)
{
	const struct Level *lev = sdata->gGT->level1;
	int enabled = g_ctrUnlimited;
#ifdef CTR_BEHOST
	/* BEHOST_NAVGEN builds them on retail tracks too, to compare with the authored paths. */
	if (getenv("BEHOST_NAVGEN"))
		enabled = 1;
#endif
	if (!enabled || lev == NULL || index < 0 || index > 2 || (sdata->gGT->gameMode1 & BATTLE_MODE) != 0)
		return NULL;
	/* BOTS_InitNavPath asks for paths 0, 1 and 2 at each level's start. */
	if (index == 0)
		s_ctruNavReady = CtruNav_Build(lev);
	return s_ctruNavReady ? &s_ctruNav[index].header : NULL;
}
