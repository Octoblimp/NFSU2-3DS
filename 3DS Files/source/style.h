#pragma once
#include <3ds.h>
#include <stdbool.h>
#include "carsim.h"
#include "langbin.h"
#include "trackpath.h"

// Style points: what a player's driving earns (power slides, air, 360s, clean laps...),
// and what they buy, which is nitrous (retail Speed.elf 0x8018D960..0x80191398).
//
// Each kind of trick is a "moment". Detectors trigger them, a moment builds up points and
// is banked when it finishes, and the newly banked points go into the nitrous bottle.
//
// The tuning is the game's own: StyleMomentsInfo, chunk 0x34A07 of GLOBAL/GLOBALB.BUN, one
// record per moment. A record also says which kinds of race the moment runs in.
//
// The HUD shows the moments that are up each frame (style_take_up). They are logged too,
// under "style:".

// eStyleMomentType, also the record's index.
enum {
	STYLE_DRIFT = 0,
	STYLE_CHAINED_DRIFT,
	STYLE_BONUS_ZONE,
	STYLE_WALL_IMPACT,
	STYLE_SPRAYSHOW = 15,
	STYLE_TRAFFIC_HIT,
	STYLE_LEADLAP,
	STYLE_CLEANSECTION,
	STYLE_CLEANLAP,
	STYLE_SHORTCUT,
	STYLE_NEARMISS,
	STYLE_360,
	STYLE_BESTLAP,
	STYLE_HEADSTART,
	STYLE_JTURN,
	STYLE_BURNOUT,
	STYLE_LEAPFROG,
	STYLE_GAINED_5TH,
	STYLE_GAINED_4TH,
	STYLE_GAINED_3RD,
	STYLE_GAINED_2ND,
	STYLE_GAINED_1ST,
	STYLE_HYDRAULIC_BOUNCE,
	STYLE_POWERSLIDE,
	STYLE_HANGTIME,
	STYLE_DRAFTING,
	STYLE_REVERSE,
	STYLE_HYDRAULIC_EXTEND,
	STYLE_TYPE_COUNT
};

// Reads the records out of GLOBALB.BUN. `lang` (may be NULL) gives them their names. False
// when the chunk is missing, and then nothing earns points.
bool style_load(const char* bunPath, const LangTable* lang);

// The kinds of race, as the bits of a record's mask. Retail has one more, 0x20, which the
// port can't tell.
enum {
	STYLE_KIND_CIRCUIT = 0x01,   // and free roam
	STYLE_KIND_DRAG    = 0x02,
	STYLE_KIND_DRIFT   = 0x04,
	STYLE_KIND_SPRINT  = 0x08,   // a point-to-point track
	STYLE_KIND_STREETX = 0x10,
	STYLE_KIND_URL     = 0x40,
};

// Starts a race, or free roam: a fresh score for `player`, with the moments that race kind
// `kind` (STYLE_KIND_*) runs. Listens to the car's collisions until style_end().
void style_begin(const CarSim* player, u8 kind);
void style_end(void);

// What one frame's update needs to know of the race and the car. +0x offsets are the retail
// fields each stands for.
typedef struct {
	float dt;                  // WorldTimer's frame time
	int   stage;               // *pCurrentRace; 4 is racing, and free roam runs at 4
	bool  finished;            // RacingCar::IsFinishedRacing
	int   gameMode;            // TheRaceParameters +0x14, 0 in free roam
	int   totalCars;           // the player and the field
	float raceSec;             // Race +0x14, seconds; below 0 in free roam
	int   position;            // RacingCar +0x0A, 1 = leading; 0 none
	// A drift race, and the car's place on its points leaderboard (0 off it), which the
	// lead-lap test reads in place of `position`.
	bool  drift;
	int   boardPos;
	bool  newLap, newProgress; // RacingCar +0x0D / +0x0E
	s32   lastLap, bestLap;    // the lap just ended and the best, in ticks
	bool  blinking;            // the player's car is blinking (just been reset)
	// The other racers, for the near misses.
	const CarSim* const* others;
	const bool* othersBlinking;
	int   otherCount;
	// PORT: the traffic, for the near misses and to tell a traffic hit.
	const CarSim* const* traffic;
	int   trafficCount;
	const CarSimWorld* world;  // for the ground height under the car
	const TrackPaths* paths;   // the SHORTCUT zones
} StyleFrame;

// One frame: runs the detectors and the moments, then tops up the nitrous. Call it after
// the car has moved and the race has been updated.
void style_update(CarSim* player, const StyleFrame* f);

// Call when the player opens the nitrous. Doing it off the throttle, or almost stopped,
// earns SPRAYSHOW (retail RacingJoyHandler, 0x8021B038).
void style_nitrous_pressed(const CarSim* player, float throttle);

// The player's banked total (retail GetRaceStylePoints).
float style_points(void);

// eStyleMomentState, a moment's life: ACTIVATING while it builds up, ACTIVE once it counts,
// then DONE (banked) or ABORTED (lost) for a frame, and back to INACTIVE.
enum {
	STYLE_STATE_ACTIVE = 0,
	STYLE_STATE_ACTIVATING = 1,
	STYLE_STATE_INACTIVE = 2,
	STYLE_STATE_DONE = 3,
	STYLE_STATE_ABORTED = 4,
};

// One moment that is up this frame, for the HUD: ACTIVE, DONE or ABORTED. +0x offsets are
// StyleMoment's, unless said otherwise.
typedef struct {
	int   type;        // StyleMoment +0x0C, eStyleMomentType
	int   state;       // +0x14
	float mult;        // +0x1C
	float points;      // +0x24
	u32   nameHash;    // the record's +0x00, its English.bin key
	const char* name;  // that string (style_load's lookup)
	bool  continuous;  // the record's +0x06
} StyleUp;

// Copies the last style_update()'s moments into `out`, at most `cap`, and empties the
// list. The HUD takes them once a frame. Returns how many.
int style_take_up(StyleUp* out, int cap);

// ---- The AI racers' own scores ----------------------------------------------
// In a drift every AI racer scores its own drift too. style_ai_add() gives `car` a slot
// (1..7) for the current race kind and listens to its collisions; -1 when there is no room
// or no style_begin(). Slots last until style_end(). style_ai_update() steps one, once a
// frame and before its DriftManager. style_select() picks the slot (0 the player) that the
// calls below read and drive, and returns the one picked before.
int  style_ai_add(const CarSim* car);
void style_ai_update(int slot, float dt);
int  style_select(int slot);

// ---- For DriftManager (drift.c), on the selected slot -----------------------
// Run it after style_update(); the times are that frame's.

// One moment's fields. style_moment() is false when the race kind doesn't run it.
typedef struct {
	int   state;     // StyleMoment +0x14, STYLE_STATE_*
	float mult;      // +0x1C
	float points;    // +0x24, what the one running has built up
	float banked;    // +0x2C, every finished one's points, whole
	float maxDur;    // +0x40, the longest, in seconds
	float maxPts;    // +0x44, the most points
} StyleMomentView;
bool style_moment(int type, StyleMomentView* out);

// Trigger a moment, set its multiplier, abort it, or put its multiplier back to 1.
// style_force_finish_all() banks every ACTIVE moment and drops every ACTIVATING one
// (retail ForceFinishAll, 0x8018E914).
void style_moment_trigger(int type, float intensity, float value);
void style_moment_set_mult(int type, float mult);
void style_moment_abort(int type);
void style_moment_clear_mult(int type);
void style_force_finish_all(void);

// A record's name hash (its language file key), and its +0x08 value. That is a hold time,
// but the King drift levels (records 8..14) keep their points there.
u32   style_record_name(int type);
// The name of the record keyed `hash`, for the HUD's King drift line. NULL when there is
// none.
const char* style_name_for_hash(u32 hash);
float style_record_value(int type);

// The last collision: seconds since it (99999.9 with none), its impulse, its type (0 two
// cars, 3 anything else, -1 none) and whether it was with traffic. style_dirty_clean_run()
// spoils the clean section and lap.
float style_time_since_collision(void);
float style_last_impulse(void);
int   style_last_collision_type(void);
bool  style_traffic_hit(void);
void  style_dirty_clean_run(void);
