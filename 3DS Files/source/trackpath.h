#pragma once
#include <3ds.h>
#include <stdbool.h>

// The TrackPathManager's zone list: polygons on the map that make things happen
// when the car is inside one. In free roam they are the triggers for races,
// shops, SMS messages, bank money and neighbourhood names.
//
// They are in TRACKS/ROUTESL4RA/PathsFreeRoam.bin, copied as-is from the PC
// install: one 0x80034147 container (TrackPathManager::Loader, Speed.elf
// 0x802016E8) with two sub-chunks:
//
//   0x0003414A  the zone list, variable-length records (671 of them)
//   0x0003414D  the barrier gates, 0x24-byte records (1788)
//
// Only the zones are read here; gps.c and race.c read the gates.
//
// A zone record, 0x44 bytes plus the polygon (field widths from the byte swaps
// the GameCube loader does, 0x80201A88 .. 0x80201BB8):
//
//   +0x00 u32       type, one of TrackPathZoneType below
//   +0x04 float[2]  entry point: where the car is put, and where the world-map
//                   marker goes. Not always inside the polygon.
//   +0x0C float[2]  entry facing, a unit vector
//   +0x14 float     entry point Z: the height UpdateTriggerEffects
//                   (SPEED2.EXE 0x605780) stands a zone's marker effects at;
//                   0 means ask the ground (SetEffectLocation, 0x6054b0)
//   +0x18 u8        a small enum, 0..2; +0x19 is always 0
//   +0x1A u16       unread here (the loader swaps it, so it is a short)
//   +0x20 float[2]  bbMin, the polygon's own XY extent
//   +0x28 float[2]  bbMax
//   +0x30 u32       data handle -- the key that names what this zone opens
//   +0x34 s32       entry point X, rounded to metres
//   +0x38 s32       entry point Y
//   +0x3C u32       unread here
//   +0x40 s16       numPoints
//   +0x42 s16       stride, the whole record's size in bytes
//   +0x44 float[2][numPoints]  the polygon, XY
//
// In the shipped file every stride is 0x44 + 8 * numPoints, every box is the
// polygon's own extent, and the list is sorted ascending by type, which is what
// TrackPathManager::FixupPointers (0x80201DC4) assumes for its per-type index.
//
// What the handle at +0x30 names
// ------------------------------
// It is matched against the career tables in GLOBALB.BUN
// (FindTrackPathZoneByDataHandle, 0x801215BC, scans types 13..15):
//
//   RACE_START_TRIGGER  196 zones -> chunk 0x34A11, CareerEventData, stride 0x88
//   SHOP_TRIGGER         23 zones -> chunk 0x34A12, stride 0xA0
//   SMS_TRIGGER          56 zones -> chunk 0x34A17, stride 0x14
//   BANK_TRIGGER         59 zones -> chunk 0x34A1E, stride 0x0C
//
// Not every race handle is in 0x34A11: 123 of the 196 are, and 30 more are in
// 0x34A16. NEIGHBOURHOOD handles are in none of the BUNs;
// GetNeighbourhoodNameInfo (0x801F3F1C) resolves those in retail.
//
// One handle outside those tables: the shipped data's single RESET_TO_POINT
// (zone 0 of every Paths file, a polygon over the south of Bayview) carries
// 0x728558D7, bStringHash("PCDEMO") -- the PC demo's fence. The PC build's
// MaybeResetToTrackPathZone (SPEED2.EXE 0x5FBE00) skips it; race.c does too.
//
// A race zone's handle is NOT the `eventId` at +0x08 of a career event record
// (eventdb.h; FindCareerEventDataByHandle, 0x80121634, compares that one). It is
// the other handle, at the record's +0x28.

typedef enum {
	TPZ_NO_WRONG_WAY = 0,
	TPZ_WRONG_WAY,
	TPZ_RESET,
	TPZ_RESET_TO_POINT,
	TPZ_GUIDED_RESET,
	TPZ_TUNNEL,
	TPZ_OVERPASS,
	TPZ_OVERPASS_SMALL,
	TPZ_DRIFT_GATE,
	TPZ_DRIFT_HOT_SPOT,
	TPZ_TUTORIAL,
	TPZ_SHORTCUT,
	TPZ_STREAMER_PREDICTION,
	TPZ_RACE_START_TRIGGER,
	TPZ_SHOP_TRIGGER,
	TPZ_SHOWCASE_TRIGGER,
	TPZ_TRAFFIC_TYPE,
	TPZ_NEIGHBOURHOOD,
	TPZ_SMS_TRIGGER,
	TPZ_BANK_TRIGGER,
	TPZ_GARAGE,
	TPZ_TYPE_COUNT
} TrackPathZoneType;

// A type's retail name (TrackPathZoneTypeNames, 0x8036FD14), for the debug
// readout. NULL past TPZ_TYPE_COUNT.
const char* trackpath_type_name(u32 type);

// The shipped record, read in place, so it is packed and its size is checked by
// the _Static_assert in trackpath.c. Fields are described above.
typedef struct __attribute__((packed)) {
	u32   type;
	float entry[2];
	float dir[2];
	float entryZ;       // +0x14, see above
	u8    kind;         // +0x18, 0..2
	u8    pad19;
	u16   unk1A;
	u8    unk1C[4];
	float bbMin[2];
	float bbMax[2];
	u32   unk30[4];     // [0] is the data handle; [1],[2] the rounded entry
	s16   numPoints;
	s16   stride;
	// float points[numPoints][2] follows.
} TrackPathZone;

#define TPZ_HEADER_BYTES 0x44

// The zone's polygon, numPoints pairs of XY. Valid while the TrackPaths that
// owns the zone is open.
static inline const float* trackpath_points(const TrackPathZone* z) {
	return (const float*)((const u8*)z + TPZ_HEADER_BYTES);
}
// The key that names what the zone opens, see above.
static inline u32 trackpath_handle(const TrackPathZone* z) {
	return z->unk30[0];
}

typedef struct TrackPaths TrackPaths;

// Opens a Paths file and reads its zones. NULL when the file is absent or
// malformed, which only means there are no triggers; free roam has to keep
// working without them. `log` may be NULL.
TrackPaths* trackpath_open(const char* path, void (*log)(const char* msg));
void        trackpath_close(TrackPaths* tp);

// The first zone of `type` that (x, y) is inside, NULL for none
// [TrackPathManager::FindZone, 0x802023C4]. Zones can overlap: pass the last
// answer as `after` to go on from there, NULL to start.
const TrackPathZone* trackpath_find(const TrackPaths* tp, float x, float y,
	u32 type, const TrackPathZone* after);

// Every zone of one type, in file order, for the map layer and the debug
// readout. `*outCount` may be 0.
const TrackPathZone* trackpath_first(const TrackPaths* tp, u32 type,
	int* outCount);

// Walks from one zone to the next of the same type (the records are variable
// length, so pointer arithmetic will not do it). NULL past the last.
const TrackPathZone* trackpath_next(const TrackPaths* tp,
	const TrackPathZone* z);

int trackpath_zone_count(const TrackPaths* tp);
int trackpath_type_count(const TrackPaths* tp, u32 type);
