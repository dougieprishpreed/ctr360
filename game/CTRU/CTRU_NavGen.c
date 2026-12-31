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
	/* Road width: from each spline point the ground is probed sideways in
	 * CTRU_NAV_SCAN_STEP steps, up to CTRU_NAV_SCAN_MAX, while it stays near the
	 * last probe's height and off the slowing terrains the point itself is not
	 * on. The spline follows the checkpoints, which sit off the middle through
	 * corners (bots cut over the grass); its points move to the middle of what
	 * the probes find, at most CTRU_NAV_RECENTRE, and the side paths keep
	 * within the road (60% of its half-width, at most CTRU_NAV_SIDE). */
	CTRU_NAV_SCAN_STEP = 128,
	CTRU_NAV_SCAN_MAX = 1536,
	CTRU_NAV_SCAN_RISE = 96,
	CTRU_NAV_RECENTRE = 500,
	/* Gaps: a run of up to CTRU_NAV_GAP_MAX frames with no ground near the path
	 * between grounded frames is a jump when one of them has no ground at all,
	 * or ground CTRU_NAV_GAP_DROP below the line between those (a pit; a road
	 * dipping less, or rising, is driven). Its frames follow an arc from take-off to landing, a
	 * CTRU_NAV_GAP_ARC-th of its length high (CTRU_NAV_GAP_MIN..TOP), and the
	 * take-off frame carries the jump flag: BOTS hops karts there (speedY +
	 * 0x1400), as on retail's jumps, whose frames hold a recorded arc. */
	CTRU_NAV_GAP_MAX = 24,
	CTRU_NAV_GAP_DROP = 400,
	CTRU_NAV_GAP_ARC = 6,
	CTRU_NAV_GAP_MIN = 96,
	CTRU_NAV_GAP_TOP = 640,
	CTRU_NAV_FLAG_JUMP = 0x400,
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
/* the level the paths were built for and their spline point count (CTRU_Crates.c) */
static const struct Level *s_ctruNavLevel;
static int s_ctruNavSamples;
static SVec3 s_ctruNavCentre[CTRU_NAV_MAX];
static u8 s_ctruNavSegment[CTRU_NAV_MAX];
static SVec3 s_ctruNavNormal[CTRU_NAV_MAX];
static s16 s_ctruNavShift[CTRU_NAV_MAX], s_ctruNavHalf[CTRU_NAV_MAX];
static u8 s_ctruNavGrounded[CTRU_NAV_MAX], s_ctruNavFound[CTRU_NAV_MAX];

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

/* Terrains that slow a kart: off the road unless the road itself is one. */
static int CtruNav_Slow(int terrain)
{
	return terrain == TERRAIN_GRASS || terrain == TERRAIN_MUD || terrain == TERRAIN_SLOWGRASS || terrain == TERRAIN_SLOWDIRT || terrain == TERRAIN_WATER;
}

/* Probes sideways from a spline point (CTRU_NAV_SCAN_*): how far the road
 * reaches to one side (sign) along (ux, uz)/ul. */
static s32 CtruNav_Extent(s16 x, s16 y, s16 z, s32 ux, s32 uz, s32 ul, int sign, int roadSlow)
{
	s16 lastY = y, gy;
	SVec3 n;
	struct QuadBlock *q;
	s32 reach = 0;
	for (s32 d = CTRU_NAV_SCAN_STEP; d <= CTRU_NAV_SCAN_MAX; d += CTRU_NAV_SCAN_STEP)
	{
		s16 px = (s16)(x + sign * (s32)((s64)d * ux / ul)), pz = (s16)(z + sign * (s32)((s64)d * uz / ul));
		if (!CtruNav_Ground(px, lastY, pz, &gy, &n, &q, 0))
			break;
		if (gy - lastY > CTRU_NAV_SCAN_RISE || lastY - gy > CTRU_NAV_SCAN_RISE)
			break;
		if (CtruNav_Slow(q->terrain_type) && !roadSlow)
			break;
		lastY = gy;
		reach = d;
	}
	return reach;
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

	/* The road's middle and width at each spline point (CTRU_NAV_SCAN_*). */
	{
		static s16 s_shift[CTRU_NAV_MAX];
		static SVec3 s_moved[CTRU_NAV_MAX];
		for (int i = 0; i < samples; i++)
		{
			const SVec3 *prev = &s_ctruNavCentre[(i + samples - 1) % samples], *next = &s_ctruNavCentre[(i + 1) % samples];
			s32 tx = next->x - prev->x, tz = next->z - prev->z, tl = CtruNav_Length(tx, 0, tz);
			s16 gy;
			SVec3 n;
			struct QuadBlock *q;
			s_shift[i] = 0;
			s_ctruNavHalf[i] = -1;
			if (tl == 0 || !CtruNav_Ground(s_ctruNavCentre[i].x, s_ctruNavCentre[i].y, s_ctruNavCentre[i].z, &gy, &n, &q, 0))
				continue;
			{
				int roadSlow = CtruNav_Slow(q->terrain_type);
				/* (-tz, tx) points to path 2's side, the right as the track runs. */
				s32 right = CtruNav_Extent(s_ctruNavCentre[i].x, gy, s_ctruNavCentre[i].z, -tz, tx, tl, 1, roadSlow);
				s32 left = CtruNav_Extent(s_ctruNavCentre[i].x, gy, s_ctruNavCentre[i].z, -tz, tx, tl, -1, roadSlow);
				s32 shift = (right - left) / 2;
				s_shift[i] = (s16)(shift > CTRU_NAV_RECENTRE ? CTRU_NAV_RECENTRE : shift < -CTRU_NAV_RECENTRE ? -CTRU_NAV_RECENTRE : shift);
				/* the edge lies between the last probe on the road and the next */
				s_ctruNavHalf[i] = (s16)((right + left) / 2 + CTRU_NAV_SCAN_STEP / 2);
			}
		}
		/* Each point moves by the mean of the five shifts around it (points
		 * without road keep theirs); directions come from the unmoved spline. */
		for (int i = 0; i < samples; i++)
		{
			const SVec3 *prev = &s_ctruNavCentre[(i + samples - 1) % samples], *next = &s_ctruNavCentre[(i + 1) % samples];
			s32 tx = next->x - prev->x, tz = next->z - prev->z, tl = CtruNav_Length(tx, 0, tz), sum = 0, cnt = 0;
			for (int k = -2; k <= 2; k++)
			{
				int j = (i + k + samples) % samples;
				if (s_ctruNavHalf[j] >= 0)
				{
					sum += s_shift[j];
					cnt++;
				}
			}
			s_ctruNavShift[i] = (s16)((cnt != 0 && s_ctruNavHalf[i] >= 0) ? sum / cnt : 0);
			s_moved[i] = s_ctruNavCentre[i];
			if (tl != 0 && s_ctruNavShift[i] != 0)
			{
				s_moved[i].x = (s16)(s_ctruNavCentre[i].x - (s32)((s64)s_ctruNavShift[i] * tz / tl));
				s_moved[i].z = (s16)(s_ctruNavCentre[i].z + (s32)((s64)s_ctruNavShift[i] * tx / tl));
			}
		}
#ifdef CTR_BEHOST
		if (getenv("BEHOST_NAVNOCENTRE"))
			memcpy(s_moved, s_ctruNavCentre, sizeof(SVec3) * (size_t)samples);
#endif
		memcpy(s_ctruNavCentre, s_moved, sizeof(SVec3) * (size_t)samples);
	}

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
			int found = 0, reachIndexFound = -1;

			memset(f, 0, sizeof(*f));
			/* Side paths step aside on the track; half as far, then the middle, where the ground runs out.
			 * Every step looks near the track's height first: the far reach at a step off a
			 * bridge or ledge found the floor below (Dark Ruins: frames dropping 500-1100
			 * units and back, bots moving impossibly). */
			f->pos.x = x;
			f->pos.z = z;
			for (int reachIndex = 0; reachIndex < 2 && !found; reachIndex++)
			{
				s32 sideReach = CTRU_NAV_SIDE;
				if (s_ctruNavHalf[i] >= 0 && s_ctruNavHalf[i] * 6 / 10 < sideReach)
					sideReach = s_ctruNavHalf[i] * 6 / 10;
#ifdef CTR_BEHOST
				if (getenv("BEHOST_NAVNOCENTRE"))
					sideReach = CTRU_NAV_SIDE;
#endif
				for (s32 side = (path - 1) * sideReach;; side /= 2)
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
						reachIndexFound = reachIndex;
						f->pos.x = sx;
						f->pos.z = sz;
					}
					if (found || side == 0)
						break;
				}
			}
			f->pos.y = found ? groundY : y;
			s_ctruNavGrounded[n] = (u8)(found && reachIndexFound == 0);
			s_ctruNavFound[n] = (u8)found;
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
			/* The bot's checkpoint. Much of the arenas' ground has none (0xff): the path knows its own. */
			f->goBackCount = (found && (quad->checkpointIndex < lev->cnt_restart_points)) ? quad->checkpointIndex : s_ctruNavSegment[i];
			f->pathChangeOpcode = (s16)((((path + 1) % 3) << 10) | n);
			f->specialBits = 0;
			s_ctruNavNormal[n] = normal;
		}
		/* Jumps' gaps (CTRU_NAV_GAP_*): no ground near the path's height, or the
		 * far reach found the floor below (Dark Ruins: frames 1,091 units down and
		 * 847 up). Earlier builds drew those frames straight between their
		 * neighbours, so karts glided across (Dreamy Heights). */
#ifdef CTR_BEHOST
		if (!getenv("BEHOST_NAVNOARC"))
#endif
		for (int a = 1; a + 1 < samples; a++)
		{
			int b2, k, gap = 0;
			if (s_ctruNavGrounded[a] || !s_ctruNavGrounded[a - 1])
				continue;
			for (b2 = a; b2 + 1 < samples && !s_ctruNavGrounded[b2] && b2 - a < CTRU_NAV_GAP_MAX; b2++)
				;
			if (!s_ctruNavGrounded[b2])
			{
				a = b2;
				continue;
			}
			/* frames a..b2-1 are off the ground; a-1 and b2 are on it */
			{
				s32 y0 = nav->frame[a - 1].pos.y, y1 = nav->frame[b2].pos.y, total = 0, top;
				s32 dist[CTRU_NAV_GAP_MAX + 2];
				for (k = a - 1; k < b2; k++)
				{
					total += CtruNav_Length(nav->frame[k + 1].pos.x - nav->frame[k].pos.x, 0, nav->frame[k + 1].pos.z - nav->frame[k].pos.z);
					dist[k - (a - 1)] = total;
				}
				for (k = a; k < b2 && !gap; k++)
				{
					/* y grows upward: d > 0 is below the line */
					s32 line = total ? y0 + (s32)((s64)(y1 - y0) * dist[k - a] / total) : y0, d = line - nav->frame[k].pos.y;
					gap = !s_ctruNavFound[k] || d > CTRU_NAV_GAP_DROP;
				}
				if (gap && total > 0)
				{
					top = total / CTRU_NAV_GAP_ARC;
					top = top < CTRU_NAV_GAP_MIN ? CTRU_NAV_GAP_MIN : top > CTRU_NAV_GAP_TOP ? CTRU_NAV_GAP_TOP : top;
					for (k = a; k < b2; k++)
					{
						s32 t = (s32)(((s64)dist[k - a] << 12) / total);
						s32 lift = (s32)(((s64)4 * top * t * (4096 - t)) >> 24);
						/* y grows upward (BOTS: gravity lowers speedY) */
						nav->frame[k].pos.y = (s16)(y0 + (s32)(((s64)(y1 - y0) * t) >> 12) + lift);
						s_ctruNavNormal[k] = (SVec3){.x = 0, .y = 0x1000, .z = 0};
					}
					nav->frame[a - 1].flags = (s16)(nav->frame[a - 1].flags | CTRU_NAV_FLAG_JUMP);
#ifdef CTR_BEHOST
					Platform_Log("[navgen] path %d jump frames %d-%d length %d drop %d arc %d\n", path, a - 1, b2, (int)total, (int)(y1 - y0), (int)top);
#endif
				}
			}
			a = b2;
		}
		/* A gap shorter than the frame spacing lies between two grounded frames:
		 * where most of the way between them has no ground near the line, the
		 * first one gets the jump flag, so karts hop it. */
		for (int n = 0; n < samples; n++)
		{
			const struct NavFrame *a = &nav->frame[n], *c = &nav->frame[(n + 1) % samples];
			int missing = 0;
			if (!s_ctruNavGrounded[n] || !s_ctruNavGrounded[(n + 1) % samples] || (a->flags & CTRU_NAV_FLAG_JUMP))
				continue;
			for (int q = 1; q <= 3; q++)
			{
				s16 gy;
				SVec3 nn;
				struct QuadBlock *qb;
				missing += !CtruNav_Ground((s16)(a->pos.x + (c->pos.x - a->pos.x) * q / 4), (s16)(a->pos.y + (c->pos.y - a->pos.y) * q / 4),
				                           (s16)(a->pos.z + (c->pos.z - a->pos.z) * q / 4), &gy, &nn, &qb, 0);
			}
			if (missing >= 2)
			{
				nav->frame[n].flags = (s16)(nav->frame[n].flags | CTRU_NAV_FLAG_JUMP);
#ifdef CTR_BEHOST
				Platform_Log("[navgen] path %d hop at frame %d\n", path, n);
#endif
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
#ifdef CTR_BEHOST
	if (getenv("BEHOST_NAVAUDIT"))
	{
		/* Each path between its frames, at quarters: on the road, on slowing
		 * terrain, or over no ground near the path (jump arcs included). */
		for (int path = 0; path < 3; path++)
		{
			const struct CtruNavPath *nav = &s_ctruNav[path];
			int road = 0, slow = 0, none = 0, jumps = 0;
			for (int n = 0; n < samples; n++)
			{
				const struct NavFrame *a = &nav->frame[n], *c = &nav->frame[(n + 1) % samples];
				jumps += (a->flags & CTRU_NAV_FLAG_JUMP) != 0;
				for (int q = 1; q <= 4; q++)
				{
					s16 x = (s16)(a->pos.x + (c->pos.x - a->pos.x) * q / 4), y = (s16)(a->pos.y + (c->pos.y - a->pos.y) * q / 4), z = (s16)(a->pos.z + (c->pos.z - a->pos.z) * q / 4), gy;
					SVec3 nn;
					struct QuadBlock *qb;
					if (!CtruNav_Ground(x, y, z, &gy, &nn, &qb, 0))
						none++;
					else if (CtruNav_Slow(qb->terrain_type))
						slow++;
					else
						road++;
				}
			}
			Platform_Log("[navaudit] level %d path %d: samples on road %d, slowing terrain %d, no ground %d; jumps %d\n", (int)sdata->gGT->levelID, path, road, slow, none, jumps);
		}
	}
#endif
	s_ctruNavSamples = samples;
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
	{
		s_ctruNavReady = CtruNav_Build(lev);
		s_ctruNavLevel = lev;
	}
	return s_ctruNavReady ? &s_ctruNav[index].header : NULL;
}
