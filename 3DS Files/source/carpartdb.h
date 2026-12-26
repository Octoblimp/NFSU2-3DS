#pragma once
#include <3ds.h>
#include <stdbool.h>

// The visual car parts database (retail CarPartDatabase): bumpers, hoods, spoilers,
// rims, paints, vinyls and their colours, about 12,000 records in GLOBALB.BUN.
// Answers "which parts can this car wear in this slot"; rideinfo.h dresses cars
// with it. It is big, so load it when needed and free it after.
//
// Where it lives, all little-endian and read as it lies:
//
//   0x00034607             CAR_SLOT_ID -> the two car types a slot's parts
//                          are filed under (GetTypesFromSlot): 0xAA pairs of
//                          u32, 0xFFFFFFFF meaning "the car's own", then
//                          {car, slot, type0, type1} overrides to the end.
//   0x80034602 container   the database proper, children back to back:
//     0x00034603           header; u32 [8] the attribute count, [14] the
//                          part count
//     0x00034606           the name strings
//     0x0003460C           attribute lists: u16 count, then u16 indices
//     0x00034605           attributes, 8 bytes {key, value}
//     0x0003460B           the car-type name hashes a part's +7 indexes
//     0x00034604           the parts, 14 bytes each (CARPARTDB_PART_*)
//
// The part records are sorted by their car-type byte. Retail binary-searches them;
// this keeps the first record of each type instead. tools/stockparts_pack.py's Db
// is the same reader in Python, and tools/randomride_check.py the RideInfo on it.

// CAR_SLOT_ID, the GameCube numbering: a save's PresetCarSlot index is one
// more (profile_save.h PROFILE_CAR_SLOTS).
#define CARPARTDB_SLOTS 0xAA

// Any upgrade level, NewGetCarPart's -1.
#define CARPARTDB_ANY_LEVEL (-1)

// The 14-byte part record.
#define CARPARTDB_PART_SIZE  14
#define CARPARTDB_PART_HASH  0   // u32, bStringHash of the name
#define CARPARTDB_PART_PID   4   // u8, the part id GetCarPartFromSlot maps a slot to
#define CARPARTDB_PART_LEVEL 5   // u8: level << 5 | kit (or vinyl group)
#define CARPARTDB_PART_TYPE  7   // u8, index into the car-type hashes
#define CARPARTDB_PART_NAME  8   // u16, the name's offset in the strings / 4
#define CARPARTDB_PART_ATTRS 10  // u16, its attribute list

// A part is a pointer to its record inside CarPartDb::buf, NULL for none. Don't
// keep one past carpartdb_free().
typedef const u8* CarPart;

// The loaded database. The const pointers all point into `buf`.
typedef struct {
	u8* buf;               // the container's body, malloc'd
	CarPart parts;
	u32 numParts;
	const u8* strings;
	u32 stringBytes;
	const u8* attrLists;
	u32 attrListBytes;
	const u8* attrs;
	u32 numAttrs;
	const u8* carTypes;    // u32 each
	u32 numCarTypes;
	// The first record of each car-type index, numParts for none.
	u32 firstOfType[256];
	u32 slotTypes[CARPARTDB_SLOTS][2];   // the car-type hashes per slot, see 0x34607
	u32 (*overrides)[4];   // {car, slot, type0, type1}, malloc'd
	int numOverrides;
} CarPartDb;

// Reads both chunks out of `bunPath` (GLOBALB.BUN). False, with `db` empty,
// when either is missing or does not hold together.
bool carpartdb_load(const char* bunPath, CarPartDb* db);
void carpartdb_free(CarPartDb* db);

// The next part after `prev` (NULL for the first) that car `carHash` can fit in
// `slot`, optionally only the one named `partHash` (0 for any) and of upgrade
// `level` (CARPARTDB_ANY_LEVEL for any). NULL when there are no more. Leaves out
// parts marked as excluded for this car's group: Underground 1 cars, Underground 2
// cars or SUVs (retail NewGetCarPart, Speed.elf 0x80243D60).
CarPart carpartdb_get(const CarPartDb* db, u32 carHash, int slot, u32 partHash,
	CarPart prev, int level);

// The first part for the slot whose level is `level` (retail FindPartWithLevel).
CarPart carpartdb_find_with_level(const CarPartDb* db, u32 carHash, int slot, int level);

// The value of the part's first attribute keyed `key`, or `def` if it has none
// (retail GetAppliedAttribute*Param).
u32 carpartdb_attr(const CarPartDb* db, CarPart p, u32 key, u32 def);

// Field readers. All accept a NULL part.
u32 carpartdb_hash(CarPart p);
int carpartdb_level(CarPart p);   // byte +5 >> 5
int carpartdb_kit(CarPart p);     // byte +5 & 0x1F
const char* carpartdb_name(const CarPartDb* db, CarPart p);

// The game's string hash, bStringHash (seed 0xFFFFFFFF), and the form that carries
// on from an earlier hash `h`.
u32 carpartdb_string_hash(const char* s);
u32 carpartdb_string_hash_from(const char* s, u32 h);
