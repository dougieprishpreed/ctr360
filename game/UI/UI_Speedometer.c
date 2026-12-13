#include <common.h>

void UI_DrawSpeedNeedle(s16 posX, s16 posY, struct Driver *driver)
{
	int minScale = 0;
	int maxScale = CTR_MipsSra(CTR_MipsAddLo(driver->const_AccelSpeed_ClassStat, driver->const_SacredFireSpeed), 8);
	int speed = driver->speedometerNeedleValue;
	int minAngle, maxAngle;
	int accelSpeedInt = FP8_INT(driver->const_AccelSpeed_ClassStat);
#ifdef CTR_NATIVE
	/* CTR Unlimited's needle (0x80050504) is OnlineCTR's: the kart's real
	 * ground speed on a scale to 100, with the number drawn below. */
	if (g_ctrUnlimited)
	{
		maxScale = 100;
		if (driver->kartState != KS_ENGINE_REVVING)
		{
			speed = MATH_FastSqrt((u32)(driver->xSpeed * driver->xSpeed + driver->zSpeed * driver->zSpeed), 0);
		}
	}
#endif
	if (driver->const_AccelSpeed_ClassStat < speed)
	{
		maxAngle = ANG(157.5);
#ifdef CTR_NATIVE
		if (g_ctrUnlimited)
		{
			maxAngle = ANG(67.5);
		}
#endif
		minAngle = ANG(213.75);
		minScale = (accelSpeedInt * 108000) / 64000;
	}
	else
	{
		maxAngle = ANG(213.75);
		minAngle = ANG(305.20);
		maxScale = accelSpeedInt;
	}

	int speedScale = (FP8_INT(speed) * 108000) / 64000;
	maxScale = (maxScale * 108000) / 64000;
	int angle1 = VehCalc_MapToRange(speedScale, minScale, maxScale, minAngle, maxAngle);
	int angle2 = angle1 + ANG(90);

	int cos[2] = {MATH_Cos(angle1), MATH_Cos(angle2)};
	int sin[2] = {MATH_Sin(angle1), MATH_Sin(angle2)};

	PolyG3 *p;
	GetPrimMem(p);
	if (p == nullptr)
	{
		return;
	}

#ifdef CTR_NATIVE
	const PrimCode primCode = {.code = 0x30};
#else
	const PrimCode primCode = {.kind.poly = {.gouraud = 1, .renderCode = RenderCode_Polygon}};
#endif

	p->v[0].color = MakeColorCode(91, 91, 0, primCode);
	p->v[1].color = MakeColorCode(50, 43, 1, primCode);
	p->v[2].color = MakeColorCode(255, 187, 0, primCode);

	/* Needle is distorted in the y axis by a factor of 0.625 */
	const int needleHeight = 60;
	const int needleWidth = 6;
	const int needleCenterX = 65;
	const int needleCenterY = 41;

	int yLen = FP_INT(cos[1] * (needleWidth + 2)) * FP8(1.25);
	if (yLen < 0)
	{
		yLen += FP8(2) - 1;
	}
	yLen = CTR_MipsSra(yLen, 9);
	p->v[2].pos.x = posX + (FP_INT(sin[1] * needleWidth) + needleCenterX);
	p->v[2].pos.y = posY + (yLen + needleCenterY);

	yLen = FP_INT(cos[0] * needleWidth) * FP8(1.25);
	if (yLen < 0)
	{
		yLen += FP8(2) - 1;
	}
	yLen = CTR_MipsSra(yLen, 9);
	p->v[1].pos.x = posX - (FP_INT(sin[0] * needleWidth) - needleCenterX);
	p->v[1].pos.y = posY - (yLen - needleCenterY);

	yLen = FP_INT(cos[0] * needleHeight) * FP8(1.25);
	if (yLen < 0)
	{
		yLen += FP8(2) - 1;
	}
	yLen = CTR_MipsSra(yLen, 9);
	p->v[0].pos.x = posX + (FP_INT(sin[0] * needleHeight) + needleCenterX);
	p->v[0].pos.y = posY + (yLen + needleCenterY);

	AddPrimitive(p, sdata->gGT->pushBuffer_UI.ptrOT);
	GetPrimMem(p);
	if (p == nullptr)
	{
		return;
	}

	p->v[0].color = MakeColorCode(255, 255, 255, primCode);
	p->v[1].color = MakeColorCode(156, 105, 0, primCode);
	p->v[2].color = MakeColorCode(255, 255, 0, primCode);

	yLen = FP_INT(cos[1] * (needleWidth + 2)) * FP8(1.25);
	if (yLen < 0)
	{
		yLen += FP8(2) - 1;
	}
	yLen = CTR_MipsSra(yLen, 9);
	p->v[2].pos.x = posX - (FP_INT(sin[1] * needleWidth) - needleCenterX);
	p->v[2].pos.y = posY - (yLen - needleCenterY);

	yLen = FP_INT(cos[0] * needleWidth) * FP8(1.25);
	if (yLen < 0)
	{
		yLen += FP8(2) - 1;
	}
	yLen = CTR_MipsSra(yLen, 9);
	p->v[1].pos.x = posX - (FP_INT(sin[0] * needleWidth) - needleCenterX);
	p->v[1].pos.y = posY - (yLen - needleCenterY);

	yLen = FP_INT(cos[0] * needleHeight) * FP8(1.25);
	if (yLen < 0)
	{
		yLen += FP8(2) - 1;
	}
	yLen = CTR_MipsSra(yLen, 9);
	p->v[0].pos.x = posX + (FP_INT(sin[0] * needleHeight) + needleCenterX);
	p->v[0].pos.y = posY + (yLen + needleCenterY);

	AddPrimitive(p, sdata->gGT->pushBuffer_UI.ptrOT);

#ifdef CTR_NATIVE
	if (g_ctrUnlimited)
	{
		char speedText[16];
		sprintf(speedText, "%d", FP8_INT(speed));
		DecalFont_DrawLine(speedText, posX + 60, posY + 46, FONT_SMALL, 0xe);
	}
#endif
}

#ifdef CTR_NATIVE
/* CTR Unlimited's speedometer face (OnlineCTR's, 0x80052b30): wider, with
 * eleven bands. The mod squeezes it by 3/4 for its 16:9 picture; the port's
 * HUD keeps 4:3 proportions, so these are ModSDK's 4:3 values. */
static const Color s_ctruSpeedBGColors[11] = {
    {.r = 0x00, .g = 0xb5, .b = 0x00}, {.r = 0x00, .g = 0xb5, .b = 0x00}, {.r = 0x00, .g = 0xb5, .b = 0x00}, {.r = 0xdb, .g = 0xb5, .b = 0x00},
    {.r = 0xdb, .g = 0x00, .b = 0x00}, {.r = 0xdb, .g = 0x00, .b = 0x00}, {.r = 0xdb, .g = 0x00, .b = 0x00}, {.r = 0xd8, .g = 0x00, .b = 0xcb},
    {.r = 0xa4, .g = 0x21, .b = 0xff}, {.r = 0xa4, .g = 0x21, .b = 0xff}, {.r = 0x18, .g = 0x18, .b = 0xf3},
};
static const Point s_ctruSpeedBGPoints[22] = {
    {.x = -65, .y = 16},  {.x = -54, .y = 13},  {.x = -70, .y = 0},  {.x = -58, .y = 0},   {.x = -65, .y = -16}, {.x = -54, .y = -13},
    {.x = -50, .y = -29}, {.x = -42, .y = -24}, {.x = -25, .y = -39}, {.x = -21, .y = -32}, {.x = 0, .y = -42},   {.x = 0, .y = -35},
    {.x = 25, .y = -39},  {.x = 21, .y = -32},  {.x = 50, .y = -29},  {.x = 42, .y = -24},  {.x = 65, .y = -16},  {.x = 54, .y = -13},
    {.x = 70, .y = 0},    {.x = 58, .y = 0},    {.x = 65, .y = 16},   {.x = 54, .y = 13},
};
#endif

const Color DrawSpeedBG_Colors[7] = {
    [0] = {.r = 0x00, .g = 0xb5, .b = 0x00}, [1] = {.r = 0x00, .g = 0xb5, .b = 0x00}, [2] = {.r = 0x00, .g = 0xb5, .b = 0x00},
    [3] = {.r = 0xff, .g = 0xd1, .b = 0x00}, [4] = {.r = 0xdb, .g = 0x00, .b = 0x00}, [5] = {.r = 0xdb, .g = 0x00, .b = 0x00},
    [6] = {.r = 0xdb, .g = 0x00, .b = 0x00},
};

void UI_DrawSpeedBG(void)
{
	Point *vertexes = (Point *)&data.speedometerBG_vertData[0];
	Point *vertexesExtLine = (Point *)&data.speedometerBG_vertData[1];
	int pointCount = sizeof(data.speedometerBG_vertData) / (sizeof(Point) * 2);
	s16 xOffset = 480;
	const s16 yOffset = 190;
	const Color *bandColors = DrawSpeedBG_Colors;
#ifdef CTR_NATIVE
	if (g_ctrUnlimited)
	{
		vertexes = (Point *)s_ctruSpeedBGPoints;
		vertexesExtLine = (Point *)s_ctruSpeedBGPoints;
		pointCount = 22;
		xOffset = 453;
		bandColors = s_ctruSpeedBGColors;
	}
#endif

	/* Draw the horizontal lines - they're a bit wider than the speedometer width */
	for (int i = 0; i < pointCount; i += 2)
	{
		Point pt[2];
		pt[0] = MakePoint(vertexesExtLine[i].x + xOffset, vertexesExtLine[i].y + yOffset);
		pt[1] = MakePoint(vertexesExtLine[i + 1].x + xOffset, vertexesExtLine[i + 1].y + yOffset);
		CTR_Box_DrawWirePrims(pt[0].x, pt[0].y, pt[1].x, pt[1].y, 0xff, 0xff, 0xff, sdata->gGT->pushBuffer_UI.ptrOT, &sdata->gGT->backBuffer->primMem);
		CTR_Box_DrawWirePrims(pt[0].x + 1, pt[0].y + 1, pt[1].x + 1, pt[1].y + 1, 0, 0, 0, sdata->gGT->pushBuffer_UI.ptrOT, &sdata->gGT->backBuffer->primMem);
	}

	/* Draw the vertical lines and colors */
	int colorIndex = 0;
	for (int i = 0; i < pointCount - 2; i += 2)
	{
		Point pt[4];
		for (int j = 0; j < 4; j++)
		{
			pt[j] = MakePoint(vertexes[i + j].x + xOffset, vertexes[i + j].y + yOffset);
		}
		CTR_Box_DrawWirePrims(pt[0].x, pt[0].y, pt[2].x, pt[2].y, 0xff, 0xff, 0xff, sdata->gGT->pushBuffer_UI.ptrOT, &sdata->gGT->backBuffer->primMem);
		CTR_Box_DrawWirePrims(pt[1].x, pt[1].y, pt[3].x, pt[3].y, 0xff, 0xff, 0xff, sdata->gGT->pushBuffer_UI.ptrOT, &sdata->gGT->backBuffer->primMem);
		CTR_Box_DrawWirePrims(pt[0].x + 1, pt[0].y + 1, pt[2].x + 1, pt[2].y + 1, 0, 0, 0, sdata->gGT->pushBuffer_UI.ptrOT, &sdata->gGT->backBuffer->primMem);
		CTR_Box_DrawWirePrims(pt[1].x + 1, pt[1].y + 1, pt[3].x + 1, pt[3].y + 1, 0, 0, 0, sdata->gGT->pushBuffer_UI.ptrOT, &sdata->gGT->backBuffer->primMem);

		PolyG4 *p;
		GetPrimMem(p);
		if (p == nullptr)
		{
			return;
		}

#ifdef CTR_NATIVE
		const PrimCode primCode = {.code = 0x38};
#else
		const PrimCode primCode = {.kind.poly = {.renderCode = RenderCode_Polygon, .gouraud = 1, .quad = 1}};
#endif
		ColorCode colorBottom = bandColors[colorIndex];
		ColorCode colorTop = bandColors[colorIndex + 1];
		colorBottom.code = primCode;
		colorTop.code = primCode;
		++colorIndex;
		for (int j = 0; j < 2; j++)
		{
			p->v[j].pos = pt[j];
			p->v[j].color = colorBottom;
			p->v[j + 2].pos = pt[j + 2];
			p->v[j + 2].color = colorTop;
		}
		p->gPolyCode = primCode;
		AddPrimitive(p, sdata->gGT->pushBuffer_UI.ptrOT);
	}

	typedef struct TPage_PolyG3
	{
		TPage t;
		PolyG3 p;
	} TPage_PolyG3;

	/* Draw transparent background */
	s16 p2x = vertexes[pointCount - 1].x + xOffset;
	s16 p2y = vertexes[1].y + yOffset;
	for (int i = 0; i < pointCount - 2; i += 2)
	{
		TPage_PolyG3 *p;
		GetPrimMem(p);
		if (p == nullptr)
		{
			return;
		}

#ifdef CTR_NATIVE
		CtrGpu_WriteControlWord(&p->t.texpage.self, 0xe1000e00u);
#else
		p->t.texpage.self = 0xe1000a00u;
#endif
		p->p.tag.self = 0;

		Color color = MakeColor(0, 0, 0);
#ifdef CTR_NATIVE
		const PrimCode primCode = {.code = 0x32};
#else
		const PrimCode primCode = {.kind.poly = {.renderCode = RenderCode_Polygon, .gouraud = 1, .semiTransparency = 1}};
#endif

		for (int j = 0; j < 3; j++)
		{
			p->p.v[j].color = color;
		}
		p->p.gPolyCode = primCode;

		p->p.v[0].pos.x = vertexes[i + 1].x + xOffset;
		p->p.v[0].pos.y = vertexes[i + 1].y + yOffset;
		p->p.v[1].pos.x = vertexes[i + 3].x + xOffset;
		p->p.v[1].pos.y = vertexes[i + 3].y + yOffset;
		p->p.v[2].pos.x = p2x;
		p->p.v[2].pos.y = p2y;

// NOTE(aalhendi): CTR_NATIVE keeps PsyCross display-area drawing enabled.
		AddPrimitive(p, sdata->gGT->pushBuffer_UI.ptrOT);
	}
}
