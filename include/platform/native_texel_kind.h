#ifndef NATIVE_TEXEL_KIND_H
#define NATIVE_TEXEL_KIND_H

/* Which texels a textured semi-transparent primitive samples, for batching (see
 * NativeRenderer_PSXTexelKind): bit 0 opaque (palette colour without STP), bit 1
 * STP. Colour 0 is transparent in both passes. Shared by the console renderer
 * and the test host so both batch alike. */

enum { NATIVE_TEXEL_RECT_MAX = 128 * 128 };

/* Palette entries only: the whole 16 or 256 colours. */
static unsigned NativeTexel_PaletteKind(const u16 *vram, unsigned clut, unsigned format)
{
	unsigned x = (clut & 63) * 16, y = (clut >> 6) & 511, entries = format == TF_4_BIT ? 16 : 256, kind = 0, i;
	for (i = 0; i < entries && kind != 3; i++)
	{
		u16 c = vram[y * 1024 + ((x + i) & 1023)];
		if (c) kind |= (c & 0x8000) ? 2 : 1;
	}
	return kind;
}

/* The texels inside u0..u1, v0..v1 (inclusive) of a 4- or 8-bit page. */
static unsigned NativeTexel_RectKind(const u16 *vram, unsigned page, unsigned clut, unsigned format,
                                     unsigned u0, unsigned v0, unsigned u1, unsigned v1)
{
	unsigned px = (page & 15) * 64, py = ((page >> 4) & 1) * 256;
	const u16 *palette = vram + ((clut >> 6) & 511) * 1024;
	unsigned cx = (clut & 63) * 16, kind = 0, u, v;
	for (v = v0; v <= v1 && kind != 3; v++)
	{
		const u16 *row = vram + ((py + v) & 511) * 1024;
		for (u = u0; u <= u1; u++)
		{
			u16 word = row[(px + (format == TF_4_BIT ? u >> 2 : u >> 1)) & 1023];
			unsigned index = format == TF_4_BIT ? (word >> ((u & 3) * 4)) & 15 : (word >> ((u & 1) * 8)) & 255;
			u16 c = palette[(cx + index) & 1023];
			if (c) kind |= (c & 0x8000) ? 2 : 1;
		}
	}
	return kind;
}

/* NativeTexel_RectKindFast: the same answer for batching at a fraction of the
 * reads. CTR Unlimited draws every leaf at full detail, and near blocks split
 * differently each frame, so the texel rectangles keep changing and the
 * per-rectangle cache misses: scanning up to 128x128 texels each time was 66%
 * of the CPU on Crow Forest (test host). Each (page, palette, format) keeps
 * the kind of every 8x8 texel cell, worked out the first time a rectangle
 * reaches it; a rectangle ORs the cells it touches. When they are not mixed,
 * the rectangle's own texels are not either, and Classify gives the same
 * result (a rectangle with no visible texel draws nothing in either pass).
 * Mixed cells give the exact kind from whole cells plus the covered parts of
 * the edge cells. 'generation' changes whenever the
 * caller's VRAM copy is rewritten, which drops every map. */
enum { NATIVE_TEXEL_MAP_COUNT = 256, NATIVE_TEXEL_CELL_UNKNOWN = 0xff };
struct NativeTexelCellMap
{
	unsigned generation, key;
	unsigned char cell[32 * 32];
};
static struct NativeTexelCellMap s_nativeTexelMaps[NATIVE_TEXEL_MAP_COUNT];
static unsigned g_nativeTexelExactScans, g_nativeTexelCellScans;

static unsigned NativeTexel_RectKindFast(const u16 *vram, unsigned generation, unsigned page, unsigned clut, unsigned format,
                                         unsigned u0, unsigned v0, unsigned u1, unsigned v1)
{
	unsigned key = (page & 31) | (clut & 32767) << 5 | (format & 3) << 20;
	struct NativeTexelCellMap *map = &s_nativeTexelMaps[((key * 2654435761u) >> 24) & (NATIVE_TEXEL_MAP_COUNT - 1)];
	unsigned kind = 0, cu, cv;
	if (u1 > 255 || v1 > 255 || u0 > u1 || v0 > v1)
		return NativeTexel_RectKind(vram, page, clut, format, u0, v0, u1, v1);
	if (map->generation != generation || map->key != key)
	{
		map->generation = generation;
		map->key = key;
		memset(map->cell, NATIVE_TEXEL_CELL_UNKNOWN, sizeof(map->cell));
	}
	for (cv = v0 >> 3; cv <= v1 >> 3 && kind != 3; cv++)
	{
		for (cu = u0 >> 3; cu <= u1 >> 3; cu++)
		{
			unsigned char *c = &map->cell[cv * 32 + cu];
			if (*c == NATIVE_TEXEL_CELL_UNKNOWN)
			{
				*c = (unsigned char)NativeTexel_RectKind(vram, page, clut, format, cu * 8, cv * 8, cu * 8 + 7, cv * 8 + 7);
				g_nativeTexelCellScans++;
			}
			kind |= *c;
		}
	}
	if (kind != 3)
		return kind;
	/* Mixed cells: the exact kind, from the cells wholly inside the rectangle
	 * and a scan of only the covered part of each edge cell. */
	g_nativeTexelExactScans++;
	kind = 0;
	for (cv = v0 >> 3; cv <= v1 >> 3 && kind != 3; cv++)
	{
		unsigned top = cv * 8 > v0 ? cv * 8 : v0, bottom = cv * 8 + 7 < v1 ? cv * 8 + 7 : v1;
		for (cu = u0 >> 3; cu <= u1 >> 3 && kind != 3; cu++)
		{
			unsigned left = cu * 8 > u0 ? cu * 8 : u0, right = cu * 8 + 7 < u1 ? cu * 8 + 7 : u1;
			if (left == cu * 8 && right == cu * 8 + 7 && top == cv * 8 && bottom == cv * 8 + 7)
				kind |= map->cell[cv * 32 + cu];
			else
				kind |= NativeTexel_RectKind(vram, page, clut, format, left, top, right, bottom);
		}
	}
	return kind;
}

/* One primitive's page, palette and texel rectangle; 0 when the vertices differ
 * in page or palette. */
static int NativeTexel_PrimitiveRect(const GrVertex *vertices, int count, unsigned *page, unsigned *clut,
                                     unsigned rect[4])
{
	int i;
	*page = (u16)vertices[0].page;
	*clut = (u16)vertices[0].clut & 32767;
	rect[0] = rect[2] = vertices[0].u;
	rect[1] = rect[3] = vertices[0].v;
	for (i = 1; i < count; i++)
	{
		const GrVertex *g = &vertices[i];
		if ((unsigned)(u16)g->page != *page || ((unsigned)(u16)g->clut & 32767) != *clut) return 0;
		if (g->u < rect[0]) rect[0] = g->u;
		if (g->u > rect[2]) rect[2] = g->u;
		if (g->v < rect[1]) rect[1] = g->v;
		if (g->v > rect[3]) rect[3] = g->v;
	}
	return 1;
}

/* 1 when the STP pass would draw nothing, 2 when the opaque pass would, else 0.
 * A primitive with no visible texel draws nothing in either: 1. */
static int NativeTexel_Classify(unsigned kind)
{
	return kind == 3 ? 0 : kind == 2 ? 2 : 1;
}

#endif
