#pragma once
#include <3ds.h>
#include <stdbool.h>
#include "perfdb.h"
#include "custtune.h"

// Builds one car's physics out of the shipped data and its fitted performance parts, and from
// that the ACCELERATION / TOP SPEED / HANDLING ratings, peak torque and power, and dyno times
// the car screens show (retail's RidePhysicsInfo).
//
// A build (RebuildPhysicsInfo 0x801C89A8) goes:
//
//   the stock CarPhysicsInfo, with each upgrade path's changes made to it
//   the junkman parts' adjustments
//   the custom tunings, if any (custtune.c)
//   the acceleration table, and the performance measure worked out from it
//
// A drag, drift or Street X race then retunes the car with ridephys_tune_for_*().
//
// Checks: tools/carrating_check.py runs the same arithmetic over GLOBALB.BUN, and its measure
// matches the shipped one for all 31 player cars. tools/ridephys_check.py runs this file on
// the PC: stock cars all match; fully upgraded, the HUMMER and ESCALADE come out 1.4% and
// 0.9% above the shipped figure, for a reason not found.
//
// The top-speed bar is rightly empty for a stock car governed at 125 mph (206, Focus,
// Corolla, Miata, the SUVs): that is the bottom of the rating's range, in retail too.

// CompleatCarPhysicsInfo, a car's block in the shipped data (CarTypeInfo +0x110). The first
// 0x2B0 bytes are the stock CarPhysicsInfo; the rest is what the upgrades move it towards and
// the junkman parts' adjustments.
#define RIDEPHYS_CPI_SIZE      0x2B0
#define RIDEPHYS_COMPLEAT_SIZE 0x610
// The fleet's lowest and highest figures, in pairs, which the ratings are scaled by: the
// floats of GLOBALB's 0x34A32 chunk.
#define RIDEPHYS_EXTREMA       30
// Entries in the acceleration table.
#define RIDEPHYS_ACCEL_SAMPLES 64
#define RIDEPHYS_PATHS         10

enum {
	RIDEPHYS_RATING_ACCEL = 0,
	RIDEPHYS_RATING_TOP_SPEED = 1,
	RIDEPHYS_RATING_HANDLING = 2,
	RIDEPHYS_RATINGS = 3
};

// One built car. Offsets are RidePhysicsInfo's.
typedef struct {
	u8 cpi[RIDEPHYS_CPI_SIZE];    // +0x24, the built CarPhysicsInfo
	float level[RIDEPHYS_PATHS];  // each upgrade path's level, 0..3
	float accel[RIDEPHYS_ACCEL_SAMPLES]; // +0x450, acceleration (m/s^2) against speed
	float accelMin, accelMax;     // +0x554 / +0x558, the speeds (m/s) the table runs over
	float measure;                // +0x08, the performance measure cars are matched by
} RidePhys;

// Builds a car from its shipped block `compleat` (RIDEPHYS_COMPLEAT_SIZE bytes). `installed`
// has a byte for each of the 68 performance parts and `junkman` a flag for each of the ten
// junkman parts. A NULL `pdb` or `installed` is a stock car; a NULL `junkman`, no junkman parts.
void ridephys_build(RidePhys* out, const u8* compleat, const PerfDb* pdb,
	const u8* installed, const int* junkman);

// The same with custom tunings: `tunings` is one of the car's CUSTTUNE_SIZE-byte tuning
// blocks. The tuning step runs if any fitted part enables a tuning, even with every value at
// its default: as in retail, that still clamps the car into the tuneable ranges and re-spaces
// its gears. A NULL `tunings` is the same as ridephys_build().
void ridephys_build_tuned(RidePhys* out, const u8* compleat, const PerfDb* pdb,
	const u8* installed, const int* junkman, const u8* tunings);

// The same for a tuning screen, which goes on using the spec: `spec` stays bound to out->cpi,
// `compleat`, `installed` and `junkman`, which must all outlive it, so the custtune_*()
// calls work on the built car. After a custtune_set_value(), call ridephys_build_tuned() with
// spec->tunings to get the new acceleration table and measure.
void ridephys_build_spec(RidePhys* out, CustTune* spec, const u8* compleat, const PerfDb* pdb,
	const u8* installed, const int* junkman, const u8* tunings);

// Puts the junkman parts' adjustments on a CarPhysicsInfo (ApplyJunkmanUpgrades 0x801C4F30)
// and takes them off (RemoveJunkmanUpgrades 0x801C50CC); custtune.c takes them off around
// its work on the car's own values. As in retail, the drive split flag 1 sets is not put back.
void ridephys_apply_junkman(const u8* compleat, u8* cpi, const int* jm);
void ridephys_remove_junkman(const u8* compleat, u8* cpi, const int* jm);

// Reads a table of `n` samples spread evenly over [lo, hi]: linear between samples, the end
// samples beyond them (Table::GetValue 0x801A4EC8).
float ridephys_table_get(const float* data, int n, float lo, float hi, float x);

// The theoretical top speed in m/s (GetTheoreticalTopSpeed 0x801C8FE0), and the 0-100 mph
// figure behind the acceleration rating (ComputeAccelMeasure 0x801C8278).
float ridephys_top_speed(const RidePhys* r);
float ridephys_accel_measure(const RidePhys* r);
// The dyno screen's figures: 0-60 and 0-100 mph times in seconds, and the quarter mile's time
// and speed (m/s). Any never reached is 0 (ComputeMiscStats 0x801C8BF8).
void ridephys_misc_stats(const RidePhys* r, int carType, float* t60, float* t100,
	float* qmTime, float* qmSpeed);

// One RIDEPHYS_RATING_*, 0.03..1, or all three in that order. `extrema` is the
// RIDEPHYS_EXTREMA floats.
float ridephys_rating(const RidePhys* r, const float* extrema, int which);
void ridephys_ratings(const RidePhys* r, const float* extrema, float out[RIDEPHYS_RATINGS]);

// The engine's peak torque and power, for the performance parts list. Without `extrema`,
// torque in kN m and power in kW; with it, the peak as a 0..1 share of the fleet's range.
// `rpm`, when not NULL, gets the engine speed of the peak (GetMaxTorque 0x801C874C,
// GetMaxHP 0x801C85EC).
float ridephys_max_torque(const RidePhys* r, float* rpm, const float* extrema);
float ridephys_max_hp(const RidePhys* r, float* rpm, const float* extrema);

// Reads the fitted parts out of one 0x10-byte row of a car's performance-config table
// (cardb_read_perf_rows): part `id` is bit 7 - (id & 7) of byte 5 + (id >> 3). The parts are
// set as listed, with no check of what they require or replace (UnpackUpgradeInfo 0x801C417C).
void ridephys_unpack_row(const u8* row, u8* installed);

// Fits an opponent's car with parts to reach a performance measure: takes the row of its
// table (`rows`) closest to `measure`, puts that row's parts in `installed` and builds the
// car into `out`. With `handling` >= 0 (and `extrema`) it then corrects the measure once for
// how far the car's handling rating is from it and picks again. With no rows or a NULL `pdb`
// nothing is changed (MatchPerformance 0x801C91C0).
void ridephys_match_performance(RidePhys* out, u8* installed, const u8* compleat,
	const PerfDb* pdb, const u8* rows, int nrows, float measure, float handling,
	const float* extrema);

// The car's class by its measure, 0 the fastest to 3 the slowest, which sets the ranges for a
// perfect shift. Take it before any race retune. PORT: retail also has a flag that forces
// class 3 (CarTypeInfo +0x844), outside the data given here and not read
// (CalculateCarClass 0x801C9780).
int ridephys_car_class(const RidePhys* r);

// Retunes a built car for a drag race: more downforce, a lighter car that turns more easily.
// The amounts depend on the upgrade levels. The acceleration table is rebuilt; the measure,
// and so the class, stays the untuned car's (TuneForDragRace 0x801C5ECC).
void ridephys_tune_for_drag(RidePhys* r);

// The same for a drift, by front, all or rear wheel drive. Empties the nitrous, which a drift
// has none of (TuneForDrift 0x801C5E2C).
void ridephys_tune_for_drift(RidePhys* r);

// The same for Street X, by the driven wheels again and with no nitrous (TuneForShortTrack
// 0x801C5E7C).
void ridephys_tune_for_short_track(RidePhys* r);
