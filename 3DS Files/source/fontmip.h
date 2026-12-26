// Mipmapped glyph sheets for a citro2d font.
//
// PORT: conduit.bcfnt has 44-pixel cells, but most menu text is drawn 13-20
// pixels tall. citro2d samples its sheets bilinearly with no mip chain, so at
// that reduction whole strokes fall between samples and small text looks broken.
// fontmip_apply() gives each sheet a box-filtered mip chain and trilinear
// filtering. Where and how big text is drawn does not change.
#pragma once

#include <citro2d.h>
#include <stdbool.h>
#include <stddef.h>

// Replaces `font`'s glyph sheets with mipmapped copies, down to `maxLevel`
// (1-7). Returns false, leaving the font exactly as it was, if the font's
// sheets are not laid out the way this expects or memory runs out. `log`
// receives one line either way.
bool fontmip_apply(C2D_Font font, int maxLevel, char* log, size_t logSize);

// The font's citro2d textScale: C2D_DrawText multiplies both of its scales by
// it (C2D_FontLoad sets 30 / the cell height). 0 for NULL or a record that
// does not check out.
float fontmip_text_scale(C2D_Font font);

// Sets it, for every later draw and C2D_TextGetDimensions of the font (main.c
// uses it to match the UI font's cap height). False, with nothing written, if
// the record does not check out.
bool fontmip_set_text_scale(C2D_Font font, float scale);
