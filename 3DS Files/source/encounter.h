#pragma once
#include <3ds.h>
#include <stdbool.h>
#include "carsim.h"
#include "opponent.h"
#include "traffic.h"

// Career free roam's racers: two AI cars that cruise the city's racing lines near the
// player, and the Outrun, a 1 v 1 against one of them. The Roamers further down are the
// map-only racers.
//
// How an encounter runs (the manager's states, Encounter.mgr):
//   0  reset
//   1  waiting: a timer runs down in career free roam (30 s at first), then the career must
//      allow it (the stage, its outruns won, no world challenge)
//   3  on the road: an inactive car is put on the racing line 250..500 m from the player,
//      at most every 5 s; it then drives to stay 10 m ahead of the player and 5 m to one
//      side, and is taken off once 30 s old and 250 m away
//   4  an Outrun is being raced
//   5  clearing the road after it, then back to 0
// (RandomEncounterState, 0x803B82EC; RandomEncounterManager::Update, 0x8003CF54;
// AIGoalOffsetPursuit. The cars are opponent.c's opponent_build_encounter.)
//
// PORT: the world is only paged in round the player, so a racer further than
// ENCOUNTER_PHYS_M away rolls along its line without physics, as a far traffic car does,
// and drops onto the ground when the player comes within range. The free-roam lines' speed
// bytes are all 100 (a placeholder), so its speed is planned off the line's curvature with
// the class's grip and braking, as a race's profile is (aidriver.c).

// The Outrun (race type 7):
//   - A racer just ahead of the player, at about the same speed and heading, can be engaged
//     and the offer goes up (GetCarThatCanBeEngaged, 0x8003DAB0).
//   - D-pad Up takes it (RequestGetAway, 0x8022A26C) and it starts on the next frame
//     (StartGetAway, 0x8022A278). The other racer blinks for 2 s and is taken off.
//   - Whoever is behind follows. The lead swaps when the follower gets past, and a follower
//     300 m (or 1000 ft) back has lost (UpdateGetAway, 0x80227C4C, and Race::Update).
//   - It ends when the player finishes (EndGetAway, 0x8022A594). main.c takes the result
//     and the manager clears the road.
// How a racer finished (RacingCar +0x10):
#define ENC_REASON_WON   6
#define ENC_REASON_LOST  7
#define ENC_PATH_MAX     96
// Longest path kept for chasing the player, in route points.

#define ENCOUNTER_CARS   2     // racers on the road at most
#define ENCOUNTER_NODES  48    // the racing line walked ahead of a car
#define ENCOUNTER_PHYS_M 200.0f // from the player: nearer than this a racer has physics

// The career's state, which decides whether an encounter may happen.
typedef struct {
	bool  career;          // DAT_803CE800 == 1, a career game
	bool  freeRoam;        // game state 6 and no race on (DAT_803FCA54 == 0)
	int   stage;           // DAT_803BB288
	int   outrunWins;      // the stage's RuntimeCareerStageInfo +0xDC
	int   outrunCap;       // the stage's StageData +0x40, -1 for none
	bool  hasCareerCar;    // DAT_803BBED0, PlayerCareerState +0x7E2C
	bool  stage0Timeout;   // DAT_803BBED4, +0x7E30
	bool  worldChallenge;  // WorldChallengeState::IsActive
} EncounterCareer;

// One point of a racer's line down the road, at a route point.
typedef struct {
	int   point;
	bool  fwd;         // driven the route's own way
	float pos[3];
	float dir[2];      // the way it is driven
	float s;           // metres along the walk
	float lo, hi;      // the road's edges, metres right of the line
	float v;           // the cornering limit there, m/s (< 0 until known)
} EncounterNode;

// One racer's driving: the stretch of line it has walked out ahead of itself, where it is
// on it, and what it is doing. `progress` and the nodes' `s` share one scale.
typedef struct {
	EncounterNode node[ENCOUNTER_NODES];
	int   nNodes;
	int   cur;           // the node the car is past
	bool  ended;         // a dead end or a route's end: no more nodes
	int   walkPoint;     // where the walk has got to
	bool  walkFwd;
	float progress;      // metres along the walk
	float lat;           // the car's metres right of the line
	float driveL;        // where across the road it is steering for, eased toward `goalL`
	float goalL;         // where it wants to be, metres right of the line
	float speed;         // the off-page mover's speed, m/s
	bool  phys;          // on the ground under physics (near the player)
	int   action;        // 1 while driving alongside the player (AIActionDriveAtOffset +0x208)
	float offsetL;       // metres to the player's right it wants to be, < 0 left
	float physSec;       // not used; the timer is Opponent.physSec
	float playerDist;
	float playerD, playerL;   // the car ahead / right of the player, m
	// The very-stuck test: the speed made along the line every
	// OPPONENT_STUCK_SAMPLE_SEC, the last ten kept.
	float stuckSec;      // the sample's clock
	float stuckRef;      // `progress` when it opened
	float stuckV[10];
	int   stuckN, stuckIdx;
	int   resets;
	// Backing out of being stuck (AIActionGetUnstuck, opponent.c).
	bool  unstuck;
	float unstuckSec;    // the action's age
	float sinceUnstuck;  // since it last started
	float sinceReset;    // since placed on the ground or reset
	int   hitWho;        // the car it is reacting to being hit by: -1 the player's, -2 none
} EncounterRacer;

// The Outrun being raced. Index 0 is the engaged AI, 1 the player.
typedef struct {
	bool  on;
	int   ai;            // the engaged racer
	bool  playerLeads;
	float gap[2];        // metres behind the leader (RacingCar +0x24)
	int   place[2];      // 0 while racing
	int   reason[2];     // ENC_REASON_WON / LOST
	float time[2];       // the race time at the finish
	float clock;         // the race clock, s
	float dist;          // a follower this far back has lost, m
	float logSec;
} EncounterGetaway;

// Everything about the free-roam racers. Offsets are the retail fields'.
typedef struct {
	bool  on;
	OpponentField* f;
	// RandomEncounterState
	float timer;         // +0x11B8, seconds until an encounter may happen
	int   state;         // +0x11BC: 0 not yet, 1 may happen, 2 Outrun on offer, 3 not on offer
	int   raceType;      // +0x11B4
	// RandomEncounterManager
	int   mgr;           // its state, see the top of the file
	float clock;         // seconds since encounter_open
	float placedAt[ENCOUNTER_CARS];   // +0x11C4 stride 0x10, on `clock`
	int   mode[ENCOUNTER_CARS];       // +0x11C8: 1 behind / ahead, 2 left, 3 right
	EncounterRacer r[ENCOUNTER_CARS];
	float carTop[ENCOUNTER_CARS];     // top speed, m/s
	float grip[ENCOUNTER_CARS], brake[ENCOUNTER_CARS];   // for planning speed: g, m/s^2
	u32   rng;           // junction choices (PORT: a generator of its own)
	float dbgPlaceM;     // DbgEncounterPlaceM: the placing distance in place of 250 m, 0 = retail
	EncounterRacer pilot; // DbgFreeRoamPilot's walk (encounter_debug_pilot)
	bool  pilotOn;
	float pilotLogSec;
	// The Outrun.
	int   engaged;                     // Player +0x244: the offer's racer, -1 for none
	bool  engageFlag[ENCOUNTER_CARS];  // +0x11CC: could be engaged when last looked at
	bool  requested;                   // Race +0xC2C, RequestGetAway
	bool  poofed[ENCOUNTER_CARS];      // Car +0x998: off the road once it stops blinking
	int   goal[ENCOUNTER_CARS];        // the AIGoal type: 9 OffsetPursuit, 6 GetAwayFromCar, 5 ChaseCar
	EncounterGetaway ga;
	float playerXY[2];                 // this frame's, for the signpost decisions
	// The chasing AI's path to the player: route points from the car's next one.
	int   pathPt[ENC_PATH_MAX];
	bool  pathFwd[ENC_PATH_MAX];
	int   pathN, pathAt;
	float chaseSec;      // until the next search
	int   pathFails;
	// The Outrun's result, for main.c to take once (encounter_take_result).
	bool  resultReady;
	bool  resultWon;
	float resultTime;
	int   offerLogged;                 // the racer last logged as on offer, -1 none
	// For the log.
	int   placed, deactivated, placeFails;
	float logSec, telSec, traceAt;
	bool  condLogged;
} Encounter;

// PORT: the map's racers, an addition that is not in retail. They are spread across the
// whole city and shown on the minimap and the GPS world map only. The world is paged in
// round the player, so each is just a car type and a position, never a model, physics or a
// driver. They roll along the racing lines of RoutesFreeRoam.bin at a steady speed, take a
// signpost they must, otherwise the road on or a turning at random, and turn round at a
// dead end.
#define ROAMERS_MAX 6

typedef struct {
// One racer on the map, somewhere on the stretch of line from `a` to `b`.
	int   carType;
	char  name[24];
	int   point;         // the route point at `b`, the end it is heading for
	int   prev;          // the point before it, not to be turned straight back to
	int   stuck;         // set when it is on points that lead nowhere; it is then moved
	float anchor[2];     // where it was at the last progress check
	bool  fwd;
	float a[3], b[3];
	float seg, along;    // that stretch's length, and how far along it
	float speed;         // m/s
	float pos[3];
	float yaw;           // the port's world yaw (0 = +X, counter-clockwise)
} Roamer;

typedef struct {
	bool  on;
	int   n;
	Roamer r[ROAMERS_MAX];
	u32   rng;
	float logSec;        // the clock of the progress check and its log line
	void (*log)(const char* msg);
} Roamers;

// Puts ROAMERS_MAX racers on the free-roam routes (gps_load()'s), each at
// least 400 m from `playerXY` and 300 m from the others, in cars picked at the
// player's measure from `db`. Returns how many.
int  roamers_open(Roamers* rs, const CarDb* db, int playerCarType, const float playerXY[2],
	u32 seed, void (*log)(const char* msg));
// Moves them all on by `dt`. One that has stopped getting anywhere is put down afresh,
// away from `playerXY`.
void roamers_update(Roamers* rs, float dt, const float playerXY[2]);
static inline void roamers_close(Roamers* rs) {
	rs->on = false;
	rs->n = 0;
}

// What a frame needs. `world[i]` is racer i's CarSimWorld (its own topology
// coordinate); `traffic` may be NULL.
typedef struct {
	CarSim* player;
	const CarSimWorld* world[ENCOUNTER_CARS];
	Traffic* traffic;
	EncounterCareer career;
	bool  metric;        // the Outrun is lost at 300 m, else 1000 ft (DAT_803BC268 == 1)
	float playerRatio;   // Player::GetSpeedRatio, for the catch-up boost
	float dt;
	void (*log)(const char* msg);
} EncounterFrame;

// Starts on the field opponent_build_encounter made, every car inactive, and sets up each
// car's driver. The first encounter may come after 30 s, or `firstSec` when >= 0.
void encounter_open(Encounter* e, OpponentField* f, const CarDb* db, float firstSec,
	void (*log)(const char* msg));
void encounter_close(Encounter* e);
// One frame: the timer and manager, the racers' driving and the Outrun.
void encounter_update(Encounter* e, const EncounterFrame* fr);

// Whether racer `i` is on the road (drawn, collided with).
static inline bool encounter_active(const Encounter* e, int i) {
	return e && e->on && e->f && i >= 0 && i < e->f->count && i < ENCOUNTER_CARS &&
		e->f->car[i].simReady && !e->f->car[i].inactive;
}

// The player's car has hit racer `i`: it goes on full physics for 5 s and reacts.
void encounter_player_contact(Encounter* e, int i);
// Free-roam racers `a` and `b` have hit each other; both react on their next update.
void encounter_car_contact(Encounter* e, int a, int b);

// DbgFreeRoamPilot (PORT: a test aid): carries the player's car along the racing line from
// where it is, 2 m right of it, at `speed` m/s or slower for corners, to watch the racers
// with no one driving. False while there is no line to put it on, when the caller drives
// the car as usual.
bool encounter_debug_pilot(Encounter* e, CarSim* player, const CarSimWorld* w, float speed,
	float dt, void (*log)(const char* msg));

// Lists the racers on the road for traffic_update in free roam, so that traffic is not
// placed too close to them.
void encounter_traffic_racers(const Encounter* e, TrafficRace* rc);

// The Outrun is on offer: its icon is up and D-pad Up starts it.
static inline bool encounter_offer_up(const Encounter* e) {
	return e && e->on && e->mgr == 3 && e->state == 2 && e->engaged >= 0 && !e->requested;
}
// Takes the offer; the race starts on the next encounter_update. False when nothing is on
// offer.
bool encounter_request_getaway(Encounter* e, void (*log)(const char* msg));
// An Outrun is being raced, or about to be.
static inline bool encounter_racing(const Encounter* e) {
	return e && e->on && (e->ga.on || e->requested);
}
// The player's distance to the other car: <= 0 ahead by that much, > 0 behind; never under
// minus the losing distance (GetDistanceFromLeader).
float encounter_player_gap(const Encounter* e);
// The leader's position while the AI leads, for the arrow; false otherwise.
bool encounter_leader_pos(const Encounter* e, float pos[3]);
// The Outrun's result, given once: whether the player won and their race time. False until
// one has ended, and after it has been taken.
bool encounter_take_result(Encounter* e, bool* won, float* raceSec);
