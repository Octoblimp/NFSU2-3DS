#pragma once
#include <3ds.h>
#include <stdbool.h>
#include "cardb.h"
#include "carpartdb.h"
#include "perfdb.h"
#include "presetcar.h"

// What an AI car wears: its visual parts and the performance parts that decide them (the
// part of retail's RideInfo an opponent needs). opponent.c dresses each RANDOM opponent in
// three steps:
//
//   rideinfo_init + rideinfo_set_stock_parts   the car as it leaves the showroom
//   rideinfo_sync_visual                       the aero level matched to the tyres, weight
//                                              and suspension, then random visual parts to
//                                              suit the upgrade levels, then the engine and
//                                              brake parts that match the packages fitted
//   rideinfo_build_random_skin                 the last part of that: vinyls and paint
//
// The second-to-last car of a field copies the one before it, with a new skin. Everything
// random draws on the same generator state as the car picker, so the order of the calls
// matters: change it and every later pick differs from retail's.
//
// tools/randomride_check.py does the same dressing on the PC: from the levels and random
// state opponent.c logs, it prints the parts this file should have chosen.

#define RIDEINFO_PATHS 10   // upgrade paths, in perfdb.h's PERF_PKG_* order; 9 is aero

// The car part slots this file names, in the GameCube's numbering.
#define RIDE_SLOT_FRONT_BUMPER  0x01
#define RIDE_SLOT_REAR_BUMPER   0x02
#define RIDE_SLOT_WIDE_BODY     0x06
#define RIDE_SLOT_ROOF          0x07
#define RIDE_SLOT_TOP           0x08
#define RIDE_SLOT_HOOD          0x09
#define RIDE_SLOT_SKIRT         0x0B
#define RIDE_SLOT_SPOILER       0x0C
#define RIDE_SLOT_ENGINE        0x0D
#define RIDE_SLOT_EXHAUST       0x10
#define RIDE_SLOT_DOOR_FIRST    0x11   // ..0x16
#define RIDE_SLOT_HOOD_UNDER    0x19
#define RIDE_SLOT_FRONT_BRAKE   0x1B
#define RIDE_SLOT_FRONT_WHEEL   0x1D
#define RIDE_SLOT_REAR_WHEEL    0x1E
#define RIDE_SLOT_WIDE_DECAL    0x3B   // ..0x3E
#define RIDE_SLOT_BASE_PAINT    0x3F
#define RIDE_SLOT_VINYL_LAYER0  0x40   // ..0x43
#define RIDE_SLOT_PAINT_SPOILER 0x45
#define RIDE_SLOT_PAINT_EXHAUST 0x47
#define RIDE_SLOT_VINYL_COLOUR  0x4D   // four per layer, ..0x5C

// The performance side of a car (PhysicsUpgradeSpecification): each upgrade path's level,
// 0..3, and a flag for each of the 68 parts fitted.
typedef struct {
	float norm[RIDEINFO_PATHS];
	u8 inst[PERFDB_NUM_PARTS];
} RideSpec;

// One car being dressed. `db` and `car` are borrowed and must outlive it.
typedef struct {
	const CarPartDb* db;
	const CarRec* car;
	CarPart part[CARPARTDB_SLOTS];
	RideSpec spec;
} RideInfo;

// Retail's random number generator, bRandom (0x800590C4): returns 0..n-1 from the state it
// was given, then advances the state.
u32 rideinfo_random(u32* state, u32 n);

// Starts a ride for `car` with no visual parts and nothing installed (Init 0x802443B0).
void rideinfo_init(RideInfo* r, const CarPartDb* db, const CarRec* car);

// Puts a part in a slot, or empties it with NULL, and updates the slots that follow from
// others: the hood's underside and the door pieces. Those slots (0x19, 0x61..0x68) can't be
// set directly, as in retail (SetPart 0x80244E88).
void rideinfo_set_part(RideInfo* r, int slot, CarPart p);

// Fits the car's stock parts, paint and vinyl colours (SetStockParts 0x80244784).
void rideinfo_set_stock_parts(RideInfo* r);

// A path's level rounded to 0..3 (GetUpgradeLevel 0x801C41DC), and on a 0..1 scale
// (GetNormalizedLevel 0x801C4208).
int rideinfo_upgrade_level(const RideSpec* s, int path);
float rideinfo_normalized_level(const RideSpec* s, int path);

// Works out every path's level again from the installed parts.
void rideinfo_compute_levels(RideSpec* s, const PerfDb* pdb);

// Finds the performance parts that bring each path in `paths` (all ten when NULL) closest to
// `level` (0..1), searching the way retail does, and installs them. Returns the mean level
// reached (MatchUpgradeLevel 0x801C48A8).
float rideinfo_match_upgrade_level(RideSpec* s, const PerfDb* pdb, float level,
	const int* paths, int numPaths);

// Gives the car one of its base paints at random and takes its vinyls off. Does nothing if
// the car has no paint (SetRandomPaint 0x80244DBC).
void rideinfo_set_random_paint(RideInfo* r, u32* rng);

// Puts a random part of `level` in `slot`, or empties it when the car has none of that level
// (SetRandomPart 0x80244954).
void rideinfo_set_random_part(RideInfo* r, int slot, int level, u32* rng);

// Random visual parts that suit the car's upgrade levels, skin included (BuildRandomRide
// 0x802470A8), and the skin alone: vinyls, their colours and the paint (BuildRandomSkin
// 0x8024748C).
void rideinfo_build_random_ride(RideInfo* r, u32* rng);
void rideinfo_build_random_skin(RideInfo* r, u32* rng);

// Dresses the car as a preset (the named cars of the career and the menus) has it. `car` must
// be the preset's own car record. Each of the preset's slots is 0 to empty it, 1 to leave it
// alone, or a part's name hash. The performance parts are fitted and the levels worked out
// too, unless `pdb` is NULL. Returns how many named parts the database doesn't have; their
// slots end up empty, as in retail (FillWithPreset 0x80245BF8).
int rideinfo_fill_with_preset(RideInfo* r, const CarPartDb* db, const CarRec* car,
	const PresetCar* p, const PerfDb* pdb);

// Makes the visual parts agree with the performance parts; with `random`, dresses the rest of
// the car at random first (SyncVisualPartsWithPhysics 0x80244A38).
void rideinfo_sync_visual(RideInfo* r, const PerfDb* pdb, bool random, u32* rng);

// The parts as a save's PresetCarSlot array, what carkit_assemble() takes:
// [0] the car's name hash, [slot + 1] each part's hash, 0 for none.
void rideinfo_slots(const RideInfo* r, unsigned int out[CARPARTDB_SLOTS + 1]);
