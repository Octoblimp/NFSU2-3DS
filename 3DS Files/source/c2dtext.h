// Text measuring that matches what citro2d actually draws, for fonts whose
// textScale is not 1.
#pragma once

#include <citro2d.h>
#include <math.h>

#include "fontmip.h"

// True when the linked citro2d already applies the font's textScale to a parsed
// text's width. 1.7.0 does ("Fix text width calculate"), 1.6.0 does it for the
// system font only, and applying it twice makes every string measure too narrow.
// Probed once, on one glyph: a parsed "M" is either its advance (1.6) or its
// advance times textScale (1.7).
static inline bool c2dWidthHasFontScale(C2D_Font font, float ts) {
	static int known = -1;
	if (known < 0 && font && ts > 0.0f && fabsf(ts - 1.0f) > 0.01f) {
		C2D_TextBuf b = C2D_TextBufNew(4);
		if (b) {
			C2D_Text t;
			C2D_TextFontParse(&t, font, b, "M");
			fontGlyphPos_s gp;
			C2D_FontCalcGlyphPos(font, &gp, C2D_FontGlyphIndexFromCodePoint(font, 'M'),
				0, 1.0f, 1.0f);
			const float a = gp.xAdvance;
			known = fabsf(t.width - a * ts) < fabsf(t.width - a) ? 1 : 0;
			C2D_TextBufDelete(b);
		}
	}
	return known == 1;
}

// The size C2D_DrawText will really draw a parsed text at. C2D_DrawText
// multiplies both scales by the font's textScale, but citro2d 1.6.0's
// C2D_TextGetDimensions only applies it to the height, which makes a font with
// cells taller than 30 pixels measure too wide. Text parsed with the system font
// (font NULL) comes back as citro2d reports it.
static inline void textDims(const C2D_Text* t, float scaleX, float scaleY,
		float* outW, float* outH) {
	float w = 0.0f, h = 0.0f;
	C2D_TextGetDimensions(t, scaleX, scaleY, &w, &h);
	// The font's own textScale rather than 30 / its cell height: the UI font's
	// is set below that to match cap heights (main.c).
	if (t->font) {
		float ts = fontmip_text_scale(t->font);
		const FINF_s* fi = C2D_FontGetInfo(t->font);
		if (ts <= 0.0f && fi && fi->tglp && fi->tglp->cellHeight)
			ts = 30.0f / (float)fi->tglp->cellHeight;
		// Not twice: citro2d 1.7.0 has already applied it.
		if (ts > 0.0f && !c2dWidthHasFontScale(t->font, ts))
			w *= ts;
	}
	if (outW)
		*outW = w;
	if (outH)
		*outH = h;
}
