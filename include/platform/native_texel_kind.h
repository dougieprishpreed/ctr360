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
