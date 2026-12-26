#pragma once
#include <3ds.h>
#include <stddef.h>

// The performance package database: what a performance part is, what it costs,
// which brands sell it, and when the career lets you have it.
//
// Read from three sub-chunks of the 0x80034A10 container in GLOBALB.BUN that eventdb.h
// also reads (loader LoaderMostWantedCareerChunk, Speed.elf 0x80123520):
//
//   0x34A14  35 records of 0x44:  the brands
//   0x34A15  30 records of 0x17C: the packages, up to four parts each
//   0x34A1C  86 records of 0x28:  the unlock table

// ---------------------------------------------------------------------------
// Chunk ids and strides
// ---------------------------------------------------------------------------
#define PERFDB_CONTAINER_TYPE 0x80034A10u
#define PERFDB_BRAND_CHUNK    0x00034A14u
#define PERFDB_PACKAGE_CHUNK  0x00034A15u
#define PERFDB_UNLOCK_CHUNK   0x00034A1Cu

#define PERFDB_BRAND_SIZE   0x44
#define PERFDB_PACKAGE_SIZE 0x17C
#define PERFDB_PART_SIZE    0x5C
#define PERFDB_UNLOCK_SIZE  0x28

// Array bounds, with some room over the shipped counts. A file with more records is cut
// off at these.
#define PERFDB_MAX_BRANDS   48
#define PERFDB_MAX_PACKAGES 48
#define PERFDB_MAX_UNLOCKS  128

// Parts per package: the record has room for exactly four.
#define PERFDB_MAX_PARTS 4
// Per part: brands that sell it, upgrade values, parts it replaces, parts it requires.
#define PERFDB_MAX_PART_BRANDS 8
#define PERFDB_MAX_PART_UPGRADES 4
#define PERFDB_MAX_PART_REPLACES 5
#define PERFDB_MAX_PART_REQUIRES 2

// Performance part ids (ePhysicsPerformanceParts) run 0..67. A car keeps one installed
// byte per id, so this is also the size of every per-part array here.
#define PERFDB_NUM_PARTS 68

// ---------------------------------------------------------------------------
// ePerfPackageTypes
// ---------------------------------------------------------------------------
// The order is the data's, not the shop screen's, which lists Engine first.
typedef enum {
	PERF_PKG_WEIGHT_REDUCTION = 0,
	PERF_PKG_TRANSMISSION     = 1,
	PERF_PKG_NITROUS          = 2,
	PERF_PKG_ENGINE           = 3,
	PERF_PKG_TURBO            = 4,
	PERF_PKG_SUSPENSION       = 5,
	PERF_PKG_BRAKES           = 6,
	PERF_PKG_ECU              = 7,
	PERF_PKG_TIRES            = 8,
	// The hidden junkman parts (56..67): free, brandless and with no name string, so
	// the category list leaves this type out.
	PERF_PKG_JUNKMAN          = 9,
	PERF_NUM_PKG_TYPES        = 10,
} ePerfPackageTypes;

// Upgrade levels that have packages. Level 0 is stock.
#define PERFDB_LEVEL_MIN 1
#define PERFDB_LEVEL_MAX 3

// ---------------------------------------------------------------------------
// The records
// ---------------------------------------------------------------------------

// One performance part (0x5C bytes in the file).
typedef struct {
	u32   partId;    // +0x00, 0..67
	u32   nameHash;  // +0x04, English.bin key of the display name
	u32   price;     // +0x08, dollars
	u32   numBrands; // +0x0C, entries used in brand[]
	u32   brand[PERFDB_MAX_PART_BRANDS];       // +0x10, PerfBrand::hash values
	float upgrade[PERFDB_MAX_PART_UPGRADES];   // +0x30, what it adds; -1.0 = unused
	s32   replaces[PERFDB_MAX_PART_REPLACES];  // +0x40, part ids, -1 = none
	s32   requires[PERFDB_MAX_PART_REQUIRES];  // +0x54, part ids, -1 = none
} PerfPackagePart;

// One package: the parts of one type at one level (0x17C bytes in the file).
typedef struct {
	u32 type;  // an ePerfPackageTypes
	u32 level; // 1..3
	u32 numParts;
	PerfPackagePart part[PERFDB_MAX_PARTS];
} PerformancePackage;

// One brand (0x44 bytes in the file).
typedef struct {
	char name[32];    // +0x00, e.g. "DC"
	char display[32]; // +0x20, the shown form
	u32  hash;        // +0x40, what a part's brand[] holds
} PerfBrand;

// What it takes to unlock one level of an entity. 0x0C bytes, from +0x04 in the record.
typedef struct {
	u16 ratingMin;
	u16 ratingMax;
	u8  kind; // see PERFDB_UNLOCK_*
	u8  level;
	u16 pad;
	u32 arg;  // depends on the kind, see below
} PerfUnlockLevel;

// The kinds (CalculateIfUnlocked, Speed.elf 0x8012DFB0). Any other value counts as always
// unlocked.
#define PERFDB_UNLOCK_ALWAYS   0
// `arg` is a shop handle: IsShopEnterable(FindShopDataDescByHandle(arg)).
#define PERFDB_UNLOCK_SHOP     1
// `arg` packs a stage in its high half and a race count in its low half:
// GetNumWorldRacesCompleted(stage) >= count.
#define PERFDB_UNLOCK_WORLD    2
// The same packing against GetNumURLRacesCompleted.
#define PERFDB_UNLOCK_URL      3
// The same packing against GetNumSponsorRacesCompleted.
#define PERFDB_UNLOCK_SPONSOR  4

#define PERFDB_UNLOCK_STAGE(arg) ((int)((s32)(arg) >> 16))
#define PERFDB_UNLOCK_COUNT(arg) ((int)((arg) & 0xFFFFu))

// An unlockable entity and its three levels (0x28 bytes in the file). The table is in
// entity order, so entity n is record n - 1.
typedef struct {
	u32             entity;
	PerfUnlockLevel level[3];
} PerfUnlockRec;

// Entities run 1..0x56 (eUnlockablePartEntity).
#define PERFDB_NUM_UNLOCK_ENTITIES 0x56

// The loaded database.
typedef struct {
	int         numBrands;
	PerfBrand   brands[PERFDB_MAX_BRANDS];
	int         numPackages;
	PerformancePackage packages[PERFDB_MAX_PACKAGES];
	int         numUnlocks;
	PerfUnlockRec unlocks[PERFDB_MAX_UNLOCKS];
} PerfDb;

// ---------------------------------------------------------------------------
// Loading and lookup
// ---------------------------------------------------------------------------

// Reads the three tables from the first 0x80034A10 container in `bunPath`; the engine
// ignores any later copy (see eventdb.h). False only when the container is missing or
// unreadable. A table that isn't in it is left empty.
bool perfdb_load(const char* bunPath, PerfDb* out);

// The package of a type and level, or NULL (GetPerformancePackage, Speed.elf 0x80122970).
const PerformancePackage* perfdb_package(const PerfDb* db, int type, int level);

// FindPerfPackageForPerfPart (0x801228FC): the package that contains this part.
const PerformancePackage* perfdb_package_for_part(const PerfDb* db, int partId);

// The brand record for a hash a part's brand[] holds, or NULL.
const PerfBrand* perfdb_brand(const PerfDb* db, u32 hash);

// The unlockable entity for a package type, 0 for none (MapPerfPackageToUnlockable
// 0x8012ED7C), and the unlock record of an entity, or NULL (FindUnlockablePartData
// 0x8012DF30).
int perfdb_type_to_entity(int type);
const PerfUnlockRec* perfdb_unlock(const PerfDb* db, int entity);

// One past the highest package level on sale: 4, except in the CC_MEGALOW performance
// shop, which stops at level 2. The handle is that of the shop the player is in
// (GetEndPerfPackageEnum, Speed.elf 0x80171D8C).
#define PERFDB_CC_MEGALOW_HASH 0x7FC8D0D0u
int perfdb_end_package_level(u32 currentShopHandle);

// ---------------------------------------------------------------------------
// Availability
// ---------------------------------------------------------------------------
// Unlock filter bits (eUnlockFilters, picked by GetPartUnlockFilter 0x8017107C); a part
// passes if any set bit accepts it.
//   CAREER     already bought. The crib uses this alone.
//   ONLINE     opened by the unlock table. A shop uses CAREER|ONLINE.
//   QUICKRACE  opened by a performance cheat code.
#define PERF_FILTER_QUICKRACE 1
#define PERF_FILTER_CAREER    2
#define PERF_FILTER_ONLINE    4

// What the availability rules need from the career. The caller fills it in, so perfdb.c
// doesn't depend on the profile or the event database. Pointers may be NULL, meaning
// nothing owned, nothing installed or no shop enterable. The race counts are races won
// per career stage (see ProfileStageInfo in profile_save.h).
#define PERFDB_NUM_STAGES 8

// Can the player enter the shop with this handle (IsShopEnterable, 0x801243B8)?
typedef bool (*PerfShopEnterableFn)(void* user, u32 shopHandle);

typedef struct {
	u32  filter;         // PERF_FILTER_* bits
	const u8* owned;     // 16 bytes: bit `id & 7` of byte `id >> 3`
	const u8* installed; // PERFDB_NUM_PARTS bytes
	int  worldRaces[PERFDB_NUM_STAGES];
	int  urlRaces[PERFDB_NUM_STAGES];
	int  sponsorRaces[PERFDB_NUM_STAGES];
	u32  currentShopHandle; // the shop walked into, 0 for none (the crib)
	PerfShopEnterableFn shopEnterable;
	void* user;          // passed to shopEnterable
} PerfUnlockCtx;

// Has the player bought the part (0x801359A8), and is it on the car (0x801C4270)?
bool perfdb_owns_part(const PerfUnlockCtx* ctx, int partId);
bool perfdb_part_installed(const PerfUnlockCtx* ctx, int partId);

// Is this level of an entity unlocked by the unlock table (0x8012DFB0)?
bool perfdb_entity_unlocked(const PerfDb* db, const PerfUnlockCtx* ctx,
	int entity, int level);

// May the player pick this package under ctx->filter? The CAREER bit asks for only one of
// its parts to be owned (CarCustomizeManager::IsPerfPackageAvailable 0x801711B0).
bool perfdb_package_available(const PerfDb* db, const PerfUnlockCtx* ctx,
	int type, int level);

// The same for a single part (0x8012FD2C).
bool perfdb_part_available(const PerfDb* db, const PerfUnlockCtx* ctx, int partId);

// True if no level of the type is available, so its row is drawn locked (AddCategory
// 0x80171DEC).
bool perfdb_category_locked(const PerfDb* db, const PerfUnlockCtx* ctx, int type);

// ---------------------------------------------------------------------------
// Price
// ---------------------------------------------------------------------------
// What a package costs now (GetPerfPackageCost, Speed.elf 0x80129648). Only parts neither
// installed nor bought are counted. Two or more of them get a bundle discount, 10% or in
// the CC_MEGALOW shop 20%; a single one is full price.
typedef struct {
	int full;    // before any discount
	int cost;    // what the player pays
	int savings; // full - cost
	int numNotOwned;  // parts still to buy
} PerfPackageCost;

void perfdb_package_cost(const PerfDb* db, const PerfUnlockCtx* ctx,
	int type, int level, PerfPackageCost* out);

// English.bin keys for the discount label.
#define PERFDB_STR_DISCOUNT_10 0x6DA17A25u // "10%% Discount:"
#define PERFDB_STR_DISCOUNT_20 0x66559034u // "20%% Discount:"
// What RefreshHeader prints in the cost and savings fields when the value is 0.
#define PERFDB_STR_NA          0xA4C02484u // "n/a"

// English.bin key of a category's header, 0 for the junkman type (0x801736C0).
u32 perfdb_type_name_hash(int type);

// ---------------------------------------------------------------------------
// Installing
// ---------------------------------------------------------------------------
// `installed` is the car's own array of PERFDB_NUM_PARTS bytes.

// The part record for a part id, or NULL.
const PerfPackagePart* perfdb_part(const PerfDb* db, int partId);

// Fits or removes a part and returns how many parts changed, 0 for none. Fitting needs
// every part it requires: those are fitted first with `autoRequires`, otherwise it
// refuses. Parts it replaces come off (InstallPerfPart, Speed.elf 0x801C4338).
int perfdb_install_part(const PerfDb* db, u8* installed, int partId,
	bool install, bool autoRequires);

// Removes every part of a type (CarCustomizeManager::ResetToStockPerf 0x80170E70).
void perfdb_reset_to_stock(const PerfDb* db, u8* installed, int type);

// How far a type is upgraded on this car, 0..3, as a float and rounded to a level. 0 is
// stock (SetNormalizedLevel 0x801C4220, GetUpgradeLevel 0x801C41DC).
float perfdb_upgrade_value(const PerfDb* db, const u8* installed, int type);
int perfdb_upgrade_level(const PerfDb* db, const u8* installed, int type);

// The same on 0..1, which ridephys.c interpolates the car's physics by. `comp` gets the
// installed parts' upgrade values summed per component, over all three levels, and the
// return value is their average. Transmission and suspension have three components, the
// junkman type two, the rest one; unused ones are 0. When the average is out of range the
// components are clamped to 0..1 as well (ComputeUpgradeLevel, Speed.elf 0x801C466C).
#define PERFDB_UPGRADE_COMPONENTS 3
float perfdb_upgrade_components(const PerfDb* db, const u8* installed, int type,
	float comp[PERFDB_UPGRADE_COMPONENTS]);

// Would fitting this part replace an installed one of a higher level
// (IsDowngradedFromInstalled 0x80171688)?
bool perfdb_part_downgrades(const PerfDb* db, const u8* installed, int partId);
