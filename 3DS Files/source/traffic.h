#pragma once
#include <3ds.h>
#include <stdbool.h>

#include "aidriver.h"
#include "cardb.h"
#include "carlights.h"
#include "carsim.h"
#include "model3d.h"
#include "race.h"
#include "trackdb.h"
#include "trackpath.h"

// Traffic: the civilian cars on the city's roads, in free roam and in races.
// Ported from three objects in the GameCube's Speed.elf:
//
//   TrafficTeleporter  owns the cars. It scatters them over the road network at
//                      the start, then once a second moves one that is stopped
//                      or out of the player's sight to a road 250 m or more
//                      from the player.
//   TrafficController  each car's driver, thinking every 0.2 s (0x8002A8EC): it
//                      picks the lane to follow through the route graph, the
//                      speed to hold, and when to avoid a car or give way at an
//                      intersection. An AiDriver (aidriver.h) turns that into
//                      steering and pedals.
//   TrafficMover       moves the car without physics, rolling it along a circle
//                      set by its steering angle (0x8002A080). A car that is hit
//                      goes over to carsim's simplified physics, the
//                      MellowMover ("mellow" here), until it is teleported.
//
// Car types: at most four at once, picked by the weights of the traffic zone the
// player starts in. Each car also draws a skin. Models are the
// CARS/<CAR>.nfsc packs made by tools/car_pack.py; their TRFX block holds the
// light materials and the head- and brake-light positions.
//
// In a race the same code runs over the race's own routes, and the teleporter
// measures distance round the race where a route point has one. On a route that
// runs against the race the sides are swapped, so "forward" is the race's way.
//
// Not ported: cross traffic (the PC's route files have no emitters for it) and
// streaming car models in and out (a car's type never changes once set).

#define TRAFFIC_MAX       16   // AddTrafficCars' min(16, ...)
#define TRAFFIC_TYPES     4    // SetInitialDesiredCarTypes' distinct types
#define TRAFFIC_FAIL_WHYS 7    // traffic.c's TF_* teleport failure reasons
#define TRAFFIC_CANDIDATES 16  // the traffic records (kind 2) in the car table
#define TRAFFIC_NODES     24   // the lane walker's points ahead of the car

// What a traffic car is busy with. A new action takes over only if it scores
// higher: driving the lane 0, avoiding a car ahead 300, obeying an intersection
// 600 (AIGoalBeTrafficCar, ChooseNewAction 0x8000CC34).
enum { TRAFFIC_ACT_LANE, TRAFFIC_ACT_AVOID, TRAFFIC_ACT_OBEY };

// One point of the lane a car is following (retail's FuturePoint).
typedef struct {
	int   point;      // the TrackRoutePoint
	bool  fwd;        // the lane runs the route's own way
	int   line;       // the driving line, 2..9
	float pos[3];     // the lane's position at the point
	float s;          // metres along the walk
	float speed;      // the lane's speed there (TrackRoutePoint +0x2C), m/s
	float localD;     // metres past the route point, where a corner moved the node (+0x54)
	float cap;        // a corner's speed cap here (FinishInterpolatingCorners), m/s
} TrafficNode;

// One of the car models in use, shared by every traffic car of that type.
typedef struct {
	int       rec;          // the CarDb record
	CarRec    car;          // a copy of it: the sim's data and the skins
	Model3D*  model;
	int       skin1Slot;    // the model's slot holding <CAR>_SKIN1, -1 if none
	// One texture array per skin number (index n - 1), the model's own
	// textures with SKIN1's slot swapped; NULL where the pack lacks it.
	C3D_Tex** skinTex[CARDB_MAX_SKINS];
	CarLights lights;       // the flares, off the pack's TRFX block
	bool      lit;          // the batches' light materials took
	int       weight;       // the zone's weight for it (+0x854): the most cars it may have
	int       count;        // how many cars have it
} TrafficType;

// One traffic car: its driver, how it moves, and the lane it is following.
typedef struct {
	bool  used;        // has a type and a sim
	bool  active;      // on the road and drawn
	bool  stopped;     // off the road, so it may be teleported at once (+0x784)
	bool  stopDriving; // stopped for good, brake held: a hard hit or a stop sign
	unsigned char stopWhy; // PORT, for the log: 1 a hit, 2 a stop sign, 3 DbgTrafficBehind
	bool  hideActive;  // traffic_hide_all: on the road when the cars were hidden
	int   type;        // index into Traffic.type
	int   skin;        // 1-based <CAR>_SKINn
	C3D_Tex** tex;     // the skin's texture array, NULL for the model's own

	CarSim   sim;
	AiDriver drv;

	// Position, heading (rad) and speed (m/s). The TrafficMover drives these;
	// while `mellow` is set and the player is near they are copied from `sim`.
	float x, y, heading, speed;
	bool  mellow;      // on the simplified physics (MellowMover), after a hit or to avoid
	float hitSum;      // the hit's impulses summed (Collision +0x48)
	float hitLast;     // seconds since the last one

	// The lane, as nodes laid out ahead of the car ("the walk").
	TrafficNode node[TRAFFIC_NODES];
	int   nNodes;
	int   cur;         // the node the car is past, toward cur + 1
	bool  walkEnded;   // a dead end or a route's end: no more nodes
	int   walkPoint;   // the route point the walk has reached; it may be past the
	bool  walkFwd;     //   last node, as points too close together get no node
	float cornerS;     // metres along the walk of the last corner taken (+0x358)
	int   lane;        // 2..5, the lane on its side of the road
	float progress;    // metres along the walk the car has reached
	float roadZ;       // the lane's height under the car

	float desired;     // the speed the driver is to hold, m/s
	float thinkSec;    // until the next Think (0.2 s)
	// Where the car was at its last Think: `driveL` metres right of its lane,
	// `driveS` along the walk. The drive target eases back onto the lane from
	// there, which is what makes a lane change smooth.
	float driveL, driveS;
	float playerDist;  // to the player, m, as of this frame
	RaceCoord coord;   // in a race: how far round it the car is (Car +0x8C8)

	// The current action, a TRAFFIC_ACT_*.
	int   action;

	// Avoiding: who (a car index, TRAFFIC_MAX for the player, -1 nobody), the
	// seconds until reaching them, and how far ahead to look, m.
	int   avoidWho;
	float avoidTime;
	float avoidLook;

	// Intersections: the one being obeyed, and whether the car has already
	// come to a stop at it.
	int   obeyInter;
	bool  obeyStopped;
	int   firstInter;  // the walk's first intersection ahead, -1 for none
	int   firstSide;   //   which of its routes the car is on
	float firstDist;   //   metres to its stopping zone, negative once inside

	// PORT, a diagnostic: spots a car driving in circles. Over each 8 s window
	// it tracks how far the car turned and moved; a full turn inside 20 m is
	// logged once.
	float dnTurn, dnPrevH, dnProg0, dnSec, dnX, dnY;
	bool  dnLogged;
} TrafficCar;

// An intersection's state: which of its two routes has the right of way, and
// the traffic cars coming down each (retail's TrafficIntersection).
typedef struct {
	s8  baton;        // the route that may go, 0 or 1; -1 for neither (+0x10)
	s8  soonest[2];   // each route's car that arrives first, -1 for none (+0x08)
	struct {
		bool  in;     // the car is coming to this intersection
		s8    side;   // down which of the two routes
		float dist;   // metres to its stopping zone
		float eta;    // seconds to its stopping zone
	} car[TRAFFIC_MAX];
} TrafficInter;

// All the traffic: the cars, their types and the teleporter's state.
typedef struct {
	bool  open;
	char  dataRoot[256];
	TrafficCar  car[TRAFFIC_MAX];
	int   count;            // cars in use in car[]
	TrafficType type[TRAFFIC_TYPES];
	int   nTypes;

	// The types to pick from: car table records of traffic cars with a pack.
	int   cand[TRAFFIC_CANDIDATES];
	int   nCand;

	const TrackPaths* paths;
	float initialSpacing;   // metres between cars at the first placing (TrackInfo +0x100)
	u32   rng;              // PORT: traffic's own random state; retail shares the World's

	// The race's traffic level, 1..3 (3 in free roam), and what the track's
	// TrackInfo record says for that level and the race's direction.
	int   level;
	bool  race;             // on the race's road network, by its distances
	bool  drag;             // a drag race: cars are placed down the strip
	float oncoming;         // +0x108[level]: the share sent against the race
	bool  startOk;          // +0xF4[reversed]: traffic allowed by the start line
	float startClear;       // metres past the start line kept clear until GO (+0xF8)
	const struct TrafficRace* rc; // this frame's race state, set during traffic_update only
	// The player's car is blinking after a reset, so traffic passes through it
	// (Car::IsBlinking). The caller sets this before traffic_update.
	bool  playerGhost;

	// Running totals of the points on routes with traffic lanes each way
	// (nRoutes + 1 entries), so a random draw can be mapped to a route point.
	int*  cumFwd;
	int*  cumBack;
	int   nRoutes, totalFwd, totalBack;

	// One per gps intersection (gps_num_intersections).
	TrafficInter* inter;
	int   nInter;
	int   yields;           // times a car has stopped to give way, for the log
	int   laneChanges;      // lanes the avoid has moved cars to, for the log
	int   racerHits;        // traffic_car_contact touches, for the log
	int   cornersCut;       // corners the walks have cut, and taken straight, for the log
	int   cornersStraight;
	float cornerOld, cornerNew, cornerOn;  // the last cut: its nodes from the new road's edge

	// The teleporter.
	bool  placed;           // the first update has put the cars on the road
	bool  hidden;           // traffic_hide_all is in force and the teleporter is off
	float dbgBehindM;       // DbgTrafficBehind, see TrafficOpen
	bool  dbgPlaced;        //   car 0 is down
	int   dbgTries;         //   attempts so far, one a second
	float dbgTrySec;        //   seconds until the next
	float thinkSec;         // seconds until its next think
	int   lastCar;          // the last car it tried; it takes them in turn
	int   altStart;         // which starting point the last teleport searched from (+0xC)
	int   altStarts;        // teleports tried from another route's point, for the log
	int   zoneType;         // the starting traffic zone's type, 0 if in none (+0x3C)
	int   teleports, teleportFails;
	int   failWhy[TRAFFIC_FAIL_WHYS];  // the failures by traffic.c's TF_* reason, for the log
	float logSec;           // seconds until the next status line
} Traffic;

// What traffic_open needs. `cars` and `track` are read during the call only.
typedef struct {
	const char* dataRoot;      // the game data directory, e.g. "sdmc:/nfsu2data"
	const CarDb* cars;         // GLOBAL/GLOBALB.BUN's car table
	const TrackRec* track;     // the count and spacing: 4000 in free roam, else the race's
	int level;                 // TheRaceParameters +0x08: 3 in free roam, 0 = no traffic
	bool reversed;             // TheRaceParameters +0x04
	bool race;                 // a race: gps_race_load()'s network, by race distance
	bool drag;                 // a drag race (TheRaceParameters +0x40)
	const TrackPaths* paths;   // the TPZ_TRAFFIC_TYPE zones; may be NULL
	const float* playerPos;    // where the player is, for the zone's types
	u32 seed;
	void (*log)(const char* msg);
	float dbgBehindM;          // DbgTrafficBehind: car 0 this far behind the player (< 0 ahead, parked), 0 = off
} TrafficOpen;

// Builds the traffic: the types for the player's zone, their models and
// skins, and one sim per car. The cars are put on the road by the first
// traffic_update. Needs gps_load() first (the road network), or for a race
// gps_race_load(). False and nothing open when there is no road network, no
// traffic record or no pack, or when the level asks for no cars.
bool traffic_open(Traffic* t, const TrafficOpen* o);
void traffic_close(Traffic* t);

// What a race tells its traffic each frame. In free roam traffic_update takes
// NULL.
#define TRAFFIC_RACERS 8
typedef struct TrafficRace {
	const RaceRoute* route;   // the race's path, for distances round it
	int   stage;              // the teleporter only runs at RACE_STAGE_RACING
	bool  started;            // the race has passed GO
	float startDist;          // the start line, metres round the race
	float playerDist;         // the player's distance round the race, m (Car +0x8EC)
	bool  playerWrongWay;     // the player is driving the wrong way (Player +0x234)
	// The AI racers, so that no traffic is dropped too close to one.
	int   nRacers;
	float racerPos[TRAFFIC_RACERS][2];
	float racerDist[TRAFFIC_RACERS];
} TrafficRace;

// One frame: the teleporter, each car's Think and its mover. `player` is the
// player's car, already stepped this frame; it is pushed by any traffic car
// it touches. `w` is the world the cars stand on. `race` is NULL in free roam.
// `log` (may be NULL) gets a line every 10 s.
void traffic_update(Traffic* t, const CarSimWorld* w, CarSim* player,
	const TrafficRace* race, float dt, void (*log)(const char* msg));

// Collides a race's AI car `car` with every traffic car near it. Call it once
// both have been stepped this frame. The traffic car goes onto physics as for any
// hit; the racer only takes the push, as only the player's car makes retail
// switch a racer to physics (AICarController::SetToPhysicsMode 0x80008930).
void traffic_car_contact(Traffic* t, CarSim* car, float dt);

// Clears the roads for a scene such as the photo shoot, or brings the cars back.
// Hiding takes every car off the road and stops the teleporter. Showing puts
// them back where they were and lets the teleporter move them again
// (MakeAllTrafficCarsDisappear 0x8002FE68 / Reappear 0x8002FEF4).
void traffic_hide_all(Traffic* t, bool hide);

// Finds the route point `metres` down the road from point `*p` going `*fwd`, and
// writes it back to both. Turns at junctions are picked at random with `rng`;
// `racing` goes by the signpost's type instead. False when the road runs out.
// Needs gps_load() (GuessTargetDestinations 0x800174E8).
bool traffic_guess_target(u32* rng, bool racing, int* p, bool* fwd, float metres);
// The free-roam route point nearest `car`, -1 for none; `*fwd` gets whether the
// car is going the route's way there (Car::GetRoutePoint).
int traffic_route_point(const CarSim* car, bool* fwd);

// Whether traffic car `i` is to be drawn.
static inline bool traffic_drawn(const Traffic* t, int i) {
	return t && t->open && i >= 0 && i < t->count && t->car[i].used && t->car[i].active &&
		t->type[t->car[i].type].model != NULL;
}

// The model a car is drawn with, and the texture array to hand
// model3d_set_textures() before drawing it (NULL: the model's own).
static inline Model3D* traffic_model(const Traffic* t, int i) {
	return t->type[t->car[i].type].model;
}
static inline C3D_Tex* const* traffic_textures(const Traffic* t, int i) {
	return (C3D_Tex* const*)t->car[i].tex;
}
// The car's light flares, and how hard its driver is braking (0..1).
static inline const CarLights* traffic_lights(const Traffic* t, int i) {
	return &t->type[t->car[i].type].lights;
}
static inline float traffic_brake(const Traffic* t, int i) {
	return t->car[i].drv.prevBrake;
}
// True when a car on physics has no wheel on the ground. One on the TrafficMover
// is always posed on the road.
static inline bool traffic_airborne(const Traffic* t, int i) {
	return t->car[i].mellow && !t->car[i].sim.onGround;
}
