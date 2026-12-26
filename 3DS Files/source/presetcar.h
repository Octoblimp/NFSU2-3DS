#pragma once
#include <3ds.h>
#include <stdbool.h>

// NFSU2's preset rides: the fixed, fully built cars the game ships for its own use, such
// as the frontend's DDAY_PLAYER_CAR, the demo and AI cars, and the crew and celebrity cars
// (CALEB_GTO, SNOOP_DOGG, ...).
//
// They are the top-level chunk 0x00030220 of GLOBAL/GLOBALB.BUN: 32 records right after
// the 8-byte chunk header (loader SPEED2.EXE:0x61C3C0). The engine finds one by the hash
// of its name (0x61C460) and puts it on a ride (0x637270).
//
// Record layout (0x338 bytes):
//   +0x000 u32[2]    list links (runtime only)
//   +0x008 char[32]  car type name, "350Z" -- FUN_00505450 of it is the car
//                    record's nameHash (cardb.h +0x0D0)
//   +0x028 char[32]  preset name, "DDAY_PLAYER_CAR"
//   +0x048 s32       performance package, or -1 for the per-upgrade bytes at
//                    +0x2F4 -- what FillWithPreset installs
//   +0x04C u32[0xAA] one part-name hash per *GC* slot -- CarSlotId - 1, the
//                    numbering Render uses -- 0 = the slot is emptied, 1 = the
//                    slot keeps whatever part the ride had
//   +0x2F4 s8[0x44]  per-upgrade bytes: 1 in, 0 out, -1 left as the ride has it.
//                    Unused by the shipped presets, as none has -1 at +0x048.

#define PRESETCAR_RECORD_SIZE 0x338
#define PRESETCAR_GC_SLOTS    0xAA
#define PRESETCAR_PERF_PARTS  0x44   // PERFDB_NUM_PARTS

// One more than the GC slots: the parts array below is indexed by CarSlotId,
// like a save's PresetCarSlot array, with [0] the car type as a save has it.
#define PRESETCAR_SLOTS (PRESETCAR_GC_SLOTS + 1)

// CarSlotId BASE_PAINT, the body colour part, looked up in PAINT.nfsp like a save's.
#define PRESETCAR_SLOT_BASE_PAINT 0x40

// One preset ride.
typedef struct {
	char car[32];   // +0x008
	char name[32];  // +0x028
	u32 carHash;    // presetcar_hash(car), the car record's nameHash
	// Part-name hashes by CarSlotId: parts[s] is the record's +0x4C + (s - 1) * 4. A 1
	// ("keep the ride's part") is passed on as it is; no shipped preset has one.
	// Unsigned int, like a save's careerParts, because carkit takes that.
	unsigned int parts[PRESETCAR_SLOTS];
	s32 perfPackage;                      // +0x048
	s8 perfParts[PRESETCAR_PERF_PARTS];   // +0x2F4
} PresetCar;

// The game's uppercase-folding string hash (SPEED2.EXE 0x505450).
u32 presetcar_hash(const char* s);

// Finds the preset whose name hashes to `nameHash` in `bunPath` (GLOBALB.BUN).
// False when the file, the chunk or the preset is missing.
bool presetcar_load(const char* bunPath, u32 nameHash, PresetCar* out);
