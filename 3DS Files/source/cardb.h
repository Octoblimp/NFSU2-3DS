#pragma once
#include <3ds.h>
#include <stdbool.h>

// The game's car database: every car's name, logo keys, engine, gearbox, chassis
// and camera data, read from GLOBAL/GLOBALB.BUN. Also builds the car list the
// car-select panel (UI_QRCarSelect) pages through.
//
// The table is the top-level bChunk 0x00034600. Its records start at the chunk
// header + 0x17, rounded down to 16 bytes, and are 0x890 bytes each, indexed by
// car type (loader SPEED2.EXE:0x636BE0, array pointer [0x8A1CCC]). The engine
// doesn't take the count from the chunk header: it uses the fixed extent 0x189E0,
// which is 46 records.
//
// Record layout, the fields this port reads (little-endian):
//   +0x000 char[32] name          "350Z", also the SECONDARY_LOGO_ key
//   +0x040 char[32] geometry path "CARS\350Z\GEOMETRY.BIN"; empty means the car
//                                 has no art on this disc
//   +0x0C0 char[32] manufacturer  "NISSAN", the CARSELECT_MANUFACTURER_ key
//   +0x0D0 dword    name hash     FEHashUpper of the name
//   +0x0DA byte     flags         bit 1 = selectable player car (0x516500)
//   +0x840 dword    carType       the record's own index, 0..45
//   +0x844 dword    kind          0 = player car, 2 = traffic
//
// Drivetrain:
//   +0x2C8 float    final drive   3.27..4.80, duplicated at +0x2CC
//   +0x2D8 dword    forward gears 4, 5 or 6
//   +0x2E0 float[8] gear ratios   [reverse, neutral, 1st..6th]; reverse is
//                                 negative and neutral is 0
//   +0x300 float    idle rpm      800 or 850
//   +0x304 float    redline rpm   6500..8000
//   +0x308 float    limiter rpm   about 500 over redline
//   +0x310 float[9] torque curve  absolute, in kN m, sampled evenly from idle to
//                                 the limiter
//
// Masses are in tonnes and inertias in tonne m^2, which is why torque is in kN m.
// The rigid body's offsets are listed above CarWheel below.

// 46 in the shipped PC data; headroom for other SKUs' tables.
#define CARDB_MAX_RECORDS 64

// SPEED2.EXE:0x516500 -- the stock list is capped at 0x30 entries.
#define CARDB_MAX_STOCK 0x30
// The car panel's row arrays: the stock list plus Customize's tuned cars
// (FEPlayerCarDB's 20 TUNED_CAR_%d slots), which the panel lists after the stock
// cars under the All Cars / My Cars filters.
#define CARDB_MAX_ROWS (CARDB_MAX_STOCK + 0x18)

// A car's engine and gearbox as stored in its record: what a gearbox and a
// tachometer need. Nothing is derived; a zero here is a zero in the data.
#define CARPERF_MAX_GEARS 6
#define CARPERF_TORQUE_POINTS 9

typedef struct {
	float finalDrive;                       // +0x2C8
	int   numGears;                         // +0x2D8, forward gears only
	float reverseRatio;                     // +0x2E0, stored negative
	float gearRatio[CARPERF_MAX_GEARS];     // +0x2E8, 1st..6th
	float idleRpm;                          // +0x300
	float redlineRpm;                       // +0x304
	float limiterRpm;                       // +0x308
	float torque[CARPERF_TORQUE_POINTS];    // +0x310, kN m (x1000 for N m)
	bool  valid;                            // false for traffic, which has no engine data
} CarPerf;

// Engine torque at `rpm` in kN m, interpolated between the nine sampled points
// and held at the end points outside idle..limiter. Returns 0 when !valid.
float carperf_torque_at(const CarPerf* p, float rpm);

// Road speed (m/s) the engine turns at `rpm` in `gear` (1..numGears, 0 =
// neutral, -1 = reverse), and the inverse. `wheelRadius` is in metres. Speeds in
// reverse are negative; the rpm is always positive, and idle in neutral.
float carperf_speed_at_rpm(const CarPerf* p, int gear, float rpm, float wheelRadius);
float carperf_rpm_at_speed(const CarPerf* p, int gear, float speed, float wheelRadius);

// The rigid body, from the same record:
//
//   +0x120 CarWheel[4]  0x30 stride, in the order FL, FR, RR, RL. Each entry is
//                       a position (+0x00 x forward, +0x04 y LEFT, +0x08 z up,
//                       all from the centre of mass), a rolling radius at +0x10,
//                       a tyre width at +0x14, and the wheel's own index 0..3 at
//                       +0x18.
//   +0x220 float        mass, in TONNES
//   +0x224 float[3]     body length, width, height, in metres
//   +0x230 float        Ixx (roll)    the inertia tensor diagonal, in tonne m^2,
//   +0x244 float        Iyy (pitch)   on a 0x14 stride with zero off-diagonals
//   +0x258 float        Izz (yaw)
//   +0x30C float        engine moment of inertia (EngineInfo +0xC, which UpdateCar
//                       divides SmoothRPMDecel by). It looks like a drag
//                       coefficient but isn't one.
//
// The stored inertia is the uniform-box tensor of the stored mass and dimensions,
// m(W^2+H^2)/12 and so on, for every record; parseChassis() checks that on load.
// Tyre friction, suspension and aero aren't here: carsim.c takes them from the
// CarPhysInfo block below.
#define CARPHYS_WHEELS 4

typedef struct {
	float pos[3];     // +0x00, metres from the CG: x forward, y LEFT, z up
	float radius;     // +0x10, rolling radius
	float tyreWidth;  // +0x14
} CarWheel;

// The parsed rigid body, in SI units.
typedef struct {
	float mass;             // kg -- converted from the record's tonnes
	float length, width, height;   // m, the body box
	float inertia[3];       // kg m^2 -- roll, pitch, yaw
	CarWheel wheel[CARPHYS_WHEELS];

	// Derived from the wheel array.
	float wheelbase;
	float trackFront, trackRear;
	float cgToFront, cgToRear;   // both positive
	float wheelRadius;           // mean of the four, for the gearing maths

	// +0x30C, really the engine inertia rather than drag (see above). Filled in,
	// but nothing reads it.
	float dragCoef;

	bool valid;             // passed all of parseChassis()'s sanity checks
} CarChassis;

// Retail's whole physics block, kept raw. The record is Speed.elf's CarTypeInfo,
// and its CarPhysicsInfo is the 0x2B0 bytes from +0x110 (RebuildPhysicsInfo
// 0x801C89A8): CG offset, the four WheelInfo, both TireInfo, the RigidBodyInfo,
// both SuspensionInfo, DriveTrainInfo, EngineInfo, AeroInfo, the control block and
// the speed governor. docs/retail_car_physics.md has every offset; carsim.c reads
// them relative to the start of this block (its CPI_* names).
//
// For a player car (kind 0) cardb_load() stores the stock BUILD of the block, not
// the shipped bytes, because the build is what retail drives (ridephys.h).
// Traffic records keep the shipped block.
#define CARPHYS_CPI_OFFSET 0x110
#define CARPHYS_CPI_SIZE   0x2B0

typedef struct {
	u8 raw[CARPHYS_CPI_SIZE];
	// CarTypeInfo +0xD8 (s8): retail's RigidBody+0x148 / Engine+0x74, which
	// adds 5% torque and 3% to the governor. Zero on every shipped car.
	s8 boostFlag;
	bool valid;
	// The car's default collision hull (carhull.h): hullN vertices, three
	// floats each, model space; NULL and 0 without GLOBAL/CARHULLS.nfsg.
	// Retail's CarCollisionBody is this polytope, not the body box above.
	const float* hull;
	int hullN;
} CarPhysInfo;

// One camera point of view out of the record's CameraInfo, CarTypeInfo +0x720
// (Speed.elf Car::GetPov 0x80224160 / CameraInfo::GetPov 0x8005FCE8): a count
// at +0, then 0x10-byte POVs from +0x10 laid out {s16 type, u16 angle, float x,
// float z, float y}. The eye is in the car's own frame (x front, y left, z up,
// metres from the record origin) and `angle` tips the look down, in
// 1/65536ths of a turn. Every shipped car carries all six types.
#define CARDB_POV_MAX 6
#define CARDB_POV_FAR_CHASE 0   // the default: PlayerSettings camera 3
#define CARDB_POV_NEAR_CHASE 1
#define CARDB_POV_BUMPER 2
#define CARDB_POV_IN_CAR 3
#define CARDB_POV_HOOD 4
#define CARDB_POV_HIGH_CHASE 5

typedef struct {
	s16 type;
	u16 angle;
	float eye[3];   // x, y, z -- reordered from the record's x, z, y
} CarPov;

typedef struct {
	char name[32];         // +0x000
	char manufacturer[32]; // +0x0C0
	u32 nameHash;          // +0x0D0
	u8 hasGeometry;        // 1 when the +0x040 path isn't empty
	// The folder in the +0x040 geometry path, i.e. the "350Z" of
	// "CARS\350Z\GEOMETRY.BIN". tools/car_pack.py names its output after it, so
	// this is the key for loading the car's 3D model off the SD card. Empty when
	// hasGeometry is 0.
	char geomDir[32];
	u8 flags;              // +0x0DA
	// +0x0DC..+0x0DE, signed: the rims the car takes. GetRandomWheel
	// (Speed.elf 0x80246D94) keeps a wheel part whose OUTER_RADIUS is
	// wheelOuter and whose INNER_RADIUS lies in wheelInnerMin..Max.
	s8 wheelOuter;
	s8 wheelInnerMin;
	s8 wheelInnerMax;
	int carType;           // +0x840
	int kind;              // +0x844
	// +0x84C, the stock body paint part, which SetStockParts (Speed.elf
	// 0x80244784) puts in the BASE_PAINT slot: the paint a car leaves the car lot
	// in. +0x850 is an alternative (set 1) that nothing in career asks for.
	u32 stockPaint;
	// Traffic cars (kind 2) only. trafficWeight (+0x854), one per zone traffic
	// type (TrackPathZone +0x3C): how likely
	// StreamingTrafficCarManager::Update is to pick this car there.
	// trafficNoLoad (+0x859): non-zero where it must not be loaded in that zone
	// type. skinCount (+0xD9) and skins (+0x880): the car's skin numbers, 1-based
	// (the <CAR>_SKINn textures), which CarTypeInfo::GetRandomSkin (0x802441D4)
	// draws from.
	#define CARDB_TRAFFIC_ZONE_TYPES 5
	#define CARDB_MAX_SKINS 8
	u8 trafficWeight[CARDB_TRAFFIC_ZONE_TYPES];
	u8 trafficNoLoad[CARDB_TRAFFIC_ZONE_TYPES];
	s8 skinCount;
	s8 skins[CARDB_MAX_SKINS];
	CarPerf perf;          // the +0x2C8..+0x330 drivetrain block
	CarChassis chassis;    // the +0x120..+0x258 rigid body
	CarPhysInfo phys;      // the +0x110..+0x3C0 retail physics block
	CarPov pov[CARDB_POV_MAX];   // the +0x720 CameraInfo
	int povCount;
	// CarHudInfo (+0x7F0) +4..+0x10, the tach needle's sweep in degrees:
	// [0]/[1] the start and end CalcAngleForRPMDrag takes with more than one
	// player, [2]/[3] the one-player drag tach's (Speed.elf 0x8010D000). The
	// second pair is -43/43 on every PC record.
	float hudAngle[4];

	// The car's performance measure, stock and fully upgraded: the first and last
	// rows of its table in the 0x80034A30 container (see cardb_perf_measure).
	// Raw values; cardb_perf_measure() puts them on the 0..10 axis. measureValid
	// is false for traffic, whose table is one empty row.
	float measureStock;
	float measureMax;
	bool  measureValid;
	// Where the whole table sits in GLOBALB.BUN and how many rows it has, for
	// cardb_read_perf_rows(): the AI's MatchPerformance searches every row.
	long  perfRowsAt;
	int   perfRowCount;

	// The stock car's three bar ratings in RIDEPHYS_RATING_* order (accel, top
	// speed, handling), 0.03..1, computed by ridephys.c with nothing installed.
	float rating[3];
	bool  ratingValid;
} CarRec;

#define CARDB_EXTREMA_FLOATS 30

// The loaded database. Big, so callers copy out what they need (CarRow) and free it.
typedef struct {
	CarRec recs[CARDB_MAX_RECORDS];
	int count;

	// The slowest and fastest measure in the fleet (Extrema +0x28 and +0x2C,
	// Speed.elf 0x803DDA64/68), which every normalized measure is scaled by.
	float measureLo, measureHi;
	bool  measureOk;

	// All of Extrema (0x803DDA3C), the 0x34A32 chunk's 30 floats: the fleet
	// ranges every rating is normalised by (ridephys.h).
	float extrema[CARDB_EXTREMA_FLOATS];
	bool  extremaOk;

	// The file offset of record 0 in GLOBALB.BUN, for cardb_read_compleat().
	long recBase;
} CarDb;

// Frontend context values the engine keeps in global 0x850078 (see trackdb.h).
// UI_QRCarSelect is shared by several modes and tells them apart by this.
#define CARDB_CTX_QUICKRACE 0x2
#define CARDB_CTX_SPLITSCREEN 0x4
#define CARDB_CTX_ONLINE 0x8          // 0x200 is LAN, see TRACKDB_CTX_LAN
#define CARDB_CTX_CUSTOMIZE 0x20
#define CARDB_CTX_ONLINE_CARSEL 0x100 // online's car select (lan-lobby-pc-re.md)
#define CARDB_CTX_LAN 0x200

// Car-filter bits, from the per-player filter global 0x83AAC0; each has its own
// FILTERTYPE label (cardb_filter_label_hash).
#define CARDB_FILTER_STOCK 0x1
#define CARDB_FILTER_MY_CARS 0x2
#define CARDB_FILTER_CAREER 0x4
#define CARDB_FILTER_SPONSOR 0x8
#define CARDB_FILTER_RANKED 0x10
#define CARDB_FILTER_ALL 0x3

// One built row of the car panel, in the engine's own order.
typedef struct {
	int carType;   // index into the record array; the value a pick commits
	u32 badgeHash; // CarBadge texture -- SPEED2.EXE:0x511E60(carType, 0)
	u32 logoHash;  // ManufacturerLogo texture -- 0x511E60(carType, 1)
	// CarRec::geomDir, so the 3D model can be loaded without keeping the CarDb.
	char geomDir[32];
	// The record's stock ratings (CarRec::rating), for the stats plate's bars.
	float rating[3];
	bool  ratingValid;
	// CarRec::nameHash and ::stockPaint, so a stock row's car can be built the
	// way FEStockCar::BuildRide builds it, also without the CarDb.
	u32 nameHash;
	u32 stockPaint;
	// Which kind of car the row shows; each is -1 when it doesn't apply, and
	// cardb_build_rows() leaves all three at -1 (a stock row).
	signed char tunedSlot;   // the profile's tuned-car slot (Customize's My Cars)
	signed char careerSlot;  // the profile's career slot (Quick Race's Career view)
	signed char sponsorIdx;  // index into DefaultSponsorCars' list (Sponsor view)
} CarRow;

// Loads the car table and the performance-config container from `bunPath`
// (GLOBAL/GLOBALB.BUN), without reading the whole ~8MB file. False when the file
// or the table is missing.
bool cardb_load(const char* bunPath, CarDb* out);

// Reads the CompleatCarPhysicsInfo of car `carType` off the card into `out`:
// RIDEPHYS_COMPLEAT_SIZE bytes from CarTypeInfo +0x110, the stock physics and
// every upgrade target, for building a car with parts fitted. Not kept in CarRec
// because only the car being shown needs it, and 46 of them would add 40 KB.
bool cardb_read_compleat(const char* bunPath, const CarDb* db, int carType, u8* out);

// Reads the car's whole performance-config table (sub-chunk 0x34A31, see below)
// into `rows`, CARDB_PERF_ROW_SIZE bytes a row, at most `maxRows` of them. Returns
// the number read, 0 for a car with no table. Row 0 is stock and the rows climb to
// fully upgraded. Each is a PhysicsUpgradePackedSpec: the measure at +0x00, and at
// +0x05 the installed-part bits UnpackUpgradeInfo (Speed.elf 0x801C417C) reads,
// bit 7 - (id & 7) of byte id >> 3.
#define CARDB_PERF_ROW_SIZE 0x10
#define CARDB_PERF_MAX_ROWS 64
int cardb_read_perf_rows(const char* bunPath, const CarDb* db, int carType, u8* rows,
	int maxRows);

// A stock car's performance measure on the 0..10 axis every comparison in the
// game is made on (retail RidePhysicsInfo::GetPerformanceMeasure, Speed.elf
// 0x801C7EF8, normalized):
//
//     (raw - Extrema[0x28]) / (Extrema[0x2C] - Extrema[0x28]) * 10
//
// Returns -1 for "no measure": a traffic car, or a file without the container.
//
// The raw figures ship with the game, so nothing has to be simulated
// (LoaderPerformanceConfigChunk 0x801C3688):
//
//   0x80034A30  the container, in GLOBALB.BUN
//   0x00034A31  one per car in FILE ORDER, at most 0x2E: the n-th sub-chunk is
//               car type n. Payload: u32 row count, then that many 0x10-byte
//               rows whose first float is the measure at that upgrade level.
//               Row 0 is stock, the last row fully upgraded.
//   0x00034A32  Extrema: 30 floats of fleet ranges, of which [10] and [11] are
//               the measure's.
//   0x00034A33  0x10C-byte records; not read here.
float cardb_perf_measure(const CarDb* db, int carType);
// The top of the 0..10 axis (Speed.elf 0x80332BE0).
#define CARDB_MEASURE_SCALE 10.0f

// The build region, which decides the cars shipped and the names on their badges
// (retail global [0x864F24], getter SPEED2.EXE:0x570A30). 0 = US, retail PC's; 1
// and 5..9 = Europe; 2 = Korea; 3 = Japan; 4 = Taiwan; 10 = Korea (English); 11 =
// China; 12 = Thailand (country codes from 0x5712A0).
#define CARDB_REGION_MAX 12
// PORT: Region=all, no retail region. Every region's cars ship; where the regions
// disagree about a car (its badge, its logo, its career unlock, whether it is a
// starter) the US arm wins, and the two cars the US build does not ship (the 106
// and the Corsa) take the European one. The AI picks from both retail lists, and
// the Best Buy vinyl stays available.
#define CARDB_REGION_ALL 13
int cardb_build_region(void);
// PORT: sets the region from the config's Region key. Out of range means 0.
void cardb_set_build_region(int region);
// PORT: the retail region whose arm a per-car table takes for this car: `region`
// itself, or under CARDB_REGION_ALL 0 (US), or 1 (Europe) for a car region 0 does
// not ship.
int cardb_region_for_car(int region, int carType);

// Does this build region ship this car (SPEED2.EXE:0x5022C0)? `debugUnlockAll` is
// the engine's debug global 0x838464, which forces "yes"; no shipped path sets it,
// so pass false. It is not cardb_build_rows()'s unlockAll: using that here would
// list cars the disc does not ship.
bool cardb_region_allows(int carType, int buildRegion, bool debugUnlockAll);

// The texture hash of a car's badge, or with `manufacturer` its maker's logo,
// under the region's own names (SPEED2.EXE:0x511E60).
u32 cardb_logo_hash(const CarRec* r, int buildRegion, bool manufacturer);

// FEHashUpper("GENERICPLACEHOLDER"), the texture shown when a car's badge or logo
// is not in the pack (as 0x4B2310 does).
u32 cardb_placeholder_hash(void);

// The English.bin key of the car's display name, the hash of "CAR_NAME_<name>"
// ("CAR_NAME_TIBURON" -> "Hyundai Tiburon GT") (retail GetCarModelNameHash,
// Speed.elf 0x8011D80C).
u32 cardb_name_label_hash(const CarRec* r);

// The unlock-filter mask for a frontend context (SPEED2.EXE:0x497DA0).
u32 cardb_unlock_filter(int frontendCtx);

// English.bin key for the FILTERTYPE field, "Stock Cars", "My Cars" and so on
// (the tail of SPEED2.EXE:0x4B2310).
u32 cardb_filter_label_hash(u32 filter);

// Builds the panel's list of stock cars, in car-type order: every selectable
// player car with art that the region ships (SPEED2.EXE:0x516500 + 0x4E22E0).
// `unlockAll` is not used yet, see cardb.c. Returns the number of rows written,
// at most `maxRows`.
int cardb_build_rows(const CarDb* db, int frontendCtx, int buildRegion,
	bool unlockAll, CarRow* rows, int maxRows);
