#pragma once
#include <3ds.h>

// The car-paint colour table, GLOBAL/PAINT.nfsp, made by tools/paint_pack.py.
//
// A save doesn't store a paint colour. It stores the bStringHash of a part name, such as
// GLOSS_L3_TEST20 or RIMS_L1_COLOR08, and the RGB is among that part's attributes in
// GLOBALB.BUN's car-parts database. Walking that at runtime would need the whole 8MB
// bundle, so the tool pulls the 494 colour parts out into this small table, sorted by
// hash. tools/car_pack.py leaves the paint out of the body skin, so the colour looked up
// here is what tints the car at runtime.

#define PAINT_MAGIC   0x5053464E  // 'NFSP' little-endian
// Version 2 carries each part's GLOSS in the byte version 1 left zero.
#define PAINT_VERSION 2

// The loaded table.
typedef struct {
	u8* buf;      // the whole file; entries point into it
	int count;
} PaintTable;

// Loads GLOBAL/PAINT.nfsp. If the file is missing or malformed it returns false and
// zeroes `out`; lookups on that are safe and give the fallback colour.
bool paint_load(const char* path, PaintTable* out);

void paint_free(PaintTable* t);

// The colour for a part hash as 0xRRGGBB, or `fallback` if this table has no
// such part. A zero hash is an empty slot and always takes the fallback.
u32 paint_lookup(const PaintTable* t, u32 partHash, u32 fallback);

// The same part's colour as 0xAARRGGBB with its GLOSS as the alpha, which is how the
// car-skin composite reads it (CompositeSkin, SPEED2.EXE 0x61D790). GLOSS is 0 in a
// version 1 table. `fallback` as above.
u32 paint_lookup_argb(const PaintTable* t, u32 partHash, u32 fallback);
