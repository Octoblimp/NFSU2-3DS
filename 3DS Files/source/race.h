#pragma once
#include <3ds.h>
#include <stdbool.h>

#include "trackpath.h" // the TrackPathZones the wrong-way test asks about

// The race layer: the route a race runs on, where a car is along it, and the lap, split,
// standings and finish rules on top. Also the wrong-way test and the start grid.
//
// This is a port of Speed.elf function for function, with the engine's own constants. The
// functions, with their GameCube addresses:
//
//   TrackPathManager  BuildConnectionTree        0x80200C74
//                     BuildPathConnectionsRecursive 0x80200878
//                     CreateSplines / CreateSpline 0x802013C4 / 0x80200358
//                     AssignDistances            0x8020068C
//                     FindClosestPoint           0x80201FC4
//                     FindClosestAdjacentPoint   0x80202728
//                     UpdatePosition             0x8020281C
//                     CompareDistances / ComparePercentDistances
//   QuickSpline       Overhauser basis (InitBasisMatricies 0x801923C0),
//                     endpoint type 2, CalibrateLength 0x80193418,
//                     FindClosestParam 0x80192FB4
//   Race              __4Race 0x80228928, FigureOutBoundaries 0x80228EFC,
//                     AddBoundaryPosition 0x80228D6C, GetLapNumberExact
//                     0x802292AC, SetRaceStage 0x802294AC,
//                     GetCountdownNumberToDisplay 0x80229620, Update 0x8022A70C
//   RacingCar         Init 0x80226F1C, FakeStartlineCrossing 0x80227580,
//                     CheckBoundaryCrossing 0x80227600, UpdateLapCounts
//                     0x80227FCC
//   RaceStarter       CalculateRacerPositions 0x8021BB94 (the grid)
//
// Files
// -----
// TRACKS/ROUTESL4RA/Paths<track>.bin and TrackPosMarkersAll.bin, copied as they are from
// the PC install. A Paths file is one 0x80034147 container; these of its chunks are read
// (all little-endian on PC):
// its chunks (all little-endian on PC):
//
//   0x34148  points, 0x18 bytes: +0 x,y; +8 u16 path; +0xA u8 near and +0xB
//            u8 far thresholds (0xFF = none); +0xC s16[3] neighbour points;
//            +0x14 float distance (runtime)
//   0x34149  paths, 0xDC bytes: +0 name; +0x1C/+0x1E/+0x20 s16 first point,
//            end point (exclusive), count; +0x22/+0x23 connections per side,
//            {u16 path, u8 side} at +0x24 + side*0x20 + i*8; +0x64 float
//            length; +0x88/+0x90 endpoints; +0x98/+0xA0 box; +0xAC/+0xAD
//            allow/deny track counts over the u16 list at +0xAE; +0xBC s16
//            zone count over the u16 0x3414D indices at +0xBE
//   0x3414C  route groups, 0x110 bytes, one per track: +0 u16 track; +2 s8
//            waypoints; +3 loop; +4 build branches; +5 u8; bVector2 waypoints
//            from +8
//   0x3414A  track path zones, decoded by trackpath.h
//   0x3414D  0x24-byte records, a gate across the road: +0x00 two bVector2
//            ends; +0x10 the "blocked" byte BuildPathConnectionsRecursive
//            (0x80200878) refuses to route through; +0x11 how many of the
//            four u32 ids at +0x14 are used; +0x12 a flag, 1 in all but 45 of
//            the 1788. The ids are bStringHash of barrier names --
//            BARRIERS_<track>, PLAYER_BARRIERS_<track>, BARRIERS_CAREER<n>.
//            The shipped +0x10 is 0 everywhere; TrackPathManager::
//            EnableBarriers (0x8020029C) sets it at load for the race's two
//            names, so the route keeps off the roads the race closes
//
// The markers file is one 0x34146 chunk of 0x30-byte records from offset 0x10
// (LoaderTrackPositionMarkers 0x801F3C00): +8 u32 name hash, +0xC slot, +0x10
// xyz, +0x20 u16 angle (0 = +X, counter-clockwise), +0x24 track.

typedef struct RaceRoute RaceRoute;

// Where one car or point is along the route (TrackPathCoordinate).
typedef struct {
	float last[2];   // +0x08 the position it was last updated with
	float onPath[2]; // +0x10 the nearest point on the route spline
	int   point;     // +0x18 the TrackPathPoint it is tracking, -1 for none
	float param;     // +0x1C that path's spline parameter
	float fraction;  // +0x20 dist / route length
	float dist;      // +0x24 metres along the route
	float dir[2];    // +0x28 the route's forward direction there, unit
	float threshold; // +0x38 the |dx|+|dy| an update has to move first
} RaceCoord;

// Opens Paths<track>.bin and builds `trackId`'s route, reversed when asked.
// NULL when the file is absent or has no group for the track, or when the
// connection tree cannot be built -- the caller reports it and stays in free
// roam. `log` may be NULL.
RaceRoute* race_route_open(const char* path, int trackId, bool reverse,
	void (*log)(const char* msg));
void  race_route_close(RaceRoute* r);
float race_route_length(const RaceRoute* r);
bool  race_route_loops(const RaceRoute* r);
// How far (m) a TrackRoute may be from the path and still count
// (GetRelevantDistance, 0x801F5870; the route group's byte +5).
float race_route_relevant(const RaceRoute* r);
// The gates across roads this race closes, each {x0, y0, x1, y1}. Returns the count.
int   race_route_closed_gates(const RaceRoute* r, const float (**out)[4]);
// The box round every path in the file, not only the route's.
bool  race_route_paths_box(const RaceRoute* r, float mn[2], float mx[2]);
int   race_route_path_count(const RaceRoute* r);
// Paths on the main route, and how many branches leave and rejoin it.
int   race_route_branch_count(const RaceRoute* r);

// Starts a coordinate afresh at `pos`.
void race_coord_init(const RaceRoute* r, RaceCoord* c, const float pos[2]);
// Moves a coordinate on to `pos`. Cheap when the car stays near where it was: only the path
// it is on and that path's neighbours are looked at.
void race_coord_update(const RaceRoute* r, RaceCoord* c, const float pos[2]);
// a - b in metres; on a loop, the shorter way round (CompareDistances, 0x8020309C).
float race_route_compare(const RaceRoute* r, float a, float b);
// The same for two route percentages.
float race_route_compare_percent(const RaceRoute* r, float a, float b);

// The route's own line `dist` metres along, pushed `lateral` metres to the right of travel,
// with the forward direction there. This is what an AI driver steers at. `dist` wraps on a
// loop. False when there is no path for that distance. Either output may be NULL.
// (TrackPathManager::GetPosition, 0x80202F94)
bool race_route_sample(const RaceRoute* r, float dist, float lateral,
	float outPos[2], float outDir[2]);

// ---------------------------------------------------------------------------
// Going off course: the wrong-way cue and the zones that reset a car.
//
// The cue only shows the "wrong way" image. It doesn't put the car back or stop the clock,
// as in retail. It compares the car's heading with the route's direction where the car is,
// over a 110-degree cone. It runs every frame, in free roam too, and each frame's answer is
// passed to the next, so the cue does not flicker (Player::UpdateGameState, 0x8021845C).
//
// Zones (trackpath.h, chunk 0x3414A) can turn the cue off, give another direction, or
// reset the car. Bayview has only one of them, a RESET_TO_POINT.

// The first zone at `pos` of type NO_WRONG_WAY, WRONG_WAY, RESET or RESET_TO_POINT, in that
// order, or NULL (FindWrongWayOrResetZone, 0x802022C4).
const TrackPathZone* race_find_wrong_way_zone(const TrackPaths* tp,
	const float pos[2]);

// What the wrong-way test needs to know of the car, at retail's Car offsets.
typedef struct {
	float pos[3];     // +0x58
	float vel[2];     // +0x68
	u16   heading;    // +0x41C, a bAngle: 65536 to the turn, 0 = +X, CCW
	float speed;      // +0x43C, m/s
	int   wheelsDown; // +0x434
	bool  topology;   // +0x5BC != 0, there is ground data under the car
} RaceCarPose;

// The reset a zone asks for (Car::MaybeResetToTrackPathZone, 0x8022120C).
typedef enum {
	RACE_RESET_NONE = 0,
	RACE_RESET_LATER,     // PleaseResetMeLater: upright where it lies
	RACE_RESET_TO_POINT,  // ResetToPosition at the zone, 8 m/s
} RaceResetKind;

// Speed in m/s after a reset to a point: the car is left rolling, not stopped.
#define RACE_RESET_SPEED 8.0f

typedef struct {
// Side results of the wrong-way test, for the caller to act on.
	bool inZone;            // Player +0x108, set by a WRONG_WAY zone
	RaceResetKind reset;
	float resetPos[2];      // RESET_TO_POINT only
	u16   resetAngle;
} RaceWrongWay;

// Whether the player is going the wrong way (Player::DetectWrongWay, 0x802190E4). `already`
// is the last frame's answer; it makes the test easier to pass, so that the cue does not
// flicker at the edge. `tp` may be NULL for no zones; the angle test still runs.
//
// `out` is always filled and must not be NULL. If it asks for a reset, the caller applies
// it to the car.
bool race_detect_wrong_way(const RaceRoute* r, const TrackPaths* tp,
	const RaceCoord* c, const RaceCarPose* car, bool already,
	RaceWrongWay* out);

// The angle of (x, y) as a bAngle: 65536 to the turn, 0 = +X (bATan, 0x8005961C).
u16 race_bangle(float x, float y);

// Every record of TrackPosMarkersAll.bin: named points such as grid slots and start lines.
typedef struct RaceMarkers RaceMarkers;
typedef struct {
	u32 nameHash;  // +0x08 bStringHash of e.g. "ForwardStartingPosition"
	s32 slot;      // +0x0C
	float pos[3];  // +0x10
	u16 angle;     // +0x20, 65536 to the turn, 0 = +X, counter-clockwise
	s32 track;     // +0x24
} RaceMarker;

RaceMarkers* race_markers_open(const char* path, void (*log)(const char* msg));
void race_markers_close(RaceMarkers* m);
// Counts, or gets the index-th of, the markers with that name on `track` (0 for any track),
// in file order.
int race_markers_count(const RaceMarkers* m, int track, u32 nameHash);
const RaceMarker* race_markers_get(const RaceMarkers* m, int track, u32 nameHash,
	int index);
// Name hash used throughout the game's data: h = h*33 + c from 0xFFFFFFFF
// (bStringHash, 0x8005DBE0).
u32 race_string_hash(const char* s);

// Stages of a race, with retail's eRaceStage values. race_set_stage(COUNTDOWN) starts the
// countdown; race_update moves on to RACING at GO.
enum {
	RACE_STAGE_NONE = 0,
	// While the race-start scene plays, until its StartCountdown marker.
	RACE_STAGE_PRE = 2,
	RACE_STAGE_COUNTDOWN = 3,
	RACE_STAGE_RACING = 4,
};

// Game mode of an outrun, a race with no route.
#define RACE_MODE_OUTRUN 7

// How the race is set up (TheRaceParameters).
typedef struct {
	int track;         // +0x00
	bool reverse;      // +0x04
	int gameMode;      // +0x14, 1 = race, 7 an outrun (RACE_MODE_OUTRUN)
	bool pointToPoint; // +0x18, TrackInfo +0x85
	int laps;          // +0x20
	int finishSlot;    // +0x3C, the ForwardFinishLine marker slot
	bool drift;        // +0x44, a drift race
	// +0x48, the Hurry! timer's length in seconds. Retail's default for every race is
	// RACE_HURRY_SEC (0x8033A980).
	float hurryLimit;
} RaceParams;
#define RACE_HURRY_SEC 30.0f

#define RACE_MAX_BOUNDARIES 5
// The world timer's reading when a race is set up, in seconds (see race_init).
#define RACE_CLOCK_START 10.0f
#define RACE_MAX_LAPS 21
// Size of the drift places table, indexed by lap from 1: ten laps, as in retail's
// FinishedRaceStatsEntry +0x1EC.
#define RACE_DRIFT_LAP_POS 11

// AI cars in a race at most. Retail's grid is six, counting the player.
#define RACE_MAX_AI 5

// One car's progress round the route: laps, splits and finish. The player and every AI car
// have one. Times are in world timer ticks, 4000 a second.
typedef struct {
	s16  progress;        // +0x04 lap*5 + boundary
	s16  maxProgress;     // +0x06, the most it has been; the standings go by this
	s8   lap;             // +0x08, -1 before the start line
	s8   maxLap;          // +0x09, laps completed
	u8   finishRank;      // +0x0C, its place once finished
	bool newLap;          // +0x0D, a lap was completed this frame
	bool newProgress;     // +0x0E, a new boundary was passed this frame
	s16  finishReason;    // +0x10, 0 while racing
	float lapExact;       // +0x14, laps with the fraction of the current one
	float prevPct;        // +0x1C, route percent last frame
	// Per boundary (split and finish lines):
	s32  crossTime[RACE_MAX_BOUNDARIES];  // +0x30, when it was last crossed
	s32  split[RACE_MAX_BOUNDARIES];      // +0x44, time to it from crossTime[0]
	s32  prevSplit[RACE_MAX_BOUNDARIES];  // +0x58, the split before
	s32  bestSplit[RACE_MAX_BOUNDARIES];  // +0x6C
	s32  prevBest[RACE_MAX_BOUNDARIES];   // +0x80, the best before
	// Per lap, from 1:
	s32  lapTime[RACE_MAX_LAPS];          // +0x94
	s32  lapTotal[RACE_MAX_LAPS];         // +0xE8, race time at the lap's end
	s32  raceTime;        // +0x198
	bool extrapolated;    // +0x19C, raceTime is an estimate
	// Stats for the post-race screen, in metres and m/s (RacingCarStats). `odometer` is the
	// distance driven, which the average is taken from.
	float topSpeed;       // +0x1A0
	float avgSpeed;       // +0x1A4
	float odometer;
	// Upshifts, and how many of them were well timed (race_car_shifts()).
	int shifts;           // +0x1B8
	int perfectShifts;    // +0x1BC
	bool finished;
	RaceCoord coord;      // the Car's own TrackPathCoordinate (+0x8C8)
} RacingCar;

// One car's record once the race is over, for the post-race stats screen
// (FinishedRaceStatsEntry, 0x224 bytes, at retail's offsets).
typedef struct {
	int position;         // +0x00, the place it finished in
	int car;              // +0x04, the race_car() index, 0 the player
	int finishReason;     // +0x08
	s32 raceTime;         // +0x0C, 0 for reason 3
	s32 bestLap;          // +0x10
	s32 lapTime[RACE_MAX_LAPS];  // +0x1C, by lap number from 1
	s32 lapTotal[RACE_MAX_LAPS]; // +0x70, the same, summed
	int maxLap;           // +0xC4
	int lapPos[RACE_MAX_LAPS];   // +0xC8, the place it held at the end of each lap
	int lapsLed;          // +0xF4, how many of those were first
	float topSpeed;       // +0x10C, m/s
	float avgSpeed;       // +0x110, m/s
	int shifts;           // +0x124
	int perfectShifts;    // +0x128
	// A drift race's figures. In a drift, lapsLed counts driftLapPos firsts.
	int bestLapScore;     // +0x140, the most points in one lap
	int driftLap[RACE_MAX_LAPS];   // +0x144, each lap's points, rounded
	int driftTotal[RACE_MAX_LAPS]; // +0x198, those summed; Results sorts by the last
	int driftLapPos[RACE_DRIFT_LAP_POS]; // +0x1E8, the place by total after each lap
	int bestDrift;        // +0x214, the most points in one drift
	float longestDrift;   // +0x218, s
	float driftScore;     // +0x21C, the banked points
} RaceStatsEntry;

// One car's drift figures, taken by race_finished_stats() from drift_car_stats(). `has` is
// false for a car whose drift is not scored.
typedef struct {
	float lapScore[RACE_MAX_LAPS];
	float banked;    // the score
	float maxPts;    // the most points in one drift
	float maxDur;    // the longest drift, s
	int boardPos;    // place on the drift leaderboard, 0 when not on it
	bool has;
} RaceDriftCar;

// A race in progress. Offsets are retail's Race; times are world timer ticks.
typedef struct {
	RaceParams params;
	RaceRoute* route;     // owned
	int stage;            // +0x00, RACE_STAGE_*
	s32 startTime;        // +0x04, GO; 0 until then
	s32 countdownTime;    // +0x08, when the countdown began, 0 when it isn't running
	float countdownStep;  // +0x0C, seconds each number shows
	s32 timerBase;        // +0x10, the race clock's zero
	s32 raceTime;         // +0x14, the race clock
	s32 bestLap;          // +0x18, the player's
	// A drift's Hurry! timer: it starts when an AI car finishes first, and every car still
	// racing when it runs out is finished. Both 0 until then.
	s32 hurryStart;       // +0x1C
	float hurrySec;       // +0x20, its length
	int laps;             // +0xBE8
	s16 numBoundaries;    // +0xBF4
	s8  startIdx;         // +0xBF6, index of the start line in boundary[]
	s8  finishIdx;        // +0xBF7, and of the finish line; the same on a circuit
	float boundary[RACE_MAX_BOUNDARIES]; // +0xBF8, route percent
	float startLine[3];   // +0xC0C
	float finishLine[3];  // +0xC1C
	s32 now;              // the world timer
	float nowSec;         // the same in seconds, unrounded, so ticks do not drift
	int nextRank;         // the place the next car to finish gets
	// The player's car, then the AI cars, index-matched to OpponentField.car[].
	RacingCar car;
	RacingCar ai[RACE_MAX_AI];
	int aiCount;
} Race;

// Sets up a race with the player's car at `carPos`; the race takes over `route`. False when
// there is no route, except for an outrun.
bool race_init(Race* race, const RaceParams* p, RaceRoute* route,
	const RaceMarkers* markers, const float carPos[2]);
void race_free(Race* race);
// Moves the race to a RACE_STAGE_*, starting the countdown or the clock when needed.
void race_set_stage(Race* race, int stage);
// One frame: the clock, the countdown, and the player's laps and finish. `pos` and `speed`
// (m/s) are the player's car's.
void race_update(Race* race, float dt, const float pos[2], float speed);

// Puts one AI car on the grid at `pos` and returns its index, or -1 when the
// race is full. The index matches OpponentField.car[].
int race_add_ai(Race* race, const float pos[2]);

// One frame for AI car `i`, like race_update() for the player. `dt` is only for its stats.
void race_update_ai(Race* race, int i, const float pos[2], float speed, float dt);

// 0 is the player, 1..aiCount the AI cars. race_car returns NULL past the end.
const RacingCar* race_car(const Race* race, int idx);
// Passes car `idx`'s upshift counts, total and well timed, from its CarSim. Ignored once it
// has finished, so its results stay as they were.
void race_car_shifts(Race* race, int idx, int shifts, int perfect);
int race_car_count(const Race* race);

// Finishes every car still racing, in the order they are running, behind the cars already
// home, with an estimated race time. Run once the player is home
// (SimulateRaceFinish, 0x8022B1F4).
void race_simulate_finish(Race* race);

// Puts car `idx` out of the race in the lowest place no car holds yet, with no race time.
// `reason` is a RACE_FINISH_*, such as a drag's blown engine or totaled car
// (FinishCar, 0x80229C88).
#define RACE_FINISH_BLOWN   8
#define RACE_FINISH_TOTALED 9
// Still racing when a drift's Hurry! timer ran out.
#define RACE_FINISH_HURRY   11
void race_retire(Race* race, int idx, int reason);
// An outrun, won or lost.
#define RACE_FINISH_OUTRUN_WON  6
#define RACE_FINISH_OUTRUN_LOST 7
// race_retire() with the race time the car is out at (ticks from GO).
void race_retire_at(Race* race, int idx, int reason, s32 raceTime);
// PORT: for LAN races. Finishes car `idx` with its own console's time (ticks from the
// start) and re-deals the lap finishers' places in time order, so that every console agrees.
// Does nothing in a drift race.
void race_set_finish_time(Race* race, int idx, s32 raceTime);

// Seconds left on the drift's Hurry! timer, below 0 while it has not started.
float race_hurry_left(const Race* race);

// Fills `out` with one entry per car in finishing order, for the stats screen, and returns
// how many (at most `cap`). Call it once every car is home.
//
// In a drift, pass `drift`, one per race_car() index. Entries then get their drift figures
// and leaderboard places, lap places and laps led go by the running score, and the table is
// sorted by total score. (cFinishedRaceStats::Construct, 0x8013303C)
int race_finished_stats(const Race* race, const RaceDriftCar* drift, RaceStatsEntry* out,
	int cap);

// Car `idx`'s place right now, 1 = leading. A finished car keeps its place; the rest are
// ordered by progress round the route.
int race_position(const Race* race, int idx);
// The number to show: 3, 2, 1, 4 for GO, 0 for nothing.
int race_countdown_number(const Race* race);
// How far through that number we are, 0..1, for fading and growing it.
float race_countdown_ratio(const Race* race);
// The race clock now, in ticks.
s32 race_clock(const Race* race);

// Timer::PrintToString (0x801A6AC8) for English: "M:SS.CC" style, "Hh:MM:SS"
// past an hour. `flags` is retail's: 4 prints zeros rather than dashes in an
// empty field, 1/2 prefix '-'/'+'. An unset time (0) prints as all zero
// fields. `out` needs 16 bytes.
void race_print_time(s32 ticks, u32 flags, char* out);

// The player's last start-line crossing, last lap and best lap, in ticks.
static inline s32 race_last_start_crossing(const Race* r) { return r->car.crossTime[r->startIdx]; }
static inline s32 race_last_lap_time(const Race* r) { return r->car.split[r->finishIdx]; }
static inline s32 race_best_lap_time(const Race* r) { return r->car.bestSplit[r->finishIdx]; }

// A tick count rounded to the nearest `step` seconds (Timer::RoundTime).
s32 race_round_time(s32 ticks, float step);

// Position and heading of grid slot `pos` (1-based), with the marker's own height. False
// when the track has no such marker (CalculateRacerPositions).
bool race_grid_slot(const RaceMarkers* m, int track, bool reverse, int pos,
	float outPos[3], u16* outAngle);
