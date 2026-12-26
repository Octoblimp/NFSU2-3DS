// Builds the player's (or an opponent's) customised car out of the parts its save picked.
//
// tools/car_pack.py's .nfsc is one fixed bake of a car's KIT00 parts -- the
// showroom car. A career save names its own: a body kit, a hood, a spoiler out
// of the shared SPOILER library, a roof scoop, mirrors, exhaust tips, a plate,
// rims (with spinners) and brakes. tools/kit_pack.py ships those as part kits
// (CARS/<KIT>.nfsk) and a part -> model table (GLOBAL/PARTMODELS.nfsm); this
// puts the save's picks together into one ordinary .nfsc in memory and hands it
// to model3d_from_memory(), so it draws through the same path as every other car.
//
// What is assembled, and where, follows Render__13CarRenderInfo (SPEED2.EXE
// 0x6219xx; see the comment above main_loop_draws() in carkit.c). Anything not
// decoded yet is left out rather than approximated. A rim or brake whose kit is
// not on the card falls back to the car's own stock one.
#pragma once

#include <3ds.h>
#include <stdbool.h>
#include "carskin.h"
#include "model3d.h"

// The paint slots a batch can carry in flags bits 24-27 -- Render's
// per-component materials, [0xe1] for the body and [0xe4..0xea] beside it.
enum {
	CARKIT_PAINT_BODY = 0,
	CARKIT_PAINT_SPOILER,
	CARKIT_PAINT_ROOF,
	CARKIT_PAINT_MIRROR,
	CARKIT_PAINT_RIM,
	CARKIT_PAINT_EXHAUST,
	CARKIT_PAINT_BRAKE,
	CARKIT_PAINT_AUDIO,
	CARKIT_PAINT_SLOTS
};

// One neon tube: the two car-space endpoints of a marker pair such as
// FRONT_NEON_<n>_START/_END. carneon.c stretches a quad between them.
typedef struct {
	float a[3];
	float b[3];
} CarKitNeonSeg;

// Three front, two side and one rear is what every stock car carries; the
// wider kits add no more, and retail's own loop stops after three of each
// prefix, so nine is the ceiling it can reach.
#define CARKIT_NEON_SEGMENTS 9
// Most tubes the engine bay and the trunk can have (retail's own loop bounds).
#define CARKIT_ENGINE_NEON 5
#define CARKIT_TRUNK_NEON  4

// One light flare, made from a LEFT_, RIGHT_ or CENTRE_ HEADLIGHT or BRAKELIGHT
// marker on model 0 of one of the car's slots (retail CreateCarLightFlares,
// Speed.elf 0x80235e50). The HEADLIGHT and BRAKELIGHT parts carry them, so a
// fitted aftermarket lamp moves its flares with it. carlights.c draws them.
enum { CARKIT_LIGHT_HEAD = 0, CARKIT_LIGHT_BRAKE = 1 };
enum { CARKIT_LIGHT_LEFT = 0, CARKIT_LIGHT_RIGHT, CARKIT_LIGHT_CENTRE };

typedef struct {
	float pos[3];   // the marker's translation, in car space
	float dir[3];   // its third row: the way the lamp faces
	u8 type;        // CARKIT_LIGHT_HEAD or _BRAKE
	u8 side;        // CARKIT_LIGHT_LEFT, _RIGHT or _CENTRE
} CarKitLight;

// Exhaust markers kept for the nitrous flame (two tips, or one, on retail cars).
#define CARKIT_EXHAUSTS 4
// Most light flares kept. Stock cars carry four to six; aftermarket lamps no more.
#define CARKIT_LIGHTS 16
#define CARKIT_DAMAGE_ITEMS 15   // cardamage.h CARDAMAGE_ITEMS
// The places broken glass bursts from: CarRenderInfo's position lists 12..17 (the
// windows) then 20..23 (the head- and brake-lights), and the markers kept for each.
#define CARKIT_GLASS_LISTS 10
#define CARKIT_GLASS_POS   2

// Rim size assumed for a car without a front wheel part (retail RenderTireMask,
// Speed.elf 0x8033bfa8).
#define CARKIT_RIM_INCHES 17.0f

// What carkit_assemble() learned about the car besides its model: paints, and where
// the neon, lights, exhaust flames, shadow and breakable items go.
typedef struct {
	// Per paint slot: the save's paint part for it, or 0 when that slot falls
	// back to the body colour. Retail gives a component its own material only
	// when the component's part is aftermarket *and* its paint slot is filled,
	// and that gate is already applied here, so a caller just looks each
	// nonzero one up in PAINT.nfsp. [CARKIT_PAINT_BODY] is always 0.
	unsigned int paintPart[CARKIT_PAINT_SLOTS];
	int parts;      // part instances assembled, LOD A
	int verts;      // LOD A's
	int lodParts;   // and the LOD B, C and D instances beside them
	int lodVerts;
	int textures;

	// The underglow's tubes, off whichever front bumper, side skirt and rear
	// bumper the save actually fitted -- the markers move with the kit, so a
	// KIT02 bumper hangs its tubes where its own bodywork is.
	CarKitNeonSeg neon[CARKIT_NEON_SEGMENTS];
	int neonSegs;
	// The save's NEON slot (CarSlotId 0x9B): the colour part, looked up in
	// NEON.nfsn. 0 when the slot is empty or past numSlots.
	unsigned int neonPart;
	// The engine bay's and the trunk's tubes, in car space: the
	// ENGINE_NEON_START_<n>/_END_<n> pairs off the ENGINE slot's model 0 and the
	// MARKER_TRUNK_NEON_START_<n>/_END_<n> pairs off the TRUNK_AUDIO layout's;
	// then the save's NEON_ENGINE (0x9C) and NEON_TRUNK (0x9E) colour parts.
	// bayLit[0] / [1]: the ENGINE / TRUNK_AUDIO part is level 3, which adds that
	// neon's colour to the bay's light (model3d.h Model3DPartPose neonAdd).
	// to the bay's scaled light (model3d.h Model3DPartPose neonAdd).
	CarKitNeonSeg engineNeon[CARKIT_ENGINE_NEON];
	int engineNeonSegs;
	CarKitNeonSeg trunkNeon[CARKIT_TRUNK_NEON];
	int trunkNeonSegs;
	unsigned int engineNeonPart, trunkNeonPart;
	bool bayLit[2];

	// The light flares, in the order the slots carry them.
	CarKitLight light[CARKIT_LIGHTS];
	int lights;
	// The save's HEADLIGHT_BULB slot (CarSlotId 0xA0): the colour part the two
	// headlight flares take, looked up in CARLIGHTS.nfsl. 0 when empty.
	unsigned int bulbPart;
	// Keep the centre brake light dark: an aftermarket spoiler covers it on the
	// CIVIC, TIBURON, SENTRA, 3000GT, GTO and IMPREZAWRX (retail RenderFlaresOnCar,
	// Speed.elf 0x80237158, SPEED2.EXE 0x60c8a0).
	bool centreBrakeOff;

	// The car-space box carshadow.c lays the drop shadow over: the union of the
	// models in the BASE..ROOF slots and the five damage slots, 0.1 m out on every
	// side (retail UpdateCarParts, Speed.elf 0x802334d0).
	float shadowMin[3], shadowMax[3];

	// The four rims' placements, FL FR RR RL, in car space as the rims are
	// drawn (row vectors, p' = p * m; local +y runs inboard from the rim's
	// face), and the front wheel part's rim size in inches: RenderTireMask's
	// inputs, for carshadow_draw_tiremask(). rims is 0 for a kit with no
	// wheel table.
	float rim[4][16];
	int rims;
	float rimInches;

	// The Nitrous Purge's hood nozzles, left then right: the translations of markers
	// 0xE3DE69DB and 0x601A6CCE on the BASE slot's model 0 (retail UpdateCarParts,
	// Speed.elf 0x802334D0). purgeHoodOk[i] is false when the model has no such marker.
	float purgeHood[2][3];
	bool purgeHoodOk[2];

	// The exhaust tips the nitrous flame comes out of, in car space: the exhaust
	// markers on model 0 of the drawn parts (CarRenderInfo's list 10, Speed.elf
	// 0x802314C0).
	float exhaust[CARKIT_EXHAUSTS][3];
	int exhausts;

	// What CompositeSkin reads off the save for the car's skin, for
	// carskin_compose(); model3d_set_skin() puts the result on the model.
	CarSkinDesc skin;

	// Where the breakable items are (cardamage.h's order), x and y in car space.
	// An entry is valid only when its bit is set in damageItems.
	float damageItem[CARKIT_DAMAGE_ITEMS][2];
	// Where broken glass bursts, in car space: up to CARKIT_GLASS_POS markers for each
	// of the CARKIT_GLASS_LISTS lists, glassPosN of them filled.
	float glassPos[CARKIT_GLASS_LISTS][CARKIT_GLASS_POS][3];
	unsigned char glassPosN[CARKIT_GLASS_LISTS];
	unsigned int damageItems;
} CarKitInfo;

// Builds `car` (its CARS/ folder name, e.g. "TIBURON") out of `slots`, a
// career record's PresetCarSlot array indexed by CarSlotId (numSlots of them).
// `dataRoot` is the game data directory as a full path ("sdmc:/nfsu2data").
//
// Returns NULL when the car's own kit or PARTMODELS.nfsm is missing or
// malformed, or nothing could be assembled -- the caller then falls back to
// the stock .nfsc. A missing *library* kit only drops the parts that live in
// it, and says so through `log` (which may be NULL).
Model3D* carkit_assemble(const char* dataRoot, const char* car,
	const unsigned int* slots, int numSlots, CarKitInfo* info,
	void (*log)(const char* msg));

// Whether the next assemblies carry the cracked window panes (CARS/GLASS.nfsk).
// On by default. A car whose damage can never show (a race opponent outside a
// drag) is built without them, saving 128 KB.
void carkit_glass(bool on);
// Whether the next assemblies carry the trunk audio install. On by default.
// Retail draws it only on the frontend car and the player's, so a race opponent
// is built without it.
void carkit_audio(bool on);

// Just the light fields (light, lights, bulbPart, centreBrakeOff) and the exhaust
// tips of `info` for `car` wearing `slots`, without building a model: what a car
// drawn from its stock .nfsc needs for its flares. Everything else in `info` is
// zeroed. False when the car's kit or PARTMODELS.nfsm is missing.
bool carkit_lights(const char* dataRoot, const char* car,
	const unsigned int* slots, int numSlots, CarKitInfo* info,
	void (*log)(const char* msg));

// Holds the shop cache. A shop preview rebuilds the whole car for every part the
// cursor rests on; while this is held, PARTMODELS.nfsm, the opened kits and the
// vertex, index and texture runs read out of them stay in RAM between builds (up
// to a few MB), so a rebuild reads almost nothing off the card. hold(false)
// frees all of it, unless a load hold remains.
void carkit_cache_hold(bool hold);
bool carkit_cache_held(void);

// The lighter hold for a world load: PARTMODELS.nfsm and the opened kits' tables
// stay in RAM from one car build to the next (the player's car, then the racers'),
// but no runs are kept. hold(false) lets go of them unless a shop hold still has
// them. carkit_cache_held() answers for the shop hold only.
void carkit_cache_hold_load(bool hold);
