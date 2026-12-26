#pragma once
#include <3ds.h>
#include <stdbool.h>
#include "aidriver.h"
#include "cardb.h"
#include "draglane.h"
#include "carsim.h"
#include "eventdb.h"
#include "model3d.h"
#include "perfdb.h"
#include "race.h"
#include "rideinfo.h"
#include "ridephys.h"
#include "trackroute.h"
#include "futurepoints.h"

// The AI opponents: who they are, what they drive, and driving them. Builds the field
// for a career event, a Quick Race, a LAN race or free roam's racers, then runs each
// car's decisions every frame (which way round traffic and rivals, when to use nitrous,
// getting unstuck) and steps its physics.
//
// Building the field (RaceStarter::AddCareerEventAIOpponents, Speed.elf 0x8011A22C).
// For each opponent in the event record:
//   1. work out the performance measure to build the car to, from the entry's mode
//      (EventOppMatch in eventdb.h);
//   2. pick the car: at random (PickRandomCarsOfSomeSort, 0x80119F24), or the named
//      preset for the seven shipped opponents that have one;
//   3. fit upgrades to reach the measure, then body parts, paint and vinyls to suit
//      (rideinfo.h). The sim and the model are built from the parts it ends up with.
//
// The upgrade modes (RidePhysicsInfo::MatchPerformance, 0x801C91C0, fits the parts of
// the row in the car's own table whose measure is closest to the target):
//   PLAYER  the player's own built measure, then their handling rating and nitrous
//           level. The class is the player's. 616 of the 679 shipped opponents.
//   STAGE   a 0..10 figure for the career stage (FIXED: the entry's own byte), taken
//           as a share of the player's car's measure range. The class always comes
//           out 0, the quickest, a retail quirk.
//   NONE    the car as picked, stock.
// The handling half is skipped in a drag.
//
// The grid: the player is position 1 and opponent i position i + 2, before any
// shuffling (CalculateRacerPositions 0x8021BB94, InitCars 0x8021BE84). Positions are
// 1-based, as race_grid_slot() takes them.
//
// Career races let the picker choose the player's own car, as retail does. A card
// missing GLOBALB.BUN data falls back to random picks and stock cars, and logs it.

#define OPPONENT_MAX EVENTDB_MAX_OPPONENTS

// Samples in the very-stuck average (Opponent progress).
#define OPPONENT_PROGRESS_N 10

// One ongoing collision between a race car and another, with every impulse so far
// summed: the AI uses the size to pick the hit that matters most (retail
// GetMostImportantNearbyCollidingAvoidable, 0x8000E61C). It ends OPPONENT_COLL_LIFE
// seconds after its last impulse. Fed by carsim's impulse hook. `who` is the other car:
// an opponent's index, or OPPONENT_COLL_PLAYER.
#define OPPONENT_COLL_MAX    (OPPONENT_MAX + 1)

// Why an AI racer last shut its nitrous (Opponent nosWhy): one of the two "may I still"
// checks said no (ShortTermCanUseNitrousRightNow, CanUseNitrousRightNow), or the bottle
// ran dry.
#define OPP_NOS_STOP_NONE  0
#define OPP_NOS_STOP_SHORT 1
#define OPP_NOS_STOP_CANT  2
#define OPP_NOS_STOP_EMPTY 3
#define OPPONENT_COLL_PLAYER (-1)
#define OPPONENT_COLL_LIFE   0.3f
typedef struct {
	bool  used;
	s8    who;
	float mag;
	float age;    // seconds since its last impulse
} OpponentColl;

// One opponent: its identity and build, its car, and the state of its AI.
typedef struct {
	char  name[20];     // the driver, out of the career string blob
	int   carType;      // the car table record it drives
	char  carDir[32];   // that record's geometry directory, e.g. "350Z"
	s8    skill;        // the entry's skill byte for the current difficulty
	int   slot;         // grid slot, 1-based -- retail's i + 2 in career
	float perf;         // its car's measure once built, 0..10
	int   parts;        // the performance parts the upgrade pass fitted
	// Upgrade levels its engine sound is picked by (carsfx.h): engine, transmission
	// and turbo, 0..3 each. All 0 for a stock car.
	int   sndEngLevel, sndTransLevel;
	int   sndTurboLevel;
	// How far its front wheels tilt: 0.5 for each of the Pro and Extreme suspension
	// parts (retail GetCamberPercent, 0x801C9394).
	float camber;
	// carClass was set by the upgrade pass; opponent_start_driving then keeps it.
	bool  classSet;

	// Its visual parts as carkit_assemble() takes them: [0] the car's name hash,
	// [slot + 1] each part's. All 0 if it was never dressed and is drawn stock.
	unsigned int ride[CARPARTDB_SLOTS + 1];

	// The model it is drawn with: its own, or one shared with an opponent in the same
	// stock car. `ownsModel` says which of them frees it.
	Model3D* model;
	bool     ownsModel;

	// Its physics, the same sim the player's car runs on.
	CarSim    sim;
	bool      simReady;
	// The world it asks for ground and walls, through its own `coord`. Left zeroed,
	// the caller's world is used.
	CarSimWorld world;
	RaceCoord coord;    // where it is along the race's route
	// Where it is along its racing line, as a distance along the race route: what it
	// steers and reads its speed from. Unlike `coord` it is never on a branch path.
	// Equals coord.dist when the field has no line.
	float     lineDist;
	int       raceCar;  // its RacingCar index in the Race, or -1
	float     desired;  // the speed its goal wants, m/s

	// Its choice of where to drive across the road, in metres right of the racing
	// line: `goalL` is the offset wanted, `curL` where its drive target has got to,
	// moving at `latRate` metres across per metre along. `choiceSec` is the seconds
	// since the choice was made.
	float     curL, goalL, latRate, choiceSec;
	// In a drag the choice is a traffic lane instead: 2..5 (draglane.h), -1 for none
	// yet or in any other race. `goalL` follows the lane's position down the road.
	int       lane;
	// While it is avoiding a car: which one (`avoidWho`: an index into the field, -1
	// for the player, OPPONENT_AVOID_TRAFFIC + k for traffic car k) and the time to
	// the hit when it began.
	bool      avoiding;
	int       avoidWho;
	float     avoidT;
	// Seconds spent avoiding, and the least it must reach before it can stop.
	float     avoidSec, avoidDone;
	// Accident recovery, for a car on its side or roof (opponent_accident_step): how
	// long it has run, whether it has asked for a reset, and the reset still to do.
	bool      accident, accidentAsked, accidentReset;
	float     accidentSec;
	// Acceleration along the car's nose over the last step, m/s^2.
	float     fwdAccel;
	// The race cars it touched in the last step, for the next think: bit k for
	// opponent k, OPPONENT_HIT_PLAYER for the player's car.
	u32       hitBy;
	// Its collisions with other race cars, and the drag's reaction to being hit while
	// that runs: `dragHitWho` is the car it reacts to, an OpponentColl `who`.
	OpponentColl coll[OPPONENT_COLL_MAX];
	bool      dragHit;
	s8        dragHitWho;
	// Where it is this frame as the cars round it see it: metres right of the line,
	// speed down the line, and its footprint's half extents along and across it.
	float     lineLat, alongV, halfAlong, halfAcross;

	// The driver (aidriver.h). `skillScale` is the fraction of the route's speed limit
	// its skill lets it use, `topSpeed` its gearing's ceiling in m/s.
	AiDriver  drv;
	float     skillScale;
	float     topSpeed;
	// Drives instead of `drv` in a drift event.
	AiDriftDriver drift;
	// Its ride's class (0..3) and top speed (m/s) after any drift tuning, which its
	// drift scoring uses. A stock car's are carClass and topSpeed.
	int       rideClass;
	float     rideTop;

	// How far (m) up or down the road from the right place it reads its speed limit,
	// and the seconds since that was last re-rolled (DIFF_LOOKAHEAD_JITTER). `rng` is
	// this driver's own random state, so one car's draws do not affect another's.
	float     lookahead;
	float     lookaheadSec;
	u32       rng;
	// The catch-up boost, which multiplies the speed it wants, and the seconds since
	// it was last recomputed. sim.catchup gets max(boost, 1).
	float     boost;
	float     boostSec;
	bool      driving;
	int       carClass;           // CalculateCarClass, 0 (quickest) .. 3
	const AiSpeedProfile* prof;   // the field's profile for this car

	// What the driver asked for last frame, for the telemetry log.
	float     lastThr, lastBrk, lastSteerDeg;
	// Also for the log, not retail: how often the wheel has swung from one side to
	// the other since the last line, and whether the car was on the MellowMover.
	u16       steerFlips;
	bool      flipMellow;

	// Backing out of whatever it has run its nose into (AIActionGetUnstuck,
	// 0x80010D58): whether it is, how long it has been, and the seconds since it last
	// started doing so and since the car was last reset.
	bool      unstuck;
	float     unstuckSec;
	float     sinceUnstuck;
	float     sinceReset;

	// The very-stuck test (RaceCarController::Think, 0x80027EDC): every 1.5 s the
	// car's progress goes into a ten-sample average, and a full one under 0.2 m/s
	// resets the car onto the route. `blinkSec` is what is left of the 2 s of
	// blinking that follows.
	// PORT: a sample is the ground made along the line since the last (`progressAt`),
	// not the speed at that instant, so a car rocking against a wall counts as
	// stuck. `roadZ` is the height it last stood at on all four wheels, `roadDist`
	// where that was; it is dropped from there when there is no TrackRoute line.
	float     progress[OPPONENT_PROGRESS_N];
	int       progressN, progressIdx;
	float     progressSec, progressAt;
	float     roadZ, roadDist;
	float     blinkSec;

	// Which physics the car runs on: a racer uses the full PhysicsMover while
	// `physSec` runs (5 s from GO, and again after any knock from the player), then
	// the cheaper MellowMover once all four wheels are down. `physSec` counts down in
	// seconds. `finished`, set by the caller, puts it back on the PhysicsMover
	// (AICarController::SetToPhysicsMode, 0x80008930).
	float     physSec;
	bool      finished;

	// Its nitrous (opponent.c "AI nitrous"). Times are on the field's race clock, 0
	// for never: when it last opened the bottle, last shut it, and since when the
	// line speeds ahead have not fallen. `nosAction` is whether what it is doing
	// this frame allows nitrous at all. `nosLine` / `nosMono` are the line speed at
	// its route point and whether the speeds ahead rise, sampled every
	// OPP_NOS_ROUTE_SEC. `nosOn` and `nosWhy` (OPP_NOS_STOP_*) are for the log.
	float     nosOnAt, nosOffAt, nosMonoAt;
	bool      nosAction, nosMono, nosOn;
	u8        nosWhy;
	float     nosLine, nosRouteSec;
	// Its refill by distance: when the bottle was last topped up (race clock) and how
	// far round the race it was then, in percent.
	float     nosFillAt, nosFillPct;

	// The race's forks (trackroute.h): the one it is taking, an index into the
	// field's table, or -1 on the line; how far the branch is off the line where the
	// car was last stepped; and, one bit each, the forks already decided this time
	// round.
	int       fork;
	float     forkLat;
	u64       forkSeen;
	// The racing line it steers and plans its speed on (futurepoints.h). Made on the
	// first racing frame; NULL in a drag or with no Routes file. `fpOn` while it is
	// in use this frame; otherwise the car drives the field's AiLine. `fpCtx` is
	// opponent.c's FpCtx.
	FuturePoints* fp;
	void*     fpCtx;
	bool      fpOn;

	// Taken off the road: not drawn, collided with or moved (retail Car::Deactivate).
	// Free roam uses it for racers that are not out (encounter.c), and a LAN race for
	// a racer who left.
	bool      inactive;

	// PORT: a LAN racer's car, driven on its own console. No AI here: it is stepped on
	// `netIn`, its owner's inputs as last sent, and main.c pulls it onto each state
	// that arrives (carsim_net_pull). `console` is its owner's LAN id.
	bool      remote;
	int       console;
	CarSimInput netIn;
} Opponent;

// A traffic car, as the racers see it to avoid it. The caller hands over each car's body
// and route coordinate every frame (opponent_set_traffic) and the field works out the
// rest.
#define OPPONENT_TRAFFIC_MAX 16    // traffic.h's TRAFFIC_MAX
#define OPPONENT_AVOID_TRAFFIC 100 // avoidWho's first traffic car
typedef struct {
	const CarSim*    sim;
	const RaceCoord* coord;
	bool  on;
	// Where it is on the line, as in Opponent's lineLat .. halfAcross, and the race
	// distance it was found at last frame, which shows up a teleport.
	bool  tracked;
	float lineDist, lat, alongV, halfAlong, halfAcross, coordDist;
} OpponentTraffic;

// What the catch-up boost needs to know about the race, filled by the caller every frame
// (see difficulty.h DiffBoostIn). `valid` false keeps every boost at 1.
typedef struct {
	bool  valid;
	bool  catchupOn;     // TheRaceParameters +0x7C
	float handicap;      // +0x80[player]
	int   players;       // +0x24
	bool  pointToPoint;  // +0x18
	int   laps;          // +0x20
	int   trafficLevel;  // +0x08
	float lapLength;     // DAT_803F4480, metres
	float raceSec;       // the race clock
	float lapsDone[OPPONENT_MAX];  // each car's RacingCar +0x14
	int   place[OPPONENT_MAX];     // and +0x0A
	float pLaps;         // the player's, the target's
	int   pPlace;
	float pSpeed;
	float pRatio;        // Player::GetSpeedRatio
} OpponentCatchup;

// The whole field and everything its cars share.
typedef struct {
	Opponent car[OPPONENT_MAX];
	int count;
	OpponentCatchup catchup;
	int difficulty;     // 0..2, the index into an entry's skill triple
	// The random state the field was built from. Each driver's own is derived from it,
	// so a race can be reproduced but the cars do not all draw the same numbers.
	u32 rngSeed;

	// The route's speed limits, one profile per car (aispeed_build). Built by
	// opponent_start_driving and freed with the field.
	AiSpeedProfile* prof[OPPONENT_MAX];

	// The racing line, matched from the TrackRoutes along the race (trackroute.h). Set
	// by the caller between building the field and opponent_start_driving; the field
	// owns it. NULL drives the race route's own spline.
	AiLine* line;
	// The Routes file `line` came from, also used for the player's reset. Owned by the
	// field; NULL when it was not loaded.
	TrackRouteSet* routes;
	// The race's route points as sorted distances along it, which drive targets are
	// built on (opponent.c retailAim). Made on first use; owned by the field.
	float* dtDist;
	int dtCount;
	// The race's way over the routes, for fp_set_race: the changes of route and which
	// routes it is on. Made on first use; owned by the field. The two flags stop a
	// failed attempt at these or dtDist from being repeated.
	TrackRouteHop* fpHops;
	int fpNHops;
	u8* fpOnRace;
	bool fpRaceTried;
	bool dtTried;

	// Seconds since GO.
	float raceSec;

	// The player's car as the field sees it: where it is on the line, and the same
	// figures as an Opponent's lineLat .. halfAcross.
	RaceCoord playerCoord;
	float playerLineDist, playerLat, playerAlongV, playerHalfAlong, playerHalfAcross;
	bool playerTracked;
	// Its collisions with the field's cars, and its drag reaction to being hit
	// (opponent_player_drag_hit), as an Opponent's.
	OpponentColl playerColl[OPPONENT_COLL_MAX];
	bool playerDragHit;
	s8 playerDragHitWho;

	// The race's traffic this frame, by traffic car index; `trafficCount` 0
	// when the race has none.
	OpponentTraffic traffic[OPPONENT_TRAFFIC_MAX];
	int trafficCount;

	// The MellowMover's friction cap for this race, carsim_mellow_mu(). 0 takes the
	// plain race's 4. This and the race flags below are set by the caller before
	// opponent_start_driving.
	float mellowMu;
	// A Street X track, which has its own steering limits (aidriver.h).
	bool shortTrack;
	// A drag race: lanes instead of a racing line.
	bool drag;
	// The race is at its countdown, set each frame: the grid revs its engines.
	bool countdown;
	// Keep every racer on the PhysicsMover: a drag or a drift (GetDefaultMovementMode,
	// 0x8021D7C8). PORT: retail also reads two flags that are not decoded, taken as 0.
	bool physicsMover;
	// A drift: every racer drives an AiDriftDriver, sliding down the line rather than
	// racing it.
	bool drift;
	// A drag's traffic lanes, from trackroute_lanes() on `line`. Set by the caller after
	// `line`; owned by the field. `lanes.lanes` is NULL in any other race.
	DragLanes lanes;
	// The race's forks, from trackroute_forks() on `line`; set and owned as `lanes` is.
	// NULL in a drag or where the race has none. `forkAfterSec` is the track's own
	// figure (TrackInfo +0xE4, trackdb.h).
	TrackForks* forks;
	float forkAfterSec;
	// Where to log what the racers decide; from opponent_start_driving.
	void (*log)(const char* msg);
} OpponentField;

// The starting value of retail's one global random state (0x8046D0A8). Keep one state for
// the whole session and pass it to every build: a fresh seed per race would put up the
// same field every time.
#define OPPONENT_RNG_SEED 0x12345678u

// What the upgrade pass needs to know about the player and the race. A NULL
// OpponentMatch, or one without `bunPath`, `pdb` or `player`, leaves opponents stock.
typedef struct {
	const char* bunPath;     // GLOBAL/GLOBALB.BUN: each car's record and table
	const PerfDb* pdb;       // the parts the tables' rows name
	const RidePhys* player;  // driver 0's ride as built, its own parts fitted
	// A drag: no handling match, and drag tuning.
	bool dragRace;
	// A drift: drift tuning over each car and the drift's physics.
	bool driftRace;
	// +0x58, Street X: TuneForShortTrack over each racer's ride.
	bool shortTrack;
	// +0x78, the race's AI skill 0..2: the DriftStabilizer's strength.
	int aiSkill;
	// Not a career session: a drag's AI racers then shift by `aiSkill` (see
	// kShiftSpeedMultipliers).
	bool quickRace;
	// The career stage's performance figure, 0..10, for STAGE entries. Below 0 when it
	// is not known: the pick then matches the player and the car stays stock.
	float stageParam;
	// Debug (DbgFieldCar): random picks are this car folder instead, "" for off.
	char forceCarDir[16];
} OpponentMatch;

// Fills `f` from a career event's roster. Returns the number of opponents built, 0 for an
// event with none. `playerCarType` and `difficulty` (0..2) come from the career. `rng` is
// the session's random state, advanced in place. `match` and `log` may be NULL.
int opponent_build(OpponentField* f, const EventRec* ev, const CarDb* db,
	int playerCarType, int difficulty, u32* rng, const OpponentMatch* match,
	void (*log)(const char* msg));

// One random Quick Race driver name (retail GetRandomCharacterNames, 0x80119BD0).
const char* opponent_random_character_name(u32* rng);
// `n` of them, no two the same.
void opponent_random_character_names(const char** out, int n, u32* rng);

// Works out a career race's grid, setting every opponent's `slot`, and returns the
// player's position. `kind` is by event type:
//   1, D-Day: the player first, the AI behind in roster order;
//   2, Street X or drift: the AI first, the player last;
//   3, circuit, sprint or drag: as 1, then the player swaps with a random driver,
//      possibly themself.
// On the later tracks of a multi-track event the player then takes `prevPlace`, where
// they finished the last one, swapping with whoever is there; 0 for none.
// (DetermineStartingPositions 0x8011ADBC, RandomizePlayerStartPositions 0x8011B07C,
// ForcePlayerToBeInThisStartPosition 0x8011ACB0.)
int opponent_career_grid(OpponentField* f, int kind, int prevPlace, u32* rng);

// Builds a Quick Race field (retail AddAIOpponentCars, 0x8011A664): `count` opponents with
// random names, in random cars upgraded to the player's measure, with skills drawn for
// `strength` (the Quick Race difficulty, 0..2). With two or more, the last drives the same
// car as the one before it. `startKind` is 2 or 3 as in opponent_career_grid;
// `*playerSlot` gets the player's grid position. Returns the number built.
int opponent_build_quickrace(OpponentField* f, int count, const CarDb* db,
	int playerCarType, int strength, u32* rng, int* playerSlot,
	const OpponentMatch* match, int startKind, void (*log)(const char* msg));

// PORT: builds a LAN race's field: the other racers' cars, each dressed as its owner has
// it and on the grid place the server gave it. No AI and no upgrades; the physics only
// carries a car between its owner's states. Returns the number built, leaving out any car
// not in `db`.
typedef struct {
	int carType;
	const unsigned int* ride;   // CARPARTDB_SLOTS + 1 hashes, or NULL
	float camber;
	int sndEng, sndTrans, sndTurbo;
	const char* name;
	int slot;                   // its grid position, 1-based
	int console;
} OpponentRemote;
int opponent_build_remote(OpponentField* f, const OpponentRemote* r, int n,
	const CarDb* db, void (*log)(const char* msg));

// Builds free roam's racers (retail AddRandomEncounterCars, 0x8011A7D8): `count` cars with
// random names, matched to the player and dressed at random, SUVs if the player drives
// one. All start inactive; encounter.c places them.
int opponent_build_encounter(OpponentField* f, int count, const CarDb* db,
	int playerCarType, int strength, u32* rng, const OpponentMatch* match,
	void (*log)(const char* msg));

// PORT: picks a car type for one of the free-roam map's racers (encounter.h, Roamers), the
// same way. -1 when nothing in the table fits.
int opponent_pick_roam_car(const CarDb* db, int playerCarType, u32* rng);

// Loads the stock car CARS/<dir>.nfsc from `dataRoot` for every opponent with no model
// yet. The caller first assembles the ones it can from their rides; any left here lose
// their ride and are drawn stock. Opponents in the same stock car share a model, one whose
// car will not load borrows the first that did, and one with nothing to borrow is not
// drawn. Returns how many models it loaded.
int opponent_load_models(OpponentField* f, const char* dataRoot,
	void (*log)(const char* msg));

// Puts opponent `i` on the ground at `pos` facing `yaw`. With `w` NULL the position is
// used as given instead of being dropped onto the surface.
void opponent_place(OpponentField* f, int i, const CarSimWorld* w,
	const float pos[3], float yaw);

// Gets the drivers ready once the field is on the grid: each one's class, skill and
// starting offset, and the route's speed profile for its car. `db` gives the fleet's
// measure range and may be NULL.
//
// difficulty_load() must have run first. Without it every driver gets the skill-9 figures
// and the whole field races flat out together.
void opponent_start_driving(OpponentField* f, const CarDb* db,
	const RaceRoute* route, void (*log)(const char* msg));

// One frame of the field: every driver decides where to go and how fast, and its car is
// stepped. `racing` false holds the grid still through the countdown. `player` is the
// player's car, for the resets and collisions to look out for; it may be NULL.
void opponent_update(OpponentField* f, const RaceRoute* route,
	const CarSimWorld* w, const CarSim* player, bool racing, float dt);

// Describes traffic car `k` for this frame's opponent_update. Set `trafficCount` and call
// it for every car up to that count.
void opponent_set_traffic(OpponentField* f, int k, const CarSim* sim,
	const RaceCoord* coord, bool on);

// Tells the field that the player's car has hit opponent `i`, which puts it back on the
// PhysicsMover for 5 s. A knock from another AI car does not.
void opponent_player_contact(OpponentField* f, int i);

// Tells the field that opponents `a` and `b` have hit each other, for their next think.
#define OPPONENT_HIT_PLAYER (1u << 31)
void opponent_car_contact(OpponentField* f, int a, int b);

// In a drag, how the player's car reacts to being hit while the AI drives it (main.c's
// drag pilot). Call once a frame after the controller's think. True while the reaction
// runs: the caller then clears its excluded lanes and its lane change, and `*lane` is the
// lane to take, or -1 to leave it.
bool opponent_player_drag_hit(OpponentField* f, const RaceRoute* route, const CarSim* player,
	int* lane);

// Drives the player's car to a stop once it has finished (AIGoalPark). Call `begin` on the
// frame it finishes, then the other once a frame after opponent_update: `pt` is the point
// to steer at, `ahead` metres on, `*lateral` how far right of its drive target the car is,
// and `*choice` (may be NULL) its offset off the line, which only moves to miss another
// car. False when the player's car is not being tracked.
void opponent_park_player_begin(OpponentField* f, const CarSim* player);
bool opponent_park_player(OpponentField* f, const RaceRoute* route, const CarSim* player,
	float ahead, float dt, float pt[2], float* lateral, float* choice);

// The car is fresh off a reset: draw it every other frame and let nothing hit it.
static inline bool opponent_blinking(const Opponent* o) {
	return o->blinkSec > 0.0f;
}

// How far opponent `i` has got along the route, in metres. 0 when it is not driving.
float opponent_distance(const OpponentField* f, int i);

void opponent_free(OpponentField* f);

// Getting unstuck, shared with encounter.c's free-roam racers. The figures are the
// GameCube game's own.
#define OPPONENT_UNSTUCK_LIFETIME   5.0f    // the action's lifetime, 0x80317BCC
#define OPPONENT_UNSTUCK_DESIRED  (-15.0f)  // a racer's speed backing out, 0x80316744
#define OPPONENT_UNSTUCK_GOAL_M    75.0f    // GetGoalFuturePoint's reach (opponent.c)
#define OPPONENT_STUCK_SAMPLE_SEC   1.5f    // the 6000-tick timer at +0x740
#define OPPONENT_STUCK_AVG_SPEED    0.2f    // 0x80317BB8
#define OPPONENT_STUCK_PLAYER_DIST 50.0f    // 0x80317BB4
#define OPPONENT_BLINK_SEC          2.0f    // Car::StartBlinking, 0x8033A558
// Which way the car points relative to the road (retail AIAction::
// GetHeadingClassification). `p` / `d` are the line's point and direction beside the car,
// `eL` / `eR` the road's edges as metres right of the line.
int opponent_heading_class(const CarSim* c, const float steerTo[2], const float p[2],
	const float d[2], float eL, float eR, bool checkSteer);
// Whether to start getting unstuck, whether it has worked, and whether to give up.
// `outside` is metres outside the road, negative inside. The grace period after GO is the
// caller's to check.
bool opponent_unstuck_score(const CarSim* s, float outside, int headCls, float sinceReset,
	float sinceUnstuck);
bool opponent_unstuck_done(const CarSim* s, const float goal[2], float sinceReset,
	float unstuckSec);
bool opponent_unstuck_failed(const CarSim* s, int headCls, float unstuckSec);


// Avoiding other cars, shared with encounter.c's free-roam racers (retail
// AIActionAvoidAvoidable). opponent.c explains how the paths are modelled. Figures with an
// address are the GameCube game's own.
#define OPPONENT_AVOID_HORIZON     3.0f     // MakeNewChoice / IsDriveable, 0x8031637C
#define OPPONENT_AVOID_HOLD_SEC    0.5f     // a new choice is kept this long, 0x80317374
#define OPPONENT_AVOID_STEPS       10.0f    // the road's width in this many steps, 0x80317378
#define OPPONENT_AVOID_STEP_MIN    1.0f     // but never under a metre, 0x8031737C
#define OPPONENT_AVOID_RATE_MIN    0.05f    // DrivingChoiceMinLateralSpeed, 0x8046CE44
#define OPPONENT_AVOID_RATE_MAX    0.151f   // 0x80317380
#define OPPONENT_AVOID_RATE_STEP   0.05f    // 0x80317384
#define OPPONENT_AVOID_BACK_SEC    0.75f    // TryAndDriveBestLine, 0x80316378
#define OPPONENT_AVOID_BACK_RELV   0.1f     // 0x80316374
#define OPPONENT_AVOID_PLAYER_PAD  -0.5f    // DoWeCareAboutThisAvoidable, 0x80317000
#define OPPONENT_AVOID_TRAFFIC_PAST -10.0f   // 0x803168E0
#define OPPONENT_AVOID_LIST_MAX    15
#define OPPONENT_AVOID_SAMPLES     20
#define OPPONENT_AVOID_PLAN_SPEED  10.0f
#define OPPONENT_AVOID_SIDE_PAD    1.0f
#define OPPONENT_AVOID_NEAR_M      100.0f
#define OPPONENT_AVOID_PACE_EPS    0.001f   // 0x80316934
#define OPPONENT_AVOID_PACE_GAP    3.0f     // 0x80316930
#define OPPONENT_AVOID_PACE_CLOSE  0.25f    // -0.25 at 0x8031693C
#define OPPONENT_AVOID_PACE_MIN    20.0f    // 0x80316944
#define OPPONENT_AVOID_DONE_PAD_SEC 2.0f     // 0x803168A4

// One nearby car, as a path to be avoided: at each sample time, metres down the line from
// where the racer is now and metres right of the line.
typedef struct {
	float d[OPPONENT_AVOID_SAMPLES], l[OPPONENT_AVOID_SAMPLES];
	float halfAlong, halfAcross;
	int   id;           // as Opponent.avoidWho
	float relD, relL;   // NearbyAvoidableList's relative D and L
	float speed;        // its speed down the line
	// Already within the padded box of the racer, and how far apart the two paths
	// start across the line (PORT, see AVOID_SIDE_PAD).
	bool  close;
	float sep;
} OpponentAvoidCar;

// Everything one racer weighs up when choosing its offset.
typedef struct {
	OpponentAvoidCar car[OPPONENT_AVOID_LIST_MAX];
	int n;
	// The racer's own run down the line at each sample, the range of offsets the road
	// leaves it there, and its footprint.
	float d[OPPONENT_AVOID_SAMPLES], lo[OPPONENT_AVOID_SAMPLES], hi[OPPONENT_AVOID_SAMPLES];
	// How far its fork's branch shifts its offsets there.
	float sh[OPPONENT_AVOID_SAMPLES];
	bool road;
	float halfAlong, halfAcross;
	// TryAndDriveBestLine's soonest time for the racer and a nearby car to meet.
	float minT;
} OpponentAvoidScene;

// The time in seconds of sample `k`.
float opponent_avoid_sample_sec(int k);
// When a path that starts at offset `from` and moves to `goal` at `rate` first meets one
// of the scene's cars (`*who`); past the horizon when it meets none.
float opponent_avoid_hit_time(const OpponentAvoidScene* sc, float from, float goal, float rate,
	int* who);
// Looks for an offset between `minL` and `maxL` that stays clear for `horizon` seconds,
// and makes it the choice (`goalL`, `latRate`, `choiceSec`). `curL` is the drive target's
// offset now. False when there is none.
bool opponent_avoid_offset(const OpponentAvoidScene* sc, float minL, float maxL, float curL,
	float* goalL, float* latRate, float* choiceSec, bool preferLeft, float horizon);
// How fast to go when there is no clear way round `c`. A huge figure means no limit, which
// is always the answer for a traffic car.
float opponent_avoid_pace(float avoidT, float alongV, float fwdAccel, float speed,
	const OpponentAvoidCar* c);

// Accident recovery, for a car on its side or roof: fewer than two wheels down and tilted
// more than 45 degrees. The car asks for no speed, and OPPONENT_ACCIDENT_RESET_SEC in it
// asks to be reset. It ends then, or once the car is upright on four wheels. Only getting
// unstuck takes priority over it (retail AIActionAccidentRecovery, 0x80011FE8).
#define OPPONENT_ACCIDENT_UPRIGHT   0.707f  // 0x803167D4 / 0x803167E0
#define OPPONENT_ACCIDENT_RESET_SEC 5.0f    // 0x8031683C
// Runs one step of it for `o`. True while it is active, when every speed asked is 0.
bool opponent_accident_step(Opponent* o, float dt);

// What a racer does about a race car it has just touched: moves its choice (`*goalL` /
// `*latRate`) clear of it and returns the speed to ask for, 1e9 for no limit. The other car
// is at `theirL`, `relD` metres ahead. `headCls` is the racer's opponent_heading_class,
// `player` the player's car if that is the one touched, and `floorOn` whether it may be
// held to a floor under the player's speed (not in a race's first 10 s) (retail
// AIActionIJustGotHit, 0x80011B20).
float opponent_hit_step(const CarSim* s, float myL, float myHalfAcross, float myHalfAlong,
	float* goalL, float* latRate, float theirL, float theirHalfAcross, float theirHalfAlong,
	float relD, int headCls, const CarSim* player, bool floorOn);
#define OPPONENT_HIT_FLOOR_SEC 10.0f   // 0x803167D0
