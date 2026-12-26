// Builds the AI opponents and drives them; opponent.h has the overview. First the
// builders (career, Quick Race, LAN, free roam), then the driving: where each car goes on
// the road, how it avoids others, and the per-frame update.
#include "opponent.h"
#include "difficulty.h"
#include "futurepoints.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// What an opponent's FuturePoints works with: whose forks to decide, and the car its
// speeds are planned for.
typedef struct {
	OpponentField* f;
	int i;
	FPCar car;
	bool carSet;
	float retryAt;      // raceSec before which a lost walk is not tried again
	float bendLimit; // PORT: the drive path's own speed limit now (fpAim), m/s
	float bendAt;    // raceSec it was made
} FpCtx;

// -------------------------------------------------------------- the generator
//
// Retail's bRandom on the session's one random state. The car picker, the names, the grid
// swap and the AI cars' parts all draw on it.
static u32 bRandomNext(u32* state, u32 n) {
	return rideinfo_random(state, n);
}

// ------------------------------------------------------------- the car lists
//
// The car types a random pick chooses from, by region, and the SUVs used instead for an
// SUV event (0x8035B9E0, 0x8035B9FC, 0x8046DC0C).
static const u8 kCarsNorthAmerica[26] = {
	27, 19, 15, 22, 13, 11, 16, 21, 2, 14, 30, 28, 26, 4, 29, 3,
	1, 0, 24, 23, 20, 17, 12, 25, 5, 18
};
static const u8 kCarsRestOfWorld[26] = {
	27, 19, 15, 22, 13, 11, 16, 21, 2, 14, 30, 28, 26, 4, 29, 3,
	1, 0, 24, 23, 20, 17, 12, 25, 7, 6
};
static const u8 kCarsSUV[3] = { 8, 9, 10 };
// PORT: for Region=all, North America's list plus the two cars only the other one has.
static const u8 kCarsAllRegions[28] = {
	27, 19, 15, 22, 13, 11, 16, 21, 2, 14, 30, 28, 26, 4, 29, 3,
	1, 0, 24, 23, 20, 17, 12, 25, 5, 18, 7, 6
};

// Whether the car is an SUV, which has its own steering limits.
static bool isSuv(int carType) {
	for (int k = 0; k < (int)(sizeof(kCarsSUV) / sizeof(kCarsSUV[0])); k++)
		if (carType == kCarsSUV[k]) return true;
	return false;
}

// The picker's tolerance, doubled before every pass (so the first window is 0.06), and
// the value below which a target means "match the player instead".
#define OPPONENT_TOL_BASE 0.03f
#define OPPONENT_TARGET_SENTINEL 0.0f
// PORT: retail loops until something fits. The cap keeps a car table with no usable
// record from hanging the race.
#define OPPONENT_TOL_PASSES 40

// ------------------------------------------------------- the performance axis
//
// The car's stock performance measure on retail's 0..10 axis, -1 if the table has none.
static float carMeasure(const CarDb* db, int carType) {
	return cardb_perf_measure(db, carType);
}

// The table row of a car type, or -1.
static int dbRow(const CarDb* db, int carType) {
	for (int i = 0; i < db->count; i++)
		if (db->recs[i].carType == carType) return i;
	return -1;
}

// ------------------------------------------------------- the upgrade pass
//
// Fits cars with parts to reach a target; opponent.h has the modes. Measures here are raw
// points figures except where it says 0..10.

// Where the fleet's handling range sits in cardb's extrema.
#define EXTREMA_HANDLING_LO 28
#define EXTREMA_HANDLING_HI 29

static bool canMatch(const OpponentMatch* m) {
	return m && m->bunPath && m->pdb && m->player;
}

// A raw measure on the 0..10 axis, not clamped (0x801C7EF8).
static float normMeasure(const CarDb* db, float raw) {
	return (raw - db->measureLo) / (db->measureHi - db->measureLo) * CARDB_MEASURE_SCALE;
}

// The car parts database, open only while a field is being built.
static CarPartDb s_parts;
static bool s_partsOk;

static void partsOpen(const OpponentMatch* m, void (*log)(const char* msg)) {
	s_partsOk = canMatch(m) && carpartdb_load(m->bunPath, &s_parts);
	if (!s_partsOk && log)
		log("opponents: no car parts database -- the field is drawn as stock cars");
}

static void partsClose(void) {
	if (s_partsOk)
		carpartdb_free(&s_parts);
	s_partsOk = false;
}

// Fits the car on `row` with parts to reach `measure` and `handling` (< 0 for none), and
// with `nitrous` >= 0 swaps its nitrous parts for that level's. The result goes in `spec`.
// False, leaving `spec` alone, when the car's data cannot be read (retail
// MatchPerformance, 0x801C91C0 / 0x801C9108).
static bool matchSpec(const CarDb* db, int row, const OpponentMatch* m, float measure,
		float handling, int nitrous, RideSpec* spec) {
	static u8 compleat[RIDEPHYS_COMPLEAT_SIZE];
	static u8 rows[CARDB_PERF_MAX_ROWS * CARDB_PERF_ROW_SIZE];
	static RidePhys rp;
	const int carType = db->recs[row].carType;
	if (!canMatch(m) || !db->recs[row].phys.valid ||
			!cardb_read_compleat(m->bunPath, db, carType, compleat))
		return false;
	const int n = cardb_read_perf_rows(m->bunPath, db, carType, rows, CARDB_PERF_MAX_ROWS);
	if (n <= 0)
		return false;
	u8 inst[PERFDB_NUM_PARTS];
	memset(inst, 0, sizeof(inst));
	ridephys_match_performance(&rp, inst, compleat, m->pdb, rows, n, measure, handling,
		db->extremaOk ? db->extrema : NULL);
	if (nitrous >= 0) {
		perfdb_reset_to_stock(m->pdb, inst, PERF_PKG_NITROUS);
		for (int l = PERFDB_LEVEL_MIN; l <= nitrous && l <= PERFDB_LEVEL_MAX; l++) {
			const PerformancePackage* p = perfdb_package(m->pdb, PERF_PKG_NITROUS, l);
			for (u32 k = 0; p && k < p->numParts && k < PERFDB_MAX_PARTS; k++)
				perfdb_install_part(m->pdb, inst, (int)p->part[k].partId, true, false);
		}
		ridephys_build(&rp, compleat, m->pdb, inst, NULL);
	}
	memcpy(spec->inst, inst, sizeof(inst));
	for (int p = 0; p < RIDEINFO_PATHS; p++)
		spec->norm[p] = rp.level[p];
	return true;
}

// Builds the car's physics from every part in its spec, with the race type's tuning, and
// its sound levels, camber and measure. False when the record cannot be read.
static bool buildSim(Opponent* o, const CarDb* db, int row, const OpponentMatch* m,
		const RideSpec* spec) {
	static u8 compleat[RIDEPHYS_COMPLEAT_SIZE];
	static RidePhys rp;
	static CarPhysInfo phys;
	if (!canMatch(m) || !db->recs[row].phys.valid ||
			!cardb_read_compleat(m->bunPath, db, db->recs[row].carType, compleat))
		return false;
	ridephys_build(&rp, compleat, m->pdb, spec->inst, NULL);
	// The gearbox takes the class from before the race type's tuning.
	const int cls = ridephys_car_class(&rp);
	if (m->dragRace)
		ridephys_tune_for_drag(&rp);
	else if (m->driftRace)
		ridephys_tune_for_drift(&rp);   // type 3, TuneForDrift
	else if (m->shortTrack)
		ridephys_tune_for_short_track(&rp);   // type 10, TuneForShortTrack
	o->rideClass = ridephys_car_class(&rp);
	o->rideTop = ridephys_top_speed(&rp);
	phys = db->recs[row].phys;
	memcpy(phys.raw, rp.cpi, CARPHYS_CPI_SIZE);
	CarPerf perf = db->recs[row].perf;
	perf.valid = false;
	const float zero[3] = { 0.0f, 0.0f, 0.0f };
	carsim_init(&o->sim, &perf, &db->recs[row].chassis, &phys, zero, 0.0f);
	o->simReady = true;
	// A drag racer's shift timing comes from its skill record: up, down, and third
	// gear's up. Outside a career its clutch speed also goes by the race's AI skill
	// (PhysicsMover ctor, 0x801BF960).
	if (m->dragRace) {
		static const float kShiftSpeedMultipliers[3] = { 0.4f, 0.8f, 1.0f };
		const int sk = o->skill;
		const int rs = m->aiSkill < 0 ? 0 : m->aiSkill > 2 ? 2 : m->aiSkill;
		const float lo[3] = { difficulty_field(sk, 13), difficulty_field(sk, 11),
			difficulty_field(sk, 15) };
		const float hi[3] = { difficulty_field(sk, 14), difficulty_field(sk, 12),
			difficulty_field(sk, 16) };
		carsim_set_shift_tuning(&o->sim, cls, 1.0f,
			m->quickRace ? kShiftSpeedMultipliers[rs] : 1.0f, lo, hi);
		carsim_set_drag(&o->sim, true);
	} else {
		carsim_set_shift_tuning(&o->sim, cls, 1.0f, 1.0f, NULL, NULL);
	}
	if (m->driftRace)
		carsim_set_drift(&o->sim, true, m->aiSkill);
	o->parts = 0;
	for (int k = 0; k < PERFDB_NUM_PARTS; k++)
		o->parts += spec->inst[k] != 0;
	o->sndEngLevel = spec->inst[0x18] ? 3 : spec->inst[0x13] ? 2 : spec->inst[0xf] ? 1 : 0;
	o->camber = (spec->inst[0x24] ? 0.5f : 0.0f) + (spec->inst[0x23] ? 0.5f : 0.0f);
	const int tl = (int)(rp.level[PERF_PKG_TRANSMISSION] + 0.5f);   // GetUpgradeLevel
	o->sndTransLevel = tl < 0 ? 0 : (tl > 3 ? 3 : tl);
	const int ul = (int)(rp.level[PERF_PKG_TURBO] + 0.5f);
	o->sndTurboLevel = ul < 0 ? 0 : (ul > 3 ? 3 : ul);
	if (db->measureOk)
		o->perf = normMeasure(db, rp.measure);
	return true;
}

// Upgrades a car to match the player's: measure, handling (not in a drag) and nitrous
// level, and takes the player's class. False when the car stays stock.
static bool matchToPlayer(Opponent* o, const CarDb* db, int row, const OpponentMatch* m,
		RideSpec* spec) {
	if (!canMatch(m))
		return false;
	const RidePhys* pl = m->player;
	const float handling = (m->dragRace || !db->extremaOk) ? -1.0f :
		ridephys_rating(pl, db->extrema, RIDEPHYS_RATING_HANDLING);
	// GetUpgradeLevel (0x801C41DC): the spec's level, rounded.
	const int nitrous = (int)(pl->level[PERF_PKG_NITROUS] + 0.5f);
	if (!matchSpec(db, row, m, pl->measure, handling, nitrous, spec))
		return false;
	o->carClass = aidriver_car_class_raw(pl->measure);
	o->classSet = true;
	return true;
}

// ------------------------------------------------------- the random car pick
//
// Shuffles the car list, then goes through it with a doubling tolerance until a car's
// measure is at most the target plus it (retail PickRandomCarsOfSomeSort, 0x80119F24).
//
// The shuffle draws from the full count at every step, so it is not a uniform one. That is
// retail's; fixing it would change which cars turn up.
static int pickRandomCar(const CarDb* db, u32* rng, bool suv, float target,
		float playerMeasure, int playerCarType, bool allowPlayerCar) {
	const u8* list;
	int n;
	if (suv) {
		list = kCarsSUV;
		n = (int)(sizeof(kCarsSUV) / sizeof(kCarsSUV[0]));
	} else if (cardb_build_region() == 0) {
		list = kCarsNorthAmerica;
		n = (int)(sizeof(kCarsNorthAmerica) / sizeof(kCarsNorthAmerica[0]));
	} else if (cardb_build_region() == CARDB_REGION_ALL) {
		// PORT: Region=all.
		list = kCarsAllRegions;
		n = (int)(sizeof(kCarsAllRegions) / sizeof(kCarsAllRegions[0]));
	} else {
		list = kCarsRestOfWorld;
		n = (int)(sizeof(kCarsRestOfWorld) / sizeof(kCarsRestOfWorld[0]));
	}

	int order[28];
	for (int i = 0; i < n; i++) order[i] = (int)list[i];
	for (int i = 0; i < n; i++) {
		const int j = (int)bRandomNext(rng, (u32)n);
		const int t = order[i];
		order[i] = order[j];
		order[j] = t;
	}

	// No target of its own: match the player.
	const float t = target < OPPONENT_TARGET_SENTINEL ? playerMeasure : target;

	float tol = OPPONENT_TOL_BASE;
	for (int pass = 0; pass < OPPONENT_TOL_PASSES; pass++) {
		tol += tol;
		for (int k = 0; k < n; k++) {
			const int carType = order[k];
			if (!allowPlayerCar && carType == playerCarType) continue;
			const int row = dbRow(db, carType);
			if (row < 0 || !db->recs[row].hasGeometry) continue;
			const float m = carMeasure(db, carType);
			if (m < 0.0f) continue;
			if (m <= t + tol) return carType;
		}
	}
	return -1;
}

// ------------------------------------------------------------ the dressing
//
// Gives each car its body parts, paint and vinyls (rideinfo.h). The log lines carry what
// tools/randomride_check.py needs to work out the same parts offline.

// Logs the parts of `r` that differ from stock, a few to a line.
static void logParts(int i, const RideInfo* r, void (*log)(const char* msg)) {
	static RideInfo stock;
	rideinfo_init(&stock, r->db, r->car);
	rideinfo_set_stock_parts(&stock);
	char b[256];
	int n = 0;
	for (int s = 0; s < CARPARTDB_SLOTS; s++) {
		if (r->part[s] == stock.part[s])
			continue;
		const char* name = r->part[s] ? carpartdb_name(r->db, r->part[s]) : NULL;
		if (n > 160) {
			log(b);
			n = 0;
		}
		if (n == 0)
			n = snprintf(b, sizeof(b), "rideinfo: opponent %d parts", i);
		n += snprintf(b + n, sizeof(b) - (size_t)n, " %02x %s", s, name ? name : "-");
	}
	if (n)
		log(b);
}

static void logRide(int i, const char* what, const RideInfo* r, u32 rng,
		void (*log)(const char* msg)) {
	char b[200];
	int n = snprintf(b, sizeof(b), "rideinfo: opponent %d %s %s rng 0x%08lx levels ", i,
		r->car->name, what, (unsigned long)rng);
	for (int p = 0; p < RIDEINFO_PATHS; p++)
		n += snprintf(b + n, sizeof(b) - (size_t)n, p ? ",%d" : "%d",
			rideinfo_upgrade_level(&r->spec, p));
	log(b);
}

// Dresses the car: aero parts to match its upgrades and, for a car picked at random, a
// random body, paint and vinyls. Stores the result as the hashes the field keeps.
static void dressRide(Opponent* o, int i, RideInfo* r, const OpponentMatch* m, bool random,
		u32* rng, void (*log)(const char* msg)) {
	const u32 before = *rng;
	rideinfo_sync_visual(r, m->pdb, random, rng);
	rideinfo_slots(r, o->ride);
	if (log) {
		logRide(i, random ? "ride" : "kept", r, before, log);
		logParts(i, r, log);
	}
}

// Only a new skin, for the car that keeps the ride of the one before it.
static void reskinRide(int i, RideInfo* r, u32* rng, void (*log)(const char* msg)) {
	const u32 before = *rng;
	rideinfo_build_random_skin(r, rng);
	if (log) {
		logRide(i, "skin", r, before, log);
		logParts(i, r, log);
	}
}

// -------------------------------------------------------- the career's field

int opponent_build(OpponentField* f, const EventRec* ev, const CarDb* db,
		int playerCarType, int difficulty, u32* rng, const OpponentMatch* match,
		void (*log)(const char* msg)) {
	char b[320];
	if (!f) return 0;
	memset(f, 0, sizeof(*f));
	if (!ev || !db || db->count <= 0) return 0;

	f->difficulty = difficulty < 0 ? 0 : (difficulty > 2 ? 2 : difficulty);

	int count = (int)ev->opponentCount;
	if (count > OPPONENT_MAX) count = OPPONENT_MAX;
	if (count <= 0) {
		if (log) {
			snprintf(b, sizeof(b), "opponents: %s carries none -- the player races alone",
				ev->name);
			log(b);
		}
		return 0;
	}

	// The player's car as built, or its stock measure when the caller has no build.
	float pm = carMeasure(db, playerCarType);
	if (canMatch(match) && db->measureOk)
		pm = normMeasure(db, match->player->measure);
	const float playerMeasure = pm < 0.0f ? 0.0f : pm;
	// STAGE and FIXED targets are a share of the player's car type's measure range.
	const int playerRow = dbRow(db, playerCarType);
	const bool playerRange = playerRow >= 0 && db->recs[playerRow].measureValid;

	u32 localRng = OPPONENT_RNG_SEED;
	if (!rng) rng = &localRng;
	f->rngSeed = *rng;
	int prevCarType = -1;
	// One ride is used for every car, as in retail, so that an entry can keep the one
	// before it.
	static RideInfo ride;
	memset(&ride, 0, sizeof(ride));
	static PresetCar preset;
	partsOpen(match, log);

	for (int i = 0; i < count; i++) {
		const EventOpponent* src = &ev->opponents[i];
		Opponent* o = &f->car[i];
		o->raceCar = -1;
		snprintf(o->name, sizeof(o->name), "%s", src->name);
		o->skill = src->skill[f->difficulty];
		o->slot = i + 2;

		// The measure to pick the car by: the player's, unless the mode names one.
		float target = playerMeasure;
		if (src->match == EVENTOPP_MATCH_FIXED) {
			target = (float)src->matchValue;
		} else if (src->match == EVENTOPP_MATCH_STAGE) {
			// Unknown stage: a negative target makes the picker match the player.
			target = match && match->stageParam >= 0.0f ? match->stageParam : -1.0f;
		}

		// Retail quirk: with more than two opponents, a RANDOM second-to-last keeps
		// the car and parts of the one before it, with a fresh skin.
		const bool random = src->carHash == EVENTDB_OPPONENT_CAR_RANDOM;
		const bool reuse = random && count > 2 && i == count - 2 && prevCarType >= 0;
		int carType = -1;
		bool fromPreset = false;
		char how[64] = "random";
		if (reuse) {
			carType = prevCarType;
			snprintf(how, sizeof(how), "same as the car before it");
		} else if (!random) {
			// A named preset: load it and find its car.
			int prow = -1;
			if (match && match->bunPath && presetcar_load(match->bunPath, src->carHash, &preset))
				for (int k = 0; k < db->count && prow < 0; k++)
					if (db->recs[k].nameHash == preset.carHash)
						prow = k;
			if (prow >= 0) {
				carType = db->recs[prow].carType;
				fromPreset = true;
				snprintf(how, sizeof(how), "preset %s", preset.name);
			} else {
				// PORT: retail has no fallback. The shipped presets all exist, so
				// this means GLOBALB.BUN's table is missing.
				snprintf(how, sizeof(how), "preset 0x%08lX not on this card, picked at random",
					(unsigned long)src->carHash);
			}
		}
		if (carType < 0)
			carType = pickRandomCar(db, rng, ev->isSUV != 0, target,
				playerMeasure, playerCarType, true);
		// Debug (DbgFieldCar): swap in the named car after the pick, so the random
		// draws stay the same.
		if (random && !reuse && match && match->forceCarDir[0])
			for (int k = 0; k < db->count; k++)
				if (strcasecmp(db->recs[k].geomDir, match->forceCarDir) == 0) {
					carType = db->recs[k].carType;
					snprintf(how, sizeof(how), "DbgFieldCar %s", match->forceCarDir);
					break;
				}
		if (carType < 0) {
			if (log) {
				snprintf(b, sizeof(b), "opponents: %s slot %d -- no car in the table fits; "
					"skipped", o->name, o->slot);
				log(b);
			}
			continue;
		}

		const int row = dbRow(db, carType);
		o->carType = carType;
		snprintf(o->carDir, sizeof(o->carDir), "%s", row >= 0 ? db->recs[row].geomDir : "");
		const float om = carMeasure(db, carType);
		o->perf = om < 0.0f ? 0.0f : om;
		prevCarType = carType;
		// Start the ride: a new skin, the preset's parts, or stock parts.
		if (reuse) {
			if (s_partsOk)
				reskinRide(i, &ride, rng, log);
		} else if (fromPreset) {
			const int missing = rideinfo_fill_with_preset(&ride, s_partsOk ? &s_parts : NULL,
				&db->recs[row], &preset, canMatch(match) ? match->pdb : NULL);
			if (missing) {
				const size_t n = strlen(how);
				snprintf(how + n, sizeof(how) - n, " (%d part(s) not in the database)", missing);
			}
		} else if (row >= 0) {
			rideinfo_init(&ride, s_partsOk ? &s_parts : NULL, &db->recs[row]);
			if (s_partsOk)
				rideinfo_set_stock_parts(&ride);
		}

		// Upgrade it by the entry's mode.
		const char* built = "stock";
		if (row >= 0 && src->match == EVENTOPP_MATCH_PLAYER) {
			if (matchToPlayer(o, db, row, match, &ride.spec))
				built = "matched to the player";
		} else if (row >= 0 && src->match != EVENTOPP_MATCH_NONE && canMatch(match) &&
				playerRange && !(src->match == EVENTOPP_MATCH_STAGE && match->stageParam < 0.0f)) {
			// The 0..10 figure, as a share of the player's car's range (0x8011A488).
			float p = src->match == EVENTOPP_MATCH_STAGE ? match->stageParam :
				src->match == EVENTOPP_MATCH_FIXED ? (float)src->matchValue : 0.0f;
			p = p < 0.0f ? 0.0f : (p > CARDB_MEASURE_SCALE ? CARDB_MEASURE_SCALE : p);
			const float lo = db->recs[playerRow].measureStock;
			const float hi = db->recs[playerRow].measureMax;
			const float raw = p / CARDB_MEASURE_SCALE * (hi - lo) + lo;
			const float handling = (match->dragRace || !db->extremaOk) ? -1.0f :
				p / CARDB_MEASURE_SCALE * (db->extrema[EXTREMA_HANDLING_HI] -
					db->extrema[EXTREMA_HANDLING_LO]) + db->extrema[EXTREMA_HANDLING_LO];
			if (matchSpec(db, row, match, raw, handling, -1, &ride.spec)) {
				built = src->match == EVENTOPP_MATCH_STAGE ? "matched to the stage" :
					"matched to its fixed measure";
				// Retail quirk: the raw measure is clamped as if it were 0..10, so
				// this is class 0 for every car.
				o->carClass = aidriver_car_class(raw, db->measureLo, db->measureHi);
				o->classSet = true;
				// Then its nitrous to the player's level.
				const int nitrous = PERF_PKG_NITROUS;
				rideinfo_match_upgrade_level(&ride.spec, match->pdb,
					match->player->level[PERF_PKG_NITROUS] / 3.0f, &nitrous, 1);
			}
		}
		// Dress it, then build the physics on every part it ended up with.
		if (row >= 0 && s_partsOk)
			dressRide(o, i, &ride, match, random && !reuse, rng, log);
		if (row >= 0 && canMatch(match))
			buildSim(o, db, row, match, &ride.spec);
		if (row >= 0 && !o->simReady) {
			const float zero[3] = { 0.0f, 0.0f, 0.0f };
			carsim_init(&o->sim, &db->recs[row].perf, &db->recs[row].chassis,
				&db->recs[row].phys, zero, 0.0f);
			o->simReady = true;
			// Stock (no ride to tune): still the drift's physics.
			if (match && match->driftRace)
				carsim_set_drift(&o->sim, true, match->aiSkill);
		}

		f->count = i + 1;
		if (log) {
			char cls[16] = "";
			if (o->classSet)
				snprintf(cls, sizeof(cls), ", class %d", o->carClass);
			snprintf(b, sizeof(b), "opponents: slot %d %s -- %s (type %d, perf %.2f vs "
				"player %.2f), skill %d, %s; %s, %d part(s)%s", o->slot, o->name,
				row >= 0 ? db->recs[row].name : "?", carType, o->perf, playerMeasure,
				(int)o->skill, how, built, o->parts, cls);
			log(b);
		}
	}
	partsClose();
	return f->count;
}

// ------------------------------------------------------ the Quick Race field
//
// The 53 names a Quick Race field is drawn from (QuickRaceCharacterNames, 0x8035B90C).
static const char* const kQuickRaceNames[53] = {
	"Phil", "Scott", "Kristian", "Carl", "Steve", "Stefan", "Jason", "Greg",
	"Marc", "Audrey", "Ben", "Mike", "Vlad", "Russ", "Neil", "Mario", "Al",
	"Carla", "Frank", "Carol", "Serena", "Bill", "Antonio", "Michelle",
	"Vince", "Amy", "Matt", "Bryce", "Clarence", "Ryan", "Eric", "Daryl",
	"Stan", "Brent", "Dana", "Hector", "Stacey", "Alex", "Simon", "Timmy",
	"Terry", "Jackie", "Alden", "Jared", "Paul", "Arnel", "Jamey", "Brian",
	"Gary", "Lola", "Kirby", "Don", "Marcel"
};
#define QR_NAME_COUNT 53
// Retail always draws eight names, whatever the size of the field.
#define QR_NAMES_DRAWN 8
// Draws per name before giving up on finding an unused one.
#define QR_NAME_TRIES 100

// Leaves a name NULL if every draw hits one already taken, which 53 names make unlikely.
void opponent_random_character_names(const char** out, int n, u32* rng) {
	bool used[QR_NAME_COUNT];
	memset(used, 0, sizeof(used));
	for (int i = 0; i < n; i++) {
		out[i] = NULL;
		for (int t = 0; t < QR_NAME_TRIES; t++) {
			const int k = (int)bRandomNext(rng, QR_NAME_COUNT);
			if (used[k]) continue;
			used[k] = true;
			out[i] = kQuickRaceNames[k];
			break;
		}
	}
}

static void quickRaceNames(const char* out[QR_NAMES_DRAWN], u32* rng) {
	opponent_random_character_names(out, QR_NAMES_DRAWN, rng);
}

const char* opponent_random_character_name(u32* rng) {
	return kQuickRaceNames[bRandomNext(rng, QR_NAME_COUNT)];
}

int opponent_career_grid(OpponentField* f, int kind, int prevPlace, u32* rng) {
	const int n = f ? f->count : 0;
	int player = kind == 2 ? n + 1 : 1;
	for (int i = 0; i < n; i++)
		f->car[i].slot = kind == 2 ? i + 1 : i + 2;
	if (kind == 3 && n > 0) {
		const int d = (int)bRandomNext(rng, (u32)(1 + n));
		if (d > 0) {
			const int s = f->car[d - 1].slot;
			f->car[d - 1].slot = player;
			player = s;
		}
	}
	if (n > 0 && prevPlace > 0 && prevPlace != player) {
		for (int i = 0; i < n; i++) {
			if (f->car[i].slot == prevPlace) {
				f->car[i].slot = player;
				player = prevPlace;
				break;
			}
		}
	}
	return player;
}

int opponent_build_quickrace(OpponentField* f, int count, const CarDb* db,
		int playerCarType, int strength, u32* rng, int* playerSlot,
		const OpponentMatch* match, int startKind, void (*log)(const char* msg)) {
	char b[320];
	if (playerSlot) *playerSlot = 1;
	if (!f) return 0;
	memset(f, 0, sizeof(*f));
	if (!db || db->count <= 0) return 0;
	if (count > OPPONENT_MAX) count = OPPONENT_MAX;
	// No opponents: no field, and no names drawn either.
	if (count <= 0) {
		if (log) log("opponents: quick race with no opponents -- the player races alone");
		return 0;
	}
	f->difficulty = strength < 0 ? 0 : (strength > 2 ? 2 : strength);

	float pm = carMeasure(db, playerCarType);
	if (canMatch(match) && db->measureOk)
		pm = normMeasure(db, match->player->measure);
	const float playerMeasure = pm < 0.0f ? 0.0f : pm;

	u32 localRng = OPPONENT_RNG_SEED;
	if (!rng) rng = &localRng;
	f->rngSeed = *rng;

	const char* names[QR_NAMES_DRAWN];
	quickRaceNames(names, rng);

	for (int i = 0; i < count; i++) {
		Opponent* o = &f->car[i];
		o->raceCar = -1;
		o->carType = -1;
		snprintf(o->name, sizeof(o->name), "%s", names[i] ? names[i] : "");
		o->slot = i + 2;
		// Matched to the player's measure, and never from the SUV list.
		const int carType = pickRandomCar(db, rng, false, -1.0f, playerMeasure,
			playerCarType, true);
		// The Quick Race difficulty is the opponents' strength.
		o->skill = (s8)difficulty_pick_skill(f->difficulty, rng);
		if (carType < 0) {
			if (log) {
				snprintf(b, sizeof(b), "opponents: %s slot %d -- no car in the table fits; "
					"skipped", o->name, o->slot);
				log(b);
			}
			continue;
		}
		o->carType = carType;
		f->count = i + 1;
	}

	// Upgrade every car to the player's and dress it. With two or more, the last takes
	// the car, parts and all, of the one before it with a fresh skin (retail
	// MatchAICarPerformanceToPlayer, 0x8011A90C).
	const int sameFrom = count > 1 ? count - 1 : 0;
	static RideInfo ride;
	bool matched[OPPONENT_MAX] = { false };
	partsOpen(match, log);
	for (int i = 0; i < f->count; i++) {
		Opponent* o = &f->car[i];
		if (o->carType < 0)
			continue;
		const bool same = sameFrom != 0 && i >= sameFrom && i > 0 && f->car[i - 1].carType >= 0;
		if (same) {
			o->carType = f->car[i - 1].carType;
			matched[i] = matched[i - 1];
			o->carClass = f->car[i - 1].carClass;
			o->classSet = f->car[i - 1].classSet;
		}
		const int row = dbRow(db, o->carType);
		snprintf(o->carDir, sizeof(o->carDir), "%s", row >= 0 ? db->recs[row].geomDir : "");
		const float om = carMeasure(db, o->carType);
		o->perf = om < 0.0f ? 0.0f : om;
		if (row < 0)
			continue;
		if (same) {
			if (s_partsOk) {
				reskinRide(i, &ride, rng, log);
				rideinfo_slots(&ride, o->ride);
			}
		} else {
			// Stock parts first; this draws no random numbers.
			rideinfo_init(&ride, s_partsOk ? &s_parts : NULL, &db->recs[row]);
			if (s_partsOk)
				rideinfo_set_stock_parts(&ride);
			matched[i] = matchToPlayer(o, db, row, match, &ride.spec);
			if (s_partsOk)
				dressRide(o, i, &ride, match, true, rng, log);
		}
		if (canMatch(match))
			buildSim(o, db, row, match, &ride.spec);
		if (!o->simReady) {
			const float zero[3] = { 0.0f, 0.0f, 0.0f };
			carsim_init(&o->sim, &db->recs[row].perf, &db->recs[row].chassis,
				&db->recs[row].phys, zero, 0.0f);
			o->simReady = true;
		}
	}
	partsClose();

	// The grid. Kind 3: the player first, then swapped with a random driver, possibly
	// themself.
	int pSlot = 1;
	int swap = 0;
	if (startKind == 2) {
		// Kind 2: the AI first in roster order, the player last, no swap.
		int n = 0;
		for (int i = 0; i < f->count; i++)
			if (f->car[i].carType >= 0)
				f->car[i].slot = ++n;
		pSlot = n + 1;
	} else {
		swap = (int)bRandomNext(rng, (u32)(1 + count));
		if (swap > 0 && swap - 1 < f->count) {
			pSlot = f->car[swap - 1].slot;
			f->car[swap - 1].slot = 1;
		}
	}
	if (playerSlot) *playerSlot = pSlot;

	for (int i = 0; log && i < f->count; i++) {
		const Opponent* o = &f->car[i];
		if (o->carType < 0)
			continue;
		const int row = dbRow(db, o->carType);
		snprintf(b, sizeof(b), "opponents: slot %d %s -- %s (type %d, perf %.2f vs "
			"player %.2f), skill %d, %s; %s, %d part(s)", o->slot, o->name,
			row >= 0 ? db->recs[row].name : "?", o->carType, o->perf, playerMeasure,
			(int)o->skill, (sameFrom != 0 && i >= sameFrom && i > 0)
				? "same car as the one before it" : "random",
			matched[i] ? "matched to the player" : "stock", o->parts);
		log(b);
	}
	if (log) {
		if (startKind == 2)
			snprintf(b, sizeof(b), "opponents: quick race field of %d, strength %d -- "
				"DetermineStartingPositions(2), the player starts in position %d",
				f->count, f->difficulty, pSlot);
		else
			snprintf(b, sizeof(b), "opponents: quick race field of %d, strength %d -- the "
				"player starts in position %d (RandomizePlayerStartPositions drew driver %d)",
				f->count, f->difficulty, pSlot, swap);
		log(b);
	}
	return f->count;
}

// ------------------------------------------------------------ LAN race field

int opponent_build_remote(OpponentField* f, const OpponentRemote* r, int n,
		const CarDb* db, void (*log)(const char* msg)) {
	char b[192];
	if (!f) return 0;
	memset(f, 0, sizeof(*f));
	if (!db || db->count <= 0 || !r) return 0;
	if (n > OPPONENT_MAX) n = OPPONENT_MAX;
	f->difficulty = 1;
	f->rngSeed = OPPONENT_RNG_SEED;
	for (int i = 0; i < n; i++) {
		const int row = dbRow(db, r[i].carType);
		if (row < 0) {
			if (log) {
				snprintf(b, sizeof(b), "opponents: LAN racer %s (console %d) -- car type %d "
					"is not in the table; left out", r[i].name ? r[i].name : "?",
					r[i].console, r[i].carType);
				log(b);
			}
			continue;
		}
		Opponent* o = &f->car[f->count];
		o->raceCar = -1;
		o->carType = r[i].carType;
		snprintf(o->name, sizeof(o->name), "%s", r[i].name ? r[i].name : "");
		snprintf(o->carDir, sizeof(o->carDir), "%s", db->recs[row].geomDir);
		o->slot = r[i].slot;
		o->skill = 5;
		o->camber = r[i].camber;
		o->sndEngLevel = r[i].sndEng;
		o->sndTransLevel = r[i].sndTrans;
		o->sndTurboLevel = r[i].sndTurbo;
		if (r[i].ride)
			memcpy(o->ride, r[i].ride, sizeof(o->ride));
		const float om = carMeasure(db, o->carType);
		o->perf = om < 0.0f ? 0.0f : om;
		const float zero[3] = { 0.0f, 0.0f, 0.0f };
		carsim_init(&o->sim, &db->recs[row].perf, &db->recs[row].chassis,
			&db->recs[row].phys, zero, 0.0f);
		o->simReady = true;
		o->remote = true;
		o->console = r[i].console;
		o->netIn.aiDriver = true;
		o->netIn.steerIsAngle = true;
		o->netIn.gear = -1;
		f->count++;
		if (log) {
			snprintf(b, sizeof(b), "opponents: LAN racer %s (console %d) -- %s (type %d), "
				"grid position %d%s", o->name, o->console, db->recs[row].name, o->carType,
				o->slot, o->ride[0] ? ", in its own ride" : ", stock");
			log(b);
		}
	}
	return f->count;
}

// ------------------------------------------------------- free roam's racers

int opponent_pick_roam_car(const CarDb* db, int playerCarType, u32* rng) {
	if (!db || db->count <= 0 || !rng) return -1;
	const float pm = carMeasure(db, playerCarType);
	return pickRandomCar(db, rng, isSuv(playerCarType), -1.0f, pm < 0.0f ? 0.0f : pm,
		playerCarType, true);
}

int opponent_build_encounter(OpponentField* f, int count, const CarDb* db,
		int playerCarType, int strength, u32* rng, const OpponentMatch* match,
		void (*log)(const char* msg)) {
	char b[320];
	if (!f) return 0;
	memset(f, 0, sizeof(*f));
	if (!db || db->count <= 0) return 0;
	if (count > OPPONENT_MAX) count = OPPONENT_MAX;
	if (count <= 0) return 0;
	f->difficulty = strength < 0 ? 0 : (strength > 2 ? 2 : strength);

	float pm = carMeasure(db, playerCarType);
	if (canMatch(match) && db->measureOk)
		pm = normMeasure(db, match->player->measure);
	const float playerMeasure = pm < 0.0f ? 0.0f : pm;

	u32 localRng = OPPONENT_RNG_SEED;
	if (!rng) rng = &localRng;
	f->rngSeed = *rng;

	// Eight names are drawn, the first `count` used.
	const char* names[8];
	opponent_random_character_names(names, 8, rng);

	// A ride per car: filled by the first loop, upgraded and dressed by the second.
	static RideInfo rides[OPPONENT_MAX];
	bool matched[OPPONENT_MAX] = { false };
	partsOpen(match, log);
	const bool suv = isSuv(playerCarType);
	for (int i = 0; i < count; i++) {
		Opponent* o = &f->car[i];
		o->raceCar = -1;
		o->carType = -1;
		o->inactive = true;
		snprintf(o->name, sizeof(o->name), "%s", names[i] ? names[i] : "");
		o->slot = i + 2;
		// The player's measure, and the SUV list when the player drives one.
		const int carType = pickRandomCar(db, rng, suv, -1.0f, playerMeasure,
			playerCarType, true);
		const int row = carType >= 0 ? dbRow(db, carType) : -1;
		if (row >= 0) {
			// Stock parts, then random paint and part 0x9A, drawn in retail's order.
			rideinfo_init(&rides[i], s_partsOk ? &s_parts : NULL, &db->recs[row]);
			if (s_partsOk) {
				rideinfo_set_stock_parts(&rides[i]);
				rideinfo_set_random_paint(&rides[i], rng);
				rideinfo_set_random_part(&rides[i], 0x9A, 2, rng);
			}
		}
		// The career's difficulty is the strength.
		o->skill = (s8)difficulty_pick_skill(f->difficulty, rng);
		if (row < 0) {
			if (log) {
				snprintf(b, sizeof(b), "encounter: %s slot %d -- no car in the table fits; "
					"skipped", o->name, o->slot);
				log(b);
			}
			continue;
		}
		o->carType = carType;
		f->count = i + 1;
	}

	// Upgrade every car to the player's and dress it; none shares a ride here.
	for (int i = 0; i < f->count; i++) {
		Opponent* o = &f->car[i];
		if (o->carType < 0)
			continue;
		const int row = dbRow(db, o->carType);
		snprintf(o->carDir, sizeof(o->carDir), "%s", row >= 0 ? db->recs[row].geomDir : "");
		const float om = carMeasure(db, o->carType);
		o->perf = om < 0.0f ? 0.0f : om;
		if (row < 0)
			continue;
		matched[i] = matchToPlayer(o, db, row, match, &rides[i].spec);
		if (s_partsOk)
			dressRide(o, i, &rides[i], match, true, rng, log);
		if (canMatch(match))
			buildSim(o, db, row, match, &rides[i].spec);
		if (!o->simReady) {
			const float zero[3] = { 0.0f, 0.0f, 0.0f };
			carsim_init(&o->sim, &db->recs[row].perf, &db->recs[row].chassis,
				&db->recs[row].phys, zero, 0.0f);
			o->simReady = true;
		}
	}
	partsClose();

	for (int i = 0; log && i < f->count; i++) {
		const Opponent* o = &f->car[i];
		if (o->carType < 0)
			continue;
		const int row = dbRow(db, o->carType);
		snprintf(b, sizeof(b), "encounter: racer %d %s -- %s (type %d, perf %.2f vs "
			"player %.2f), skill %d, %s, %d part(s)", i, o->name,
			row >= 0 ? db->recs[row].name : "?", o->carType, o->perf, playerMeasure,
			(int)o->skill, matched[i] ? "matched to the player" : "stock", o->parts);
		log(b);
	}
	return f->count;
}

int opponent_load_models(OpponentField* f, const char* dataRoot,
		void (*log)(const char* msg)) {
	char path[600], b[224];
	int resident = 0;
	if (!f || !dataRoot) return 0;
	for (int i = 0; i < f->count; i++) {
		Opponent* o = &f->car[i];
		if (o->model || o->carDir[0] == '\0') continue;
		// Drawn as the stock car, so its lights are the stock car's too.
		memset(o->ride, 0, sizeof(o->ride));
		// One load per distinct stock car: an assembled one wears its own
		// paint and is nobody else's.
		for (int k = 0; k < i; k++) {
			if (f->car[k].model && !f->car[k].ride[0] &&
					strcmp(f->car[k].carDir, o->carDir) == 0) {
				o->model = f->car[k].model;
				o->ownsModel = false;
				break;
			}
		}
		if (o->model) continue;
		snprintf(path, sizeof(path), "%s/CARS/%s.nfsc", dataRoot, o->carDir);
		o->model = model3d_load(path);
		o->ownsModel = o->model != NULL;
		if (o->model) resident++;
		if (log) {
			snprintf(b, sizeof(b), "opponents: slot %d car CARS/%s.nfsc %s", o->slot,
				o->carDir, o->model ? "loaded" : "MISSING or invalid");
			log(b);
		}
	}
	// An opponent whose own car would not load still races: it borrows the
	// first model that did, so the grid is not short a car. One with nothing
	// to borrow is simply not drawn.
	Model3D* fallback = NULL;
	for (int i = 0; i < f->count; i++)
		if (f->car[i].model) { fallback = f->car[i].model; break; }
	for (int i = 0; i < f->count; i++) {
		if (f->car[i].model || !fallback) continue;
		f->car[i].model = fallback;
		f->car[i].ownsModel = false;
	}
	return resident;
}

// The car's own world when it has one, else the caller's.
static const CarSimWorld* carWorld(const Opponent* o, const CarSimWorld* w) {
	return o->world.groundProbe ? &o->world : w;
}

void opponent_place(OpponentField* f, int i, const CarSimWorld* w,
		const float pos[3], float yaw) {
	if (!f || i < 0 || i >= f->count || !f->car[i].simReady) return;
	carsim_place(&f->car[i].sim, carWorld(&f->car[i], w), pos, yaw);
}

// ------------------------------------------------------------- the driving
//
// Each frame every car picks an offset off the racing line and a speed, and its driver
// (aidriver.h) steers for them. Retail does this through a RaceCarController's goals,
// actions and DrivingChoice.

// Avoiding others. A racer keeps to the racing line and leaves it only to get round what
// is in front: when its path would hit a car within AVOID_HORIZON seconds it looks for an
// offset that does not (AIActionAvoidAvoidable, 0x80012A9C; ChooseOffsetFromDrivingLine,
// 0x8001E09C), and goes back once the way is clear (TryAndDriveBestLine, 0x8000EF34).
// opponent.h has the figures.
#define AVOID_HORIZON        OPPONENT_AVOID_HORIZON
#define AVOID_HOLD_SEC       OPPONENT_AVOID_HOLD_SEC
#define AVOID_STEPS          OPPONENT_AVOID_STEPS
#define AVOID_STEP_MIN       OPPONENT_AVOID_STEP_MIN
#define AVOID_RATE_MIN       OPPONENT_AVOID_RATE_MIN
#define AVOID_RATE_MAX       OPPONENT_AVOID_RATE_MAX
#define AVOID_RATE_STEP      OPPONENT_AVOID_RATE_STEP
#define AVOID_BACK_SEC       OPPONENT_AVOID_BACK_SEC
#define AVOID_BACK_RELV      OPPONENT_AVOID_BACK_RELV
#define AVOID_PLAYER_PAD    OPPONENT_AVOID_PLAYER_PAD
// Avoiding a traffic car also lasts until it is this far down the line (negative is
// behind). A racer never slows for one (0x800127B4, 0x80012BC0).
#define AVOID_TRAFFIC_PAST  OPPONENT_AVOID_TRAFFIC_PAST
// The most cars weighed up at once. PORT: the field and the player come before traffic.
#define AVOID_LIST_MAX       OPPONENT_AVOID_LIST_MAX
// How fast a drag racer moves across to a new lane, metres per metre (0x803172C4).
#define DRAG_LANE_RATE       0.151f
// PORT: how a path is tested for a hit. Retail sweeps each car's box down its drive target
// (CollisionPredictor). Here a path is the car's offset moving from `curL` to `goalL` as it
// runs down the line, sampled AVOID_SAMPLES times over the horizon, against each other
// car's footprint.
//  - The racer is assumed to do at least AVOID_PLAN_SPEED. From a standing start every path
//    would otherwise be clear, and the whole grid would make for the line at once.
//  - Paths must clear by AVOID_SIDE_PAD too, as the port's cars hold their line less
//    tightly than retail's.
//  - Two cars already that close count as a hit only if a path brings them closer still.
//    Otherwise neither of two cars side by side could ever move away.
//  - Only cars within AVOID_NEAR_M up or down the line count.
#define AVOID_SAMPLES        OPPONENT_AVOID_SAMPLES
#define AVOID_PLAN_SPEED     OPPONENT_AVOID_PLAN_SPEED
#define AVOID_SIDE_PAD       OPPONENT_AVOID_SIDE_PAD
#define AVOID_NEAR_M         OPPONENT_AVOID_NEAR_M
// With no way round, a racer mostly pushes on. It holds back only if the other car would
// still be more than AVOID_PACE_GAP ahead at the time of the hit (or is ahead when the hit
// was already due): then it asks for its own speed plus AVOID_PACE_CLOSE of any closing
// speed, never under AVOID_PACE_MIN (0x80012BC0..0x80012E68). Pushing on can use nitrous
// (updateNitrous).
#define AVOID_PACE_EPS       OPPONENT_AVOID_PACE_EPS
#define AVOID_PACE_GAP       OPPONENT_AVOID_PACE_GAP
#define AVOID_PACE_CLOSE     OPPONENT_AVOID_PACE_CLOSE
// While its car is still nearby, avoiding lasts at least this much longer than the time to
// the hit it began with (0x800127B4).
#define AVOID_DONE_PAD_SEC   OPPONENT_AVOID_DONE_PAD_SEC
#define AVOID_PACE_MIN       OPPONENT_AVOID_PACE_MIN
// Reacting to a touch (AIActionIJustGotHit, 0x800118D0). It comes before avoiding, and ends
// at the first think with no contact. The racer moves to HIT_CLEAR past the side of the car
// it touched, or just holds its offset if that car is behind. It slows only for the
// player's car ahead of it, never under HIT_FLOOR once the race is HIT_FLOOR_SEC old; one
// heading off the road with the other car ahead brakes hard instead.
// PORT: also active in the grace period after GO, or the grid's first touches hold and the
// cars go into the first bend door to door.
#define HIT_CLEAR            5.0f    // 0x803167AC
#define HIT_RATE             0.25f   // 0x803167A8
#define HIT_OVERLAP          2.8f    // 0x803167B0
#define HIT_FLOOR            20.0f   // 0x803167B8
#define HIT_FLOOR_SEC        OPPONENT_HIT_FLOOR_SEC
#define HIT_BRAKE_SEC        0.2f    // 0x803167B4
// Figures for working out whether a car is heading off the road (GetHeadingClassification,
// 0x8000DF8C) and whether a point is ahead of it (0x80016388).
#define HEAD_SLOW            1.0f    // |speed| at or under it: the nose test
#define HEAD_PREDICT         0.1f    // seconds of velocity ahead
#define HEAD_RATE_MIN        0.001f  // m/s across, the least that times an edge
#define HEAD_NEVER           99999.0f
#define HEAD_SOON            1.0f    // seconds to an edge that count as out
#define HEAD_NOSE_M          2.0f    // the nose point, metres ahead
#define HEAD_STEER_COS       0.5f    // the steer point "ahead" (60 degrees)
#define HEAD_ALONG_COS       0.342f  // nose "along the road" (70 degrees)
#define AHEAD_SLOW           1.0f    // 0x80316F24: under it, the nose not the velocity
// Getting unstuck also starts when a car is this far (m) outside the road, or heading out
// of it at this speed (m/s) or less on the MellowMover (0x80010D58).
#define UNSTUCK_OUT          20.0f   // 0x80316684
#define UNSTUCK_HEAD_SPEED   25.0f   // 0x80316688
// How far (m) a car's side stays inside the road's edge (0x803172F4).
#define LINE_EDGE_MARGIN     1.0f
// How far (m) along the line a car is looked for. Each frame: a little behind and ahead of
// where it was. When it is first placed, or turns out more than LINE_LOST_M off the line:
// LINE_FIND_M either side of where the race route says it is.
#define LINE_TRACK_BACK      15.0f
#define LINE_TRACK_AHEAD     30.0f
#define LINE_FIND_M          60.0f
#define LINE_LOST_M          20.0f

// Getting unstuck: when a racer may start backing out and when it is done.
#define UNSTUCK_SINCE_RESET  2.0f    // 0x80316670 / 0x803166C4
#define UNSTUCK_COOLDOWN     6.0f    // AllowedToCallGetUnstuckAction, 0x80317BEC
#define UNSTUCK_TOUCH_AGE    0.4f    // 0x80316690 / 0x803166D8 / 0x803166FC
#define UNSTUCK_SLOW         5.0f    // 0x80316698 / 0x803166DC / 0x80316700
#define UNSTUCK_SLOW_EPS     0.001f  // 0x8031669C / 0x80316704
#define UNSTUCK_FACING       0.9f    // HasBeenAccomplished, 0x803166D4
#define UNSTUCK_MIN_LIFE     1.3f    // GetMinLifetimeForGetUnstuck, 0x80317BF0
#define UNSTUCK_LIFETIME     OPPONENT_UNSTUCK_LIFETIME
#define UNSTUCK_DESIRED      OPPONENT_UNSTUCK_DESIRED
// The grace period after GO in seconds, in which no car gets unstuck; each later driver
// leaves it a little sooner (GracePeriodIsActive, 0x8022B510).
#define UNSTUCK_GRACE        12.0f
#define UNSTUCK_GRACE_STEP   0.5f
// How far down the line it aims to get going again. PORT: retail aims three route points
// ahead, about this far in Bayview's files.
#define UNSTUCK_GOAL_M       OPPONENT_UNSTUCK_GOAL_M

// The very-stuck test, and how long a car blinks after a reset.
#define STUCK_SAMPLE_SEC     OPPONENT_STUCK_SAMPLE_SEC
#define STUCK_AVG_SPEED      OPPONENT_STUCK_AVG_SPEED
#define STUCK_PLAYER_DIST    OPPONENT_STUCK_PLAYER_DIST
#define BLINK_SEC            OPPONENT_BLINK_SEC
// A car still overlapping another keeps blinking for its last half second (0x8021F3F4).
#define BLINK_HOLD_SEC       0.5f
// How long (s) a racer stays on the PhysicsMover after GO or a knock from the player, and
// how much longer if a wheel is off the ground when that runs out (retail's 20000 and 4000
// ticks of 4000 a second).
#define PHYS_HOLD_SEC        5.0f
#define PHYS_REARM_SEC       1.0f
// PORT: for resets when the field has no TrackRoute line. The road's height is noted when
// all four wheels are down this near the route, and trusted this far along from there.
#define ROAD_Z_LATERAL       3.0f
#define ROAD_Z_REACH         50.0f


// `from` moved `step` toward `to`, and no farther.
static float toward(float from, float to, float step) {
	if (from < to) return from + step < to ? from + step : to;
	return from - step > to ? from - step : to;
}

// The offsets, metres right of the line, a car `halfAcross` wide either side may take at
// `dist` and stay on the road. Always includes the line itself, even where an edge comes
// closer than that. False where there is no line (retail ChangeCurrentL, 0x8001DADC).
static bool roadSpan(const OpponentField* f, float dist, float halfAcross,
		float* lo, float* hi) {
	AiLineSample s;
	if (!ailine_at(f->line, dist, &s)) return false;
	*lo = s.left - s.line + LINE_EDGE_MARGIN + halfAcross;
	*hi = s.right - s.line - LINE_EDGE_MARGIN - halfAcross;
	if (*lo > 0.0f) *lo = 0.0f;
	if (*hi < 0.0f) *hi = 0.0f;
	return true;
}

// Half `o`'s width across the line: its last footprint there (linePose), or
// its chassis's before it has one.
static float halfWidth(const Opponent* o) {
	if (o->halfAcross > 0.0f) return o->halfAcross;
	return 0.5f * (o->sim.chassis.width > 0.5f ? o->sim.chassis.width : 1.8f);
}

static float keepOnRoad(float l, float lo, float hi) {
	return l < lo ? lo : (l > hi ? hi : l);
}

// The race's forks. Each is decided FORK_DECIDE_M before its sign and forgotten
// FORK_FORGET_M past it, so a circuit decides afresh every lap (retail
// DecideSignpostAsRacer, 0x8000A914).
#define FORK_DECIDE_M 60.0f
#define FORK_FORGET_M 50.0f
// How far outside a branch's road a car put back on the road may be and keep
// to the branch (chooseHere).
#define FORK_KEEP_M   2.0f

// The branch `o` is taking at `dist`, false where it is on the line there.
static bool forkRoad(const OpponentField* f, const Opponent* o, float dist, TrackLaneRoad* r) {
	return o->fork >= 0 && trackroute_fork_road(f->forks, o->fork, dist, r);
}

// PORT: the speed limit on a fork's branch. The speed profile only covers the line, so the
// branch's own bends are planned here, up to FORK_SPEED_M ahead, braked back to the car.
#define FORK_SPEED_M  150.0f
static float forkLimit(const OpponentField* f, const Opponent* o, const AiSpeedProfile* prof,
		float limit) {
	if (o->fork < 0 || !prof) return limit;
	const float step = 2.0f;   // metres a sample
	const float brake = aispeed_braking(prof);
	for (float s = 0.0f; s <= FORK_SPEED_M; s += step) {
		float k;
		if (!trackroute_fork_curv(f->forks, o->fork, o->lineDist + s, &k)) {
			if (s > 0.0f) break;   // past its end
			continue;
		}
		const float v = aispeed_corner(prof, k);
		const float cap = sqrtf(v * v + 2.0f * brake * s);
		if (cap < limit) limit = cap;
	}
	return limit;
}

// How far the branch `o` is on shifts its offsets between the car and `dist`.
static float forkShift(const OpponentField* f, const Opponent* o, float dist) {
	TrackLaneRoad r;
	if (o->fork < 0) return 0.0f;
	return (forkRoad(f, o, dist, &r) ? r.lat : 0.0f) - o->forkLat;
}

// roadSpan for the road `o` is really on: its fork's branch, or its lane's road in a drag
// (where a race splits, each pair of lanes has its own); otherwise the line's.
static bool ownRoadSpan(const OpponentField* f, const Opponent* o, float dist, float* lo,
		float* hi) {
	TrackLaneRoad r;
	const float half = halfWidth(o);
	if (!forkRoad(f, o, dist, &r) &&
			(o->lane < 0 || !trackroute_lane_road(f->lanes.lanes, o->lane, dist, &r)))
		return roadSpan(f, dist, half, lo, hi);
	*lo = r.lo + LINE_EDGE_MARGIN + half;
	*hi = r.hi - LINE_EDGE_MARGIN - half;
	if (*lo > r.lat) *lo = r.lat;
	if (*hi < r.lat) *hi = r.lat;
	return true;
}

// The edges of that same road at `dist`, metres right of the line, with no margin. Used for
// getting unstuck and the heading test: measured off the line's road, a drag racer in its
// own lane can look far off the road.
static bool roadEdges(const OpponentField* f, const Opponent* o, float dist, float* l, float* r) {
	TrackLaneRoad lr;
	if (forkRoad(f, o, dist, &lr) ||
			(o->lane >= 0 && trackroute_lane_road(f->lanes.lanes, o->lane, dist, &lr))) {
		*l = lr.lo;
		*r = lr.hi;
		return true;
	}
	AiLineSample s;
	if (!ailine_at(f->line, dist, &s)) return false;
	*l = s.left - s.line;
	*r = s.right - s.line;
	return true;
}

// The offset `o`'s choice wants at `dist`: its lane's in a drag, else `goalL`, carried along
// the branch on a fork.
static float choiceL(const OpponentField* f, const Opponent* o, float dist) {
	float at;
	if (o->lane >= 0 && trackroute_lane_at(f->lanes.lanes, o->lane, dist, &at)) return at;
	return o->goalL + forkShift(f, o, dist);
}

// Makes a traffic lane the drag racer's choice (DrivingChoice::SetChoice).
static void setLane(const OpponentField* f, Opponent* o, int lane) {
	o->lane = lane;
	o->latRate = DRAG_LANE_RATE;
	o->choiceSec = 0.0f;
	o->goalL = choiceL(f, o, o->lineDist);
}

// `gap` along the route, the short way round a lap.
static float wrapGap(const RaceRoute* route, float gap) {
	if (race_route_loops(route)) {
		const float len = race_route_length(route);
		if (gap < -0.5f * len) gap += len;
		else if (gap > 0.5f * len) gap -= len;
	}
	return gap;
}

// Finds a car on the line from where it was last frame, and returns how far
// right of the line it is. Without a line, both are the race route's.
static float trackLine(const OpponentField* f, const RaceCoord* c, float* lineDist,
		const float xy[2]) {
	if (!f->line) {
		*lineDist = c->dist;
		const float dx = xy[0] - c->onPath[0], dy = xy[1] - c->onPath[1];
		return dx * c->dir[1] - dy * c->dir[0];
	}
	float lat;
	*lineDist = ailine_track(f->line, *lineDist, LINE_TRACK_BACK, LINE_TRACK_AHEAD,
		xy, &lat, NULL);
	if (fabsf(lat) > LINE_LOST_M) {
		float again;
		const float d = ailine_track(f->line, c->dist, LINE_FIND_M, LINE_FIND_M,
			xy, &again, NULL);
		if (fabsf(again) < fabsf(lat)) {
			*lineDist = d;
			lat = again;
		}
	}
	return lat;
}

// How `s` sits on the line at `dist`: its speed down the line, and the half
// extents of its body's footprint along and across the line -- a car spun
// across the road blocks its length of it.
static void linePose(const OpponentField* f, const RaceCoord* c, float dist,
		const CarSim* s, float* alongV, float* halfAlong, float* halfAcross) {
	float p[2], dir[2] = { c->dir[0], c->dir[1] };
	if (f->line) ailine_pose(f->line, dist, 0.0f, p, dir);
	*alongV = s->vel[0] * dir[0] + s->vel[1] * dir[1];
	const float len = s->chassis.length > 1.0f ? s->chassis.length : 4.5f;
	const float wid = s->chassis.width > 0.5f ? s->chassis.width : 1.8f;
	const float fx = s->rot[0][0], fy = s->rot[0][1];
	const float fl = sqrtf(fx * fx + fy * fy);
	float ca = 1.0f, sa = 0.0f;
	if (fl > 1e-4f) {
		ca = fabsf(fx * dir[0] + fy * dir[1]) / fl;
		sa = fabsf(fx * dir[1] - fy * dir[0]) / fl;
	}
	*halfAlong = 0.5f * (ca * len + sa * wid);
	*halfAcross = 0.5f * (sa * len + ca * wid);
}

// PORT: how far (m) a car is short of a sprint line's first point. Some grids are 35 to 80 m
// back from it; retail's routes run under the grid. The distance counts toward the
// look-ahead, so cars do not cut across the road to a point well past the start.
static float shortOfStart(const OpponentField* f, const RaceRoute* route,
		const Opponent* o) {
	float p[2], dir[2];
	if (!f->line || race_route_loops(route) || o->lineDist > 0.0f ||
			!ailine_pose(f->line, 0.0f, 0.0f, p, dir))
		return 0.0f;
	const float back = -((o->sim.pos[0] - p[0]) * dir[0] + (o->sim.pos[1] - p[1]) * dir[1]);
	return back > 0.0f ? back : 0.0f;
}

// Starts a new choice from where the car is: that offset, kept on the road, or in a drag the
// nearest lane.
static void chooseHere(const OpponentField* f, Opponent* o, float lat) {
	float lo, hi;
	// A car put back on the line, or backed out of the branch, has left its fork.
	TrackLaneRoad fr;
	if (o->fork >= 0 && !(forkRoad(f, o, o->lineDist, &fr) &&
			lat >= fr.lo - FORK_KEEP_M && lat <= fr.hi + FORK_KEEP_M))
		o->fork = -1;
	o->forkLat = forkRoad(f, o, o->lineDist, &fr) ? fr.lat : 0.0f;
	// The lane first: its road is the one the offset keeps to.
	o->lane = draglane_nearest(&f->lanes, o->lineDist, lat, o->sim.pos[2], DRAGLANE_NONE,
		DRAGLANE_NONE);
	o->curL = o->goalL = ownRoadSpan(f, o, o->lineDist, &lo, &hi) ?
		keepOnRoad(lat, lo, hi) : lat;
	o->latRate = AVOID_RATE_MIN;
	o->choiceSec = AVOID_HOLD_SEC;
	if (o->lane >= 0) {
		setLane(f, o, o->lane);
		o->choiceSec = AVOID_HOLD_SEC;
	}
}

// Switches a car between the PhysicsMover and the MellowMover, the AI's cheaper default. The
// mellow tyres' grip goes by the car's performance.
static void setMover(const OpponentField* f, Opponent* o, bool mellow) {
	const float mu = f->mellowMu > 0.0f ? f->mellowMu : carsim_mellow_mu(false, 0u);
	carsim_set_mellow(&o->sim, mellow, o->perf, mu);
}

void opponent_player_contact(OpponentField* f, int i) {
	if (!f || i < 0 || i >= f->count) return;
	Opponent* o = &f->car[i];
	if (!o->simReady || !o->driving) return;
	o->hitBy |= OPPONENT_HIT_PLAYER;
	o->physSec = PHYS_HOLD_SEC;
	setMover(f, o, false);
}

void opponent_car_contact(OpponentField* f, int a, int b) {
	if (!f || a < 0 || b < 0 || a >= f->count || b >= f->count || a == b) return;
	f->car[a].hitBy |= 1u << b;
	f->car[b].hitBy |= 1u << a;
}

// ---- Collisions between race cars (OpponentColl)
// The field opponent_update last ran and its player's car, for the impulse hook.
static OpponentField* s_collField;
static const CarSim* s_collPlayer;

// Adds an impulse to the list's entry for `who`, making one if there is room.
static void addColl(OpponentColl* list, int who, float mag) {
	OpponentColl* spare = NULL;
	for (int k = 0; k < OPPONENT_COLL_MAX; k++) {
		OpponentColl* c = &list[k];
		if (c->used && c->who == who) {
			c->mag += mag;
			c->age = 0.0f;
			return;
		}
		if (!c->used && !spare) spare = c;
	}
	if (!spare) return;
	spare->used = true;
	spare->who = (s8)who;
	spare->mag = mag;
	spare->age = 0.0f;
}

// Ends collisions that have had no impulse for OPPONENT_COLL_LIFE.
static void ageColl(OpponentColl* list, float dt) {
	for (int k = 0; k < OPPONENT_COLL_MAX; k++) {
		OpponentColl* c = &list[k];
		if (c->used && (c->age += dt) > OPPONENT_COLL_LIFE) c->used = false;
	}
}

// The opponent driving `s`, -1 for none.
static int opponentOf(const OpponentField* f, const CarSim* s) {
	for (int k = 0; k < f->count; k++)
		if (&f->car[k].sim == s) return k;
	return -1;
}

// carsim's impulse hook. Adds the impulse to both cars' lists; only collisions between two
// race cars are kept.
static void onCollImpulse(const CarSim* car, const CarSim* other, CarSimProp* prop, bool ground,
		const float pos[3], const float imp[3], float slip) {
	(void)prop;
	(void)ground;
	(void)pos;
	(void)slip;
	OpponentField* f = s_collField;
	if (!f || !car || !other) return;
	const int a = opponentOf(f, car), b = opponentOf(f, other);
	const bool aPlayer = car == s_collPlayer, bPlayer = other == s_collPlayer;
	if ((a < 0 && !aPlayer) || (b < 0 && !bPlayer)) return;
	const float mag = sqrtf(imp[0] * imp[0] + imp[1] * imp[1] + imp[2] * imp[2]);
	addColl(a >= 0 ? f->car[a].coll : f->playerColl, b >= 0 ? b : OPPONENT_COLL_PLAYER, mag);
	addColl(b >= 0 ? f->car[b].coll : f->playerColl, a >= 0 ? a : OPPONENT_COLL_PLAYER, mag);
}

void opponent_start_driving(OpponentField* f, const CarDb* db,
		const RaceRoute* route, void (*log)(const char* msg)) {
	if (f) f->log = log;
	if (!f) return;
	if (!route) {
		// PORT: with no route (LAN Outrun) every car here is a LAN racer's, driven
		// by its own console, so no AI needs a road.
		f->raceSec = 0.0f;
		f->playerTracked = false;
		for (int i = 0; i < f->count; i++) {
			Opponent* o = &f->car[i];
			o->driving = o->simReady && o->remote;
			if (!o->driving) continue;
			o->blinkSec = 0.0f;
			o->finished = false;
			setMover(f, o, false);
		}
		return;
	}
	char b[224];
	f->raceSec = 0.0f;
	f->playerTracked = false;

	// Class first: a profile's top speed is its class's quickest car's, and its grip the
	// class's lowest.
	float classTop[4] = { 0 }, classGrip[4] = { 0 };
	for (int i = 0; i < f->count; i++) {
		Opponent* o = &f->car[i];
		o->driving = false;
		o->prof = NULL;
		if (!o->simReady) continue;

		float lo = db ? db->measureLo : 0.0f;
		float hi = db ? db->measureHi : 10.0f;
		if (!o->classSet)
			o->carClass = aidriver_car_class(o->perf, lo, hi);
		o->topSpeed = o->sim.topSpeed > 5.0f ? o->sim.topSpeed : 90.0f;
		if (o->topSpeed > classTop[o->carClass]) classTop[o->carClass] = o->topSpeed;
		// The grip cap is that of the mover the car races on: the MellowMover's
		// friction cap, or the car's own tyres in a drag or street drift.
		const float g = f->physicsMover ? carsim_tyre_grip(&o->sim)
			: (f->mellowMu > 0.0f ? f->mellowMu : carsim_mellow_mu(false, 0u));
		if (classGrip[o->carClass] <= 0.0f || g < classGrip[o->carClass])
			classGrip[o->carClass] = g;
	}
	// Then one profile a car, from its own acceleration (ScrubSpeeds, 0x80036CD8).
	for (int i = 0; i < OPPONENT_MAX; i++) {
		aispeed_free(f->prof[i]);
		f->prof[i] = NULL;
		if (i >= f->count || !f->car[i].simReady) continue;
		const Opponent* o = &f->car[i];
		float accel[CARSIM_ACCEL_N];
		const float top = carsim_accel_table(&o->sim, accel);
		f->prof[i] = aispeed_build(route, f->line, o->carClass, classTop[o->carClass],
			top > 0.0f ? accel : NULL, top, classGrip[o->carClass], log);
	}

	for (int i = 0; i < f->count; i++) {
		Opponent* o = &f->car[i];
		if (!o->simReady) continue;
		int cls = o->carClass;
		aidriver_init(&o->drv, cls);
		aidrift_init(&o->drift);
		if (o->rideTop <= 0.0f) {
			o->rideClass = o->carClass;
			o->rideTop = o->topSpeed;
		}
		o->drv.suv = isSuv(o->carType);
		o->drv.shortTrack = f->shortTrack;
		o->prof = f->prof[i];
		// How much of the speed limit its skill lets it use. The career difficulty has
		// already chosen the skill, so it is not applied again.
		o->skillScale = difficulty_field(o->skill,
			f->shortTrack ? DIFF_STREETX_SPEED_SCALE : DIFF_RACER_SPEED_SCALE);
		o->lookahead = 0.0f;
		o->lookaheadSec = 0.0f;
		// No boost until the first recompute, which the large age makes immediate.
		o->boost = 1.0f;
		o->boostSec = 1e6f;
		o->sim.catchup = 1.0f;
		// Nitrous never used yet.
		o->nosOnAt = o->nosOffAt = o->nosMonoAt = 0.0f;
		o->nosAction = o->nosMono = o->nosOn = false;
		o->nosWhy = OPP_NOS_STOP_NONE;
		o->nosLine = o->nosRouteSec = 0.0f;
		o->nosFillAt = o->nosFillPct = 0.0f;
		// Its own random state, so cars do not jitter in step.
		o->rng = f->rngSeed ^ (0x9E3779B9u * (u32)(i + 1));
		o->fork = -1;
		o->forkLat = 0.0f;
		o->forkSeen = 0;
		if (o->fp) fp_clear(o->fp);
		if (o->fpCtx) {
			((FpCtx*)o->fpCtx)->carSet = false;
			((FpCtx*)o->fpCtx)->retryAt = 0.0f;
		}
		o->fpOn = false;

		float xy[2] = { o->sim.pos[0], o->sim.pos[1] };
		race_coord_init(route, &o->coord, xy);
		float lat = 0.0f;
		o->lineDist = f->line ? ailine_track(f->line, o->coord.dist, LINE_FIND_M,
			LINE_FIND_M, xy, &lat, NULL) : o->coord.dist;
		if (!f->line) lat = trackLine(f, &o->coord, &o->lineDist, xy);
		// PORT: each starts on the offset its grid slot put it at (chosen below, once
		// the whole grid is placed) and joins the line when the way is clear. What
		// retail starts with is not decoded.
		o->lineLat = lat;
		linePose(f, &o->coord, o->lineDist, &o->sim, &o->alongV, &o->halfAlong,
			&o->halfAcross);
		o->desired = 0.0f;
		o->driving = true;

		// The grid placement counts as the car's last reset.
		o->unstuck = false;
		o->unstuckSec = 0.0f;
		o->sinceUnstuck = 1e6f;
		o->sinceReset = 0.0f;
		o->progressN = o->progressIdx = 0;
		o->progressSec = 0.0f;
		o->progressAt = o->lineDist;
		o->roadZ = o->sim.pos[2];
		o->roadDist = o->coord.dist;
		o->blinkSec = 0.0f;
		// The grid starts on the PhysicsMover, with its timer full.
		o->physSec = PHYS_HOLD_SEC;
		o->finished = false;
		setMover(f, o, false);
	}

	// PORT: a grid short of a sprint line's start is measured off the line's first
	// point, and a bend on the way there puts every offset out by about the same.
	// Held to the road's edge one by one, the field would funnel into a single lane, so
	// they are shifted together, just enough to bring the farthest onto the road.
	float overR = 0.0f, overL = 0.0f;
	for (int i = 0; i < f->count; i++) {
		const Opponent* o = &f->car[i];
		float lo, hi;
		if (!o->driving || shortOfStart(f, route, o) <= 0.0f ||
				!roadSpan(f, o->lineDist, halfWidth(o), &lo, &hi))
			continue;
		if (o->lineLat - hi > overR) overR = o->lineLat - hi;
		if (lo - o->lineLat > overL) overL = lo - o->lineLat;
	}
	const float shift = overR > 0.0f && overL <= 0.0f ? -overR
		: (overL > 0.0f && overR <= 0.0f ? overL : 0.0f);
	for (int i = 0; i < f->count; i++) {
		Opponent* o = &f->car[i];
		if (!o->driving) continue;
		chooseHere(f, o, o->lineLat + (shortOfStart(f, route, o) > 0.0f ? shift : 0.0f));
		const int cls = o->carClass;
		if (log) {
			float lo = 0.0f, hi = 0.0f;
			roadSpan(f, o->lineDist, halfWidth(o), &lo, &hi);
			snprintf(b, sizeof(b), "ai: %s slot %d class %d (perf %.1f), skill %d "
				"-> %.0f%% of the limit +/-%.0f m, %+.1f m off the %s (slot %+.1f, "
				"road %+.1f..%+.1f), top %.0f km/h",
				o->name, o->slot, cls, o->perf, (int)o->skill,
				o->skillScale * 100.0f,
				difficulty_field(o->skill, DIFF_LOOKAHEAD_JITTER),
				o->goalL, f->line ? "racing line" : "race route", o->lineLat, lo, hi,
				o->topSpeed * 3.6f);
			log(b);
			if (o->lane >= 0) {
				snprintf(b, sizeof(b), "ai: %s drives traffic lane %d (%+.1f m)", o->name,
					o->lane, o->goalL);
				log(b);
			}
		}
	}
}

// Where `o` will be at `dist`, metres right of the racing line (or of the race route without
// one): its offset moving from `curL` to its choice, kept on the road.
static float lineOffset(const OpponentField* f, const Opponent* o, float dist) {
	const float ahead = dist - o->lineDist;
	// On a fork the whole walk shifts with the branch.
	const float sh = forkShift(f, o, dist);
	const float l = sh + toward(o->curL, choiceL(f, o, dist) - sh,
		o->latRate * (ahead > 0.0f ? ahead : 0.0f));
	float lo, hi;
	return ownRoadSpan(f, o, dist, &lo, &hi) ? keepOnRoad(l, lo, hi) : l;
}

// The race distance `m` metres up the line from the car. PORT: measured along the line,
// whose metres differ from the race route's where the two part.
static float lineAhead(const OpponentField* f, const Opponent* o, float m) {
	return f->line ? ailine_along(f->line, o->lineDist, m) : o->lineDist + m;
}

// The world point `o` drives through at `dist`: its offset off the line, or off the race
// route when there is none.
static bool drivePoint(const OpponentField* f, const RaceRoute* route,
		const Opponent* o, float dist, float out[2]) {
	if (!f->line)
		return race_route_sample(route, dist, lineOffset(f, o, dist), out, NULL);
	if (!race_route_loops(route) && dist > race_route_length(route)) {
		// PORT: the line ends at a sprint's finish, where retail's road goes on. Past
		// it, carry straight on down the line's last heading. Not the car's own
		// heading, which runs into the outside wall when the route ends on a bend.
		const float end = race_route_length(route) - 1.0f;
		float p[2], dir[2];
		if (!ailine_pose(f->line, end, lineOffset(f, o, end), p, dir)) return false;
		out[0] = p[0] + dir[0] * (dist - end);
		out[1] = p[1] + dir[1] * (dist - end);
		return true;
	}
	return ailine_pose(f->line, dist, lineOffset(f, o, dist), out, NULL);
}

// PORT: shortens the look-ahead in bends. Retail's 25 m or more is meant for its own corner
// smoothing; over the port's line, the straight run at the point cuts across the inside of a
// tight corner. So the point comes no farther than where that run stays within
// LINE_CHORD_SAG of the line, down to LINE_CHORD_MIN.
#define LINE_CHORD_SAG       1.0f
#define LINE_CHORD_MIN       8.0f
#define LINE_CHORD_STEP      2.0f
#define LINE_CHORD_POINTS    40

static float chordAhead(const OpponentField* f, const RaceRoute* route,
		const Opponent* o, float ahead) {
	float a[2], p[LINE_CHORD_POINTS][2];
	if (!f->line || ahead <= LINE_CHORD_MIN || !drivePoint(f, route, o, o->lineDist, a))
		return ahead;
	int n = 0;
	for (float s = LINE_CHORD_STEP; s < ahead && n < LINE_CHORD_POINTS; s += LINE_CHORD_STEP) {
		if (!drivePoint(f, route, o, lineAhead(f, o, s), p[n])) return ahead;
		n++;
	}
	// The farthest end -- `ahead` itself, then each point back -- whose chord
	// from `a` passes every point before it within the sag.
	for (int e = n; e >= 0; e--) {
		const float s = e == n ? ahead : (float)(e + 1) * LINE_CHORD_STEP;
		if (s < LINE_CHORD_MIN) return LINE_CHORD_MIN;
		float b[2];
		if (e == n) {
			if (!drivePoint(f, route, o, lineAhead(f, o, ahead), b)) return ahead;
		} else {
			b[0] = p[e][0];
			b[1] = p[e][1];
		}
		const float dx = b[0] - a[0], dy = b[1] - a[1];
		const float l = sqrtf(dx * dx + dy * dy);
		if (l < 0.1f) return s;
		bool ok = true;
		for (int i = 0; i < e && ok; i++) {
			const float c = ((p[i][0] - a[0]) * dy - (p[i][1] - a[1]) * dx) / l;
			if (fabsf(c) > LINE_CHORD_SAG) ok = false;
		}
		if (ok) return s;
	}
	return LINE_CHORD_MIN;
}

// Retail's aim point: the drive target is a list of points down the road, and the point
// `ahead` metres along it is found with bends counting extra, by DT_BEND times what the
// corner adds over the straight, so the point comes in closer round a bend by itself. The
// weight is DT_BEND_START for the first DT_BEND_SEC of the race (BuildDriveTarget
// 0x8001CFBC, InterpolatePoint 0x8001ADE0).
// PORT: retailAim takes the points from the port's racing line at the route points'
// distances.
#define DT_POINTS     20
#define DT_BEND_START 7.0f
#define DT_BEND       1.0f
#define DT_BEND_SEC   5.0f
#define DT_SAME_M     1.0f   // route points this close along the race are one place
#define DT_NEAR_M     25.0f  // a point further than this off the line is another road's

// Off: over the port's line this is worse than chordAhead. Retail's points are set wide for
// it in corners, while this line holds the apex, so cars cut the inside of every tight bend.
// fpAim is the version that works, on real FuturePoints.
static const bool kRetailAim = false;

static int cmpFloat(const void* a, const void* b) {
	const float x = *(const float*)a, y = *(const float*)b;
	return x < y ? -1 : x > y ? 1 : 0;
}

// Collects the race's route points as sorted distances along it (dtDist), once. False when
// there are too few.
static bool dtBuild(OpponentField* f) {
	if (f->dtTried)
		return f->dtCount > 1;
	f->dtTried = true;
	if (!f->routes || !f->line)
		return false;
	const TrackRouteSource src = trackroute_source(f->routes);
	int total = 0;
	for (int r = 0; r < src.nRoutes; r++) {
		int first, count;
		float bbMin[2], bbMax[2];
		u32 bits;
		src.route(src.ctx, r, &first, &count, bbMin, bbMax, &bits);
		if (count > 0) total += count;
	}
	float* d = total > 0 ? (float*)malloc(sizeof(float) * (size_t)total) : NULL;
	if (!d)
		return false;
	int n = 0;
	for (int r = 0; r < src.nRoutes; r++) {
		int first, count;
		float bbMin[2], bbMax[2];
		u32 bits;
		src.route(src.ctx, r, &first, &count, bbMin, bbMax, &bits);
		for (int p = first; p < first + count; p++) {
			TrackRoutePt pt;
			src.point(src.ctx, p, &pt);
			if (!(pt.raceDist > 0.0f))
				continue;
			float lp[2];
			if (!ailine_pose(f->line, pt.raceDist, 0.0f, lp, NULL))
				continue;
			const float dx = pt.pos[0] - lp[0], dy = pt.pos[1] - lp[1];
			if (dx * dx + dy * dy > DT_NEAR_M * DT_NEAR_M)
				continue;
			d[n++] = pt.raceDist;
		}
	}
	qsort(d, (size_t)n, sizeof(float), cmpFloat);
	int m = 0;
	for (int i = 0; i < n; i++)
		if (m == 0 || d[i] - d[m - 1] >= DT_SAME_M)
			d[m++] = d[i];
	f->dtDist = d;
	f->dtCount = m;
	if (f->log) {
		char b[120];
		snprintf(b, sizeof(b), "ai: drive target from %d route points along the race (%.1f m "
			"apart on average)", m, m > 1 ? (double)((d[m - 1] - d[0]) / (float)(m - 1)) : 0.0);
		f->log(b);
	}
	return m > 1;
}

static void aimThrough(const float car[2], const float (*P)[2], int n, float ahead, float kb,
		float out[2]);

// The aim point `ahead` metres up the drive target; false to use the caller's own.
static bool retailAim(OpponentField* f, const RaceRoute* route, const Opponent* o,
		float ahead, float out[2]) {
	if (!kRetailAim || !dtBuild(f))
		return false;
	const bool loops = race_route_loops(route);
	const float len = race_route_length(route);
	float base = o->lineDist;
	if (loops && len > 0.0f) {
		base = fmodf(base, len);
		if (base < 0.0f) base += len;
	}
	// The point the car is passing: the last at or before it.
	int lo = 0, hi = f->dtCount;
	while (lo < hi) {
		const int mid = (lo + hi) / 2;
		if (f->dtDist[mid] <= base) lo = mid + 1;
		else hi = mid;
	}
	const float car[2] = { o->sim.pos[0], o->sim.pos[1] };
	float hx = o->sim.vel[0], hy = o->sim.vel[1];
	if (o->sim.speed < AHEAD_SLOW) {
		hx = o->sim.rot[0][0];
		hy = o->sim.rot[0][1];
	}
	float P[DT_POINTS][2];
	int n = 0;
	float run = 0.0f;
	for (int j = 0; n < DT_POINTS && j < f->dtCount; j++) {
		int idx = lo - 1 + j;
		float dist;
		if (idx < 0) {
			if (!loops) continue;
			idx += f->dtCount;
			dist = f->dtDist[idx] - len;
		} else if (idx >= f->dtCount) {
			if (!loops) break;
			idx -= f->dtCount;
			dist = f->dtDist[idx] + len;
		} else {
			dist = f->dtDist[idx];
		}
		float p[2];
		if (!drivePoint(f, route, o, dist + (o->lineDist - base), p))
			break;
		const float dx = p[0] - (n ? P[n - 1][0] : car[0]);
		const float dy = p[1] - (n ? P[n - 1][1] : car[1]);
		if (n == 0 && dx * hx + dy * hy <= 0.0f)
			continue;   // GetFirstPoint: not ahead of the car
		P[n][0] = p[0];
		P[n][1] = p[1];
		n++;
		run += sqrtf(dx * dx + dy * dy);
		if (run > ahead && n >= 2)
			break;      // the bends only lengthen it: enough points
	}
	if (n == 0)
		return false;   // PORT: retail aims at the car itself; the caller goes straight on
	aimThrough(car, (const float (*)[2])P, n, ahead,
		f->raceSec < DT_BEND_SEC ? DT_BEND_START : DT_BEND, out);
	return true;
}

// The point `ahead` metres from the car along the points P, each stretch lengthened by `kb`
// times how far the path bends there. Past the last point it runs straight on (retail
// InterpolatePoint, 0x8001C8C4).
static void aimThrough(const float car[2], const float (*P)[2], int n, float ahead, float kb,
		float out[2]) {
	float d[DT_POINTS];
	if (n > DT_POINTS) n = DT_POINTS;
	float vx = P[0][0] - car[0], vy = P[0][1] - car[1];
	d[0] = sqrtf(vx * vx + vy * vy);
	if (n == 1) {
		const float k = d[0] > 1e-4f ? ahead / d[0] : 0.0f;
		out[0] = car[0] + vx * k;
		out[1] = car[1] + vy * k;
		return;
	}
	int i = 0;
	if (d[0] < ahead) {
		float prevSeg = d[0];
		const float* pp = car;
		for (i = 1; i < n; i++) {
			const float sx = P[i][0] - P[i - 1][0], sy = P[i][1] - P[i - 1][1];
			const float cx = P[i][0] - pp[0], cy = P[i][1] - pp[1];
			const float seg = sqrtf(sx * sx + sy * sy), chord = sqrtf(cx * cx + cy * cy);
			d[i] = kb * (seg + prevSeg - chord) + seg + d[i - 1];
			if (ahead <= d[i]) break;
			pp = P[i - 1];
			prevSeg = seg;
		}
	}
	if (i > n - 1) {
		const int l = n - 1;
		vx = P[l][0] - P[l - 1][0];
		vy = P[l][1] - P[l - 1][1];
		const float sl = sqrtf(vx * vx + vy * vy);
		const float k = sl > 1e-4f ? (ahead - d[l]) / sl : 0.0f;
		out[0] = P[l][0] + vx * k;
		out[1] = P[l][1] + vy * k;
	} else {
		const float* a = i > 0 ? P[i - 1] : car;
		const float da = i > 0 ? d[i - 1] : 0.0f;
		const float span = d[i] - da;
		const float t = span > 1e-4f ? (ahead - da) / span : 0.0f;
		out[0] = a[0] + (P[i][0] - a[0]) * t;
		out[1] = a[1] + (P[i][1] - a[1]) * t;
	}
}

// Whether driver `i` is still in the grace period after GO: no getting unstuck yet.
static bool graceActive(const OpponentField* f, int i) {
	return f->raceSec <= UNSTUCK_GRACE - UNSTUCK_GRACE_STEP * (float)i;
}

// Finds the player's car on the line, the way trackLine finds one of the
// field's, and measures it as linePose does.
static void trackPlayer(OpponentField* f, const RaceRoute* route, const CarSim* p) {
	const float xy[2] = { p->pos[0], p->pos[1] };
	if (!f->playerTracked) {
		race_coord_init(route, &f->playerCoord, xy);
		f->playerLineDist = f->line ? ailine_track(f->line, f->playerCoord.dist,
			LINE_FIND_M, LINE_FIND_M, xy, NULL, NULL) : f->playerCoord.dist;
		f->playerTracked = true;
	} else {
		race_coord_update(route, &f->playerCoord, xy);
	}
	f->playerLat = trackLine(f, &f->playerCoord, &f->playerLineDist, xy);
	linePose(f, &f->playerCoord, f->playerLineDist, p, &f->playerAlongV,
		&f->playerHalfAlong, &f->playerHalfAcross);
}

void opponent_set_traffic(OpponentField* f, int k, const CarSim* sim,
		const RaceCoord* coord, bool on) {
	if (!f || k < 0 || k >= OPPONENT_TRAFFIC_MAX) return;
	OpponentTraffic* t = &f->traffic[k];
	t->sim = sim;
	t->coord = coord;
	t->on = on && sim && coord;
	if (!t->on) t->tracked = false;
}

// Finds each traffic car on the line as trackPlayer finds the player's car.
// A teleport moves one round the race in a frame, and it is found afresh.
static void trackTraffic(OpponentField* f, const RaceRoute* route) {
	for (int k = 0; k < f->trafficCount && k < OPPONENT_TRAFFIC_MAX; k++) {
		OpponentTraffic* t = &f->traffic[k];
		if (!t->on) continue;
		const float xy[2] = { t->sim->pos[0], t->sim->pos[1] };
		if (t->tracked &&
				fabsf(wrapGap(route, t->coord->dist - t->coordDist)) > LINE_TRACK_AHEAD)
			t->tracked = false;
		if (!t->tracked) {
			t->lineDist = f->line ? ailine_track(f->line, t->coord->dist, LINE_FIND_M,
				LINE_FIND_M, xy, NULL, NULL) : t->coord->dist;
			t->tracked = true;
		}
		t->coordDist = t->coord->dist;
		t->lat = trackLine(f, t->coord, &t->lineDist, xy);
		linePose(f, t->coord, t->lineDist, t->sim, &t->alongV, &t->halfAlong,
			&t->halfAcross);
	}
}

// Short names for opponent.h's types.
typedef OpponentAvoidCar AvoidCar;
typedef OpponentAvoidScene AvoidScene;

static float sampleSec(int k) {
	return (float)(k + 1) * (AVOID_HORIZON / (float)AVOID_SAMPLES);
}

// Adds a car to the scene as `o` sees it, unless it is too far off or behind. `dist` and
// `lat` are where it is on the line, `v` its speed down it, `goal` / `rate` where it is
// moving across to. `pad` moves the point where it counts as behind, and `q` is the
// opponent, if it is one.
static void addAvoidable(AvoidScene* sc, const OpponentField* f, const RaceRoute* route,
		const Opponent* o, int id, float dist, float lat, float v, float halfAlong,
		float halfAcross, float goal, float rate, float pad, const Opponent* q) {
	const float relD = wrapGap(route, dist - o->lineDist);
	if (fabsf(relD) > AVOID_NEAR_M) return;
	// When the two meet at this pace; the soonest decides whether to return to the line.
	const float relV = v - o->alongV;
	if (fabsf(relV) > AVOID_BACK_RELV) {
		const float t = relD / -relV;
		if (t > 0.0f && t < sc->minT) sc->minT = t;
	}
	// Ignore it once it is wholly behind (DoWeCareAboutThisAvoidable).
	if (relD <= -(sc->halfAlong + halfAlong + pad)) return;
	if (sc->n >= AVOID_LIST_MAX) return;
	AvoidCar* c = &sc->car[sc->n++];
	c->id = id;
	c->relD = relD;
	c->relL = lat - o->lineLat;
	c->speed = v;
	c->halfAlong = halfAlong;
	c->halfAcross = halfAcross;
	// Measured from the racer's drive target, where its path starts, not from the car.
	// Otherwise a few centimetres' difference reads as closing in, and a grid's cars
	// each wait for the next to pull away.
	c->sep = fabsf(lat - o->curL);
	c->close = fabsf(relD) < sc->halfAlong + halfAlong &&
		c->sep < sc->halfAcross + halfAcross + AVOID_SIDE_PAD;
	// Its path is kept on the road as the racer's own is, so two cars a narrowing road
	// squeezes together do meet.
	const float fwd = v > 0.0f ? v : 0.0f;
	for (int k = 0; k < AVOID_SAMPLES; k++) {
		const float run = fwd * sampleSec(k);
		float lo, hi;
		c->d[k] = relD + run;
		c->l[k] = toward(lat, goal, rate * run);
		// On a fork it follows the branch.
		if (q && q->fork >= 0) {
			c->l[k] += forkShift(f, q, dist + run);
			if (ownRoadSpan(f, q, dist + run, &lo, &hi)) c->l[k] = keepOnRoad(c->l[k], lo, hi);
		} else if (rate > 0.0f && !f->lanes.lanes && roadSpan(f, dist + run, halfAcross, &lo, &hi))
			c->l[k] = keepOnRoad(c->l[k], lo, hi);
	}
}

// Gathers everything round `o`: its own road and run ahead, then rivals, player, traffic.
static void buildScene(AvoidScene* sc, const OpponentField* f, const RaceRoute* route,
		const Opponent* o, const CarSim* player) {
	sc->n = 0;
	sc->minT = 1e9f;
	const CarSim* s = &o->sim;
	sc->halfAlong = 0.5f * (s->chassis.length > 1.0f ? s->chassis.length : 4.5f);
	sc->halfAcross = 0.5f * (s->chassis.width > 0.5f ? s->chassis.width : 1.8f);
	const float fwd = o->alongV > AVOID_PLAN_SPEED ? o->alongV : AVOID_PLAN_SPEED;
	sc->road = f->line != NULL;
	for (int k = 0; k < AVOID_SAMPLES; k++) {
		sc->d[k] = fwd * sampleSec(k);
		sc->sh[k] = forkShift(f, o, o->lineDist + sc->d[k]);
		if (sc->road && !ownRoadSpan(f, o, o->lineDist + sc->d[k], &sc->lo[k], &sc->hi[k]))
			sc->road = false;
	}
	for (int k = 0; k < f->count; k++) {
		const Opponent* q = &f->car[k];
		// A blinking car is passed through, and passes through.
		if (q == o || !q->driving || !q->simReady || opponent_blinking(q)) continue;
		addAvoidable(sc, f, route, o, k, q->lineDist, q->lineLat, q->alongV, q->halfAlong,
			q->halfAcross, q->unstuck ? q->lineLat : q->goalL, q->latRate, 0.0f, q);
	}
	if (player && f->playerTracked)
		addAvoidable(sc, f, route, o, -1, f->playerLineDist, f->playerLat, f->playerAlongV,
			f->playerHalfAlong, f->playerHalfAcross, f->playerLat, 0.0f, AVOID_PLAYER_PAD, NULL);
	// The traffic, each down the line where it is, as the player's car is.
	for (int k = 0; k < f->trafficCount && k < OPPONENT_TRAFFIC_MAX; k++) {
		const OpponentTraffic* t = &f->traffic[k];
		if (!t->on || !t->tracked) continue;
		addAvoidable(sc, f, route, o, OPPONENT_AVOID_TRAFFIC + k, t->lineDist, t->lat,
			t->alongV, t->halfAlong, t->halfAcross, t->lat, 0.0f, 0.0f, NULL);
	}
}

// Whether the traffic car `o` is avoiding is still near and not yet far enough behind.
static bool trafficNotPassed(const OpponentField* f, const RaceRoute* route,
		const Opponent* o) {
	const int k = o->avoidWho - OPPONENT_AVOID_TRAFFIC;
	if (!o->avoiding || k < 0 || k >= f->trafficCount || k >= OPPONENT_TRAFFIC_MAX)
		return false;
	const OpponentTraffic* t = &f->traffic[k];
	if (!t->on || !t->tracked) return false;
	const float relD = wrapGap(route, t->lineDist - o->lineDist);
	return relD >= AVOID_TRAFFIC_PAST && relD <= AVOID_NEAR_M;
}

// When, in seconds, the path from offset `from` to `goal` at `rate` first meets one of the
// scene's cars, and which (`who`); past the horizon when it meets none.
static float hitTime(const AvoidScene* sc, float from, float goal, float rate, int* who) {
	for (int k = 0; k < AVOID_SAMPLES; k++) {
		float l = sc->sh[k] + toward(from, goal, rate * sc->d[k]);
		if (sc->road) l = keepOnRoad(l, sc->lo[k], sc->hi[k]);
		for (int i = 0; i < sc->n; i++) {
			const AvoidCar* c = &sc->car[i];
			float clear = sc->halfAcross + c->halfAcross + AVOID_SIDE_PAD;
			if (c->close && c->sep < clear) clear = c->sep;
			if (fabsf(c->d[k] - sc->d[k]) < sc->halfAlong + c->halfAlong &&
					fabsf(c->l[k] - l) < clear) {
				if (who) *who = i;
				return sampleSec(k);
			}
		}
	}
	return 1e9f;
}

float opponent_avoid_sample_sec(int k) {
	return sampleSec(k);
}

float opponent_avoid_hit_time(const OpponentAvoidScene* sc, float from, float goal, float rate,
		int* who) {
	return hitTime(sc, from, goal, rate, who);
}

// Tries offsets either side of the current goal, a step farther each time, first at the
// gentlest lateral speed and then at faster ones, until one is clear for `horizon` seconds.
// `preferLeft` names the side tried first. True without looking when the last choice is
// under AVOID_HOLD_SEC old; false when nothing is clear (retail
// ChooseOffsetFromDrivingLine, 0x8001E09C).
bool opponent_avoid_offset(const OpponentAvoidScene* sc, float minL, float maxL, float curL,
		float* goalL, float* latRate, float* choiceSec, bool preferLeft, float horizon) {
	if (*choiceSec < AVOID_HOLD_SEC) return true;
	float step = (maxL - minL) / AVOID_STEPS;
	if (step < AVOID_STEP_MIN) step = AVOID_STEP_MIN;
	for (float rate = AVOID_RATE_MIN; rate <= AVOID_RATE_MAX; rate += AVOID_RATE_STEP) {
		for (float delta = step; ; delta += step) {
			const float left = *goalL - delta, right = *goalL + delta;
			const bool leftIn = left > minL, rightIn = right < maxL;
			const float a = preferLeft ? left : right, b = preferLeft ? right : left;
			const bool aIn = preferLeft ? leftIn : rightIn, bIn = preferLeft ? rightIn : leftIn;
			float pick = 0.0f;
			bool found = false;
			if (aIn && hitTime(sc, curL, a, rate, NULL) > horizon) {
				pick = a;
				found = true;
			} else if (bIn && hitTime(sc, curL, b, rate, NULL) > horizon) {
				pick = b;
				found = true;
			}
			if (found) {
				*goalL = pick;
				*latRate = rate;
				*choiceSec = 0.0f;
				return true;
			}
			if (!leftIn && !rightIn) break;
		}
	}
	return false;
}

// The same for racer `o`, over the road it is on. PORT: without a line, five metres either
// side of the race route.
static bool chooseOffset(const OpponentField* f, Opponent* o, const AvoidScene* sc,
		bool preferLeft, float horizon) {
	AiLineSample s;
	TrackLaneRoad fr;
	float minL = -5.0f, maxL = 5.0f;
	if (forkRoad(f, o, o->lineDist, &fr)) {
		minL = fr.lo;
		maxL = fr.hi;
	} else if (ailine_at(f->line, o->lineDist, &s)) {
		minL = s.left - s.line;
		maxL = s.right - s.line;
	}
	return opponent_avoid_offset(sc, minL, maxL, o->curL, &o->goalL, &o->latRate, &o->choiceSec,
		preferLeft, horizon);
}

// See opponent.h. A reset is asked for only once per accident.
bool opponent_accident_step(Opponent* o, float dt) {
	const CarSim* s = &o->sim;
	const bool upright = s->rot[2][2] > OPPONENT_ACCIDENT_UPRIGHT;
	if (o->accident) {
		o->accidentSec += dt;
		if (o->accidentAsked || (s->wheelsDown == CARPHYS_WHEELS && upright))
			o->accident = false;
	} else if (s->wheelsDown < 2 && !upright) {
		o->accident = true;
		o->accidentSec = 0.0f;
		o->accidentAsked = false;
	}
	if (!o->accident) return false;
	if (o->accidentSec >= OPPONENT_ACCIDENT_RESET_SEC && !o->accidentAsked) {
		o->accidentAsked = true;
		o->accidentReset = true;
	}
	return true;
}

// See opponent.h; the AVOID_PACE_* comment above has the rule.
float opponent_avoid_pace(float avoidT, float alongV, float fwdAccel, float speed,
		const OpponentAvoidCar* c) {
	if (c->id >= OPPONENT_AVOID_TRAFFIC) return 1e9f;
	const float t = avoidT;
	const float relV = c->speed - alongV;
	const bool hold = fabsf(t) <= AVOID_PACE_EPS ? c->relD > 0.0f :
		c->relD + relV * t + 0.5f * fwdAccel * t * t > AVOID_PACE_GAP;
	if (!hold) return 1e9f;
	const float v = speed - AVOID_PACE_CLOSE * (relV < 0.0f ? relV : 0.0f);
	return v > AVOID_PACE_MIN ? v : AVOID_PACE_MIN;
}

static float avoidPace(const Opponent* o, const AvoidCar* c) {
	return opponent_avoid_pace(o->avoidT, o->alongV, o->fwdAccel, o->sim.speed, c);
}

// Whether the car the racer is avoiding is still within AVOID_NEAR_M up or down the line.
static bool avoideeNear(const OpponentField* f, const RaceRoute* route, const Opponent* o,
		const CarSim* player) {
	float dist;
	const int k = o->avoidWho;
	if (k >= OPPONENT_AVOID_TRAFFIC) {
		const int t = k - OPPONENT_AVOID_TRAFFIC;
		if (t >= f->trafficCount || t >= OPPONENT_TRAFFIC_MAX) return false;
		if (!f->traffic[t].on || !f->traffic[t].tracked) return false;
		dist = f->traffic[t].lineDist;
	} else if (k < 0) {
		if (!player || !f->playerTracked) return false;
		dist = f->playerLineDist;
	} else {
		if (k >= f->count) return false;
		const Opponent* q = &f->car[k];
		if (!q->driving || !q->simReady || opponent_blinking(q)) return false;
		dist = q->lineDist;
	}
	return fabsf(wrapGap(route, dist - o->lineDist)) <= AVOID_NEAR_M;
}

// Normal driving for one frame: keeps the choice, goes back to the racing line, or finds a
// way round a car in its path. Returns the speed to hold to when there is no way round, or
// a huge figure for no limit (retail AIActionJustDrive and AIActionAvoidAvoidable).
static float driveChoice(const OpponentField* f, const RaceRoute* route, int i,
		Opponent* o, const CarSim* player) {
	AvoidScene sc;
	buildScene(&sc, f, route, o, player);
	const bool grace = graceActive(f, i);
	int who = -1;
	const float hit = hitTime(&sc, o->curL, o->goalL, o->latRate, &who);
	if (hit > AVOID_HORIZON) {
		// Nothing in the way, but still passing the last car: keep the choice.
		if (trafficNotPassed(f, route, o)) return 1e9f;
		if (o->avoiding && o->avoidSec < o->avoidDone && avoideeNear(f, route, o, player))
			return 1e9f;
		o->avoiding = false;
		// Go back to the racing line (or the branch's, on a fork) once no nearby car
		// is about to be met and the way there is clear. PORT: not in the grace
		// period, or the whole grid closes up on the line from the start and reaches
		// the first corner door to door.
		const float best = o->fork >= 0 ? o->forkLat : 0.0f;
		if (!grace && o->goalL != best && sc.minT > AVOID_BACK_SEC &&
				hitTime(&sc, o->curL, best, AVOID_RATE_MIN, NULL) > AVOID_HORIZON) {
			o->goalL = best;
			o->latRate = AVOID_RATE_MIN;
			o->choiceSec = 0.0f;
		}
		return 1e9f;
	}
	// Something is in the way. Avoiding a different car restarts the time to the hit,
	// and the new offset is looked for on the side away from it first.
	const AvoidCar* c = &sc.car[who];
	if (!o->avoiding) {
		o->avoidSec = 0.0f;
		o->avoidDone = hit + AVOID_DONE_PAD_SEC;
	}
	if (!o->avoiding || o->avoidWho != c->id) {
		o->avoiding = true;
		o->avoidWho = c->id;
		o->avoidT = hit;
	}
	if (chooseOffset(f, o, &sc, c->relL > 0.0f, AVOID_HORIZON)) return 1e9f;
	// PORT: in the grace period too, unlike retail.
	return avoidPace(o, c);
}

// The lane a car is in: the nearest one to its offset, at its height.
static int laneOf(const OpponentField* f, float dist, float lat, float z) {
	return draglane_nearest(&f->lanes, dist, lat, z, DRAGLANE_NONE, DRAGLANE_NONE);
}

// Moves a drag racer to lane `to` if every lane on the way may be crossed and the path
// there is clear for `horizon` seconds (CanChangeTrafficLane, 0x8001DF24).
static bool canChangeTrafficLane(const OpponentField* f, Opponent* o, const AvoidScene* sc,
		int to, float horizon) {
	if (o->lane < 0 || to == o->lane) return false;
	const int step = to > o->lane ? 1 : -1;
	for (int l = o->lane; l != to; l += step)
		if (!draglane_can_change(&f->lanes, o->lineDist, o->lineDist, l, l + step, true, false))
			return false;
	float at;
	if (!trackroute_lane_at(f->lanes.lanes, to, o->lineDist, &at) ||
			hitTime(sc, o->curL, at, DRAG_LANE_RATE, NULL) <= horizon)
		return false;
	setLane(f, o, to);
	return true;
}

// Finds a drag racer another lane: one over, then two, then three, trying the preferred
// side first each time (DrivingChoice::ChangeTrafficLane, 0x8001DDEC).
static bool changeTrafficLane(const OpponentField* f, Opponent* o, const AvoidScene* sc,
		bool preferLeft, float horizon) {
	for (int k = 1; k < 4; k++) {
		const int a = preferLeft ? o->lane - k : o->lane + k;
		const int b = preferLeft ? o->lane + k : o->lane - k;
		if (canChangeTrafficLane(f, o, sc, a, horizon) ||
				canChangeTrafficLane(f, o, sc, b, horizon))
			return true;
	}
	return false;
}

// ---- Parking after the finish (AIGoalPark, 0x80009424; AIActionStopDriving, 0x800139AC)
//
// A finished car brakes to a stop on the offset it has, and picks another only if that
// would hit a car within STOP_HIT_SEC. It never backs out or dodges. The player's car does
// the same once the game takes it over (opponent_park_player).
// PORT: outside a drag there are no traffic lanes, so AI cars choose off the racing line.
#define STOP_HIT_SEC    3.0f    // 0x80316A68
#define STOP_CHOICE_SEC 2.0f    // 0x80316A6C

// Moves a parking car's choice out of the way of a car it would hit.
static void stopChoice(const OpponentField* f, const RaceRoute* route, Opponent* o,
		const CarSim* player) {
	AvoidScene sc;
	buildScene(&sc, f, route, o, player);
	int who = -1;
	if (hitTime(&sc, o->curL, o->goalL, o->latRate, &who) > STOP_HIT_SEC || who < 0) return;
	const bool left = sc.car[who].relL > 0.0f;
	if (o->lane >= 0)
		changeTrafficLane(f, o, &sc, left, STOP_CHOICE_SEC);
	else
		chooseOffset(f, o, &sc, left, STOP_CHOICE_SEC);
}

// Whether the front or a side is against a wall now, which sends a drag racer back to its
// nearest lane. PORT: retail scores the wall's Collision instead.
static bool onWall(const CarSim* s) {
	static const int side[3] = { CARSIM_TOUCH_FRONT, CARSIM_TOUCH_LEFT, CARSIM_TOUCH_RIGHT };
	for (int k = 0; k < 3; k++)
		if (carsim_touch_age(s, side[k]) >= 0.0f && s->touchWith[side[k]] == CARSIM_TOUCH_WALL)
			return true;
	return false;
}

// ---- Being hit in a drag (AIActionIJustGotHitDragRace, 0x80012EF8)
// Starts when a collision with a race car adds up to DRAGHIT_SCORE_IMPULSE and lasts until
// the car has no collision left. Meanwhile it follows the most important one.
#define DRAGHIT_SCORE_IMPULSE 8.3333f    // 0x80316968
#define DRAGHIT_DONE_IMPULSE  (-1.0f)    // 0x8031696C
#define COLL_NONE (-2)                   // no such collision

// The car in the most important of the collisions `coll` with an impulse of `floor` or
// more, or COLL_NONE. The player's car comes first, then one ahead before one behind, then
// the one less far along. `self` is the car's own opponent index (-1 for the player) and
// `dist` where it is on the line (0x8000E61C).
// PORT: retail lets the car's controller rule a car out, which is not decoded.
static int mostImportantColliding(const OpponentField* f, const RaceRoute* route,
		const OpponentColl* coll, int self, float dist, const CarSim* player, float floor) {
	int who = COLL_NONE;
	float bestD = 0.0f;
	for (int k = 0; k < OPPONENT_COLL_MAX; k++) {
		const OpponentColl* c = &coll[k];
		if (!c->used || c->mag < floor) continue;
		float d;
		if (c->who == OPPONENT_COLL_PLAYER) {
			if (!player || !f->playerTracked) continue;
			d = wrapGap(route, f->playerLineDist - dist);
		} else {
			if (c->who == self || c->who < 0 || c->who >= f->count) continue;
			const Opponent* q = &f->car[c->who];
			if (!q->driving || !q->simReady) continue;
			d = wrapGap(route, q->lineDist - dist);
		}
		const bool isP = c->who == OPPONENT_COLL_PLAYER, bestP = who == OPPONENT_COLL_PLAYER;
		bool take = who == COLL_NONE || (isP && !bestP);
		if (!take && isP == bestP) take = (bestD < 0.0f && d > 0.0f) || d < bestD;
		if (take) {
			who = c->who;
			bestD = d;
		}
	}
	return who;
}

// Starts, continues or ends the reaction to a hit. True while it runs; `*target` is the
// car it is about.
static bool dragHitRun(const OpponentField* f, const RaceRoute* route, const OpponentColl* coll,
		int self, float dist, const CarSim* player, bool* on, s8* target) {
	if (*on) {
		const int who = mostImportantColliding(f, route, coll, self, dist, player,
			DRAGHIT_DONE_IMPULSE);
		if (who == COLL_NONE) *on = false;
		else *target = (s8)who;
	}
	if (!*on) {
		const int who = mostImportantColliding(f, route, coll, self, dist, player,
			DRAGHIT_SCORE_IMPULSE);
		if (who == COLL_NONE) return false;
		*on = true;
		*target = (s8)who;
	}
	return true;
}

// A car in a hit as dragHitLane needs it: its place on the line, height and half width.
typedef struct {
	float dist, lat, z, halfAcross;
	bool player;
} HitCar;

// Fills `h` for opponent `who` or the player's car; false when it is not being tracked.
static bool hitCar(const OpponentField* f, int who, const CarSim* player, HitCar* h) {
	if (who == OPPONENT_COLL_PLAYER) {
		if (!player || !f->playerTracked) return false;
		h->dist = f->playerLineDist;
		h->lat = f->playerLat;
		h->z = player->pos[2];
		h->halfAcross = f->playerHalfAcross;
		h->player = true;
		return true;
	}
	if (who < 0 || who >= f->count) return false;
	const Opponent* q = &f->car[who];
	if (!q->driving || !q->simReady) return false;
	h->dist = q->lineDist;
	h->lat = q->lineLat;
	h->z = q->sim.pos[2];
	h->halfAcross = q->halfAcross;
	h->player = false;
	return true;
}

// The lane `me` should take after being hit by `them`, -1 when either is in no lane
// (0x8001311C). `drag` is true for the player's car, which has its own lane-change rules.
//   * In different lanes it keeps its own.
//   * In the same lane with either car off the middle by its half width or more, it moves,
//     unless it is the one nearer the middle and the other is not the player.
//   * In the same lane with both on the middle, it moves if the other is ahead.
//   * It also moves if the other car has no lane to go to on its own side.
// Moving is one lane away from the other car, where that is allowed.
static int dragHitLane(const OpponentField* f, const RaceRoute* route, const HitCar* me,
		const HitCar* them, bool drag) {
	const int my = laneOf(f, me->dist, me->lat, me->z);
	const int their = laneOf(f, them->dist, them->lat, them->z);
	if (my < 0 || their < 0) return -1;
	// Metres right of `me`.
	const float relL = them->lat - me->lat;
	bool move = false;
	if (my == their) {
		float atMe = me->lat, atThem = them->lat;
		trackroute_lane_at(f->lanes.lanes, my, me->dist, &atMe);
		trackroute_lane_at(f->lanes.lanes, my, them->dist, &atThem);
		const float myL = fabsf(me->lat - atMe), theirL = fabsf(them->lat - atThem);
		if (myL >= me->halfAcross || theirL >= them->halfAcross)
			move = !(myL < theirL) || them->player;
		else
			move = wrapGap(route, them->dist - me->dist) >= 0.0f;
		const int side = relL < 0.0f ? my - 1 : my + 1;
		if (!draglane_can_change(&f->lanes, me->dist, me->dist, my, side, !drag, drag))
			move = true;
	}
	if (!move) return my;
	const int away = relL >= 0.0f ? my - 1 : my + 1;
	return draglane_can_change(&f->lanes, me->dist, me->dist, my, away, !drag, drag) ? away : my;
}

// Driving in a drag race: hold a traffic lane and leave it only after a hit, off a wall, or
// to get round a car. There is no racing line to go back to. Returns the speed to hold to,
// as driveChoice does (retail AIGoalWinDragRace).
static float dragChoice(const OpponentField* f, const RaceRoute* route, int i, Opponent* o,
		const CarSim* player) {
	if (o->lane < 0 || !trackroute_lane_at(f->lanes.lanes, o->lane, o->lineDist, NULL)) {
		const int lane = laneOf(f, o->lineDist, o->lineLat, o->sim.pos[2]);
		if (lane >= 0) setLane(f, o, lane);
	}
	if (o->lane < 0) {
		o->nosAction = true;   // JustDrive's
		return driveChoice(f, route, i, o, player);
	}
	// Just been hit by a race car.
	if (dragHitRun(f, route, o->coll, i, o->lineDist, player, &o->dragHit, &o->dragHitWho)) {
		const HitCar me = { o->lineDist, o->lineLat, o->sim.pos[2], o->halfAcross, false };
		HitCar them;
		if (hitCar(f, o->dragHitWho, player, &them)) {
			const int lane = dragHitLane(f, route, &me, &them, false);
			if (lane >= 0) setLane(f, o, lane);
		}
		o->avoiding = false;
		return 1e9f;
	}
	// Against a wall: back to the nearest lane.
	if (onWall(&o->sim)) {
		const int lane = laneOf(f, o->lineDist, o->lineLat, o->sim.pos[2]);
		if (lane >= 0 && lane != o->lane) setLane(f, o, lane);
		o->avoiding = false;
		return 1e9f;
	}
	// A car in the lane ahead: find another. Nitrous is allowed from here on.
	o->nosAction = true;
	AvoidScene sc;
	buildScene(&sc, f, route, o, player);
	int who = -1;
	const float hit = hitTime(&sc, o->curL, choiceL(f, o, o->lineDist), o->latRate, &who);
	if (hit > AVOID_HORIZON) {
		o->avoiding = false;
		return 1e9f;
	}
	const AvoidCar* c = &sc.car[who];
	if (!o->avoiding || o->avoidWho != c->id) {
		o->avoiding = true;
		o->avoidWho = c->id;
		o->avoidT = hit;
	}
	// No new choice in the grace period: the grid holds its lanes.
	if (!graceActive(f, i) && changeTrafficLane(f, o, &sc, c->relL > 0.0f, AVOID_HORIZON))
		return 1e9f;
	return avoidPace(o, c);
}

// The same reaction to a hit for the player's car. True while it runs, with the lane to
// move to in `*lane` (-1 for no change).
bool opponent_player_drag_hit(OpponentField* f, const RaceRoute* route, const CarSim* player,
		int* lane) {
	*lane = -1;
	if (!f || !route || !player || !f->lanes.lanes || !f->playerTracked) return false;
	if (!dragHitRun(f, route, f->playerColl, -1, f->playerLineDist, player, &f->playerDragHit,
			&f->playerDragHitWho))
		return false;
	const HitCar me = { f->playerLineDist, f->playerLat, player->pos[2], f->playerHalfAcross,
		true };
	HitCar them;
	if (hitCar(f, f->playerDragHitWho, player, &them))
		*lane = dragHitLane(f, route, &me, &them, true);
	return true;
}

// The player's car while it parks after the finish, held as an opponent so that the same
// code can steer it. parkSync copies in the field's figures for it.
static Opponent s_park;

static void parkSync(const OpponentField* f, const CarSim* player) {
	Opponent* o = &s_park;
	o->lineDist = f->playerLineDist;
	o->lineLat = f->playerLat;
	o->alongV = f->playerAlongV;
	o->halfAlong = f->playerHalfAlong;
	o->halfAcross = f->playerHalfAcross;
	o->sim.chassis = player->chassis;
	memcpy(o->sim.pos, player->pos, sizeof(o->sim.pos));
	o->sim.speed = player->speed;
}

void opponent_park_player_begin(OpponentField* f, const CarSim* player) {
	memset(&s_park, 0, sizeof(s_park));
	if (!f || !player) return;
	parkSync(f, player);
	// PORT: retail's first choice here is not decoded; start from where the car is.
	chooseHere(f, &s_park, f->playerLat);
}

bool opponent_park_player(OpponentField* f, const RaceRoute* route, const CarSim* player,
		float ahead, float dt, float pt[2], float* lateral, float* choice) {
	if (!f || !route || !player || !f->playerTracked) return false;
	Opponent* o = &s_park;
	parkSync(f, player);
	// Move toward the choice, then change it if a car is in the way, as a racer does.
	const float run = o->alongV > 0.0f ? o->alongV * dt : 0.0f;
	float lo, hi;
	o->curL = toward(o->curL, choiceL(f, o, o->lineDist), o->latRate * run);
	if (ownRoadSpan(f, o, o->lineDist, &lo, &hi)) o->curL = keepOnRoad(o->curL, lo, hi);
	o->choiceSec += dt;
	stopChoice(f, route, o, NULL);
	o->goalL = choiceL(f, o, o->lineDist);
	// The point to steer for.
	const float a = chordAhead(f, route, o, ahead);
	if (!drivePoint(f, route, o, lineAhead(f, o, a), pt)) {
		pt[0] = player->pos[0] + player->rot[0][0] * a;
		pt[1] = player->pos[1] + player->rot[0][1] * a;
	}
	*lateral = o->lineLat - lineOffset(f, o, o->lineDist);
	if (choice) *choice = o->goalL;
	return true;
}

// Whether `pt` is ahead of the car, within acos(cosMin) of the way it is moving, or of its
// nose when slower than AHEAD_SLOW (0x80016388).
static bool pointAhead(const CarSim* s, const float pt[2], float cosMin) {
	float dx = pt[0] - s->pos[0], dy = pt[1] - s->pos[1];
	float hx = s->vel[0], hy = s->vel[1];
	if (s->speed < AHEAD_SLOW) {
		hx = s->rot[0][0];
		hy = s->rot[0][1];
	}
	const float dl = sqrtf(dx * dx + dy * dy), hl = sqrtf(hx * hx + hy * hy);
	if (dl < 1e-6f || hl < 1e-6f) return false;
	return (dx * hx + dy * hy) / (dl * hl) > cosMin;
}

// Whether the car is leaving the road: 0 no, 1 driving out across an edge, 2 backing out
// across one (GetHeadingClassification, 0x8000DF8C).
//
// Moving, it is leaving when it will reach the right-hand edge within HEAD_SOON, or is past
// either edge and still going out. The left edge counts only once past it: retail's test
// for reaching it repeats the right's conditions and never runs. Nearly stopped, it is 1
// when a point HEAD_NOSE_M ahead of the nose is past an edge and farther out than the car.
//
// `checkSteer` drops a 1 when the driver's steer point is ahead of the car. A 2 is dropped
// when the nose points within 70 degrees of the road's direction.
// PORT: measured off the racing line, where retail uses the car's route point.
static int headingClass(const OpponentField* f, const Opponent* o, bool checkSteer) {
	float p[2], d[2], eL, eR;
	if (!roadEdges(f, o, o->lineDist, &eL, &eR) ||
			!ailine_pose(f->line, o->lineDist, 0.0f, p, d))
		return 0;
	return opponent_heading_class(&o->sim, o->drv.steerTo, p, d, eL, eR, checkSteer);
}

// The test itself. `p` and `d` are the line's point and direction beside the car, `eL` and
// `eR` the road's edges as metres right of it (`eL` negative).
int opponent_heading_class(const CarSim* c, const float steerTo[2], const float p[2],
		const float d[2], float eL, float eR, bool checkSteer) {
	const float wL = -eL, wR = eR;
	const int out = c->vfwd > 0.0f ? 1 : 2;
	// Metres right of the line, along it.
#define HEAD_LAT(x, y) (((x) - p[0]) * d[1] - ((y) - p[1]) * d[0])
	int cls = 0;
	if (fabsf(c->speed) > HEAD_SLOW) {
		const float now = HEAD_LAT(c->pos[0], c->pos[1]);
		const float fut = HEAD_LAT(c->pos[0] + c->vel[0] * HEAD_PREDICT,
			c->pos[1] + c->vel[1] * HEAD_PREDICT);
		const float inL = wL + now, inR = wR - now;       // inside each edge
		const float inLFut = wL + fut, inRFut = wR - fut;
		const float rate = (inLFut - inL) / HEAD_PREDICT;  // m/s to the right
		float t = HEAD_NEVER;
		if (rate > HEAD_RATE_MIN && inR > 0.0f && inL > 0.0f) t = inR / rate;
		if (t <= HEAD_SOON) cls = out;
		else if (inR < 0.0f && inRFut < inR) cls = out;
		else if (inL < 0.0f && inLFut < inL) cls = out;
	} else {
		float nx = c->rot[0][0], ny = c->rot[0][1];
		const float nl = sqrtf(nx * nx + ny * ny);
		if (nl > 1e-6f) {
			nx /= nl;
			ny /= nl;
		}
		const float now = HEAD_LAT(c->pos[0], c->pos[1]);
		const float nose = HEAD_LAT(c->pos[0] + nx * HEAD_NOSE_M, c->pos[1] + ny * HEAD_NOSE_M);
		const float inR = wR - nose, inL = wL + nose;
		if (inR < 0.0f && inR - (wR - now) < 0.0f) cls = 1;
		else if (inL < 0.0f && inL - (wL + now) < 0.0f) cls = 1;
	}
#undef HEAD_LAT
	if (cls == 1 && checkSteer && pointAhead(c, steerTo, HEAD_STEER_COS)) cls = 0;
	if (cls == 2) {
		float nx = c->rot[0][0], ny = c->rot[0][1];
		const float nl = sqrtf(nx * nx + ny * ny), dl = sqrtf(d[0] * d[0] + d[1] * d[1]);
		if (nl > 1e-6f && dl > 1e-6f && (nx * d[0] + ny * d[1]) / (nl * dl) > HEAD_ALONG_COS)
			cls = 0;
	}
	return cls;
}

// How far (m) outside the road the car is, negative inside or with no line. One of the
// triggers for getting unstuck (0x80010E44).
static float outsideRoad(const OpponentField* f, const Opponent* o) {
	float l, r;
	if (!roadEdges(f, o, o->lineDist, &l, &r)) return -1.0f;
	const float lat = o->lineLat;
	return lat - r > l - lat ? lat - r : l - lat;
}

// Reacts to the race cars touched since the last think (`hits`, a bit per opponent plus
// OPPONENT_HIT_PLAYER). False when there are none; otherwise it has set the choice, and
// `*follow` is the speed to hold to, huge for no limit.
static bool gotHit(const OpponentField* f, const RaceRoute* route, int i, Opponent* o,
		u32 hits, const CarSim* player, float* follow) {
	if (!hits) return false;
	// Which car to react to: the player's first, then one ahead before one behind,
	// then the one less far along.
	int who = -2;
	float bestD = 0.0f;
	for (int k = -1; k < f->count; k++) {
		float d;
		if (k < 0) {
			if (!(hits & OPPONENT_HIT_PLAYER) || !player || !f->playerTracked) continue;
			d = wrapGap(route, f->playerLineDist - o->lineDist);
		} else {
			const Opponent* q = &f->car[k];
			if (!(hits & (1u << k)) || k == i || !q->driving || !q->simReady) continue;
			d = wrapGap(route, q->lineDist - o->lineDist);
		}
		bool take = who == -2;
		if (!take && (k < 0) == (who < 0))
			take = (bestD < 0.0f && d > 0.0f) || d < bestD;
		if (take) {
			who = k;
			bestD = d;
		}
	}
	if (who == -2) return false;

	const Opponent* q = who >= 0 ? &f->car[who] : NULL;
	*follow = opponent_hit_step(&o->sim, o->lineLat, o->halfAcross, o->halfAlong, &o->goalL,
		&o->latRate, q ? q->lineLat : f->playerLat, q ? q->halfAcross : f->playerHalfAcross,
		q ? q->halfAlong : f->playerHalfAlong, bestD,
		bestD > 0.0f ? headingClass(f, o, false) : 0, q ? NULL : player,
		f->raceSec > HIT_FLOOR_SEC);
	return true;
}

// See opponent.h (0x80011B20).
float opponent_hit_step(const CarSim* s, float myL, float myHalfAcross, float myHalfAlong,
		float* goalL, float* latRate, float theirL, float theirHalfAcross, float theirHalfAlong,
		float relD, int headCls, const CarSim* player, bool floorOn) {
	// The offset that clears the other car on the side this one is already on, unless
	// the choice is already farther out.
	float l, rate = HIT_RATE;
	if (theirL - myL < 0.0f) {
		l = theirL + theirHalfAcross + myHalfAcross + HIT_CLEAR;
		if (*goalL > l) l = *goalL;
	} else {
		l = theirL - theirHalfAcross - myHalfAcross - HIT_CLEAR;
		if (*goalL < l) l = *goalL;
	}
	const float overlap = myHalfAlong + theirHalfAlong - HIT_OVERLAP;
	const bool ahead = relD > overlap, behind = relD < -overlap;
	if (behind) {
		l = *goalL;
		rate = AVOID_RATE_MIN;
	}
	*goalL = l;       // DrivingChoice::SetChoice: the offset and the rate
	*latRate = rate;

	// Leaving the road with the other car ahead: brake as hard as it can.
	if (headCls == 1 && relD > 0.0f)
		return s->speed + carsim_max_decel(s, s->speed) * HIT_BRAKE_SEC;
	if (player && ahead) {
		float v = sqrtf(player->vel[0] * player->vel[0] + player->vel[1] * player->vel[1] +
			player->vel[2] * player->vel[2]);
		if (v < HIT_FLOOR && floorOn) v = HIT_FLOOR;
		return v;
	}
	return 1e9f;
}

// Whether something has been pressing on `side` for UNSTUCK_TOUCH_AGE or longer.
static bool touchHeld(const CarSim* s, int side) {
	return carsim_touch_age(s, side) >= UNSTUCK_TOUCH_AGE;
}

// Less than `lim`, or within a hair of it, as retail tests it.
static bool slowerThan(float v, float lim) {
	return v < lim || fabsf(v - lim) <= UNSTUCK_SLOW_EPS;
}

// Whether the racer should start getting unstuck: too far outside the road, driving out of
// it slowly on the MellowMover, or held up at the front or a side at walking pace (retail
// AIActionGetUnstuck::CalculateScore, 0x80010D58).
static bool unstuckWanted(const OpponentField* f, int i, const Opponent* o) {
	if (graceActive(f, i)) return false;
	// PORT: no heading test on FuturePoints. Their steer point is so far round a tight
	// corner that every one taken wide would read as driving off the road.
	return opponent_unstuck_score(&o->sim, outsideRoad(f, o),
		o->fpOn ? 0 : headingClass(f, o, true), o->sinceReset, o->sinceUnstuck);
}

// The test itself, past the grace period. `outside` is metres outside the road and
// `headCls` the heading class with checkSteer.
bool opponent_unstuck_score(const CarSim* s, float outside, int headCls, float sinceReset,
		float sinceUnstuck) {
	if (sinceReset <= UNSTUCK_SINCE_RESET || !s->onGround) return false;
	if (sinceUnstuck <= UNSTUCK_COOLDOWN) return false;
	if (outside >= UNSTUCK_OUT) return true;
	if (s->mellow && s->speed <= UNSTUCK_HEAD_SPEED && headCls == 1)
		return true;
	if (!slowerThan(s->speed, UNSTUCK_SLOW)) return false;
	return touchHeld(s, CARSIM_TOUCH_FRONT) ||
		touchHeld(s, CARSIM_TOUCH_LEFT) ||
		touchHeld(s, CARSIM_TOUCH_RIGHT);
}

// The point on its own line that the car backs round to face (GetGoalPoint, 0x80011218).
static void unstuckGoal(const OpponentField* f, const RaceRoute* route,
		const Opponent* o, float out[2]) {
	if (!drivePoint(f, route, o, lineAhead(f, o, UNSTUCK_GOAL_M), out)) {
		out[0] = o->sim.pos[0] + o->sim.rot[0][0] * UNSTUCK_GOAL_M;
		out[1] = o->sim.pos[1] + o->sim.rot[0][1] * UNSTUCK_GOAL_M;
	}
}

// Whether it has worked: the nose points within about 26 degrees of the goal and nothing
// is still pinning the front (0x800112A8).
static bool unstuckDone(const Opponent* o, const float goal[2]) {
	return opponent_unstuck_done(&o->sim, goal, o->sinceReset, o->unstuckSec);
}

bool opponent_unstuck_done(const CarSim* s, const float goal[2], float sinceReset,
		float unstuckSec) {
	if (sinceReset <= UNSTUCK_SINCE_RESET || unstuckSec < UNSTUCK_MIN_LIFE)
		return false;
	float gx = goal[0] - s->pos[0], gy = goal[1] - s->pos[1];
	float fx = s->rot[0][0], fy = s->rot[0][1];
	float gl = sqrtf(gx * gx + gy * gy), fl = sqrtf(fx * fx + fy * fy);
	if (gl < 1e-4f || fl < 1e-4f) return false;
	bool facing = (gx * fx + gy * fy) / (gl * fl) >= UNSTUCK_FACING;
	if (touchHeld(s, CARSIM_TOUCH_FRONT) && s->speed < UNSTUCK_SLOW)
		return false;
	return facing;
}

// Whether to give up: off the ground, backing out across the road's edge, or backed into
// something (0x80011524).
static bool unstuckFailed(const OpponentField* f, const Opponent* o) {
	return opponent_unstuck_failed(&o->sim, headingClass(f, o, true), o->unstuckSec);
}

bool opponent_unstuck_failed(const CarSim* s, int headCls, float unstuckSec) {
	if (!s->onGround) return true;
	if (unstuckSec < UNSTUCK_MIN_LIFE) return false;
	if (headCls == 2) return true;
	return touchHeld(s, CARSIM_TOUCH_BEHIND) &&
		slowerThan(fabsf(s->speed), UNSTUCK_SLOW);
}

// Whether `o` is still inside another car, which keeps a blinking car blinking.
static bool overlapsAnother(const OpponentField* f, const Opponent* o,
		const CarSim* player) {
	if (player && carsim_cars_overlap(&o->sim, player)) return true;
	for (int k = 0; k < f->count; k++) {
		const Opponent* q = &f->car[k];
		if (q == o || !q->driving || !q->simReady) continue;
		if (carsim_cars_overlap(&o->sim, &q->sim)) return true;
	}
	return false;
}

// Puts a car back on the road facing down it, still rolling at up to RACE_RESET_SPEED of the
// speed it had along the road, and blinking (retail ResetToRoutePoint 0x80221314, ResetCore
// 0x80220F60).
// PORT: retail uses the route point itself. Here it is the racing line beside the car,
// since at some splits the route point is on the wrong road. Without a line it is the race
// route, at the last road height noted near there, or the car's own height if that was too
// far back.
static void resetToRoute(const OpponentField* f, const RaceRoute* route,
		Opponent* o, const CarSimWorld* w) {
	float p[3], dir[2];
	AiLineSample s;
	if (ailine_at(f->line, o->lineDist, &s) &&
			ailine_pose(f->line, o->lineDist, 0.0f, p, dir)) {
		p[2] = s.z;
	} else {
		float gap = fabsf(o->coord.dist - o->roadDist);
		float len = race_route_length(route);
		if (race_route_loops(route) && len - gap < gap) gap = len - gap;
		p[0] = o->coord.onPath[0];
		p[1] = o->coord.onPath[1];
		p[2] = gap <= ROAD_Z_REACH ? o->roadZ : o->sim.pos[2];
		dir[0] = o->coord.dir[0];
		dir[1] = o->coord.dir[1];
	}
	float along = o->sim.rot[0][0] * dir[0] + o->sim.rot[0][1] * dir[1];
	float roll = (o->sim.vfwd > 0.0f ? o->sim.vfwd : 0.0f) * (along > 0.0f ? along : 0.0f);
	if (roll > RACE_RESET_SPEED) roll = RACE_RESET_SPEED;
	carsim_place(&o->sim, w, p, atan2f(dir[1], dir[0]));
	carsim_set_rolling(&o->sim, roll);
	// Clear the driver's steering state.
	aidriver_zero_memory(&o->drv);
	o->drv.dirState = 1;
	o->sim.resetRequest = false;
	o->sinceReset = 0.0f;
	o->unstuck = false;
	o->progressN = o->progressIdx = 0;
	o->progressSec = 0.0f;
	o->progressAt = o->lineDist;
	o->blinkSec = BLINK_SEC;
	o->lastThr = o->lastBrk = o->lastSteerDeg = 0.0f;
	// PORT: what retail does with the choice here is not decoded. The car is on the
	// line now, so it drives on from there.
	o->lineLat = 0.0f;
	chooseHere(f, o, 0.0f);
}

// PORT: two of retail's race routes cross a 1.5 m vertical step no car can climb (race 4042,
// and 4044 backwards). Every AI car would stop under it and be reset there for ever. So a
// car about to reach one is put on the line just past it, blinking but keeping its speed.
#define HOP_REACH  6.0f   // how near the crossing the car's middle comes first
#define HOP_LAND   4.0f   // and how far past its last wall the car is put

// PORT: where a car past a sprint's end steers as it brakes to a stop: straight on along the
// right-hand edge of the road's last stretch, so that it does not block the cars behind.
// `outLat` is that edge, metres right of the line. False with no line.
static bool pullOver(const OpponentField* f, const RaceRoute* route, const Opponent* o,
		float ahead, float out[2], float* outLat) {
	const float end = race_route_length(route) - 1.0f;
	float p[2], dir[2], lo, hi;
	if (!roadSpan(f, end, halfWidth(o), &lo, &hi) || !ailine_pose(f->line, end, hi, p, dir))
		return false;
	const float run = (o->sim.pos[0] - p[0]) * dir[0] + (o->sim.pos[1] - p[1]) * dir[1];
	const float at = (run > 0.0f ? run : 0.0f) + ahead;
	out[0] = p[0] + dir[0] * at;
	out[1] = p[1] + dir[1] * at;
	*outLat = hi;
	return true;
}

// Moves a car past the step `face`, keeping its speed (see HOP_REACH).
static void hopFace(const OpponentField* f, const RaceRoute* route, Opponent* o,
		const CarSimWorld* w, const AiLineCrossing* face) {
	float d = face->end + HOP_LAND;
	if (race_route_loops(route)) d = fmodf(d, race_route_length(route));
	float p[3], dir[2];
	AiLineSample s;
	if (!ailine_at(f->line, d, &s) || !ailine_pose(f->line, d, 0.0f, p, dir)) return;
	p[2] = s.z;
	float along = o->sim.rot[0][0] * dir[0] + o->sim.rot[0][1] * dir[1];
	float roll = (o->sim.vfwd > 0.0f ? o->sim.vfwd : 0.0f) * (along > 0.0f ? along : 0.0f);
	carsim_place(&o->sim, w, p, atan2f(dir[1], dir[0]));
	carsim_set_rolling(&o->sim, roll);
	aidriver_zero_memory(&o->drv);
	o->drv.dirState = 1;
	o->sim.resetRequest = false;
	o->unstuck = false;
	o->lineDist = d;
	o->progressN = o->progressIdx = 0;
	o->progressSec = 0.0f;
	o->progressAt = d;
	o->blinkSec = BLINK_SEC;
	o->lineLat = 0.0f;
	chooseHere(f, o, 0.0f);
}

// How far (degrees) either way the steering must swing to count as chatter in the telemetry.
#define STEER_FLIP_DEG 5.0f

// ---- AI nitrous
//
// A racer opens its bottle while driving normally or avoiding a car, never while backing
// out, parking or reacting to a hit, when nosCanUse allows it (AIAction::MaybeUseNitrous,
// 0x8000EEA8). It shuts it when nosShortTerm or nosCanUse says no and it has burnt long
// enough. PORT: both are asked every frame; retail spreads them over its thinks.
//
// The skill record's fields used here: 17 is the cooldown in seconds and 18 the last lap's,
// 19 the least in the bottle to open it and the least burn before shutting it, 20 the
// longest burn.

#define NOS_LAST_QUARTER   0.75f  // 0x80317c04: the last lap's last quarter
#define NOS_GETAWAY_BURN   2.0f   // 0x80317c0c: the getaway's longest burn
#define NOS_LINE_SPEED_MIN 0.001f // 0x80317c1c
#define NOS_BEHIND_LINE    0.8f   // 0x80317c20: under 80% of the line's speed
#define NOS_MONO_SEC       1.0f   // 0x80317c08: rising speeds held this long
#define NOS_SLIP           2.0f   // AreDriveWheelsSlipping (0x80315f10)
#define NOS_SHIFT_BAND     0.95f  // IsCloseToShiftingGears (0x80315ef8)
// The lowest gear it is used in, in the DriveTrain's numbering (dtGear, 0 reverse): first
// on a circuit, neutral in a drag.
#define NOS_GEAR_CIRCUIT   2
#define NOS_GEAR_DRAG      1
// PORT: how often the route point the car is on is looked up, which searches every route,
// and how many points ahead are checked for rising speeds.
#define OPP_NOS_ROUTE_SEC  0.5f
#define OPP_NOS_FUTURE     8

// Seconds since the race time `at`. 0 means it never happened, so a very long time.
static float nosSince(const OpponentField* f, float at) {
	return at == 0.0f ? 1e9f : f->raceSec - at;
}

// Reads the route point the car is on: the line's speed there, and whether the speeds after
// it never fall. With no route point, 0 and false.
static void nosRouteSample(const OpponentField* f, const RaceRoute* route, Opponent* o) {
	o->nosLine = 0.0f;
	o->nosMono = false;
	if (!f->routes) return;
	const TrackRouteSource src = trackroute_source(f->routes);
	if (src.nRoutes <= 0) return;
	TrackRouteQuery q;
	memset(&q, 0, sizeof(q));
	q.pos[0] = o->sim.pos[0];
	q.pos[1] = o->sim.pos[1];
	q.pos[2] = o->sim.pos[2];
	q.flags = TRN_RACE_DIST;
	q.racing = true;
	q.raceDist = o->coord.dist;
	q.loopLen = race_route_loops(route) ? race_route_length(route) : 0.0f;
	TrackRoutePick rp;
	if (!trackroute_nearest(&src, &q, &rp)) return;
	o->nosLine = (float)rp.pt.speed;
	int first, count;
	float bbMin[2], bbMax[2];
	u32 bits;
	src.route(src.ctx, rp.route, &first, &count, bbMin, bbMax, &bits);
	bool mono = true;
	float prev = o->nosLine;
	for (int k = 1; k <= OPP_NOS_FUTURE && rp.point + k < first + count; k++) {
		TrackRoutePt p;
		src.point(src.ctx, rp.point + k, &p);
		if ((float)p.speed < prev) {
			mono = false;
			break;
		}
		prev = (float)p.speed;
	}
	o->nosMono = mono;
}

// Whether any side of the body is against a wall now.
static bool nosWallTouch(const CarSim* s) {
	for (int k = 0; k < 4; k++)
		if (carsim_touch_age(s, k) >= 0.0f && s->touchWith[k] == CARSIM_TOUCH_WALL)
			return true;
	return false;
}

// Whether nitrous is any use this moment: some in the bottle, all wheels down and gripping,
// no wall, in gear and not about to shift (0x80008C70).
static bool nosShortTerm(const OpponentField* f, Opponent* o) {
	CarSim* s = &o->sim;
	const float minLeft = difficulty_field(o->skill < 0 ? 0 : o->skill, 19);
	if (!(carsim_nos_on(s) || carsim_nos_remaining(s) >= minLeft)) return false;
	if (s->wheelsDown != CARPHYS_WHEELS) return false;
	if (nosWallTouch(s)) return false;
	// The drive wheels' average slip.
	float slip = 0.0f;
	int n = 0;
	for (int k = 0; k < CARPHYS_WHEELS; k++)
		if (carsim_is_drive_wheel(s, k)) {
			slip += fabsf(s->wheel[k].s);
			n++;
		}
	if (n > 0) slip /= (float)n;
	if (slip > NOS_SLIP) return false;
	if (s->dtGear < (f->drag ? NOS_GEAR_DRAG : NOS_GEAR_CIRCUIT)) return false;
	// Not close to a shift, up or down.
	float lo, hi;
	carsim_shift_band(s, &lo, &hi);
	hi = (hi - lo) * NOS_SHIFT_BAND + lo;
	return s->rpm >= lo && s->rpm <= hi;
}

// Whether the racer wants nitrous at all: burn time and cooldown allow it, and it is well
// under the line's speed or the road ahead is speeding up. A drag asks only nosShortTerm
// (RaceCarController::CanUseNitrousRightNow, 0x80028D48).
static bool nosCanUse(const OpponentField* f, int i, Opponent* o) {
	CarSim* s = &o->sim;
	if (f->drag) return nosShortTerm(f, o);
	const int sk = o->skill < 0 ? 0 : o->skill;
	const OpponentCatchup* c = &f->catchup;
	// No cooldown in the last quarter of the last lap.
	const float laps = c->valid ? c->lapsDone[i] : 0.0f;
	const int lap = laps > 0.0f ? (int)laps : 0;
	const bool lastLap = lap == (c->laps > 0 ? c->laps : 1) - 1;
	const bool lastQuarter = lastLap && laps - (float)lap > NOS_LAST_QUARTER;
	const bool on = carsim_nos_on(s) != 0;
	if (on && nosSince(f, o->nosOnAt) >= difficulty_field(sk, 20)) return false;
	float cool = difficulty_field(sk, lastLap ? 18 : 17);
	if (lastQuarter) cool = 0.0f;
	if (!on && nosSince(f, o->nosOffAt) <= cool) return false;
	// Under 80% of the line's speed (always so in a forwards traffic lane), or the
	// line's speeds rising for a second.
	bool behind = false;
	if (o->lane >= 2 && o->lane < 6) behind = true;
	else if (o->nosLine > NOS_LINE_SPEED_MIN)
		behind = s->speed / o->nosLine < NOS_BEHIND_LINE;
	if (!o->nosMono) o->nosMonoAt = 0.0f;
	else if (o->nosMonoAt == 0.0f) o->nosMonoAt = f->raceSec;
	const bool rising = o->nosMonoAt != 0.0f && f->raceSec - o->nosMonoAt > NOS_MONO_SEC;
	if (!behind && !rising) return false;
	return nosShortTerm(f, o);
}

// Whether an open bottle may be shut: any time in a drag, else after its least burn
// (0x800291D4).
static bool nosCanStop(const OpponentField* f, const Opponent* o) {
	if (f->drag) return true;
	return difficulty_field(o->skill < 0 ? 0 : o->skill, 19) < nosSince(f, o->nosOnAt);
}

// Shuts the bottle; `why` is an OPP_NOS_STOP_* for the log.
static void nosStop(OpponentField* f, Opponent* o, u8 why) {
	carsim_nos_stop(&o->sim);
	o->nosOffAt = f->raceSec;   // JustStoppedNitrous
	o->nosWhy = why;
}

// One frame of a racer's nitrous: shut it if need be, then open it if its action allows.
static void updateNitrous(OpponentField* f, const RaceRoute* route, int i, float dt) {
	Opponent* o = &f->car[i];
	CarSim* s = &o->sim;
	o->nosRouteSec -= dt;
	if (o->nosRouteSec <= 0.0f) {
		o->nosRouteSec = OPP_NOS_ROUTE_SEC;
		nosRouteSample(f, route, o);
	}
	if (carsim_nos_on(s) && !nosShortTerm(f, o) && nosCanStop(f, o))
		nosStop(f, o, OPP_NOS_STOP_SHORT);
	if (carsim_nos_on(s) && !nosCanUse(f, i, o) && nosCanStop(f, o))
		nosStop(f, o, OPP_NOS_STOP_CANT);
	if (o->nosAction && !carsim_nos_on(s) && nosCanUse(f, i, o) && carsim_nos_start(s)) {
		o->nosOnAt = f->raceSec;   // JustStartedNitrous
		o->nosWhy = OPP_NOS_STOP_NONE;
	}
}

// Refills a racer's nitrous by distance: half a bottle a lap, topped up every second, and
// nothing in a drag (RacingCar::Update, 0x80227770).
#define NOS_FILL_SEC      1.0f
#define NOS_FILL_PER_LAP  0.5f

static void updateNosFill(OpponentField* f, const RaceRoute* route, Opponent* o) {
	const float len = race_route_length(route);
	if (len <= 0.0f) return;
	const bool loops = race_route_loops(route);
	float d = o->coord.dist;
	if (loops) {
		d = fmodf(d, len);
		if (d < 0.0f) d += len;
	}
	const float pct = d / len * 100.0f;
	if (o->nosFillAt == 0.0f) {
		o->nosFillAt = f->raceSec;
		o->nosFillPct = pct;
		return;
	}
	if (!(f->raceSec - o->nosFillAt > NOS_FILL_SEC)) return;
	float gain = pct - o->nosFillPct;
	if (loops) {
		if (gain < -50.0f) gain += 100.0f;
		else if (gain > 50.0f) gain -= 100.0f;
	}
	if (gain < 0.0f) gain = 0.0f;
	carsim_nos_fill(&o->sim, gain / 100.0f * (f->drag ? 0.0f : NOS_FILL_PER_LAP));
	o->nosFillPct = pct;
	o->nosFillAt = f->raceSec;
}

// The racer's catch-up boost, from the race standings the caller left in f->catchup
// (difficulty.h).
static void updateBoost(OpponentField* f, int i, float dt) {
	Opponent* o = &f->car[i];
	const OpponentCatchup* c = &f->catchup;
	if (!c->valid) {
		o->boost = 1.0f;
		o->sim.catchup = 1.0f;
		return;
	}
	o->boostSec += dt;
	DiffBoostIn in;
	memset(&in, 0, sizeof(in));
	in.gameMode = 1;
	in.racer = true;
	in.dragOrDrift = f->drag || f->drift;
	in.streetX = f->shortTrack;
	in.pointToPoint = c->pointToPoint;
	in.laps = c->laps;
	in.trafficLevel = c->trafficLevel;
	in.catchupOn = c->catchupOn;
	in.handicap = c->handicap;
	in.players = c->players;
	in.lapLength = c->lapLength;
	in.raceSec = c->raceSec;
	in.actionAllows = !o->unstuck;
	in.skill = o->skill;
	in.laps_done = c->lapsDone[i];
	in.place = c->place[i];
	in.speed = o->sim.speed;
	in.tLaps = c->pLaps;
	in.tPlace = c->pPlace;
	in.tSpeed = c->pSpeed;
	in.tRatio = c->pRatio;
	o->boost = difficulty_decide_boost(&in, &o->boostSec, o->boost);
	o->sim.catchup = o->boost > 1.0f ? o->boost : 1.0f;
}

// Decides fork `j` once for racer `i`: a roll against the sign's odds, if the forks are open
// yet and the car is not on another branch (DecideSignpostAsRacer, 0x8000A914). They open
// `forkAfterSec` into the race, or after the grace period when that is negative.
static void forkDecide(OpponentField* f, int i, Opponent* o, int j) {
	const u64 bit = (u64)1 << j;
	o->forkSeen |= bit;
	TrackFork k;
	if (!trackroute_fork_info(f->forks, j, &k)) return;
	const bool open = f->forkAfterSec < 0.0f ? !graceActive(f, i)
		: f->forkAfterSec < f->raceSec;
	const float roll = (float)bRandomNext(&o->rng, 0x10000u) * (1.0f / 65536.0f);
	const bool take = open && o->fork < 0 && roll < k.p;
	if (take) o->fork = j;
	if (f->log) {
		char b[128];
		snprintf(b, sizeof(b), "ai: %s %s fork %d onto r%d at %.0f m (roll %.2f of %.2f%s)",
			o->name, take ? "takes" : "passes", j, k.branch, (double)k.sign,
			(double)roll, (double)k.p, !open ? ", not yet open" :
			(o->fork >= 0 && !take ? ", on another" : ""));
		f->log(b);
	}
}

// Follows the forks for one frame: leaves a branch past its end, shifts the car's offsets
// along the one it is on, and decides each sign as it comes up.
static void forkStep(OpponentField* f, int i, Opponent* o) {
	if (!f->forks) return;
	TrackLaneRoad r;
	if (o->fork >= 0 && !forkRoad(f, o, o->lineDist, &r) &&
			trackroute_fork_ahead(f->forks, o->fork, o->lineDist) < 0.0f) {
		if (f->log) {
			char b[96];
			snprintf(b, sizeof(b), "ai: %s off fork %d at %.0f m", o->name, o->fork,
				(double)o->lineDist);
			f->log(b);
		}
		o->fork = -1;
	}
	const float lat = forkRoad(f, o, o->lineDist, &r) ? r.lat : 0.0f;
	const float d = lat - o->forkLat;
	o->curL += d;
	o->goalL += d;
	o->forkLat = lat;
	if (o->finished) return;
	const int n = trackroute_fork_count(f->forks);
	for (int j = 0; j < n && j < 64; j++) {
		const u64 bit = (u64)1 << j;
		const float a = trackroute_fork_ahead(f->forks, j, o->lineDist);
		if (a < -FORK_FORGET_M) {
			o->forkSeen &= ~bit;
			continue;
		}
		if (a < 0.0f || a > FORK_DECIDE_M || (o->forkSeen & bit)) continue;
		forkDecide(f, i, o, j);
	}
}

// ---------------------------------------------------------------------------
// FuturePoints (futurepoints.h): retail's own racing line, walked over the TrackRoutes ahead
// of each racer. When it is good the car steers for it and takes its speeds; otherwise (no
// Routes file, a drag's lanes, or the walk lost) it drives the port's AiLine.
//
// PORT: a walk that strays from the race's own line FP_AGREE_AHEAD up the road is dropped
// and started again from the car. Retail relies on its signs for that.
static const bool kFuturePoints = true;
static const bool kFpSpeed = true;    // its speeds, under the profile's
static const bool kFpChord = true;    // chordAhead over its drive target
static const bool kFpBend = false;    // a cap off the path's own bends; much too slow
static const bool kFpEdges = true;    // the drive target inside ownRoadSpan
static const bool kFpAiLat = false;   // the choice shifted onto its line; no gain
static const bool kFpTrust = true;    // only where its line is on the port's road
// Not used for this long after GO (see fpStep).
#define FP_LAUNCH_SEC 20.0f
// How far its line is checked against the port's road, the step, how far (m) the car or the
// line may be past the edge, how long it stays off after failing, and how far inside the
// edge the car must be to start.
#define FP_TRUST_AHEAD 80.0f
#define FP_TRUST_STEP  8.0f
#define FP_TRUST_M     0.5f
#define FP_TRUST_PATH_M 1.0f
#define FP_TRUST_SEC   3.0f
#define FP_TRUST_IN_M  0.5f
// kFpBend's: the bend is measured over the span, every step, out to the reach.
#define FP_BEND_SPAN  15.0f
#define FP_BEND_SPAN_NEAR 15.0f
#define FP_BEND_STEP  5.0f
#define FP_BEND_REACH 120.0f
#define FP_MAXD_BASE   100.0f   // metres walked past the car, plus
#define FP_MAXD_SEC    2.0f     // two seconds' run at its speed
#define FP_LOST_M      30.0f    // off the walk's line farther than that: lost
#define FP_AGREE_AHEAD 40.0f
#define FP_AGREE_M     25.0f
#define FP_RETRY_SEC   0.5f
// PORT: the race leaves the routes' own driving lines in places. Where it is more than
// FP_ROUTE_OFF from them, between FP_ROUTE_BACK behind the car and FP_ROUTE_AHEAD plus
// FP_ROUTE_SEC of its speed ahead, the car drives the AiLine instead.
#define FP_ROUTE_OFF   8.0f
#define FP_ROUTE_BACK  10.0f
#define FP_ROUTE_AHEAD 40.0f
#define FP_ROUTE_SEC   2.0f
#define FP_ROUTE_STEP  4.0f

// Whether the race stays near the routes' lines around the car.
static bool fpRoutesHold(const OpponentField* f, const Opponent* o) {
	if (!f->line) return true;
	const float from = o->lineDist - FP_ROUTE_BACK > 0.0f ? o->lineDist - FP_ROUTE_BACK : 0.0f;
	const float to = o->lineDist + FP_ROUTE_AHEAD + FP_ROUTE_SEC * o->sim.speed;
	for (float d = from; d <= to; d += FP_ROUTE_STEP)
		if (ailine_route_off(f->line, f->routes, d) > FP_ROUTE_OFF) return false;
	return true;
}

// fp_new's callback: whether to take a sign's fork onto `newRoute`. Uses the racer's one
// decision for that fork.
static bool fpFork(void* ctx, int sign, int newRoute, float p) {
	(void)sign;
	(void)p;
	FpCtx* c = (FpCtx*)ctx;
	OpponentField* f = c->f;
	Opponent* o = &f->car[c->i];
	if (!f->forks) return false;
	const int n = trackroute_fork_count(f->forks);
	for (int j = 0; j < n && j < 64; j++) {
		TrackFork k;
		if (!trackroute_fork_info(f->forks, j, &k) || k.branch != newRoute) continue;
		if (!(o->forkSeen & ((u64)1 << j))) forkDecide(f, c->i, o, j);
		return o->fork == j;
	}
	return false;   // not one of the race's forks: stay on the race
}

// Drops the walk and puts off the next try. `why` says what the caller found; not logged.
static void fpLost(OpponentField* f, Opponent* o, FpCtx* c, const char* why) {
	(void)f;
	(void)why;
	fp_clear(o->fp);
	c->retryAt = f->raceSec + FP_RETRY_SEC;
	o->fpOn = false;
}

// Updates car `i`'s FuturePoints and sets o->fpOn when they can be driven (0x80033FD0).
static void fpStep(OpponentField* f, int i, Opponent* o) {
	if (!kFuturePoints || !f->routes || o->lane >= 0 || o->remote || !o->prof) {
		o->fpOn = false;
		return;
	}
	// PORT: not off the grid. The whole field would close onto the one line at the
	// start and keep touching; the port's launch holds each car in its slot instead.
	if (f->raceSec < FP_LAUNCH_SEC) {
		o->fpOn = false;
		return;
	}
	if (!o->fp) {
		FpCtx* nc = (FpCtx*)calloc(1, sizeof(FpCtx));
		if (!nc) return;
		nc->f = f;
		nc->i = i;
		o->fp = fp_new(f->routes, fpFork, nc);
		if (!o->fp) {
			free(nc);
			return;
		}
		o->fpCtx = nc;
		if (!f->fpRaceTried && f->line) {
			// Once a race: the routes the race takes, for every racer's walk.
			f->fpRaceTried = true;
			const int max = 512;
			f->fpHops = (TrackRouteHop*)malloc(sizeof(TrackRouteHop) * (size_t)max);
			const TrackRouteSource rs = trackroute_source(f->routes);
			f->fpOnRace = (u8*)calloc((size_t)(rs.nRoutes > 0 ? rs.nRoutes : 1), 1);
			if (f->fpHops && f->fpOnRace)
				f->fpNHops = ailine_hops(f->line, f->routes, f->fpHops, max, f->fpOnRace);
			if (f->log) {
				char b[96];
				snprintf(b, sizeof(b), "ai: futurepoints follow %d route hop(s) of the race",
					f->fpNHops);
				f->log(b);
			}
		}
		if (f->fpHops && f->fpOnRace) fp_set_race(o->fp, f->fpHops, f->fpNHops, f->fpOnRace,
			ailine_loops(f->line));
	}
	FpCtx* c = (FpCtx*)o->fpCtx;
	c->f = f;
	if (!c->carSet) {
		c->car.friction = aispeed_friction(o->prof);
		c->car.brake = aispeed_braking(o->prof);
		c->car.accelTop = carsim_accel_table(&o->sim, c->car.accel);
		c->carSet = true;
	}
	const float pos[3] = { o->sim.pos[0], o->sim.pos[1], o->sim.pos[2] };
	if (!fpRoutesHold(f, o)) {
		if (o->fpOn && f->log) {
			char b[96];
			snprintf(b, sizeof(b), "ai: %s leaves futurepoints: the race leaves the routes at %.0f m",
				o->name, (double)o->lineDist);
			f->log(b);
		}
		fp_clear(o->fp);
		o->fpOn = false;
		return;
	}
	// No walk yet: start one at the car, along the way it is moving.
	if (fp_count(o->fp) < 2) {
		if (f->raceSec < c->retryAt) {
			o->fpOn = false;
			return;
		}
		float h[2] = { o->sim.rot[0][0], o->sim.rot[0][1] };
		if (o->sim.speed > 3.0f) {
			h[0] = o->sim.vel[0] / o->sim.speed;
			h[1] = o->sim.vel[1] / o->sim.speed;
		}
		if (!fp_seed(o->fp, pos, h,
				f->line ? ailine_route_at(f->line, f->routes, o->lineDist) : -1,
				f->line ? ailine_hop_next(f->line, f->fpHops, f->fpNHops, o->lineDist) : 0)) {
			fpLost(f, o, c, "no route point");
			return;
		}
	}
	const float maxD = FP_MAXD_BASE + FP_MAXD_SEC * o->sim.speed;
	if (!fp_update(o->fp, pos, maxD, &c->car)) {
		fpLost(f, o, c, "walk ended");
		return;
	}
	if (fp_distance(o->fp, pos) > FP_LOST_M) {
		fpLost(f, o, c, "off its line");
		return;
	}
	// Dropped if it has strayed from the race.
	if (f->line) {
		const float at = lineAhead(f, o, FP_AGREE_AHEAD);
		float a[2], b[2];
		if (fp_point_ahead(o->fp, pos, FP_AGREE_AHEAD, 0.0f, a) &&
				ailine_pose(f->line, at, forkShift(f, o, at) + o->forkLat, b, NULL)) {
			const float dx = a[0] - b[0], dy = a[1] - b[1];
			if (dx * dx + dy * dy > FP_AGREE_M * FP_AGREE_M) {
				fpLost(f, o, c, "off the race");
				return;
			}
		}
	}
	// PORT: used only where its line is on the road the port measured. Retail's line is
	// laid for its own road widths and in places runs past this road's edge.
	if (kFpTrust && f->line) {
		// The car must be on the road too, or one knocked over the edge would run on
		// beside the line, outside the barrier.
		if (outsideRoad(f, o) > (o->fpOn ? FP_TRUST_M : -FP_TRUST_IN_M)) {
			fpLost(f, o, c, "car off the road");
			c->retryAt = f->raceSec + FP_TRUST_SEC;
			return;
		}
		float d = o->lineDist;
		for (float s = 0.0f; s <= FP_TRUST_AHEAD; s += FP_TRUST_STEP) {
			float a[2], lat, lo, hi;
			if (!fp_point_ahead(o->fp, pos, s, 0.0f, a)) break;
			d = ailine_track(f->line, d, 10.0f, 60.0f, a, &lat, NULL);
			if (!ownRoadSpan(f, o, d, &lo, &hi)) continue;
			// Once on it, the line may run a little past the edge (fpAim keeps the
			// drive target inside); to start, it must be within.
			const float tol = o->fpOn ? FP_TRUST_PATH_M : 0.0f;
			if (lat < lo - tol || lat > hi + tol) {
				fpLost(f, o, c, "off the road");
				c->retryAt = f->raceSec + FP_TRUST_SEC;
				return;
			}
		}
	}
	if (!o->fpOn && f->log && o->lineDist < 50.0f) {
		char b[96];
		snprintf(b, sizeof(b), "ai: %s futurepoints on, %d points", o->name, fp_count(o->fp));
		f->log(b);
	}
	o->fpOn = true;
}

// The point `s` metres along the path car, P[0], P[1], ... (straight
// segments); false past its end.
static bool fpPathAt(const float car[2], const float (*P)[2], int n, float s, float out[2]) {
	float a[2] = { car[0], car[1] };
	for (int i = 0; i < n; i++) {
		const float dx = P[i][0] - a[0], dy = P[i][1] - a[1];
		const float l = sqrtf(dx * dx + dy * dy);
		if (s <= l) {
			const float t = l > 1e-4f ? s / l : 0.0f;
			out[0] = a[0] + dx * t;
			out[1] = a[1] + dy * t;
			return true;
		}
		s -= l;
		a[0] = P[i][0];
		a[1] = P[i][1];
	}
	return false;
}

// PORT: chordAhead over the drive target, for bends with no corner sign, where the straight
// run at the point would cut the inside.
static float fpChordAhead(const float car[2], const float (*P)[2], int n, float ahead) {
	if (ahead <= LINE_CHORD_MIN) return ahead;
	float p[LINE_CHORD_POINTS][2];
	int m = 0;
	for (float s = LINE_CHORD_STEP; s < ahead && m < LINE_CHORD_POINTS; s += LINE_CHORD_STEP) {
		if (!fpPathAt(car, P, n, s, p[m])) break;
		m++;
	}
	for (int e = m; e >= 0; e--) {
		const float s = e == m ? ahead : (float)(e + 1) * LINE_CHORD_STEP;
		if (s < LINE_CHORD_MIN) return LINE_CHORD_MIN;
		float b[2];
		if (e == m) {
			if (!fpPathAt(car, P, n, ahead, b)) continue;
		} else {
			b[0] = p[e][0];
			b[1] = p[e][1];
		}
		const float dx = b[0] - car[0], dy = b[1] - car[1];
		const float l = sqrtf(dx * dx + dy * dy);
		if (l < 0.1f) return s;
		bool ok = true;
		for (int i = 0; i < e && ok; i++) {
			const float c = ((p[i][0] - car[0]) * dy - (p[i][1] - car[1]) * dx) / l;
			if (fabsf(c) > LINE_CHORD_SAG) ok = false;
		}
		if (ok) return s;
	}
	return LINE_CHORD_MIN;
}

// The point to steer for on FuturePoints, `ahead` metres along the drive target, and how far
// (m) the car is off its path (`lateral`). False when the car is not on them.
static bool fpAim(OpponentField* f, const Opponent* o, float ahead, float out[2],
		float* lateral) {
	if (!o->fpOn) return false;
	const float pos[3] = { o->sim.pos[0], o->sim.pos[1], o->sim.pos[2] };
	float P[DT_POINTS][2];
	// PORT: the choice is measured off the port's line; this shifts it onto the
	// FuturePoints' one.
	float fpShift = 0.0f;
	if (kFpAiLat && f->line) {
		float at[2], lat;
		if (fp_point_ahead(o->fp, pos, ahead > 0.0f ? ahead : 0.0f, 0.0f, at)) {
			ailine_track(f->line, o->lineDist, 10.0f, 60.0f + (ahead > 0.0f ? ahead : 0.0f),
				at, &lat, NULL);
			fpShift = lat;
		}
	}
	const int n = fp_drive_target(o->fp, pos, o->sim.speed, o->goalL - o->forkLat - fpShift, o->latRate,
		LINE_EDGE_MARGIN + halfWidth(o), P, DT_POINTS);
	if (n < 1) return false;
	// PORT: keep the points inside the road's own edges too. The route's widths run past
	// them in places, and a car far from the line would cut a bend into the wall.
	if (kFpEdges && f->line) {
		float d = o->lineDist;
		for (int i = 0; i < n; i++) {
			float lat, lo, hi;
			d = ailine_track(f->line, d, 10.0f, 60.0f, P[i], &lat, NULL);
			if (!ownRoadSpan(f, o, d, &lo, &hi)) continue;
			if (lat >= lo && lat <= hi) continue;
			float dir[2];
			ailine_pose(f->line, d, lat < lo ? lo : hi, P[i], dir);
			fp_drive_target_move(o->fp, i, P[i]);
		}
	}
	const float off = fp_drive_target_offset(o->fp, pos);
	// The path's own point beside the car.
	float on[2];
	const bool haveOn = fp_point_ahead(o->fp, pos, 0.0f, fp_lateral(o->fp, pos) - off, on);
	if (kFpBend && haveOn && o->prof && o->fpCtx) {
		// The slowest any bend ahead allows here, braking for it from the car.
		FpCtx* bc = (FpCtx*)o->fpCtx;
		const float fr = aispeed_friction(o->prof), br = aispeed_braking(o->prof);
		float lim = 1e9f;
		static const float kSpan[2] = { FP_BEND_SPAN_NEAR, FP_BEND_SPAN };
		for (int w = 0; w < 2 && fr > 0.0f && br > 0.0f; w++) {
			const float span = kSpan[w];
			float p0[2], p1[2], p2[2];
			for (float at = 0.0f; at <= FP_BEND_REACH; at += FP_BEND_STEP) {
				const float s0 = at > span ? at - span : 0.0f;
				if (!fpPathAt(on, (const float (*)[2])P, n, s0, p0) ||
						!fpPathAt(on, (const float (*)[2])P, n, at, p1) ||
						!fpPathAt(on, (const float (*)[2])P, n, at + span, p2)) break;
				if (at <= 0.0f) continue;
				const float vmax = ai_speed_for_curvature(fr, ai_curvature(p0, p1, p2), 100.0f);
				const float v = sqrtf(vmax * vmax + 2.0f * br * at);
				if (v < lim) lim = v;
			}
		}
		bc->bendLimit = lim < 1e8f ? lim : 0.0f;
		bc->bendAt = f->raceSec;
	}
	if (kFpChord) {
		// Bring the point in for bends. Measured from the path beside the car: from the
		// car itself, one just off its path would take the way back onto it for a bend.
		if (haveOn) {
			const float a = fpChordAhead(on, (const float (*)[2])P, n, ahead);
			if (a < ahead && fpPathAt(on, (const float (*)[2])P, n, a, out)) {
				*lateral = off;
				return true;
			}
		}
	}
	aimThrough(pos, (const float (*)[2])P, n, ahead,
		f->raceSec < DT_BEND_SEC ? DT_BEND_START : DT_BEND, out);
	*lateral = fp_drive_target_offset(o->fp, pos);
	return true;
}

// Runs every opponent for one frame: where it is, what it wants to do, its driver, its
// physics, and resets. `racing` is false on the grid before GO.
void opponent_update(OpponentField* f, const RaceRoute* route,
		const CarSimWorld* w, const CarSim* player, bool racing, float dt) {
	if (!f || dt <= 0.0f) return;
	if (!route) {
		// PORT: a race with no route has only LAN racers' cars. Each runs on its
		// owner's inputs, with contacts between them.
		if (racing) f->raceSec += dt;
		s_collField = f;
		s_collPlayer = player;
		carsim_add_impulse_hook(onCollImpulse);
		ageColl(f->playerColl, dt);
		for (int i = 0; i < f->count; i++) ageColl(f->car[i].coll, dt);
		for (int i = 0; i < f->count; i++) {
			Opponent* o = &f->car[i];
			o->hitBy = 0;
			if (!o->driving || !o->simReady || !o->remote) continue;
			if (o->blinkSec > 0.0f) {
				o->blinkSec -= dt;
				if (o->blinkSec < 0.0f) o->blinkSec = 0.0f;
			}
			o->lastThr = o->netIn.throttle;
			o->lastBrk = o->netIn.brake;
			if (!racing || o->inactive) continue;
			o->netIn.racing = true;
			carsim_update(&o->sim, &o->netIn, carWorld(o, w), dt);
		}
		return;
	}
	if (racing) f->raceSec += dt;
	if (player) trackPlayer(f, route, player);
	// Collisions between race cars are collected through carsim's impulse hook.
	s_collField = f;
	s_collPlayer = player;
	carsim_add_impulse_hook(onCollImpulse);
	ageColl(f->playerColl, dt);
	for (int i = 0; i < f->count; i++) ageColl(f->car[i].coll, dt);
	trackTraffic(f, route);
	for (int i = 0; i < f->count; i++) {
		Opponent* o = &f->car[i];
		// Which race cars it has touched since last frame.
		const u32 hits = o->hitBy;
		o->hitBy = 0;
		if (!o->driving || !o->simReady) continue;
		const CarSimWorld* cw = carWorld(o, w);

		// Where the car is on the route and the racing line.
		float xy[2] = { o->sim.pos[0], o->sim.pos[1] };
		race_coord_update(route, &o->coord, xy);
		const float lineLat = trackLine(f, &o->coord, &o->lineDist, xy);
		o->lineLat = lineLat;
		linePose(f, &o->coord, o->lineDist, &o->sim, &o->alongV, &o->halfAlong,
			&o->halfAcross);
		// PORT: past a sprint's end the route stops, so the car pulls over and brakes
		// (pullOver) rather than run into whatever is beyond.
		const bool home = !race_route_loops(route) && o->lineDist >= race_route_length(route);
		o->sinceReset += dt;
		o->sinceUnstuck += dt;

		// A LAN racer's car runs on its owner's inputs, with no AI, and waits on the
		// grid like the others. main.c corrects it to the state its owner sends.
		if (o->remote) {
			if (o->blinkSec > 0.0f) {
				o->blinkSec -= dt;
				if (o->blinkSec < 0.0f) o->blinkSec = 0.0f;
			}
			o->lastThr = o->netIn.throttle;
			o->lastBrk = o->netIn.brake;
			if (!racing || o->inactive)
				continue;
			o->netIn.racing = true;
			carsim_update(&o->sim, &o->netIn, cw, dt);
			continue;
		}

		// Blinking after a reset runs out, but its last half second waits while the
		// car is still inside another.
		if (o->blinkSec > 0.0f && racing) {
			if (!(o->blinkSec <= BLINK_HOLD_SEC && overlapsAnother(f, o, player)))
				o->blinkSec -= dt;
			if (o->blinkSec < 0.0f) o->blinkSec = 0.0f;
		}

		// Getting unstuck: carry on, finish, or start. The driver's steering state is
		// cleared when it ends.
		float goal[2];
		// A finished car parks instead.
		if (o->finished && o->unstuck) {
			aidriver_clear_steering(&o->drv, &o->sim);
			o->unstuck = false;
		}
		if (o->unstuck) {
			o->unstuckSec += dt;
			unstuckGoal(f, route, o, goal);
			if (unstuckDone(o, goal) || unstuckFailed(f, o) ||
					o->unstuckSec > UNSTUCK_LIFETIME) {
				aidriver_clear_steering(&o->drv, &o->sim);
				o->unstuck = false;
				// PORT: drives on from wherever it backed out to.
				chooseHere(f, o, lineLat);
			}
		} else if (racing && !home && !o->finished && unstuckWanted(f, i, o)) {
			o->unstuck = true;
			o->unstuckSec = 0.0f;
			o->sinceUnstuck = 0.0f;    // JustCalledGetUnstuckAction
			unstuckGoal(f, route, o, goal);
		}

		// The drive target moves across toward the choice as the car runs down the
		// road, always kept on the road: left past an edge by a car alongside, it
		// would steer into the wall once the road bent back. Then the choice itself.
		float follow = 1e9f;
		if (racing && !o->unstuck && !home) forkStep(f, i, o);
		if (racing) {
			const float run = o->alongV > 0.0f ? o->alongV * dt : 0.0f;
			float lo, hi;
			o->curL = toward(o->curL, choiceL(f, o, o->lineDist), o->latRate * run);
			if (ownRoadSpan(f, o, o->lineDist, &lo, &hi))
				o->curL = keepOnRoad(o->curL, lo, hi);
			o->choiceSec += dt;
			o->avoidSec += dt;
			// What it does now, most important first: getting unstuck, parking, a
			// drag's own rules, accident recovery, reacting to a hit, driving. Only
			// driving may use nitrous (nosAction).
			o->nosAction = false;
			if (o->unstuck || home) {
				o->avoiding = false;
				o->accident = false;
			} else if (o->finished) {
				stopChoice(f, route, o, player);
				o->avoiding = false;
			} else if (f->lanes.lanes)
				follow = dragChoice(f, route, i, o, player);
			else if (opponent_accident_step(o, dt)) {
				// No speed until it is over. PORT: asked before a hit or
				// avoiding, as neither can interrupt it once it runs.
				o->avoiding = false;
				follow = 0.0f;
			} else if (gotHit(f, route, i, o, hits, player, &follow))
				o->avoiding = false;
			else {
				follow = driveChoice(f, route, i, o, player);
				o->nosAction = true;
			}
			// In a drag, the lane's offset here, which the cars round it plan on.
			o->goalL = choiceL(f, o, o->lineDist);
		}

		// The point to steer for.
		const bool fpWas = o->fpOn;
		fpStep(f, i, o);
		if (o->unstuck && o->fp) fp_drive_target_clear(o->fp);
		// PORT: just off FuturePoints, the port's drive target starts again from the
		// car, or it would swing across the road to where the target had got to.
		if (fpWas && !o->fpOn && !o->unstuck) {
			float lo, hi;
			o->curL = lineLat - forkShift(f, o, o->lineDist);
			if (ownRoadSpan(f, o, o->lineDist, &lo, &hi))
				o->curL = keepOnRoad(o->curL, lo, hi);
		}
		float pt[2];
		float planLat = lineOffset(f, o, o->lineDist);
		bool fpAimed = false;
		float fpLat = 0.0f;
		if (o->unstuck) {
			// Backing out: the goal alone.
			pt[0] = goal[0];
			pt[1] = goal[1];
		} else if (home && pullOver(f, route, o, aidriver_lookahead(&o->drv, &o->sim, o->sim.speed),
				pt, &planLat)) {
		} else {
			// The first that works: FuturePoints, retailAim, then the racing line.
			float ahead = aidriver_lookahead(&o->drv, &o->sim, o->sim.speed);
			const float shortBy = shortOfStart(f, route, o);
			ahead = ahead > shortBy ? ahead - shortBy : 0.0f;
			if (fpAim(f, o, ahead, pt, &fpLat)) {
				fpAimed = true;
			} else if (retailAim(f, route, o, ahead, pt)) {
			} else if (ahead = chordAhead(f, route, o, ahead),
					!drivePoint(f, route, o, lineAhead(f, o, ahead), pt)) {
				// Past a sprint's end or a gap in the splines: straight on.
				pt[0] = o->sim.pos[0] + o->sim.rot[0][0] * ahead;
				pt[1] = o->sim.pos[1] + o->sim.rot[0][1] * ahead;
			}
		}
		o->drv.steerTo[0] = pt[0];
		o->drv.steerTo[1] = pt[1];

		// How far (m) the car is off its own line, positive to the right.
		o->drv.lateral_m = fpAimed ? fpLat : lineLat - planLat;
		o->drv.retailTarget = fpAimed;

		// Every so often the driver picks a new spot up or down the road to read its
		// speed limit from, within its skill's own range. That is why a weak AI corners
		// badly: it brakes late for one bend and crawls through the next
		// (SetDesiredSpeedAsRacer, 0x8000B7D0).
		if (racing) {
			o->lookaheadSec += dt;
			if (o->lookaheadSec > difficulty_get()->lookaheadSwitchSec) {
				o->lookaheadSec = 0.0f;
				float half = difficulty_field(o->skill, DIFF_LOOKAHEAD_JITTER);
				o->lookahead = difficulty_random(&o->rng, half + half) - half;
			}
		}

		// The speed limit at that spot. Street X reads it at the car (0x8000B8E8).
		const float ahead = f->shortTrack ? 0.0f : o->lookahead;
		float at = lineAhead(f, o, ahead);
		if (at < 0.0f) at = 0.0f;
		float limit = o->prof ? aispeed_at(o->prof, at) : o->topSpeed;
		// FuturePoints' own speed there, if lower. PORT: the profile still caps it, as
		// route points mostly allow 100 m/s and only corner signs lower that.
		const float fpPos[2] = { o->sim.pos[0], o->sim.pos[1] };
		const bool fpSpeed = kFpSpeed && o->fpOn;
		if (fpSpeed) {
			const float v = fp_speed_ahead(o->fp, fpPos, ahead);
			if (v > 0.0f && v < limit) limit = v;
		}
		// PORT: the cap for the walk's own bends (kFpBend).
		if (kFpBend && o->fpOn && o->fpCtx) {
			const FpCtx* bc = (const FpCtx*)o->fpCtx;
			if (bc->bendLimit > 0.0f && f->raceSec - bc->bendAt < 0.25f && bc->bendLimit < limit)
				limit = bc->bendLimit;
		}
		// PORT: when it reads behind the car, no more than the limit where it is. The
		// port plans corners on what the tyres really hold, with no grip to spare for a
		// late brake, so cars would run wide. Retail plans on more grip than that.
		if (o->prof && ahead < 0.0f) {
			float here = aispeed_at(o->prof, o->lineDist > 0.0f ? o->lineDist : 0.0f);
			if (fpSpeed) {
				const float v = fp_speed_ahead(o->fp, fpPos, 0.0f);
				if (v > 0.0f && v < here) here = v;
			}
			if (limit > here) limit = here;
		}
		limit = forkLimit(f, o, o->prof, limit);
		// The catch-up boost, on the speed wanted and on the car's physics.
		updateBoost(f, i, dt);
		float want = limit * o->skillScale * o->boost;
		if (want > o->topSpeed) want = o->topSpeed;
		if (want > follow) want = follow;
		if (o->unstuck) want = UNSTUCK_DESIRED;
		if (home || o->finished) want = 0.0f;   // parking
		o->desired = want;
		o->drv.desired = want;
		o->drv.racing = racing;

		// Which mover it is on: the PhysicsMover once finished or while its timer runs,
		// then the race's default, once all four wheels are down (0x80028198).
		if (racing) {
			if (o->finished || home) {
				setMover(f, o, false);
			} else if (o->physSec > 0.0f) {
				o->physSec -= dt;
				if (o->physSec > 0.0f)
					setMover(f, o, false);
				else if (o->sim.wheelsDown < CARPHYS_WHEELS)
					o->physSec = PHYS_REARM_SEC;
				else {
					o->physSec = 0.0f;
					setMover(f, o, !f->physicsMover);
				}
			}
		}

		CarSimInput in;
		// The driver turns the point and the speed into inputs.
		if (f->drift) {
			// A drift has its own driver, which steers by two points up the line.
			// Backing out or parking, both are the one point.
			float p1[2], p2[2];
			bool have = true;
			if (o->unstuck || home) {
				p1[0] = p2[0] = pt[0];
				p1[1] = p2[1] = pt[1];
			} else {
				float d1, d2;
				aidrift_ahead(&o->sim, o->drv.lateral_m, &d1, &d2);
				have = drivePoint(f, route, o, lineAhead(f, o, d1), p1) &&
					drivePoint(f, route, o, lineAhead(f, o, d2), p2);
			}
			aidrift_set_desired(&o->drift, want);
			o->drift.mode = racing ? 0 : 1;   // SetStartLineState
			aidrift_drive(&o->drift, &o->sim, dt, have ? p1 : NULL, have ? p2 : NULL,
				!o->sim.mellow, &in);
			o->drv.steerU16 = o->drift.steerU16;
		} else {
			aidriver_drive(&o->drv, &o->sim, dt, &in);
			// Nitrous, before the car moves. Drift cars have none.
			if (racing) updateNitrous(f, route, i, dt);
		}
		o->lastThr = in.throttle;
		o->lastBrk = in.brake;
		float deg = (float)in.steerAngleU16 * (360.0f / 65536.0f);
		{
			// Counts steering swings from side to side, for the telemetry.
			const float was = o->lastSteerDeg;
			o->lastSteerDeg = deg > 180.0f ? deg - 360.0f : deg;
			if ((was > STEER_FLIP_DEG && o->lastSteerDeg < -STEER_FLIP_DEG) ||
					(was < -STEER_FLIP_DEG && o->lastSteerDeg > STEER_FLIP_DEG)) {
				if (o->steerFlips < 0xFFFF) o->steerFlips++;
				if (o->sim.mellow) o->flipMellow = true;
			}
		}
		// Until GO: in a drag, or once the countdown runs, the cars rev in neutral on
		// the brakes (DoStartLineThrottlePlay, 0x80021B04) and are put back on their
		// spot, as they would creep otherwise. Before that they are not stepped at all.
		if (!racing && (f->drag || f->countdown)) {
			in.throttle = 1.0f;
			in.brake = 1.0f;
			in.handbrake = false;
			in.gear = 1;
			// So that the engine sound hears the revs.
			o->lastThr = in.throttle;
			o->lastBrk = in.brake;
			carsim_update(&o->sim, &in, cw, dt);
			carsim_hold_xy(&o->sim, xy);
			continue;
		}
		if (!racing)
			continue;
		// Drive the car, noting its acceleration along the nose for opponent_avoid_pace.
		updateNosFill(f, route, o);
		const float was[3] = { o->sim.vel[0], o->sim.vel[1], o->sim.vel[2] };
		carsim_update(&o->sim, &in, cw, dt);
		if (dt > 0.0f) {
			float a = 0.0f;
			for (int k = 0; k < 3; k++) a += (o->sim.vel[k] - was[k]) * o->sim.rot[0][k];
			o->fwdAccel = a / dt;
		}

		// Note the road's height for a reset without a line: all four wheels down, near
		// the route.
		bool level = true;
		for (int k = 0; k < CARPHYS_WHEELS; k++)
			if (!o->sim.wheel[k].onGround) level = false;
		const float dx = xy[0] - o->coord.onPath[0], dy = xy[1] - o->coord.onPath[1];
		if (level && fabsf(dx * o->coord.dir[1] - dy * o->coord.dir[0]) <= ROAD_Z_LATERAL) {
			o->roadZ = o->sim.pos[2];
			o->roadDist = o->coord.dist;
		}

		// Very stuck: a full set of progress samples averaging almost nothing, with the
		// player not close by, resets the car. PORT: measured as ground made along the
		// line, see opponent.h.
		bool reset = o->sim.resetRequest || o->accidentReset;
		if (o->accidentReset && f->log) {
			char b[128];
			snprintf(b, sizeof(b), "opponent %d (%s): AccidentRecovery -- PleaseResetMeLater", i,
				o->name);
			f->log(b);
		}
		o->accidentReset = false;
		o->progressSec += dt;
		if (o->progressSec >= STUCK_SAMPLE_SEC) {
			const float gain = wrapGap(route, o->lineDist - o->progressAt);
			o->progressAt = o->lineDist;
			const float v = gain / o->progressSec;
			o->progressSec = 0.0f;
			o->progress[o->progressIdx] = v;
			o->progressIdx = (o->progressIdx + 1) % OPPONENT_PROGRESS_N;
			if (o->progressN < OPPONENT_PROGRESS_N) o->progressN++;
			float sum = 0.0f;
			for (int k = 0; k < o->progressN; k++) sum += o->progress[k];
			float near = 1e9f;
			if (player) {
				float px = player->pos[0] - o->sim.pos[0];
				float py = player->pos[1] - o->sim.pos[1];
				float pz = player->pos[2] - o->sim.pos[2];
				near = sqrtf(px * px + py * py + pz * pz);
			}
			// Not a finished car, which is parked and standing still on purpose.
			if (!home && !o->finished && !opponent_blinking(o) &&
					o->progressN == OPPONENT_PROGRESS_N &&
					sum / (float)o->progressN < STUCK_AVG_SPEED &&
					near >= STUCK_PLAYER_DIST)
				reset = true;
		}
		// Reset it, or lift it past a step in the route.
		AiLineCrossing face;
		if (reset)
			resetToRoute(f, route, o, cw);
		else if (!home && ailine_face_ahead(f->line, o->lineDist, HOP_REACH, &face))
			hopFace(f, route, o, cw, &face);
	}
}

// Race distance (m) of opponent `i`, 0 when it is not driving.
float opponent_distance(const OpponentField* f, int i) {
	if (!f || i < 0 || i >= f->count || !f->car[i].driving) return 0.0f;
	return f->car[i].coord.dist;
}

// Frees everything the field owns and clears it.
void opponent_free(OpponentField* f) {
	if (!f) return;
	if (s_collField == f) {
		carsim_remove_impulse_hook(onCollImpulse);
		s_collField = NULL;
		s_collPlayer = NULL;
	}
	for (int k = 0; k < OPPONENT_MAX; k++) {
		aispeed_free(f->prof[k]);
		f->prof[k] = NULL;
	}
	trackroute_lanes_free((TrackLanes*)f->lanes.lanes);
	f->lanes.lanes = NULL;
	trackroute_forks_free(f->forks);
	f->forks = NULL;
	ailine_free(f->line);
	f->line = NULL;
	free(f->dtDist);
	f->dtDist = NULL;
	f->dtCount = 0;
	f->dtTried = false;
	trackroute_close(f->routes);
	f->routes = NULL;
	free(f->fpHops);
	f->fpHops = NULL;
	free(f->fpOnRace);
	f->fpOnRace = NULL;
	for (int i = 0; i < OPPONENT_MAX; i++) {
		fp_free(f->car[i].fp);
		f->car[i].fp = NULL;
		free(f->car[i].fpCtx);
		f->car[i].fpCtx = NULL;
	}
	for (int i = 0; i < f->count; i++) {
		if (f->car[i].ownsModel)
			model3d_free(f->car[i].model);
		f->car[i].model = NULL;
		f->car[i].ownsModel = false;
	}
	memset(f, 0, sizeof(*f));
}
