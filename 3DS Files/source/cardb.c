#include "cardb.h"
#include "bunidx.h"
#include "carhull.h"
#include "ridephys.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Car database loader and car-list builder. cardb.h has the file format.
#define CARDB_CHUNK_TYPE 0x00034600u
// LoaderPerformanceConfigChunk's container and its three sub-chunks, plus the
// Extrema block's own layout -- see cardb_perf_measure() in the header.
#define CARDB_PERF_CHUNK_TYPE 0x80034A30u
#define CARDB_PERF_TABLE_CHUNK 0x00034A31u
#define CARDB_PERF_EXTREMA_CHUNK 0x00034A32u
// The loader stops reading and counting past 46 tables.
#define CARDB_PERF_MAX_TABLES 0x2E
#define CARDB_EXTREMA_SIZE 0x78
#define CARDB_EXTREMA_MEASURE_LO 0x28
#define CARDB_EXTREMA_MEASURE_HI 0x2C
#define CARDB_RECORD_SIZE 0x890    // the stride 0x516500 / 0x4E22E0 / 0x511E60 use
#define CARDB_ARRAY_EXTENT 0x189E0 // the literal bound 0x636BE0 and 0x516500 test

// Record field offsets.
#define CR_OFF_NAME 0x000
#define CR_OFF_GEOMETRY 0x040
#define CR_OFF_MANUFACTURER 0x0C0
#define CR_OFF_NAMEHASH 0x0D0
#define CR_OFF_FLAGS 0x0DA
#define CR_OFF_WHEEL_OUTER 0x0DC
#define CR_OFF_WHEEL_INNER_MIN 0x0DD
#define CR_OFF_WHEEL_INNER_MAX 0x0DE
#define CR_OFF_CARTYPE 0x840
#define CR_OFF_KIND 0x844
#define CR_OFF_STOCK_PAINT 0x84C
#define CR_OFF_SKIN_COUNT 0x0D9    // s8
#define CR_OFF_TRAFFIC_WEIGHT 0x854
#define CR_OFF_TRAFFIC_NO_LOAD 0x859
#define CR_OFF_SKINS 0x880         // s8 each
#define CR_OFF_BOOST_FLAG 0x0D8    // s8, CarTypeInfo+0xD8; see CarPhysInfo

// Drivetrain. The ratio table's first two slots are reverse and neutral, so the
// forward gears start two floats in.
#define CR_OFF_FINALDRIVE 0x2C8
#define CR_OFF_NUMGEARS 0x2D8
#define CR_OFF_GEARTABLE 0x2E0
#define CR_OFF_IDLE_RPM 0x300
#define CR_OFF_REDLINE_RPM 0x304
#define CR_OFF_LIMITER_RPM 0x308
#define CR_OFF_TORQUE_CURVE 0x310
#define CR_OFF_DRAG 0x30C          // engine inertia, not drag; see cardb.h

// Rigid body.
#define CR_OFF_WHEELS 0x120        // CarWheel[4], 0x30 stride, order FL FR RR RL
#define CR_OFF_WHEEL_STRIDE 0x30
#define CR_OFF_WHEEL_POS 0x00      // x forward, y left, z up, from the CG
#define CR_OFF_WHEEL_RADIUS 0x10
#define CR_OFF_WHEEL_TYREWIDTH 0x14
#define CR_OFF_WHEEL_INDEX 0x18    // the record's own 0..3
#define CR_OFF_MASS 0x220          // TONNES
#define CR_OFF_BODY_DIMS 0x224     // length, width, height
#define CR_OFF_INERTIA 0x230       // Ixx, then +0x14 Iyy, then +0x14 Izz, tonne m^2
#define CR_OFF_INERTIA_STRIDE 0x14
#define CR_OFF_CAMERA_INFO 0x720   // CameraInfo: count, then POVs from +0x10
#define CR_OFF_HUD_INFO 0x7F0      // CarHudInfo; see CarRec.hudAngle
#define CR_OFF_POV_STRIDE 0x10

static u32 rd32le(const u8* p) {
	return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

// Little-endian float. Goes through memcpy because the record buffer has no
// alignment guarantee and a cast would be a misaligned load on ARM.
static float rdf32le(const u8* p) {
	u32 bits = rd32le(p);
	float out;
	memcpy(&out, &bits, sizeof(out));
	return out;
}

// Fills `out` with the rigid body and derives the wheelbase, tracks and so on.
// Leaves valid false, so carsim never gets a car with no mass, unless the wheels
// carry their own indices in order, the sizes are plausible and the inertia is
// the uniform-box tensor of the mass and dimensions.
static void parseChassis(const u8* rec, CarChassis* out) {
	memset(out, 0, sizeof(*out));

	out->mass = rdf32le(rec + CR_OFF_MASS) * 1000.0f;   // tonnes -> kg
	out->length = rdf32le(rec + CR_OFF_BODY_DIMS + 0);
	out->width  = rdf32le(rec + CR_OFF_BODY_DIMS + 4);
	out->height = rdf32le(rec + CR_OFF_BODY_DIMS + 8);
	for (int i = 0; i < 3; i++)
		out->inertia[i] = rdf32le(rec + CR_OFF_INERTIA + i * CR_OFF_INERTIA_STRIDE) * 1000.0f;

	// Checked apart from `ok`: a bad value here doesn't spoil the rigid body.
	out->dragCoef = rdf32le(rec + CR_OFF_DRAG);
	if (!(out->dragCoef > 1.0e-6f && out->dragCoef < 1.0e-2f))
		out->dragCoef = 0.0f;

	bool ok = out->mass > 200.0f && out->mass < 40000.0f &&
		out->length > 1.0f && out->length < 25.0f &&
		out->width > 0.5f && out->width < 5.0f &&
		out->height > 0.5f && out->height < 6.0f;

	for (int i = 0; i < CARPHYS_WHEELS; i++) {
		const u8* w = rec + CR_OFF_WHEELS + i * CR_OFF_WHEEL_STRIDE;
		CarWheel* d = &out->wheel[i];
		for (int c = 0; c < 3; c++)
			d->pos[c] = rdf32le(w + CR_OFF_WHEEL_POS + c * 4);
		d->radius = rdf32le(w + CR_OFF_WHEEL_RADIUS);
		d->tyreWidth = rdf32le(w + CR_OFF_WHEEL_TYREWIDTH);
		// A wrong index means a wrong stride.
		if ((int)rd32le(w + CR_OFF_WHEEL_INDEX) != i)
			ok = false;
		if (d->radius < 0.15f || d->radius > 1.2f)
			ok = false;
	}

	if (ok) {
		// The record's y is positive to the LEFT. Order is FL, FR, RR, RL.
		out->cgToFront = out->wheel[0].pos[0];
		out->cgToRear = -out->wheel[2].pos[0];
		out->wheelbase = out->cgToFront + out->cgToRear;
		out->trackFront = out->wheel[0].pos[1] - out->wheel[1].pos[1];
		out->trackRear = out->wheel[3].pos[1] - out->wheel[2].pos[1];
		if (out->trackFront < 0.0f) out->trackFront = -out->trackFront;
		if (out->trackRear < 0.0f) out->trackRear = -out->trackRear;
		out->wheelRadius = 0.25f * (out->wheel[0].radius + out->wheel[1].radius +
			out->wheel[2].radius + out->wheel[3].radius);
		if (out->cgToFront <= 0.1f || out->cgToRear <= 0.1f ||
			out->trackFront <= 0.3f || out->trackRear <= 0.3f)
			ok = false;
	}

	// The inertia must match a uniform box of the mass and dimensions, within 2%.
	if (ok) {
		float L = out->length, W = out->width, H = out->height, m = out->mass;
		float pred[3] = {
			m * (W * W + H * H) / 12.0f,
			m * (L * L + H * H) / 12.0f,
			m * (L * L + W * W) / 12.0f
		};
		for (int i = 0; i < 3; i++) {
			float d = out->inertia[i] - pred[i];
			if (d < 0.0f) d = -d;
			if (d > pred[i] * 0.02f)
				ok = false;
		}
	}

	out->valid = ok;
}

// Fills `out` from one raw record. A record with no engine data (traffic) comes
// back with valid = false.
static void parsePerf(const u8* rec, CarPerf* out) {
	memset(out, 0, sizeof(*out));
	out->finalDrive = rdf32le(rec + CR_OFF_FINALDRIVE);
	out->numGears = (int)rd32le(rec + CR_OFF_NUMGEARS);
	out->reverseRatio = rdf32le(rec + CR_OFF_GEARTABLE);
	out->idleRpm = rdf32le(rec + CR_OFF_IDLE_RPM);
	out->redlineRpm = rdf32le(rec + CR_OFF_REDLINE_RPM);
	out->limiterRpm = rdf32le(rec + CR_OFF_LIMITER_RPM);
	if (out->numGears < 1 || out->numGears > CARPERF_MAX_GEARS)
		out->numGears = 0;
	// Forward gears start after the reverse and neutral slots.
	for (int g = 0; g < out->numGears; g++)
		out->gearRatio[g] = rdf32le(rec + CR_OFF_GEARTABLE + 8 + g * 4);
	for (int i = 0; i < CARPERF_TORQUE_POINTS; i++)
		out->torque[i] = rdf32le(rec + CR_OFF_TORQUE_CURVE + i * 4);

	// Sanity check: every gear counted must have a ratio, ratios must descend, the
	// final drive must be plausible and the rev range in order.
	bool ok = out->numGears > 0 && out->finalDrive > 1.0f && out->finalDrive < 10.0f &&
		out->idleRpm > 0.0f && out->redlineRpm > out->idleRpm &&
		out->limiterRpm >= out->redlineRpm && out->reverseRatio != 0.0f;
	for (int g = 0; ok && g < out->numGears; g++) {
		if (out->gearRatio[g] <= 0.0f)
			ok = false;
		else if (g > 0 && out->gearRatio[g] >= out->gearRatio[g - 1])
			ok = false;
	}
	bool anyTorque = false;
	for (int i = 0; i < CARPERF_TORQUE_POINTS; i++)
		if (out->torque[i] > 0.0f)
			anyTorque = true;
	out->valid = ok && anyTorque;
}

float carperf_torque_at(const CarPerf* p, float rpm) {
	if (!p || !p->valid)
		return 0.0f;
	// The nine points are sampled evenly across idle..limiter.
	float span = p->limiterRpm - p->idleRpm;
	if (span <= 0.0f)
		return 0.0f;
	float t = (rpm - p->idleRpm) / span * (float)(CARPERF_TORQUE_POINTS - 1);
	if (t <= 0.0f)
		return p->torque[0];
	if (t >= (float)(CARPERF_TORQUE_POINTS - 1))
		return p->torque[CARPERF_TORQUE_POINTS - 1];
	int i = (int)t;
	float f = t - (float)i;
	return p->torque[i] + (p->torque[i + 1] - p->torque[i]) * f;
}

// Total reduction from engine to road wheel for `gear`, 0 in neutral and negative
// in reverse (the table stores reverse negative).
static float gearTotalRatio(const CarPerf* p, int gear) {
	if (!p || !p->valid)
		return 0.0f;
	if (gear < 0)
		return p->reverseRatio * p->finalDrive;
	if (gear == 0 || gear > p->numGears)
		return 0.0f;
	return p->gearRatio[gear - 1] * p->finalDrive;
}

float carperf_speed_at_rpm(const CarPerf* p, int gear, float rpm, float wheelRadius) {
	float ratio = gearTotalRatio(p, gear);
	if (ratio == 0.0f)
		return 0.0f;
	// rpm -> rad/s is 2*pi/60; the wheel then turns `ratio` times slower.
	return rpm * 0.104719755f / ratio * wheelRadius;
}

float carperf_rpm_at_speed(const CarPerf* p, int gear, float speed, float wheelRadius) {
	float ratio = gearTotalRatio(p, gear);
	if (ratio == 0.0f || wheelRadius <= 0.0f)
		return p ? p->idleRpm : 0.0f;
	float rpm = speed / wheelRadius * ratio / 0.104719755f;
	return rpm < 0.0f ? -rpm : rpm;
}

// SPEED2.EXE:0x505450, and inlined into the sprintf-and-hash wrapper 0x50B9C0
// that 0x511E60 calls: the frontend's string hash, h = c + h * 0x21 from seed -1
// with a..z folded to upper case. Same hash as fng.c/trackdb.c apart from the fold.
static u32 feHashUpper(const char* s) {
	u32 h = 0xFFFFFFFFu;
	for (const unsigned char* p = (const unsigned char*)s; *p; p++) {
		unsigned char c = *p;
		if (c >= 'a' && c <= 'z')
			c = (unsigned char)(c - 0x20);
		h = (u32)c + h * 0x21u;
	}
	return h;
}

// Texture name prefixes for a car's badge and its maker's logo.
#define CARDB_BADGE_PREFIX "SECONDARY_LOGO_"        // .rdata 0x79ADA8
#define CARDB_LOGO_PREFIX "CARSELECT_MANUFACTURER_" // .rdata 0x79ADE0

// Hash of `prefix` followed by `name`.
static u32 hashPrefixed(const char* prefix, const char* name) {
	char key[80];
	snprintf(key, sizeof(key), "%s%s", prefix, name);
	return feHashUpper(key);
}

// Reads one 0x80034A30 performance-config container: each car's measures and where
// its table sits, and the Extrema block. `begin`/`end` are the file offsets of the
// container's payload. Leaves measureOk false if Extrema is missing (retail
// LoaderPerformanceConfigChunk, Speed.elf 0x801C3688).
static void readPerfConfig(FILE* f, long begin, long end, CarDb* out) {
	long co = begin;
	int nth = 0;
	while (co + 8 <= end) {
		u8 h[8];
		if (fseek(f, co, SEEK_SET) != 0 || fread(h, 1, 8, f) != 8)
			break;
		const u32 ct = rd32le(h);
		const u32 cs = rd32le(h + 4);
		const long pay = co + 8;
		if (ct == CARDB_PERF_TABLE_CHUNK) {
			u8 cb[4];
			if (fseek(f, pay, SEEK_SET) == 0 && fread(cb, 1, 4, f) == 4) {
				const u32 rows = rd32le(cb);
				if (rows > 0 && nth < CARDB_PERF_MAX_TABLES) {
					u8 v0[4], vN[4];
					const long r0 = pay + 4;
					const long rN = r0 + (long)(rows - 1) * CARDB_PERF_ROW_SIZE;
					if (rN + 4 <= pay + (long)cs &&
							fseek(f, r0, SEEK_SET) == 0 && fread(v0, 1, 4, f) == 4 &&
							fseek(f, rN, SEEK_SET) == 0 && fread(vN, 1, 4, f) == 4) {
						for (int i = 0; i < out->count; i++) {
							if (out->recs[i].carType != nth)
								continue;
							out->recs[i].measureStock = rdf32le(v0);
							out->recs[i].measureMax = rdf32le(vN);
							// Traffic has one empty row, which would otherwise
							// read as the slowest car in the game.
							out->recs[i].measureValid = rows > 1;
							out->recs[i].perfRowsAt = r0;
							out->recs[i].perfRowCount = (int)rows;
							break;
						}
					}
				}
				if (nth < CARDB_PERF_MAX_TABLES)
					nth++;
			}
		} else if (ct == CARDB_PERF_EXTREMA_CHUNK && cs >= CARDB_EXTREMA_SIZE) {
			u8 ex[CARDB_EXTREMA_SIZE];
			if (fseek(f, pay, SEEK_SET) == 0 &&
					fread(ex, 1, CARDB_EXTREMA_SIZE, f) == CARDB_EXTREMA_SIZE) {
				out->measureLo = rdf32le(ex + CARDB_EXTREMA_MEASURE_LO);
				out->measureHi = rdf32le(ex + CARDB_EXTREMA_MEASURE_HI);
				out->measureOk = out->measureHi > out->measureLo;
				for (int k = 0; k < CARDB_EXTREMA_FLOATS; k++)
					out->extrema[k] = rdf32le(ex + 4 * k);
				out->extremaOk = true;
			}
		}
		if (cs == 0 && ct == 0)
			break;
		co = pay + (long)cs;
	}
}

bool cardb_load(const char* bunPath, CarDb* out) {
	memset(out, 0, sizeof(*out));

	FILE* f = fopen(bunPath, "rb");
	if (!f)
		return false;
	if (fseek(f, 0, SEEK_END) != 0) {
		fclose(f);
		return false;
	}
	long fileSize = ftell(f);
	if (fileSize <= 0) {
		fclose(f);
		return false;
	}

	// The shared index (bunidx.h) knows where the chunk is, which saves walking the
	// file's chunk headers.
	long chunkOff = -1;
	u32 chunkSize = 0;
	if (!bunidx_find(bunPath, CARDB_CHUNK_TYPE, &chunkOff, &chunkSize))
		chunkOff = -1;

	if (chunkOff < 0) {
		fclose(f);
		return false;
	}

	// Records start at (chunk + 0x17) & ~0xF. The engine applies that to the loaded
	// address; it works on file offsets too, as top-level chunks are 16-aligned.
	long base = (chunkOff + 0x17) & ~0xFL;
	out->recBase = base;

	// The engine uses a fixed extent of 46 records. Clamp it to what the chunk
	// holds, in case another version's data is shorter.
	long avail = (chunkOff + 8 + (long)chunkSize) - base;
	long extent = CARDB_ARRAY_EXTENT;
	if (avail < extent)
		extent = avail;
	if (extent < CARDB_RECORD_SIZE) {
		fclose(f);
		return false;
	}
	int count = (int)(extent / CARDB_RECORD_SIZE);
	if (count > CARDB_MAX_RECORDS)
		count = CARDB_MAX_RECORDS;

	// One read for all the records rather than a seek and a read each.
	u8* all = (u8*)malloc((size_t)count * CARDB_RECORD_SIZE);
	if (!all) {
		fclose(f);
		return false;
	}
	if (fseek(f, base, SEEK_SET) != 0)
		count = 0;
	else
		count = (int)fread(all, CARDB_RECORD_SIZE, (size_t)count, f);
	// Each car's collision hull is looked up by name below.
	carhull_load(bunPath);
	int kept = 0;
	for (int i = 0; i < count; i++) {
		const u8* rec = all + (size_t)i * CARDB_RECORD_SIZE;
		CarRec* r = &out->recs[kept++];
		memcpy(r->name, rec + CR_OFF_NAME, 31);
		r->name[31] = '\0';
		memcpy(r->manufacturer, rec + CR_OFF_MANUFACTURER, 31);
		r->manufacturer[31] = '\0';
		r->nameHash = rd32le(rec + CR_OFF_NAMEHASH);
		r->hasGeometry = (rec[CR_OFF_GEOMETRY] != 0) ? 1 : 0;
		// The folder in "CARS\<dir>\GEOMETRY.BIN": the text between the first and
		// last separator, of either kind. Stays "" for any other shape of path,
		// which the caller treats as "no model on the SD card".
		r->geomDir[0] = '\0';
		if (r->hasGeometry) {
			const char* path = (const char*)(rec + CR_OFF_GEOMETRY);
			const char* first = NULL;
			const char* last = NULL;
			for (const char* p = path; *p && (p - path) < 32; p++) {
				if (*p != '\\' && *p != '/')
					continue;
				if (!first)
					first = p;
				last = p;
			}
			if (first && last && last > first + 1) {
				size_t n = (size_t)(last - first - 1);
				if (n > sizeof(r->geomDir) - 1)
					n = sizeof(r->geomDir) - 1;
				memcpy(r->geomDir, first + 1, n);
				r->geomDir[n] = '\0';
			}
		}
		r->flags = rec[CR_OFF_FLAGS];
		r->wheelOuter = (s8)rec[CR_OFF_WHEEL_OUTER];
		r->wheelInnerMin = (s8)rec[CR_OFF_WHEEL_INNER_MIN];
		r->wheelInnerMax = (s8)rec[CR_OFF_WHEEL_INNER_MAX];
		r->carType = (int)rd32le(rec + CR_OFF_CARTYPE);
		r->kind = (int)rd32le(rec + CR_OFF_KIND);
		r->stockPaint = rd32le(rec + CR_OFF_STOCK_PAINT);
		memcpy(r->trafficWeight, rec + CR_OFF_TRAFFIC_WEIGHT, CARDB_TRAFFIC_ZONE_TYPES);
		memcpy(r->trafficNoLoad, rec + CR_OFF_TRAFFIC_NO_LOAD, CARDB_TRAFFIC_ZONE_TYPES);
		r->skinCount = (s8)rec[CR_OFF_SKIN_COUNT];
		memcpy(r->skins, rec + CR_OFF_SKINS, CARDB_MAX_SKINS);
		parsePerf(rec, &r->perf);
		parseChassis(rec, &r->chassis);
		memcpy(r->phys.raw, rec + CARPHYS_CPI_OFFSET, CARPHYS_CPI_SIZE);
		r->phys.boostFlag = (s8)rec[CR_OFF_BOOST_FLAG];
		// The two parses above already vet the block's main parts.
		r->phys.valid = r->perf.valid && r->chassis.valid;
		r->phys.hullN = carhull_find(r->name, &r->phys.hull);
		for (int k = 0; k < 4; k++)
			r->hudAngle[k] = rdf32le(rec + CR_OFF_HUD_INFO + 4 + 4 * k);
		// The camera points of view; the record stores x, z, y.
		const u8* ci = rec + CR_OFF_CAMERA_INFO;
		int nPov = (int)rd32le(ci);
		if (nPov < 0) nPov = 0;
		if (nPov > CARDB_POV_MAX) nPov = CARDB_POV_MAX;
		r->povCount = nPov;
		for (int k = 0; k < nPov; k++) {
			const u8* pv = ci + 0x10 + k * CR_OFF_POV_STRIDE;
			r->pov[k].type = (s16)(pv[0] | (pv[1] << 8));
			r->pov[k].angle = (u16)(pv[2] | (pv[3] << 8));
			r->pov[k].eye[0] = rdf32le(pv + 4);
			r->pov[k].eye[1] = rdf32le(pv + 12);
			r->pov[k].eye[2] = rdf32le(pv + 8);
		}
	}
	out->count = kept;

	// The performance-config container is a top-level chunk too.
	long po = 0;
	u32 sz = 0;
	if (bunidx_find(bunPath, CARDB_PERF_CHUNK_TYPE, &po, &sz))
		readPerfConfig(f, po + 8, po + 8 + (long)sz, out);

	// Replace each player car's physics block with its stock build
	// (RebuildPhysicsInfo with nothing fitted), as that is what retail drives. The
	// build matters even for a stock car: it folds the stock boost curve into the
	// torque curve, which raises the turbo cars' torque by up to half. With Extrema
	// it also gives the three ratings. Traffic keeps the shipped block.
	for (int i = 0; i < kept; i++) {
		CarRec* r = &out->recs[i];
		if (r->kind != 0 || !r->phys.valid)
			continue;
		RidePhys rp;
		ridephys_build(&rp, all + (size_t)i * CARDB_RECORD_SIZE + CARPHYS_CPI_OFFSET,
			NULL, NULL, NULL);
		memcpy(r->phys.raw, rp.cpi, CARPHYS_CPI_SIZE);
		if (out->extremaOk) {
			ridephys_ratings(&rp, out->extrema, r->rating);
			r->ratingValid = true;
		}
	}
	free(all);

	fclose(f);
	return kept > 0;
}

bool cardb_read_compleat(const char* bunPath, const CarDb* db, int carType, u8* out) {
	if (!db || !out || db->recBase <= 0)
		return false;
	int idx = -1;
	for (int i = 0; i < db->count; i++) {
		if (db->recs[i].carType == carType) {
			idx = i;
			break;
		}
	}
	if (idx < 0)
		return false;
	FILE* f = fopen(bunPath, "rb");
	if (!f)
		return false;
	const long at = db->recBase + (long)idx * CARDB_RECORD_SIZE + CARPHYS_CPI_OFFSET;
	const bool ok = fseek(f, at, SEEK_SET) == 0 &&
		fread(out, 1, RIDEPHYS_COMPLEAT_SIZE, f) == RIDEPHYS_COMPLEAT_SIZE;
	fclose(f);
	return ok;
}

int cardb_read_perf_rows(const char* bunPath, const CarDb* db, int carType, u8* rows,
		int maxRows) {
	if (!db || !rows || maxRows <= 0)
		return 0;
	const CarRec* r = NULL;
	for (int i = 0; i < db->count; i++) {
		if (db->recs[i].carType == carType) {
			r = &db->recs[i];
			break;
		}
	}
	if (!r || r->perfRowsAt <= 0 || r->perfRowCount <= 0)
		return 0;
	const int n = r->perfRowCount < maxRows ? r->perfRowCount : maxRows;
	FILE* f = fopen(bunPath, "rb");
	if (!f)
		return 0;
	const size_t want = (size_t)n * CARDB_PERF_ROW_SIZE;
	const bool ok = fseek(f, r->perfRowsAt, SEEK_SET) == 0 && fread(rows, 1, want, f) == want;
	fclose(f);
	return ok ? n : 0;
}

float cardb_perf_measure(const CarDb* db, int carType) {
	if (!db || !db->measureOk)
		return -1.0f;
	const float span = db->measureHi - db->measureLo;
	if (span <= 0.0f)
		return -1.0f;
	for (int i = 0; i < db->count; i++) {
		if (db->recs[i].carType != carType)
			continue;
		if (!db->recs[i].measureValid)
			return -1.0f;
		return (db->recs[i].measureStock - db->measureLo) / span * CARDB_MEASURE_SCALE;
	}
	return -1.0f;
}

// The build region. The retail PC build always runs as 0, US: nothing ever writes
// [0x864F24] (SPEED2.EXE:0x570A30 returns it).
//
// PORT: the config's Region key can pick another (cardb_set_build_region). What a
// region changes in SPEED2.EXE:
//   - 0x5022C0: the cars not shipped there (cardb_region_allows).
//   - 0x511E60: the badges and logos (cardb_logo_hash), e.g. the Corsa as a
//     Vauxhall in Europe and the G35 as a Skyline in Japan.
//   - Opponents' random cars: the North American or Rest of World list
//     (opponent.c pickRandomCar).
//   - 0x5712A0 / 0x571380: the language and country codes. Not ported; nothing
//     here reads them.
//   - 0x57FB40: GlobalTexturesNA.bin or ...ROW.bin, which differ only in
//     ADS_BESTBUY_BBH_A. Not ported: the port loads neither.
//   - 0x575770: the needperformance1 table's AD_BESTBUY entries off outside
//     region 0. Not ported (no such table here).
static int s_buildRegion = 0;

int cardb_build_region(void) {
	return s_buildRegion;
}

void cardb_set_build_region(int region) {
	s_buildRegion = (region >= 0 && region <= CARDB_REGION_MAX) || region == CARDB_REGION_ALL
		? region : 0;
}

// Is this one of the European regions (SPEED2.EXE:0x570A40)?
static bool cardb_region_is_euro(int region) {
	return region == 1 || (region >= 5 && region <= 9);
}

// The sub-region flag [0x7F70D0] the European arms of 0x511E60 test: 0 takes the
// Vauxhall logo and CORSA badge, anything else Opel and OPEL_CORSA. What sets it
// in retail is not decoded.
#define CARDB_EURO_SUBREGION_UK 0

// The two car types not shipped in region 0 (CORSA 7 and PEUGOT106 6) and in every
// other region (5 and 18), for 0x5022C0.
static const int kBlockedRegion0[2] = { 7, 6 }; // .data 0x7F7C48
static const int kBlockedOther[2] = { 5, 18 };  // .data 0x7F7C50

int cardb_region_for_car(int region, int carType) {
	if (region != CARDB_REGION_ALL)
		return region;
	for (int i = 0; i < 2; i++)
		if (kBlockedRegion0[i] == carType)
			return 1;
	return 0;
}

bool cardb_region_allows(int carType, int buildRegion, bool debugUnlockAll) {
	if (debugUnlockAll || buildRegion == CARDB_REGION_ALL)
		return true;
	const int* blocked = (buildRegion != 0) ? kBlockedOther : kBlockedRegion0;
	for (int i = 0; i < 2; i++) {
		if (blocked[i] == carType)
			return false;
	}
	return true;
}

// Transcribed arm for arm from SPEED2.EXE:0x511E60. Both halves start from the
// record's own string and replace it only where the region sells the car under
// another name.
u32 cardb_logo_hash(const CarRec* r, int buildRegion, bool manufacturer) {
	if (!r)
		return 0;
	buildRegion = cardb_region_for_car(buildRegion, r->carType);

	if (manufacturer) {
		// The maker's logo.
		u32 h = hashPrefixed(CARDB_LOGO_PREFIX, r->manufacturer);
		if (buildRegion == 0)
			return h;
		if (!cardb_region_is_euro(buildRegion)) {
			if (buildRegion == 3) {
				// JP: the G35 is sold as a Nissan Skyline, the IS300 as a
				// Toyota Altezza.
				if (r->carType == 0x17)
					return hashPrefixed(CARDB_LOGO_PREFIX, "NISSAN");
				if (r->carType == 0x0E)
					return hashPrefixed(CARDB_LOGO_PREFIX, "TOYOTA");
			}
			if (r->carType != 7)
				return h;
		} else {
			if (r->carType != 7)
				return h;
			if (CARDB_EURO_SUBREGION_UK == 0)
				return hashPrefixed(CARDB_LOGO_PREFIX, "VAUXHALL");
		}
		return hashPrefixed(CARDB_LOGO_PREFIX, "OPEL");
	}

	// The car's badge.
	u32 h = hashPrefixed(CARDB_BADGE_PREFIX, r->name);
	const char* sub;
	if (buildRegion == 0) {
		// The US names are the ones the records already carry, so this arm changes
		// nothing; kept to match retail.
		if (r->carType == 0x04)
			sub = "MIATA";
		else if (r->carType == 0x0B)
			sub = "TIBURON";
		else
			return h;
	} else if (!cardb_region_is_euro(buildRegion)) {
		if (buildRegion == 2) {
			if (r->carType == 0x04)
				sub = "MX5";
			else if (r->carType == 0x0B)
				sub = "TUSCANI";
			else if (r->carType == 0x07)
				sub = "OPEL_CORSA";
			else
				return h;
		} else if (buildRegion == 3) {
			switch (r->carType) {
			case 0x04: sub = "MIATA_ROADSTER_JAPAN"; break;
			case 0x02: sub = "TRUENO"; break;
			case 0x0E: sub = "ALTEZZA"; break;
			case 0x0B: sub = "COUPE"; break;
			case 0x16: sub = "FAIRLADYZ"; break;
			case 0x17: sub = "SKYLINE_JAPAN"; break;
			case 0x07: sub = "OPEL_CORSA"; break;
			default: return h;
			}
		} else {
			if (r->carType == 0x04)
				sub = "MX5";
			else if (r->carType == 0x0B)
				sub = "COUPE";
			else if (r->carType == 0x07)
				sub = "OPEL_CORSA";
			else
				return h;
		}
	} else {
		if (r->carType == 0x04)
			sub = "MX5";
		else if (r->carType == 0x0B)
			sub = "COUPE";
		else if (r->carType == 0x07)
			sub = (CARDB_EURO_SUBREGION_UK == 0) ? "CORSA" : "OPEL_CORSA";
		else
			return h;
	}
	return hashPrefixed(CARDB_BADGE_PREFIX, sub);
}

u32 cardb_placeholder_hash(void) {
	return feHashUpper("GENERICPLACEHOLDER");
}

u32 cardb_name_label_hash(const CarRec* r) {
	return hashPrefixed("CAR_NAME_", r->name);
}

u32 cardb_unlock_filter(int frontendCtx) {
	switch (frontendCtx) {
	case CARDB_CTX_ONLINE:
	case CARDB_CTX_ONLINE_CARSEL:
		return 0x1F8u;
	case CARDB_CTX_LAN:             // not in the switch: the default, 1
	case CARDB_CTX_QUICKRACE:
	case CARDB_CTX_SPLITSCREEN:
	case CARDB_CTX_CUSTOMIZE:
	default:
		return 1u;
	}
}

// "All Cars" is an exact match; the rest are bit tests in this order, so with
// several bits set the last one that matches is shown.
u32 cardb_filter_label_hash(u32 filter) {
	if (filter == CARDB_FILTER_ALL)
		return 0x6B68362Cu; // "All Cars"
	u32 h = 0xE798A2F7u;    // "Stock Cars" -- the default arm
	if (filter & CARDB_FILTER_MY_CARS)
		h = 0xE7AB43D3u; // "My Cars"
	if (filter & CARDB_FILTER_CAREER)
		h = 0xB4045365u; // "Career"
	if (filter & CARDB_FILTER_SPONSOR)
		h = 0x26FECEE7u; // "SPONSOR CARS"
	if (filter & CARDB_FILTER_RANKED)
		h = 0x1A23D5E6u; // "Ranked Cars"
	return h;
}

int cardb_build_rows(const CarDb* db, int frontendCtx, int buildRegion,
		bool unlockAll, CarRow* rows, int maxRows) {
	if (!db || !rows || maxRows <= 0)
		return 0;

	// Two retail passes in one loop:
	//
	// 1. DefaultStockCars (SPEED2.EXE:0x516500) keeps up to 0x30 records that have
	//    a geometry path, bit 1 of the flags set, and are player cars. In the
	//    shipped table that is car types 0..30.
	// 2. BuildCarList (0x4E22E0) drops those the region does not ship, those with
	//    no art on the disc, and those still locked.
	//
	// Retail then sorts with a comparator that never swaps, so record order is the
	// final order.
	//
	// Two of pass 2's gates are not applied here:
	//  - Unlocked (0x534180): under the stock filter it accepts every stock car
	//    whatever the profile holds, so `filter` and `unlockAll` go unused.
	//  - Art on disc (0x610180): it looks for the car's CARS\<NAME>\ directory,
	//    which this port does not ship. The geometry-path test stands in for it.
	//
	// Don't pass unlockAll to the region test: that one is about which cars the
	// disc ships, not about career progress.
	u32 filter = cardb_unlock_filter(frontendCtx);
	(void)filter;
	(void)unlockAll;

	int n = 0;
	int stock = 0;
	for (int i = 0; i < db->count && n < maxRows; i++) {
		const CarRec* r = &db->recs[i];

		// Pass 1.
		if (!r->hasGeometry)
			continue;
		if (((r->flags >> 1) & 1) == 0)
			continue;
		if (r->kind != 0) // traffic needs the debug global 0x838470
			continue;
		if (stock >= CARDB_MAX_STOCK)
			break;
		stock++;

		// Pass 2.
		if (r->carType < 0)
			continue;
		if (!cardb_region_allows(r->carType, buildRegion, /*debugUnlockAll=*/false))
			continue;

		rows[n].carType = r->carType;
		rows[n].badgeHash = cardb_logo_hash(r, buildRegion, false);
		rows[n].logoHash = cardb_logo_hash(r, buildRegion, true);
		snprintf(rows[n].geomDir, sizeof(rows[n].geomDir), "%s", r->geomDir);
		memcpy(rows[n].rating, r->rating, sizeof(rows[n].rating));
		rows[n].ratingValid = r->ratingValid;
		rows[n].nameHash = r->nameHash;
		rows[n].stockPaint = r->stockPaint;
		rows[n].tunedSlot = -1;
		rows[n].careerSlot = -1;
		rows[n].sponsorIdx = -1;
		n++;
	}

	return n;
}
