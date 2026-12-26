#include "ridephys.h"
#include <math.h>
#include <string.h>

// Builds a car's physics and ratings; see ridephys.h. The blocks are read and written by raw
// byte offset, as in the decompile: P is the CarPhysicsInfo being built, C the car's
// CompleatCarPhysicsInfo. docs/retail_car_physics.md has the full layout; the P offsets most
// used here:
//
//   0x000         centre of gravity, height at 0x008
//   0x010         four wheels, 0x30 each (+0x08 height, +0x10 radius)
//   0x0D0 0x0F0   front and rear tyres
//   0x110         mass, then the body's size, inertia tensor and Izz scale (0x160)
//   0x170 0x190   front and rear suspension
//   0x1B0         drivetrain: final drives 0x1B8 / 0x1BC, drive split 0x1C0 (0 front, 1 rear),
//                 gear count 0x1C8, ratios 0x1D0 (reverse, neutral, first...)
//   0x1F0         engine: idle, redline, limiter, inertia, torque curve 0x200, turbo boost
//                 curve 0x224, engine braking 0x248
//   0x260         aero: drag, front and rear downforce
//   0x270         steer scale, brake, handbrake, brake bias
//   0x290         speed governor, mph (0 for none)
//   0x2A0 0x2AC   nitrous capacity and torque

static float rd(const u8* b, int off) {
	float v;
	memcpy(&v, b + off, sizeof(v));
	return v;
}

static void wr(u8* b, int off, float v) {
	memcpy(b + off, &v, sizeof(v));
}

static int rdi(const u8* b, int off) {
	int v;
	memcpy(&v, b + off, sizeof(v));
	return v;
}

// Moves `v` the fraction `t` of the way to `target`.
static float lerp(float v, float target, float t) {
	return (target - v) * t + v;
}

float ridephys_table_get(const float* data, int n, float lo, float hi, float x) {
	if (n <= 0)
		return 0.0f;
	const float mult = hi != lo ? (float)(n - 1) / (hi - lo) : 0.0f;
	const float f = mult * (x - lo);
	if (f < 0.0f)
		return data[0];
	if (f >= (float)(n - 1))
		return data[n - 1];
	const int i = (int)f;
	float fi = (float)i;
	if (f < fi)
		fi -= 1.0f;
	const float t = f - fi;
	return (1.0f - t) * data[i] + t * data[i + 1];
}

// ---------------------------------------------------------------------------
// The upgrade paths' changes (BuildCarPhysicsInfo's builders, 0x801C5254 .. 0x801C5B6C). Each
// takes the path's level `lvl` (0..1), some its components too, and does nothing at level 0,
// except the turbo and the ECU's governor. The "- 0.0f" and "+ 0.0f" are the original's
// arithmetic, written out as it does it.
// ---------------------------------------------------------------------------

static void build_weight(const u8* C, u8* P, float lvl) {
	if (lvl == 0.0f)
		return;
	wr(P, 0x000, rd(P, 0x000) + ((rd(C, 0x344) - 0.0f) * lvl + 0.0f));
	wr(P, 0x160, lerp(rd(P, 0x160), rd(C, 0x348), lvl));
	wr(P, 0x110, rd(P, 0x110) * ((rd(C, 0x340) - 1.0f) * lvl + 1.0f));
}

// The third component picks one of three whole drivetrains (final drives, split, shift point,
// ratios); the gear count is the number of non-zero forward ratios, six at most.
static void build_drivetrain(const u8* C, u8* P, float lvl, const float* comp) {
	if (lvl == 0.0f)
		return;
	const int idx = (int)(comp[2] * 3.0f + 0.5f);
	if (idx >= 1 && idx <= 3) {
		const int b = 0x310 + idx * 0x40;
		wr(P, 0x1B8, rd(C, b + 0x08));
		wr(P, 0x1BC, rd(C, b + 0x0C));
		wr(P, 0x1C0, rd(C, b + 0x10));
		wr(P, 0x1B0, rd(C, b + 0x00));
		wr(P, 0x1B4, rd(C, b + 0x04));
		memcpy(P + 0x1D0, C + b + 0x20, 0x20);
		int gears = 0;
		for (int k = 0; k < 6 && rd(C, b + 0x28 + 4 * k) != 0.0f; k++)
			gears++;
		memcpy(P + 0x1C8, &gears, sizeof(gears));
	}
	wr(P, 0x1CC, lerp(rd(P, 0x1CC), rd(C, 0x3EC), comp[0]));
	wr(P, 0x1C4, lerp(rd(P, 0x1C4), rd(C, 0x3E4), comp[0]));
	wr(P, 0x1FC, rd(P, 0x1FC) + ((rd(C, 0x41C) - 0.0f) * comp[1] + 0.0f));
}

static void build_nitrous(const u8* C, u8* P, float lvl, const float* comp) {
	if (lvl == 0.0f)
		return;
	wr(P, 0x2A0, lerp(rd(P, 0x2A0), rd(C, 0x580), comp[0]));
	wr(P, 0x2AC, rd(P, 0x2AC) + (rd(C, 0x58C) - rd(P, 0x2AC)));
}

static void build_engine(const u8* C, u8* P, float lvl) {
	if (lvl == 0.0f)
		return;
	for (int k = 0; k < 9; k++)
		wr(P, 0x200 + 4 * k, rd(P, 0x200 + 4 * k) + ((rd(C, 0x420 + 4 * k) - 0.0f) * lvl + 0.0f));
	for (int k = 0; k < 3; k++)
		wr(P, 0x248 + 4 * k, rd(P, 0x248 + 4 * k) + ((rd(C, 0x444 + 4 * k) - 0.0f) * lvl + 0.0f));
}

// Runs at level 0 too: the boost curve, moved towards the turbo kit's, is added to the torque
// curve on every build, so a stock turbo car gets its stock boost.
static void build_turbo(const u8* C, u8* P, float lvl) {
	for (int k = 0; k < 9; k++) {
		const float boost = lerp(rd(P, 0x224 + 4 * k), rd(C, 0x510 + 4 * k), lvl);
		wr(P, 0x224 + 4 * k, boost);
		wr(P, 0x200 + 4 * k, rd(P, 0x200 + 4 * k) + boost);
	}
}

// Springs and dampers front and rear, then the ride height: the wheels up and the centre of
// gravity down.
static void build_suspension(const u8* C, u8* P, float lvl, const float* comp) {
	if (lvl == 0.0f)
		return;
	for (int a = 0; a < 2; a++) {
		const int s = a ? 0x5E0 : 0x5C0;
		const int p = 0x170 + a * 0x20;
		wr(P, p + 0x1C, lerp(rd(P, p + 0x1C), rd(C, s + 0x1C), comp[0]));
		wr(P, p + 0x00, lerp(rd(P, p + 0x00), rd(C, s + 0x00), comp[0]));
		wr(P, p + 0x04, lerp(rd(P, p + 0x04), rd(C, s + 0x04), comp[0]));
		for (int j = 0; j < 2; j++) {
			wr(P, p + 0x14 + 4 * j, lerp(rd(P, p + 0x14 + 4 * j), rd(C, s + 0x14 + 4 * j), comp[0]));
			wr(P, p + 0x08 + 4 * j, lerp(rd(P, p + 0x08 + 4 * j), rd(C, s + 0x08 + 4 * j), comp[0]));
		}
		wr(P, p + 0x10, lerp(rd(P, p + 0x10), rd(C, s + 0x10), comp[1]));
	}
	for (int w = 0; w < 2; w++)
		wr(P, 0x18 + w * 0x30, rd(P, 0x18 + w * 0x30) + ((rd(C, 0x604) - 0.0f) * comp[0] + 0.0f));
	for (int w = 2; w < 4; w++)
		wr(P, 0x18 + w * 0x30, rd(P, 0x18 + w * 0x30) + ((rd(C, 0x608) - 0.0f) * comp[0] + 0.0f));
	wr(P, 0x008, rd(P, 0x008) - ((rd(C, 0x600) - 0.0f) * comp[0] + 0.0f));
	wr(P, 0x270, lerp(rd(P, 0x270), rd(C, 0x5BC), comp[2]));
}

static void build_brakes(const u8* C, u8* P, float lvl) {
	if (lvl == 0.0f)
		return;
	wr(P, 0x27C, lerp(rd(P, 0x27C), rd(C, 0x5B8), lvl));
	wr(P, 0x278, lerp(rd(P, 0x278), rd(C, 0x5B4), lvl));
	wr(P, 0x274, lerp(rd(P, 0x274), rd(C, 0x5B0), lvl));
}

// Parts 0x2D, 0x2E and 0x33 take the speed governor off whatever the level. The rounded level
// then picks one of three sets of idle / redline / limiter offsets.
static void build_ecu(const u8* C, u8* P, float lvl, float level7, const u8* installed) {
	if (installed && (installed[0x2D] || installed[0x2E] || installed[0x33]))
		wr(P, 0x290, 0.0f);
	if (lvl == 0.0f)
		return;
	const int l = (int)(level7 + 0.5f);
	if (l >= 1 && l <= 3) {
		const int b = 0x410 + l * 0x40;
		wr(P, 0x1F0, rd(P, 0x1F0) + rd(C, b + 0x0));
		wr(P, 0x1F4, rd(P, 0x1F4) + rd(C, b + 0x4));
		wr(P, 0x1F8, rd(P, 0x1F8) + rd(C, b + 0x8));
	}
	for (int k = 0; k < 9; k++)
		wr(P, 0x200 + 4 * k, rd(P, 0x200 + 4 * k) + ((rd(C, 0x4E0 + 4 * k) - 0.0f) * lvl + 0.0f));
	for (int k = 0; k < 3; k++)
		wr(P, 0x248 + 4 * k, rd(P, 0x248 + 4 * k) + ((rd(C, 0x504 + 4 * k) - 0.0f) * lvl + 0.0f));
}

// The front tyres, then the rear.
static void build_tires(const u8* C, u8* P, float lvl) {
	if (lvl == 0.0f)
		return;
	for (int a = 0; a < 2; a++) {
		const int t = a ? 0x560 : 0x540;
		const int p = 0xD0 + a * 0x20;
		wr(P, p + 0x08, lerp(rd(P, p + 0x08), rd(C, t + 0x08), lvl));
		wr(P, p + 0x04, lerp(rd(P, p + 0x04), rd(C, t + 0x04), lvl));
		wr(P, p + 0x00, lerp(rd(P, p + 0x00), rd(C, t + 0x00), lvl));
		wr(P, p + 0x10, lerp(rd(P, p + 0x10), rd(C, t + 0x10), lvl));
		wr(P, p + 0x0C, lerp(rd(P, p + 0x0C), rd(C, t + 0x0C), lvl));
	}
}

// Adds the two aero kits' downforce, front and rear.
static void build_aero(const u8* C, u8* P, float lvl, const float* comp) {
	if (lvl == 0.0f)
		return;
	wr(P, 0x264, rd(P, 0x264) + (((rd(C, 0x5A0) + rd(C, 0x590)) - 0.0f) * comp[0] + 0.0f));
	wr(P, 0x268, rd(P, 0x268) + (((rd(C, 0x5A4) + rd(C, 0x594)) - 0.0f) * comp[1] + 0.0f));
	wr(P, 0x26C, rd(P, 0x26C) + (((rd(C, 0x5A8) + rd(C, 0x598)) - 0.0f) * lvl + 0.0f));
}

// The inertia tensor of a solid box of the body's size and mass (BuildInertiaTensor
// 0x801C98F8).
static void build_inertia(u8* P) {
	const int rb = 0x110;
	const float m = rd(P, rb), l = rd(P, rb + 4), w = rd(P, rb + 8), h = rd(P, rb + 0xC);
	for (int k = 0; k < 16; k++)
		wr(P, rb + 0x10 + 4 * k, (k % 5) == 0 ? 1.0f : 0.0f);
	wr(P, rb + 0x10, ((w * w + h * h) * m) / 12.0f);
	wr(P, rb + 0x24, ((l * l + h * h) * m) / 12.0f);
	wr(P, rb + 0x38, ((l * l + w * w) * m) / 12.0f);
}

// Flags 0 mass, 1 drive split, 2 nitrous, 3 engine, 4 turbo, 6 brakes, 7 ECU, 8 tyres.
void ridephys_apply_junkman(const u8* C, u8* P, const int* jm) {
	if (jm[0])
		wr(P, 0x110, rd(P, 0x110) * (1.0f - rd(C, 0x2B0)));
	if (jm[1])
		memcpy(P + 0x1C0, C + 0x2B4, 4);
	if (jm[2])
		wr(P, 0x2AC, rd(P, 0x2AC) + rd(C, 0x2B8));
	if (jm[6])
		wr(P, 0x274, rd(P, 0x274) + rd(C, 0x2BC));
	if (jm[8]) {
		for (int a = 0; a < 2; a++) {
			wr(P, 0xDC + a * 0x20, rd(P, 0xDC + a * 0x20) + rd(C, 0x2C0 + 4 * a));
			wr(P, 0xE0 + a * 0x20, rd(P, 0xE0 + a * 0x20) + rd(C, 0x2C8 + 4 * a));
		}
	}
	// The engine, ECU and turbo torque curves; the turbo's goes into the boost curve as well.
	for (int k = 0; k < 9; k++) {
		const int t = 0x200 + 4 * k;
		wr(P, t, rd(P, t) + (jm[3] ? rd(C, 0x2D0 + 4 * k) : 0.0f));
		wr(P, t, rd(P, t) + (jm[7] ? rd(C, 0x2F4 + 4 * k) : 0.0f));
		wr(P, t, rd(P, t) + (jm[4] ? rd(C, 0x318 + 4 * k) : 0.0f));
		wr(P, 0x224 + 4 * k, rd(P, 0x224 + 4 * k) + (jm[4] ? rd(C, 0x318 + 4 * k) : 0.0f));
	}
}

// Undoes the above, all but flag 1's drive split.
void ridephys_remove_junkman(const u8* C, u8* P, const int* jm) {
	if (jm[0])
		wr(P, 0x110, rd(P, 0x110) / (1.0f - rd(C, 0x2B0)));
	if (jm[2])
		wr(P, 0x2AC, rd(P, 0x2AC) - rd(C, 0x2B8));
	if (jm[6])
		wr(P, 0x274, rd(P, 0x274) - rd(C, 0x2BC));
	if (jm[8]) {
		for (int a = 0; a < 2; a++) {
			wr(P, 0xDC + a * 0x20, rd(P, 0xDC + a * 0x20) - rd(C, 0x2C0 + 4 * a));
			wr(P, 0xE0 + a * 0x20, rd(P, 0xE0 + a * 0x20) - rd(C, 0x2C8 + 4 * a));
		}
	}
	for (int k = 0; k < 9; k++) {
		const int t = 0x200 + 4 * k;
		wr(P, t, rd(P, t) - (jm[3] ? rd(C, 0x2D0 + 4 * k) : 0.0f));
		wr(P, t, rd(P, t) - (jm[7] ? rd(C, 0x2F4 + 4 * k) : 0.0f));
		wr(P, t, rd(P, t) - (jm[4] ? rd(C, 0x318 + 4 * k) : 0.0f));
		wr(P, 0x224 + 4 * k, rd(P, 0x224 + 4 * k) - (jm[4] ? rd(C, 0x318 + 4 * k) : 0.0f));
	}
}

// ---------------------------------------------------------------------------
// The acceleration table
// ---------------------------------------------------------------------------

#define STEP_3MPH  1.34108f  // 0x80332CAC: 3 mph in m/s
#define RAD_TO_RPM 9.5493f   // 0x80332CB8
#define MPH100     44.7027f  // 0x80332C14
#define NACCEL     0x5C      // steps in the run up through the gears

// The upshift revs by gear index (1 = neutral, 2 = first): neutral's at a fraction of the rev
// range, the others 100 below the redline, the top gear's out of reach above the limiter
// (CalculateShiftPoints 0x801C99C8, shift method 0 as shipped).
static void shift_points(const u8* P, float up[10]) {
	const int gears = rdi(P, 0x1C8);
	const float idle = rd(P, 0x1F0), redline = rd(P, 0x1F4), limiter = rd(P, 0x1F8);
	for (int g = 0; g < 10; g++)
		up[g] = 0.0f;
	up[1] = rd(P, 0x1B0) * (redline - idle) + idle;
	int g = 2;
	for (; g < gears + 1 && g < 9; g++)
		up[g] = redline - 100.0f;
	up[g] = limiter + 500.0f;
}

// Fills the acceleration table: from rest, 3 mph a step, the engine's force through the
// current gear over the mass, changing up at each shift point until the top gear runs out.
// The last sample is zeroed, and the run is resampled over the speed reached
// (MakeAccelerationTable 0x801C940C).
static void make_accel_table(RidePhys* r) {
	const u8* P = r->cpi;
	const float split = rd(P, 0x1C0), mass = rd(P, 0x110);
	const float radius = (1.0f - split) * rd(P, 0x20) + split * rd(P, 0x80);
	const float fd = (1.0f - split) * rd(P, 0x1B8) + split * rd(P, 0x1BC);
	const int gears = rdi(P, 0x1C8);
	float up[10];
	shift_points(P, up);
	float torque[9];
	for (int k = 0; k < 9; k++)
		torque[k] = rd(P, 0x200 + 4 * k);
	const float tLo = rd(P, 0x1F0), tHi = rd(P, 0x1F8);
	float acc[NACCEL];
	memset(acc, 0, sizeof(acc));
	int gear = 2;
	float v = 0.0f;
	int i = 0;
	for (; i < NACCEL; i++) {
		const float rpm = (v / radius) * fd * rd(P, 0x1D0 + 4 * gear) * RAD_TO_RPM;
		if (up[gear] <= rpm) {
			gear++;
			if (gears + 2 <= gear || gear > 7)
				break;
		}
		v += STEP_3MPH;
		acc[i] = ridephys_table_get(torque, 9, tLo, tHi, rpm) * fd * rd(P, 0x1D0 + 4 * gear) / radius / mass;
	}
	for (int k = i - 1; k < NACCEL; k++)
		if (k >= 0)
			acc[k] = 0.0f;
	for (int k = 0; k < RIDEPHYS_ACCEL_SAMPLES; k++)
		r->accel[k] = ridephys_table_get(acc, i, 0.0f, v,
			0.0f + ((float)k * (v - 0.0f)) / (float)(RIDEPHYS_ACCEL_SAMPLES - 1));
	r->accelMin = 0.0f;
	r->accelMax = v;
}

// The table's acceleration at speed `v`, m/s^2.
static float accel_at(const RidePhys* r, float v) {
	return ridephys_table_get(r->accel, RIDEPHYS_ACCEL_SAMPLES, r->accelMin, r->accelMax, v);
}

// The aero drag at speed `v`, as a deceleration.
static float drag_at(const RidePhys* r, float v) {
	return (v * v * rd(r->cpi, 0x260)) / rd(r->cpi, 0x110);
}

// ---------------------------------------------------------------------------

// The whole build; ridephys.h has the stages. `spec`, when given, is bound to the car and
// carries the custom tunings.
static void build(RidePhys* out, CustTune* spec, const u8* compleat, const PerfDb* pdb,
		const u8* installed, const int* junkman, const u8* tunings) {
	memset(out, 0, sizeof(*out));
	if (spec)
		memset(spec, 0, sizeof(*spec));
	if (!compleat)
		return;
	const u8* C = compleat;
	u8* P = out->cpi;
	// Start from the stock block, and get each upgrade path's level from the fitted parts.
	memcpy(P, C, RIDEPHYS_CPI_SIZE);
	float comp[RIDEPHYS_PATHS][PERFDB_UPGRADE_COMPONENTS];
	float lvl[RIDEPHYS_PATHS];
	const bool parts = pdb && installed;
	for (int t = 0; t < RIDEPHYS_PATHS; t++) {
		lvl[t] = parts ? perfdb_upgrade_components(pdb, installed, t, comp[t]) : 0.0f;
		if (!parts)
			memset(comp[t], 0, sizeof(comp[t]));
		float n = lvl[t];
		if (n < 0.0f) n = 0.0f;
		if (n > 1.0f) n = 1.0f;
		out->level[t] = n * 3.0f;
	}
	build_weight(C, P, lvl[PERF_PKG_WEIGHT_REDUCTION]);
	build_drivetrain(C, P, lvl[PERF_PKG_TRANSMISSION], comp[PERF_PKG_TRANSMISSION]);
	build_nitrous(C, P, lvl[PERF_PKG_NITROUS], comp[PERF_PKG_NITROUS]);
	build_engine(C, P, lvl[PERF_PKG_ENGINE]);
	build_turbo(C, P, lvl[PERF_PKG_TURBO]);
	build_suspension(C, P, lvl[PERF_PKG_SUSPENSION], comp[PERF_PKG_SUSPENSION]);
	build_brakes(C, P, lvl[PERF_PKG_BRAKES]);
	build_ecu(C, P, lvl[PERF_PKG_ECU], out->level[PERF_PKG_ECU], parts ? installed : NULL);
	build_tires(C, P, lvl[PERF_PKG_TIRES]);
	// Retail would match the aero level to the other paths here, but skips it as shipped
	// (HookupVisualAeroPartsToPhysics 0x8046E490 is 1).
	build_aero(C, P, lvl[PERF_PKG_JUNKMAN], comp[PERF_PKG_JUNKMAN]);
	build_inertia(P);
	if (junkman)
		ridephys_apply_junkman(C, P, junkman);
	// The custom tunings go over the car with its junkman parts on.
	if (spec) {
		custtune_init(spec, C, P, parts ? installed : NULL, junkman, tunings);
		if (custtune_num_active(spec) > 0)
			custtune_rebuild(spec);
	}
	make_accel_table(out);
	// The performance measure: the acceleration left over the drag, summed in 3 mph steps
	// until the drag wins.
	float m = 0.0f;
	for (float v = out->accelMin; v <= out->accelMax; ) {
		const float a = accel_at(out, v), d = drag_at(out, v);
		if (a < d)
			break;
		v += STEP_3MPH;
		m += (a - d) * STEP_3MPH;
	}
	out->measure = m;
}

void ridephys_build(RidePhys* out, const u8* compleat, const PerfDb* pdb,
		const u8* installed, const int* junkman) {
	build(out, NULL, compleat, pdb, installed, junkman, NULL);
}

void ridephys_build_tuned(RidePhys* out, const u8* compleat, const PerfDb* pdb,
		const u8* installed, const int* junkman, const u8* tunings) {
	if (!tunings) {
		build(out, NULL, compleat, pdb, installed, junkman, NULL);
		return;
	}
	CustTune spec;
	build(out, &spec, compleat, pdb, installed, junkman, tunings);
}

void ridephys_build_spec(RidePhys* out, CustTune* spec, const u8* compleat, const PerfDb* pdb,
		const u8* installed, const int* junkman, const u8* tunings) {
	build(out, spec, compleat, pdb, installed, junkman, tunings);
}

float ridephys_top_speed(const RidePhys* r) {
	float v = r->accelMin;
	while (v <= r->accelMax) {
		if (accel_at(r, v) < drag_at(r, v))
			break;
		v += STEP_3MPH;
	}
	// The governor, in mph (0x80332C90 is 1 mph in m/s), caps it.
	const float gov = rd(r->cpi, 0x290);
	if (gov > 0.0f && gov * 0.447027f < v)
		v = gov * 0.447027f;
	return v;
}

float ridephys_accel_measure(const RidePhys* r) {
	float m = 0.0f;
	float v = 0.0f;
	do {
		const float a = accel_at(r, v), d = drag_at(r, v);
		if (a < d)
			return m;
		v += STEP_3MPH;
		m += (a - d) * STEP_3MPH;
	} while (v < MPH100);
	return m;
}

// How much of the acceleration and top-speed ratings the nitrous counts for
// (OverallNOSEffect 0x80470960).
static const float kNosEffect[2] = { 0.1f, 0.085f };
// HandlingVariableWeights (0x80333648), one per handling term below.
static const float kHandlingWeight[9] = { 0.14f, 0.1f, 0.15f, 0.15f, 0.1f, 0.15f, 0.15f, 0.08f,
	0.08f };

// Where `v` lies between the extrema pair at e[lo], 0..1 inside it.
static float norm(float v, const float* e, int lo) {
	return (v - e[lo]) / (e[lo + 1] - e[lo]);
}

static float clamp_rating(float v) {
	if (v - 0.03f < 0.0f) v = 0.03f;
	if (1.0f - v < 0.0f) v = 1.0f;
	return v;
}

// The nitrous's part of a rating: its capacity times its torque, over the fleet's range.
static float nos_term(const RidePhys* r, const float* e) {
	return norm(rd(r->cpi, 0x2A0) * (rd(r->cpi, 0x2AC) + 0.0f), e, 8);
}

float ridephys_rating(const RidePhys* r, const float* e, int which) {
	const u8* P = r->cpi;
	switch (which) {
	case RIDEPHYS_RATING_TOP_SPEED:
		// The theoretical top speed, plus the nitrous's share.
		return clamp_rating(kNosEffect[1] * nos_term(r, e) +
			(1.0f - kNosEffect[1]) * norm(ridephys_top_speed(r), e, 0));
	case RIDEPHYS_RATING_ACCEL: {
		// The 0-100 mph measure, plus shares for the nitrous and the transmission's level.
		const int gearbox = (int)(r->level[PERF_PKG_TRANSMISSION] + 0.5f);
		return clamp_rating(((float)gearbox / 3.0f) * 0.08f + kNosEffect[0] * nos_term(r, e) +
			(1.0f - (kNosEffect[0] + 0.08f)) * norm(ridephys_accel_measure(r), e, 2));
	}
	case RIDEPHYS_RATING_HANDLING: {
		// Nine weighted terms: tyre grip, brakes and springs for the mass, the mass, the
		// drive split (best at 0.6 to the rear), the height of the centre of gravity, the
		// Izz scale, and front and rear downforce.
		const float mass = rd(P, 0x110);
		float t[9];
		t[0] = norm(((((rd(P, 0xDC) + 0.0f) + rd(P, 0xE0)) + 0.0f) * 0.5f +
			(((rd(P, 0xFC) + 0.0f) + rd(P, 0x100)) + 0.0f) * 0.5f) * 0.5f / mass, e, 14);
		t[1] = norm((rd(P, 0x274) * 0.65f + rd(P, 0x278) * 0.35f) / mass, e, 16);
		t[2] = norm(((rd(P, 0x174) * rd(P, 0x170) + rd(P, 0x180)) * 0.5f +
			(rd(P, 0x194) * rd(P, 0x190) + rd(P, 0x1A0)) * 0.5f) * 0.5f / mass, e, 12);
		t[3] = 1.0f - norm(mass, e, 18);
		const float split = rd(P, 0x1C0);
		t[4] = split <= 0.6f ? (split + 0.2f) / 0.8f : (1.0f - split) / 0.4f;
		t[5] = 1.0f - norm(rd(P, 0x008), e, 20);
		t[6] = 1.0f - norm(rd(P, 0x160), e, 22);
		t[7] = norm(rd(P, 0x264), e, 24);
		t[8] = norm(rd(P, 0x268), e, 26);
		float sum = 0.0f;
		for (int k = 0; k < 9; k++)
			sum = t[k] * kHandlingWeight[k] + sum;
		return clamp_rating(sum);
	}
	default:
		return 0.0f;
	}
}

void ridephys_ratings(const RidePhys* r, const float* extrema, float out[RIDEPHYS_RATINGS]) {
	for (int k = 0; k < RIDEPHYS_RATINGS; k++)
		out[k] = ridephys_rating(r, extrema, k);
}

// The peak of the torque curve, or of the power worked out from it, sampled every 50 rpm from
// idle to the limiter. With `e`, it is clamped to e[lo]..e[lo + 1] and returned as a share of
// that range. The power constant is SPEED2.EXE's 1 / 9550.
static float engine_peak(const RidePhys* r, bool power, float* rpm, const float* e, int lo) {
	const u8* P = r->cpi;
	const float idle = rd(P, 0x1F0), limit = rd(P, 0x1F8);
	float curve[9];
	memcpy(curve, P + 0x200, sizeof(curve));
	float best = 0.0f, at = 0.0f;
	for (float x = idle; x < limit; x += 50.0f) {
		float v = ridephys_table_get(curve, 9, idle, limit, x);
		if (power)
			v = v * 1000.0f * x * 0.00010471204f;
		if (v > best) {
			best = v;
			at = x;
		}
	}
	if (rpm)
		*rpm = at;
	if (!e)
		return best;
	if (!(best > e[lo]))
		best = e[lo];
	if (!(e[lo + 1] > best))
		best = e[lo + 1];
	return (best - e[lo]) / (e[lo + 1] - e[lo]);
}

float ridephys_max_torque(const RidePhys* r, float* rpm, const float* extrema) {
	return engine_peak(r, false, rpm, extrema, 4);
}

float ridephys_max_hp(const RidePhys* r, float* rpm, const float* extrema) {
	return engine_peak(r, true, rpm, extrema, 6);
}

// The size of a performance-config row: the measure, then the part bits from +0x05.
#define PACKED_ROW 0x10
// How much the measure moves for a handling rating 1 off the one wanted (0x80332CA0).
#define MATCH_HANDLING_WEIGHT 150.0f

void ridephys_unpack_row(const u8* row, u8* installed) {
	memset(installed, 0, PERFDB_NUM_PARTS);
	for (int id = 0; id < PERFDB_NUM_PARTS; id++)
		if ((row[5 + (id >> 3)] >> (7 - (id & 7))) & 1)
			installed[id] = 1;
}

void ridephys_match_performance(RidePhys* out, u8* installed, const u8* compleat,
		const PerfDb* pdb, const u8* rows, int nrows, float measure, float handling,
		const float* extrema) {
	if (!rows || nrows <= 0 || !pdb)
		return;
	bool again = handling >= 0.0f && extrema;
	for (;;) {
	// Picks the closest row and builds the car; goes round once more if handling is wanted.
		const u8* pick = rows;
		if (nrows > 1) {
			int i = 0;
			while (i + 1 < nrows - 1 && !(measure < rd(rows, (i + 1) * PACKED_ROW)))
				i++;
			const float dLo = fabsf(rd(rows, i * PACKED_ROW) - measure);
			const float dHi = fabsf(rd(rows, (i + 1) * PACKED_ROW) - measure);
			pick = rows + (dLo < dHi ? i : i + 1) * PACKED_ROW;
		}
		ridephys_unpack_row(pick, installed);
		ridephys_build(out, compleat, pdb, installed, NULL);
		if (!again)
			return;
		again = false;
		measure += (handling - ridephys_rating(out, extrema, RIDEPHYS_RATING_HANDLING)) *
			MATCH_HANDLING_WEIGHT;
	}
}

// ---------------------------------------------------------------------------
// The car's class, and the retunes for a race type

int ridephys_car_class(const RidePhys* r) {
	static const float kClassRange[4] = { 0.0f, 273.0f, 401.0f, 500.0f };
	if (r->measure > kClassRange[3])
		return 0;
	for (int i = 2; i >= 0; i--)
		if (r->measure > kClassRange[i])
			return 3 - i;
	return 3;
}

// A race type's tunings (SpecialModeTunings): [0..10] for upgrade level 0 and [11..21] for the
// top level, mixed by the level of the path in brackets:
//   [0]     added to the brake bias (brakes)
//   [1]     added to the drive split (transmission)
//   [2,3]   scale the front and rear downforce (aero)
//   [4,5]   scale the Izz scale and the mass (weight)
//   [6]     taken off the height of the centre of gravity (suspension)
//   [7..10] scale two values of the front and rear tyres (tyres)
// The drag's are the same for every car.
static const float kDragTunings[22] = {
	0.0f, 0.0f, 1.2f, 1.2f, 0.9f, 0.95f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f,
	0.0f, 0.0f, 1.4f, 1.4f, 0.9f, 0.95f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f
};

// The drift's, by misc_record(): front, all and rear wheel drive. The front-drive car is given
// more drive at the rear, the rear-drive car more at the front.
static const float kDriftTunings[3][22] = {
	{ 0.0f, 0.15f, 1.0f, 1.0f, 0.95f, 1.0f, 0.0f, 0.95f, 0.95f, 1.0f, 1.0f,
	  0.0f, 0.15f, 1.0f, 1.0f, 0.95f, 1.0f, 0.0f, 0.9f, 0.9f, 0.9f, 0.9f },
	{ 0.0f, 0.0f, 1.0f, 1.0f, 0.95f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f,
	  0.0f, 0.0f, 1.0f, 1.0f, 0.9f, 1.0f, 0.0f, 1.0f, 1.0f, 1.1f, 1.1f },
	{ 0.0f, -0.15f, 1.0f, 1.0f, 0.95f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f,
	  0.0f, -0.15f, 1.0f, 1.0f, 0.95f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f },
};

// Street X's, by misc_record() again: more downforce and tyre grip, a lower Izz scale and
// centre of gravity.
static const float kShortTrackTunings[3][22] = {
	{ 0.0f, 0.0f, 1.1f, 1.1f, 0.92f, 1.0f, 0.02f, 1.08f, 1.1f, 1.1f, 1.09f,
	  0.0f, 0.0f, 1.12f, 1.4f, 0.88f, 0.95f, 0.02f, 1.1f, 1.12f, 1.15f, 1.1f },
	{ -0.015f, 0.0f, 1.07f, 1.4f, 0.88f, 0.985f, 0.02f, 1.12f, 1.1f, 1.35f, 1.12f,
	  -0.01f, 0.0f, 1.15f, 1.3f, 0.95f, 0.95f, 0.03f, 1.15f, 1.075f, 1.3f, 1.075f },
	{ 0.0f, 0.0f, 1.13f, 1.35f, 0.9f, 1.0f, 0.02f, 1.06f, 1.1f, 1.1f, 1.1f,
	  0.0f, 0.0f, 1.3f, 1.6f, 0.8f, 0.9f, 0.0f, 1.15f, 1.15f, 1.14f, 1.1f },
};

// Which of the tables above a car uses: 0 front, 1 all, 2 rear wheel drive. Read it before a
// tuning moves the drive split (GetMiscCarTunings).
static int misc_record(const RidePhys* r) {
	const float split = rd(r->cpi, 0x1C0);
	return split < 0.2f ? 0 : (split > 0.8f ? 2 : 1);
}

// Applies one set of the tunings above to the built car, then rebuilds its inertia
// (ApplySpecialTunings 0x801C5C34).
static void apply_special_tunings(RidePhys* r, const float* t) {
	u8* P = r->cpi;
	float n = r->level[PERF_PKG_JUNKMAN] / 3.0f;
	wr(P, 0x264, rd(P, 0x264) * lerp(t[2], t[13], n));
	wr(P, 0x268, rd(P, 0x268) * lerp(t[3], t[14], n));
	n = r->level[PERF_PKG_WEIGHT_REDUCTION] / 3.0f;
	wr(P, 0x160, rd(P, 0x160) * lerp(t[4], t[15], n));
	wr(P, 0x110, rd(P, 0x110) * lerp(t[5], t[16], n));
	n = r->level[PERF_PKG_SUSPENSION] / 3.0f;
	wr(P, 0x8, rd(P, 0x8) - lerp(t[6], t[17], n));
	n = r->level[PERF_PKG_TIRES] / 3.0f;
	for (int i = 0; i < 2; i++) {
		const int a = 0xD0 + i * 0x20;
		wr(P, a + 0xC, rd(P, a + 0xC) * lerp(t[7 + i], t[18 + i], n));
		wr(P, a + 0x10, rd(P, a + 0x10) * lerp(t[9 + i], t[20 + i], n));
	}
	n = r->level[PERF_PKG_BRAKES] / 3.0f;
	wr(P, 0x27C, rd(P, 0x27C) + lerp(t[0], t[11], n));
	float nos = rd(P, 0x27C);   // the brake bias, despite the name; clamped to 0..1
	nos = nos < 0.0f ? 0.0f : (nos > 1.0f ? 1.0f : nos);
	n = r->level[PERF_PKG_TRANSMISSION] / 3.0f;
	wr(P, 0x1C0, rd(P, 0x1C0) + lerp(t[1], t[12], n));
	float s8 = rd(P, 0x8);
	wr(P, 0x8, s8 < 0.0f ? 0.0f : s8);
	wr(P, 0x27C, nos);
	build_inertia(P);
}

void ridephys_tune_for_drag(RidePhys* r) {
	apply_special_tunings(r, kDragTunings);
	make_accel_table(r);
}

void ridephys_tune_for_drift(RidePhys* r) {
	apply_special_tunings(r, kDriftTunings[misc_record(r)]);
	wr(r->cpi, 0x2A0, 0.0f);   // no nitrous in a drift
	make_accel_table(r);
}

void ridephys_tune_for_short_track(RidePhys* r) {
	apply_special_tunings(r, kShortTrackTunings[misc_record(r)]);
	wr(r->cpi, 0x2A0, 0.0f);   // no nitrous in Street X
	make_accel_table(r);
}

// The factors retail's displayed 0-60 and 0-100 mph times are multiplied by, per car type
// (TimingStatsKludgeFactor060 0x8035FC1C, TimingStatsKludgeFactor0100 0x8035FCD4).
static const float kKludge060[31] = {
	1.02f, 1.164f, 1.056f, 1.32f, 1.152f, 1.068f, 1.248f, 1.044f, 1.224f, 1.08f,
	1.08f, 1.056f, 1.164f, 1.272f, 1.296f, 1.14f, 1.092f, 1.212f, 1.14f, 1.092f,
	1.236f, 1.284f, 1.344f, 1.176f, 1.212f, 0.972f, 0.96f, 1.008f, 0.81f, 1.008f,
	0.984f };
static const float kKludge0100[31] = {
	1.22f, 1.31f, 1.22f, 1.3f, 1.15f, 1.18f, 1.27f, 1.09f, 1.26f, 1.24f,
	1.38f, 1.15f, 1.18f, 1.28f, 1.27f, 1.05f, 1.12f, 1.06f, 1.17f, 1.31f,
	1.0f, 1.28f, 1.18f, 1.17f, 1.26f, 1.06f, 1.15f, 1.11f, 1.1f, 1.21f,
	1.0f };

// Runs the car from rest in 1/60 s steps: engine force through the current gear, less the
// drag. A change up starts 100 rpm before the shift point; the clutch goes out and back in,
// with no drive while it moves. As in retail, the shift test is skipped on the step after a
// clutch step, so a change alternates clutch and drive steps.
//
// PORT: the torque curve's argument is lost in the decompile and taken to be the engine speed
// the shift test uses. The top gear never changes up, where retail reads past its table.
void ridephys_misc_stats(const RidePhys* r, int carType, float* t60, float* t100,
		float* qmTime, float* qmSpeed) {
	const u8* P = r->cpi;
	const float split = rd(P, 0x1C0), mass = rd(P, 0x110), cd = rd(P, 0x260);
	const float radius = (1.0f - split) * rd(P, 0x20) + split * rd(P, 0x80);
	const float fd = (1.0f - split) * rd(P, 0x1B8) + split * rd(P, 0x1BC);
	const int gears = rdi(P, 0x1C8);
	const float k60 = carType >= 0 && carType < 31 ? kKludge060[carType] : 1.0f;
	const float k100 = carType >= 0 && carType < 31 ? kKludge0100[carType] : 1.0f;
	const float dt = 0.0166667f;
	float up[10];
	shift_points(P, up);
	float torque[9];
	for (int k = 0; k < 9; k++)
		torque[k] = rd(P, 0x200 + 4 * k);
	const float tLo = rd(P, 0x1F0), tHi = rd(P, 0x1F8);
	*t60 = *t100 = *qmTime = *qmSpeed = 0.0f;
	if (radius <= 0.0f || mass <= 0.0f)
		return;
	int gear = 2;
	float clutch = 1.0f, v = 0.0f, x = 0.0f, t = 0.0f;
	bool out = true, shifting = false;
	for (int it = 0; it < 999999; it++) {
		const bool was = shifting;
		shifting = false;
		const float ratio = rd(P, 0x1D0 + 4 * gear);
		const float rpm = (v / radius) * fd * ratio * RAD_TO_RPM;
		if (!was && gear < gears + 1 && gear < 9 && up[gear] - 100.0f <= rpm)
			shifting = true;
		float a = 0.0f;
		if (shifting) {
			clutch += (out ? -3.0f : 1.5f) * dt;
			if (clutch > 0.0f) {
				if (clutch >= 1.0f) {
					out = true;
					shifting = false;
					gear++;
					clutch = 1.0f;
				}
			} else {
				out = false;
				clutch = 0.0f;
			}
		} else {
			a = ridephys_table_get(torque, 9, tLo, tHi, rpm) * fd * ratio / radius / mass;
		}
		t += dt;
		a -= (v * v * cd) / mass;
		x += v * dt + a * 0.5f * dt * dt;
		v += a * dt;
		if (*t60 == 0.0f && 60.0f <= v * 2.237f)
			*t60 = t * k60;
		if (*t100 == 0.0f && 100.0f <= v * 2.237f)
			*t100 = t * k100;
		if (*qmTime == 0.0f && 400.5f <= x) {   // the quarter mile, as retail has it
			*qmTime = t;
			*qmSpeed = v;
		}
		if (*t60 != 0.0f && *t100 != 0.0f && *qmTime != 0.0f && *qmSpeed != 0.0f)
			break;
		if (v <= 0.0f && it > 600)
			break;   // PORT: a car that cannot move at all
	}
}
