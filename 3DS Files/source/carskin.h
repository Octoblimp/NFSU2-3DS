// The car's skin: one body texture composited on the CPU whenever the car's look changes.
//
// NFSU2 has no paint shader. Base colour, vinyls and door lines are all texels of one
// texture, and so are the colours of the spoiler, roof scoop, mirrors, brakes, exhaust
// tips, engine and audio (seven 4x4 swatches those parts' UVs point at). Retail builds it
// with CompositeSkin (SPEED2.EXE 0x61D790) and CompositeSkin32 (0x611F10), and SwitchSkin
// (0x636840) puts it in every body texture slot.
//
// The layers come from CARS/<CAR>.nfsv (tools/vinyl_pack.py). carkit.c points the parts'
// skin slots at the <CAR>_SKIN1 placeholder in the car's kit, and model3d_set_skin()
// uploads the result into it.
#pragma once

#include <3ds.h>
#include "paint.h"

// The regions with a swatch, in swatch order, by CarSlotId: engine 0x45, spoiler 0x46,
// brake 0x47, exhaust 0x48, audio 0x49, roof 0x4C, mirror 0x4D.
#define CARSKIN_REGIONS 7
#define CARSKIN_VINYLS  4    // vinyl layers
#define CARSKIN_REMAPS  4    // recolourable channels per vinyl

// What to composite: part hashes from the car's save slots.
typedef struct {
	// The save's BASE_PAINT part (CarSlotId 0x40), 0 for none.
	u32 basePaint;
	// Each region's paint part, 0 to take the base colour. The caller has already zeroed
	// the audio region unless a level-3 TRUNK_AUDIO is fitted.
	u32 regionPart[CARSKIN_REGIONS];
	// VINYL_LAYER0..3 (CarSlotId 0x41..0x44), 0 when empty.
	u32 vinyl[CARSKIN_VINYLS];
	// Each layer's remap colours, CarSlotId 0x4E + layer * 4 + k, 0 when empty.
	u32 vinylColour[CARSKIN_VINYLS][CARSKIN_REMAPS];
	// Which door line art fits the body: "", "_KIT" or "_WIDEBODY" (FUN_00612B70).
	char doorline[12];
	// What carskin_wheels() reads: the FRONT_WHEEL part (CarSlotId 0x1E) and
	// the PAINT_RIM / PAINT_SPINNER parts (0x4A / 0x4B), 0 when empty.
	u32 frontWheel;
	u32 rimPaint;
	u32 spinnerPaint;
} CarSkinDesc;

// Composites the skin `d` describes for `car` (its CARS/ folder name). Returns malloc'd
// 0xAARRGGBB texels, *w by *h, row 0 the top, alpha the paint's gloss; the caller frees
// them. `dataRoot` is the full path of the game data. `paint` is PAINT.nfsp, NULL for
// fallback colours. Without the car's .nfsv the skin is the base colour alone. NULL only
// when out of memory. `log` may be NULL.
u32* carskin_compose(const char* dataRoot, const char* car, const CarSkinDesc* d,
	const PaintTable* paint, int* w, int* h, void (*log)(const char* msg));

// The painted rim and spinner textures. Each result carries the hash of the texture it
// replaces, for model3d_set_texture() (retail CompositeRim / CompositeSpinner, SPEED2.EXE
// 0x6343A0 / 0x61E040).
#define CARSKIN_WHEEL_TEXS 2
typedef struct {
	u32 hash;    // the rim or spinner texture it replaces
	u32* argb;   // w * h 0xAARRGGBB, row 0 the top, malloc'd
	int w, h;
} CarSkinTex;

// Composites `d`'s rim and spinner from CARS/WHEELS.nfsr (tools/rim_pack.py) into out[] and
// returns how many it filled; the caller frees each argb. None without a BASE_PAINT (as in
// retail), a front wheel part or the file. `log` may be NULL.
int carskin_wheels(const char* dataRoot, const CarSkinDesc* d, const PaintTable* paint,
	CarSkinTex out[CARSKIN_WHEEL_TEXS], void (*log)(const char* msg));

// While held, carskin_compose() keeps the car's .nfsv open and its inflated textures (up
// to 4 MB) for the next composite, for a shop's vinyl previews. hold(false) frees them.
void carskin_cache_hold(bool hold);
