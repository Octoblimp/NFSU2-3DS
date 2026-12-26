// The car physics: everything that decides how a car moves, for the player, the AI racers
// and (as bodies to hit) traffic and loose props.
//
// This is retail's car model, ported from the GameCube Speed.elf with the same components,
// order, constants and per-car data. docs/retail_car_physics.md is the write-up; carsim.c
// names the retail function each piece comes from.
//
//   * The PhysicsMover, the full model: a 3D rigid body, four wheels on suspensions, engine
//     and drivetrain, stepped in Euler substeps of at most 0.0044 s.
//   * Each suspension is a spring and damper on the surface under its own wheel; tyres have
//     slip, load sensitivity, a friction cap and brake lock; the engine has torque and
//     braking curves; the gearbox uses retail's shift points.
//   * Steering has the player's speed-sensitive lock and rate, then Ackermann angles.
//   * Hits on walls, ground, cars and props use retail's contact impulse.
//   * The MellowMover, the cheaper model an AI racer switches to away from the player: the
//     same body and springs with simpler tyres and engine (carsim_set_mellow).
//
// The per-car data is the CarPhysicsInfo block of the shipped car record (CarPhysInfo in
// cardb.h). Deliberate differences from retail are marked PORT.
#pragma once

#include <stdbool.h>

#include "cardb.h"
#include "trackpoly.h"

// How the simulation asks about the world: function pointers, so the physics needs no
// world.h and can be tested on a flat plane. main.c passes the real ones.
typedef struct {
	// Finds the highest drivable surface under each of `n` points, ignoring anything above
	// `zMax`. `xy` is n interleaved pairs. Per point it writes the height, whether there
	// was any ground at all, the unit up-facing normal of the face (3 floats) and the
	// eTerrainType (1 = road; outTerrain may be NULL). Returns how many were found.
	//
	// Batched because each query scans a section's triangles, and a car asks about four
	// wheels and four body corners every frame.
	int (*groundProbe)(void* ctx, const float* xy, int n, float zMax,
		float* outZ, bool* outHit, float* outN, signed char* outTerrain);

	// Keeps a car-shaped footprint, moved from `from` to `to`, out of the walls by
	// correcting `to`'s XY in place. When it returns true it also writes the XY normal of
	// the surface that pushed hardest and where on the footprint it pushed, as an offset
	// from the centre (`outArm`), which is what lets the hit turn the car.
	bool (*collide)(void* ctx, const float from[3], float to[3], float yaw,
		float halfLength, float halfWidth, float* outNx, float* outNy,
		float outArm[2]);

	void* ctx;

	// The track polygons the body collides with: every surface in `box` (min x, min y,
	// max x, max y), at most `max`, as ids for `trackPoly` and boxes of 4 floats each
	// (retail TopologyTree::BuildTrackPolygons). If this is NULL or returns < 0 (no
	// topology), the body falls back to the ground planes and `collide` (PORT).
	int  (*trackPolys)(void* ctx, const float box[4], u32* ids, float* boxes, int max);
	bool (*trackPoly)(void* ctx, u32 id, TrackPoly* out);
} CarSimWorld;

// One frame of driver input. Pedals are 0..1 so an analogue control works; `steer` is
// -1..1, positive to the left, matching the world's counter-clockwise yaw.
typedef struct {
	float steer;
	float throttle;
	float brake;       // also reverse, from a standstill (RealDriver)
	bool  handbrake;
	bool  shiftUp;     // pressed this frame; read with a manual box only
	bool  shiftDown;
	bool  racing;      // past GO in a race, or in free roam (retail's race stage 4)

	// An AI driver sets the steering angle itself and skips the player's lock and rate,
	// since its own tables have done that job (PsychoDriver::Drive 0x8001FBEC). With
	// `steerIsAngle` set, `steer` is ignored and `steerAngleU16` is used, 65536 to the turn.
	bool  steerIsAngle;
	u16   steerAngleU16;

	// An AI driver works the pedals and gears itself too. With `aiDriver` set, `throttle`
	// and `brake` are used as they are (brake never becomes reverse) and `gear` is the gear
	// it wants: -1 leaves it to the automatic box, 0 is reverse.
	bool  aiDriver;
	int   gear;
} CarSimInput;

// Where on the body something touched it, for the AI: a side when the contact is past 0.95
// of the half-width, otherwise front or behind. Retail's numbering
// (AIAction::GetCollisionClassification 0x8000E564).
#define CARSIM_TOUCH_FRONT  0
#define CARSIM_TOUCH_BEHIND 1
#define CARSIM_TOUCH_LEFT   2
#define CARSIM_TOUCH_RIGHT  3
// PORT: seconds a side still counts as touched after its last contact. Retail instead keeps
// a Collision for as long as the two bodies' boxes stay close.
#define CARSIM_TOUCH_GAP 0.25f
// CarSim::touchWith when it was a wall and not a car.
#define CARSIM_TOUCH_WALL (-1.0f)

// ---- retail's components (internal; carsim.c owns every field)

#define CARSIM_WINDOW_MAX 33

// The most vertices a collision hull may have (carhull.h's CARHULL_MAX_VERTS).
#define CARSIM_HULL_MAX 64

// A running average over the last `length` seconds of samples (retail AverageWindow).
typedef struct {
	float value[CARSIM_WINDOW_MAX];
	float time[CARSIM_WINDOW_MAX];
	int   cap, idx, oldest, count;
	float sum, avg, length;
} CarSimWindow;

// One wheel. The offsets are the retail Wheel's.
typedef struct {
	// state
	float angle, w;           // +0x24 / +0x28
	// geometry and data
	float pos[3];             // WheelInfo position, record frame
	float radius;             // m
	const float* tire;        // TireInfo, 5 floats
	// auxiliaries
	float rowC[2][2];         // car-frame fwd / side (the +0xb0 matrix, xy)
	float fwd[3], side[3], up[3], wpos[3];   // the +0x70 world matrix
	float cvel[3];            // +0xf0 contact velocity
	float gpt[3], n[3];       // +0x13c ground point, +0x14c ground normal
	float T;                  // +0x108 drive + brake torque
	float g;                  // +0x120 smoothed ground torque
	float s;                  // +0x118 longitudinal slip
	float slip;               // +0x168, the same slip as last worked out
	float Flong, Flat, Fz;    // +0x124 / +0x128 / +0x160
	float F[3];               // +0x12c world force
	float gripUse;            // +0x16c, force over the friction cap, 0..1
	// +0x100 / +0x104, for the skid sound: forward slip while the tyre slides (else 0), and
	// the contact's sideways speed.
	float sndSlip[2];
	float brake, ebrake;      // +0x174 / +0x178
	float grip1, grip2, grip3;    // +0x17c / +0x180 / +0x184, factors on the friction
	float longScale, latScale;    // +0x18c / +0x190, factors on the two forces
	int   locked, dir, sliding, onGround;
	// eTerrainType under the wheel, from the last probe that hit; the sounds read it
	// (Wheel::CheckTerrain 0x801CF40C). Retail's drag-race override to ROAD is not ported.
	int   terrain;
} CarSimWheel;

// One suspension, FL FR RR RL like the wheels. The offsets are the retail Suspension's.
typedef struct {
	const float* info;        // SuspensionInfo, 8 floats
	int   partner;            // the wheel across the axle, for the anti-roll bar
	float x, xdot, F;         // +0x1c / +0x20 / +0x24: travel, its rate, the force
	float preload;            // +0x80
	float attach[3];          // +0x84, from the CG
	float wcpos[3];           // +0x28, wheel centre from the CG
	int   onGround;           // +0x78
} CarSimSusp;

// The ground under one probe point, kept between probes.
typedef struct {
	float p[3], n[3];         // a point on the surface and its normal
	bool  valid;
} CarSimPlane;

// The most track polygons kept near the car, and the most tested against its hull at once
// (retail's limits: BuildTrackPolygons, CreateTrackPolygonCollisionBodies).
#define CARSIM_TP_MAX       160
#define CARSIM_WITNESS_MAX  48

// One car-against-track-polygon pair (retail CollisionBodyWitness): the polygon, which of
// the car's two shapes it is tested with, and the last closest-point answer.
typedef struct {
	TrackPoly poly;
	u32   id;
	int   wnv;            // vertices in the polygon's collision shape, 3 or 4
	float lastPos[3];     // GJKWitness +0xc: where the car was for `dist`
	float dist;           // +0
	float pa[3], pb[3];   // +0xac / +0xbc: the closest points, world
	float hitAt;          // its Collision's last impulse, on `clock`; < 0 none
	u8    box;            // tested with the hull's bounding box, not the hull
	u8    colliding, deep, resolves;
} CarSimWitness;

// A car's whole simulated state. Callers read the first two groups; the rest belongs to
// carsim.c except where a field says its owner sets it.
typedef struct {
	// ---- pose, the part the renderer and the camera read
	float pos[3];      // ground contact under the CG at ride height, world m
	float yaw;         // rad, 0 = facing world +X (the model's own front)
	float pitch;       // rad, nose-up positive
	float roll;        // rad, right-side-down positive
	float rot[3][3];   // rows: the car's forward, left and up axes in world
	float origin[3];   // the record origin: where the model is drawn from

	// ---- readouts for the HUD, the camera and the debug overlay
	float vel[3];      // world m/s at the CG
	float speed;       // horizontal speed, m/s
	int   gear;        // -1 reverse, 0 neutral, 1..numGears
	float rpm;         // smoothed, as retail's tachometer reads it
	bool  shifting;
	bool  onGround;    // any wheel down
	float lastImpact;  // speed into the last wall or ground hit, m/s
	bool  resetRequest;    // on its roof and stopped for 1 s: the owner should reset it

	// ---- the car this is configured for
	CarPerf    perf;
	CarChassis chassis;
	float      topSpeed;   // m/s: the gearing at redline, capped by the governor

	// ---- retail state (carsim.c)
	float cpi[CARPHYS_CPI_SIZE / 4];   // CarPhysicsInfo, as floats
	s8    boostFlag;   // from the car record: raises the governed speed by 3%
	float cg[3];       // centre of gravity, record frame
	float hRest;       // CG height above the ground at rest
	// The collision hull the body meets the world with, in model space; NULL and 0 when the
	// car has none, and the record's body box is used.
	const float* hull;
	int   hullN;

	// RigidBody: position of the CG, momentum, angular momentum; velocity, spin, and the
	// force and torque gathered for the substep. World space; tonnes, kN, metres.
	float rbPos[3], P[3], L[3], damping;
	float rbVel[3], w[3], F[3], T[3];
	float mass, invMass, Iinv[3], IinvZ[3];
	int   zdamp, flag13c, flag140;
	float g, yawClamp, governor, govBoost;
	// The catch-up boost, set by the owner (retail's DecideBoostFactor). It scales engine
	// torque, grip and the governed speed; anything under 1, including unset, reads as 1.
	float catchup;

	CarSimWheel wheel[CARPHYS_WHEELS];
	CarSimSusp  susp[CARPHYS_WHEELS];
	CarSimPlane plane[CARPHYS_WHEELS * 2];   // 4 wheels, 4 body corners
	int   corner[CARPHYS_WHEELS];            // which body point each body slot probes
	// How hard each wheel bottomed out this frame: the ground-penalty impulse, summed over
	// the substeps. Read by carsim_bottom_out.
	float bottomPen[CARPHYS_WHEELS];
	// The hydraulics. hydBounce / hydExtend are the driver's input per corner, 0..1: bounce
	// strength and how far up it is asked to be (carsim_set_hydraulics). hydExt is each
	// corner's extension in metres (at most 0.2), hydState is 0 down, 1 held up, 2 rising,
	// 3 lowering, and hydFired marks the corners a bounce kicked this frame.
	float hydBounce[CARPHYS_WHEELS], hydExtend[CARPHYS_WHEELS];
	float hydExt[CARPHYS_WHEELS];
	int   hydState[CARPHYS_WHEELS];
	int   hydFired[CARPHYS_WHEELS];
	// Backfire detection (carsim_backfire): the gear and whether the clutch was engaged at
	// the last look, whether a neutral rev is armed, and when the gear last changed (on
	// `clock`).
	int   bfGear, bfEngaged, bfArmed;
	float bfAt;

	// Engine
	float engW, engThr, engMult, engExt;
	int   limiter;
	// A drag race's engine heat (carsim_set_heat): -1 while it is not building, 0..1.2 while
	// it is, 2 once the engine has blown.
	float heat;
	// Turbo pressure (Engine::ComputeTurboPressure): the car's peak value (0 without a
	// turbo), the boost now, the state (0 at rest, 1 building, 2 the blow-off's wobble),
	// and the wobble's start, clock and last turn.
	float turboMax, turboBoost;
	int   turboState;
	float turboFrom, turboT, turboLast;

	// DriveTrain
	float clutch, diffW, clutchT, rpmSlip, split;
	int   dtGear, desired, clutchState, dtShifting, driverGear;
	float mod78, mod7c, mod80;
	float up[10], down[10];
	u32   rng;
	// Drag racing and shift tuning (carsim_set_drag, carsim_set_shift_tuning):
	// modLo/modHi are the ranges the random shift modifiers mod78 / mod7c / mod80 are drawn
	// from ([0] up, [1] down, [2] third's up); shiftRangeMul and clutchMul scale the
	// perfect-shift range and the clutch speed; carClass is 0 the fastest to 3. shiftBonus
	// is what the last upshift earned, bonusAt when it began to pay (on `clock`, 0 while it
	// does not). shifts / perfectShifts are totals for the results screen.
	bool  drag;
	float modLo[3], modHi[3];
	float shiftRangeMul, clutchMul;
	int   carClass;
	float shiftBonus, bonusAt;
	int   shifts, perfectShifts;
	// The start line (carsim_set_start_line): the box held in neutral with the brake on, the
	// throttle free to rev. launchTicks is the drag launch timer in 1/4000 s. drvThr, below,
	// is last step's throttle, which limits how fast a drag's neutral rev can rise.
	bool  startLine;
	int   launchTicks;
	// The dyno (carsim_set_dyno): the body is held in place while its momentum runs on, so
	// the car's speed is the rollers'. PORT: height and attitude are held too.
	bool  dyno;
	float dynoXY[2];
	float dynoZ;
	float dynoRot[3][3];
	// PORT: the rollers' own drag while a pull coasts down, m/s^2, else 0
	// (carsim_set_dyno_drag).
	float dynoDrag;
	float drvThr;
	// A drag race's car wrecked by a crash; carsim_set_drag clears it (Car+0x964).
	bool  totaled;
	// The drift (carsim_set_drift): the flag, and the race's AI skill 0..2, which picks how
	// strongly every car is stabilised. yawAccel is the change in yaw rate over the last
	// frame, prevWz the yaw rate it was taken from.
	bool  drift;
	int   driftSkill;
	float yawAccel, prevWz;

	// Aerodynamics
	float aeroThr, aeroDown;

	// PhysicsMover / CarState
	float thr, brakeIn, ebrakeIn, ebrakeRecovery;
	float vfwd, speedAbs, rpmSmooth;
	int   wheelsDown, reverseFlag;
	// The handling mode: 0 with Stability Control on, 1 with it off. carsim_init sets 1; the
	// owner sets the player's choice, and gives every AI racer in a race the same.
	int   controlMode;
	// The gearbox: 0 automatic, 1 manual (carsim_set_transmission).
	int   transmission;
	int   dousing;
	float roofTimer;
	bool  touching;
	// The dampening mode (Car::SetDampenMode 0x80223FF4): 1 after a wild hit, the only mode
	// in which an impulse turns the car at its full inertia; 2 while something touches the
	// body; 0 otherwise. dampenQuiet is how long mode 1 has been calm on four wheels (< 0
	// while not counting). contacts is how many things the body touched last frame.
	int   dampenMode;
	float dampenQuiet;
	int   contacts;
	// Count of wild car-to-car hits. The owner watches it change to start the crash camera.
	unsigned wildHits;
	// Contact per side of the body, for the AI (index CARSIM_TOUCH_*). touchStart is when
	// the current run of contact began and touchLast when it last touched, both on `clock`;
	// touchLast < 0 means not since the car was placed. touchX is where across the car the
	// last touch was (+ to the right), and touchWith the other car's speed, or
	// CARSIM_TOUCH_WALL.
	float touchStart[4], touchLast[4];
	float touchX[4], touchWith[4];
	float ugly;        // length of the last substep, s; rates are taken over it
	float clock;       // seconds simulated; every "on `clock`" time above is on this
	// When the body last hit another car, a prop or a wall, on `clock`. For a moment after
	// it the steering lock is reduced (CalculateMaxSteering).
	float yawHitAt;
	// Theoretical top speed, m/s: where the gears' acceleration falls under the drag, capped
	// at the governor (RidePhysicsInfo::GetTheoreticalTopSpeed 0x801C8FE0).
	float theoTop;

	// The nitrous bottle, in ticks of 1/4000 s: its size, one shot, what is left, and when
	// it was opened (on `clock`, 0 while shut). nosLevel is the level burning this step.
	int   nosCap, nosShot, nosLeft, nosOnAt;
	int   nosLevel;

	// Each rim spinner's angle (rad) and spin rate; it lags its wheel (Car::UpdateSpinners).
	float spinnerAngle[CARPHYS_WHEELS], spinnerRate[CARPHYS_WHEELS];

	// PlayerSteering: the steering angle (65536 to the turn), what it was worked out from,
	// and the two front wheels' angles, rad.
	u16   steerU16;
	float steerLastIn, steerLastMax;
	int   slideState;
	CarSimWindow winA, winB;
	float steerFL, steerFR;

	// MellowMover: the cheaper mover an AI racer runs on away from the player
	// (carsim_set_mellow). While `mellow` is set the wheel, suspension and gear fields above
	// hold its state too; these are the rest.
	int   mellow;
	float mlRating;           // Mellovator +0x144, the friction rating
	float mlRpm;              // +0x120
	float mlBrake;            // +0x12C
	float mlMu;               // ResolveForces' friction cap for this race
	float mlFc[CARPHYS_WHEELS][2];   // +0x70, each tyre's force, wheel frame
	float mlPen[CARPHYS_WHEELS];     // +0xD0, how far past the bump stop
	// The front wheels' angle as drawn, degrees: both movers turn it toward steerU16 at 120
	// degrees a second.
	float mlSteerVis;
	// Factors on drag and downforce that only the MellowMover changes; 1 otherwise.
	float aeroScale, aeroSurf;

	// Track-polygon collision (carsim.c, "Track polygons"). The hull's bounds from the CG:
	// its box, radius, the two slab heights the polygon check reads (below and above), and
	// the box's middle.
	float tpMin[3], tpMax[3], tpR, tpBelow, tpAbove, tpCentre[3];
	// The pose, velocity and length of this frame's move, which a collision backs up along,
	// and the world box's middle at its start, which tells which side of a two-sided
	// polygon the car came from.
	float mvRot[3][3], mvPos[3], mvVel[3], mvDt, mvCentre[3];
	// The polygons near the car: the area they were gathered for, their ids and boxes.
	// tpN < 0 until the first fill.
	float tpBox[4];
	int   tpN;
	u32   tpId[CARSIM_TP_MAX];
	float tpBoxes[CARSIM_TP_MAX][4];
	CarSimWitness wit[CARSIM_WITNESS_MAX];
	int   witN;
	// Whether an AI or traffic drives this car (from the last step). It decides which shape
	// is used when two cars meet.
	bool  aiDriven;
	// The last step's input, kept so the mover can be run again after another car backs this
	// one up (carsim_car_contact); and whether the last step was a carsim_traffic_pose,
	// which has no mover to run.
	CarSimInput mvIn;
	bool  posed;
} CarSim;

// Points the simulation at one car and parks it at (`pos`,`yaw`). `phys` is the
// car's retail physics block; when it is NULL or invalid the 350Z's block is
// used, so a missing table yields a stand-in car and not a dead one. `perf` and
// `chassis` are kept for the HUD and the camera, with the same fallback.
void carsim_init(CarSim* s, const CarPerf* perf, const CarChassis* chassis,
	const CarPhysInfo* phys, const float pos[3], float yaw);

// Advances one frame, as PhysicsMover::Move: Euler substeps of at most 0.0044 s.
void carsim_update(CarSim* s, const CarSimInput* in, const CarSimWorld* w, float dt);

// Puts the car upright on the surface under `pos` (a ground point) facing `yaw` and stops
// it: for a spawn, a reset or a teleport.
void carsim_place(CarSim* s, const CarSimWorld* w, const float pos[3], float yaw);

// Picks the gearbox: 0 automatic (what carsim_init leaves), 1 manual. A manual box starts
// in the gear the car is in and moves a gear at a time by CarSimInput.shiftUp / shiftDown
// (RealDriver::SetTransmission 0x800256D0).
void carsim_set_transmission(CarSim* s, int manual);

// Drag mode: on, the box may shift up at the limiter instead of the redline, and upshifts
// are scored; off clears the score and the heat (TheRaceParameters+0x40).
void carsim_set_drag(CarSim* s, bool on);
// How the car shifts: its class (0..3, 0 the fastest), the scales on the perfect-shift range
// (by difficulty) and on the clutch speed (AI racers), and the ranges its random shift-point
// offsets are drawn from (lo/hi [0] up, [1] down, [2] third's up; NULL for -100..0).
// carsim_init sets class 3, both scales 1 and the default ranges.
void carsim_set_shift_tuning(CarSim* s, int carClass, float rangeMul, float clutchMul,
	const float lo[3], const float hi[3]);
// Drift mode, with the race's AI skill 0..2 (TheRaceParameters+0x44). In a drift or a drag
// the steering uses the drift's input curve and counter-steer, and the tyres drop the
// stability control and rear yaw boost; a drift that is not a drag also stabilises the slide.
void carsim_set_drift(CarSim* s, bool on, int skill);
// The driver's hydraulics for the next steps: bounce strength and extension per corner, 0..1,
// FL FR RR RL. NULL for either is all zero.
void carsim_set_hydraulics(CarSim* s, const float bounce[CARPHYS_WHEELS],
	const float extend[CARPHYS_WHEELS]);
// Whether any corner is being bounced, and whether any is raised or asked to be
// (Car::AreHydraulicsBouncing 0x80224B3C, AreHydraulicsExtended 0x80224B7C).
bool carsim_hyd_bouncing(const CarSim* s);
bool carsim_hyd_extended(const CarSim* s);
// Lets engine heat build (a drag race past GO) or not. Call it every step.
void carsim_set_heat(CarSim* s, bool accumulating);
// The start line: on, the car waits in neutral with the brake on and the throttle free to
// rev; off puts it in gear (first on a manual box), and in a drag starts the 0.25 s launch
// timer (RealDriver::SetStartLineState 0x80044B08).
void carsim_set_start_line(CarSim* s, bool on);
// PORT: puts a car waiting on the start line back on its grid spot `xy` after a step.
// Retail's brake holds it there; here it would creep off as the body settles on its springs.
void carsim_hold_xy(CarSim* s, const float xy[2]);
// PORT: pulls a LAN racer's car from another console toward the state its owner last sent:
// the body's centre `pos` (rbPos), forward and up axes, velocity and spin, all world space.
// `k` is how much of the way for the pose, `kv` for the velocities; 1 snaps it there.
void carsim_net_pull(CarSim* s, const float pos[3], const float fwd[3],
	const float up[3], const float vel[3], const float w[3], float k, float kv);
// Puts the car on the dyno's rollers or takes it off: its position is held after every step
// while its momentum runs on, so speed and gears behave as if driving. On also clears the
// motion and selects neutral; off stops the car where it is (PhysicsMover::SetDynoMode
// 0x801C2B78).
// PORT: retail springs the body to an anchor and spins the undriven wheels itself; here the
// wheels keep their contact with the ground and all turn at the held body's speed.
void carsim_set_dyno(CarSim* s, bool on);
// PORT: the rollers' drag on the held car, m/s^2, for the coast-down after a pull.
void carsim_set_dyno_drag(CarSim* s, float mps2);
// Engine heat 0..1 for the temperature gauge, and whether the engine has blown.
float carsim_engine_heat(const CarSim* s);
bool  carsim_engine_blown(const CarSim* s);
// Turbo boost for the boost gauge; `*hasTurbo` (may be NULL) tells whether the car has one
// (Car::GetTurboBoost 0x802243F0).
float carsim_turbo_boost(const CarSim* s, bool* hasTurbo);
// Whether a crash has wrecked the car in a drag race.
bool  carsim_totaled(const CarSim* s);
// The bonus an upshift out of the current gear would earn at `rpm` (for the shift light), and
// the one the last upshift earned: > 0 good, 1 perfect, -1 over-revved.
float carsim_shift_potential(const CarSim* s, float rpm);
float carsim_shift_bonus(const CarSim* s);
// The RPM to shift up at in the current gear.
float carsim_optimal_shift_rpm(const CarSim* s);
// The same two for gear `g` in the drivetrain's numbering (0 R, 1 N, 2 first), for the drag
// tachometer, which asks about the gear it showed the frame before.
float carsim_shift_potential_gear(const CarSim* s, float rpm, int g);
float carsim_optimal_shift_rpm_gear(const CarSim* s, int g);
// The RPM the automatic box shifts down and up at in the current gear, for the AI
// (AICarController::IsCloseToShiftingGears 0x80008E28).
void  carsim_shift_band(const CarSim* s, float* lo, float* hi);
// How far under the shift point, in RPM, an upshift out of gear `g` still earns a bonus.
float carsim_perfect_shift_range(const CarSim* s, int g);
// Re-reads mass, inertia and shift points after the caller has changed s->cpi (a drag or
// drift tune).
void carsim_retune(CarSim* s);

// Switches an AI racer between the full mover (`on` false) and the cheap MellowMover (`on`
// true), which retail uses away from the player. Pose, velocity, wheel spin, gear and revs
// carry over. `rating` is the car's performance on a 0..10 axis, which sets the MellowMover's
// tyre friction, and `mu` the cap from carsim_mellow_mu; both are ignored when `on` is false.
// Does nothing when already on that mover (Car::SetMovementMode 0x8021ED7C).
void carsim_set_mellow(CarSim* s, bool on, float rating, float mu);

// The MellowMover's friction cap for a race: lower in Street X, and on the URL courses
// (TrackInfo +0x94 race-type mask, bit 0x2000).
static inline float carsim_mellow_mu(bool streetX, u32 trackRaceTypeMask) {
	if (trackRaceTypeMask & 0x2000u) return 3.2f;
	return streetX ? 2.0f : 4.0f;
}

// Collides two cars that have both been stepped this frame (`dt` is that step). If their
// hulls touch, both are backed up to where they first met, or pushed apart if they never
// were apart, given retail's two-body impulse, and moved on again over the time taken back.
// Returns true when they were touching. Call it once per pair, after both cars'
// carsim_update (or carsim_traffic_pose).
bool carsim_car_contact(CarSim* a, CarSim* b, float dt);

// The distance between the two cars' hulls as they stand, 0 when they meet.
float carsim_car_distance(const CarSim* a, const CarSim* b);

// A loose prop a car pushes (a barrel, sign or bin; smokeable.c), as the collision code sees
// it. smokeable.c fills it from its body; carsim_prop_contact() resolves the pair and writes
// back the momenta, velocities, pose and anchor state.
typedef struct {
	float pos[3];        // the centre of gravity, world
	float rot[3][3];     // rows: the body's own x, y and z axes, world
	float lo[3], hi[3];  // its box, from the centre of gravity along rot
	float cg[3];         // the centre of gravity in the model's own space
	float P[3], L[3];    // momentum, angular momentum
	float vel[3], w[3];  // velocity and spin, worked out from the momenta
	float invMass;       // the RigidBody's 1/mass
	float invI[3][3];    // and inverse inertia, body space
	float anchor;        // how firmly it is fixed down; it is immovable until this is 0
	float bounce, friction;
	bool  awake;         // impulses act on it only while set
	bool  woke;          // set when this contact woke it (Awaken)
	bool  anchorGave;    // and when it broke the anchor
	// What the collision sounds read and write (colsfx.c).
	u32   serial;        // which prop this is, never 0 (smokeable.c reuses the slot)
	u8    category;      // SmokeableInfo +0xD8, the kind of prop
	bool  emitted;       // its particle emitters have started
	bool  splashed;      // the barrel's splash has played
} CarSimProp;

// Collides a car with one prop, after the car's carsim_update for the frame: their boxes are
// tested, backed up to where they first touched within `dt`, and given the impulse. True when
// they touched.
bool carsim_prop_contact(CarSim* car, CarSimProp* p, float dt);
// The car's body box from above, for the props' broad test: its plan centre,
// the half-length and half-width the box reaches round it, and its height
// range (world).
void carsim_body_extent(const CarSim* s, float c[2], float* reach, float* zLo,
	float* zHi);
// That box exactly: its plan centre, its unit forward and left axes flattened, and its
// half-length and half-width.
void carsim_plan_box(const CarSim* s, float c[2], float ax[2][2], float half[2]);
// The points of the car's collision shape: the hull's vertices, or the body box's eight
// corners without a hull. From the centre of gravity, body frame, metres.
int carsim_body_point_count(const CarSim* s);
void carsim_body_point(const CarSim* s, int k, float out[3]);

// Listeners for every contact impulse, which is how the collision sounds and style points
// hear about hits (Collision::AddImpulse 0x801AB990).
//   car      the car hit, NULL for a prop against the world
//   other    the other car, or NULL
//   prop     the prop, or NULL
//   ground   for the world: the body's ground contact, not a wall
//   pos      the contact point, world
//   impulse  as retail passes it: the negative of what `car` (or the prop) takes, before it
//            is scaled down for a light car
//   slip     the contact's sliding speed, m/s
// Up to four can listen at once; adding one twice does nothing.
typedef void (*CarSimImpulseHook)(const CarSim* car, const CarSim* other, CarSimProp* prop,
	bool ground, const float pos[3], const float impulse[3], float slip);
void carsim_add_impulse_hook(CarSimImpulseHook fn);
void carsim_remove_impulse_hook(CarSimImpulseHook fn);
// Reports a prop's hit on the world to the listeners (smokeable.c's ground and walls);
// `impulse` is the one the prop takes.
void carsim_prop_world_impulse(CarSimProp* p, bool ground, const float pos[3],
	const float impulse[3], float slip);

// Whether a wheel the engine drives is on the ground, as of the last carsim_update.
bool carsim_drive_wheel_down(const CarSim* s);

// Whether a front wheel is on the ground, as of the last carsim_update.
bool carsim_front_wheel_down(const CarSim* s);

// How hard the car bottomed out this frame, 0..1, on `terrain` (the eTerrainType under its
// middle). Always 0 with fewer than three wheels down. Above 0 the caller plays the scrape
// and fires the sparks (Car::TriggerCarTerrainEffects 0x80222300).
float carsim_bottom_out(const CarSim* s, int terrain);

// Whether the exhaust backfires this frame: on a change into first, neutral or reverse, when
// the clutch bites after a shift into second or above, or on a rev in neutral. `level` is the
// turbo upgrade level (+ 0.5 with the junkman turbo); nothing fires under 2. The caller shows
// the flame and plays the sound. Call it once a frame, after carsim_update
// (Car::ChangeGear 0x80220B64).
bool carsim_backfire(CarSim* s, float level);

// Whether the engine drives wheel `i` (CarState::IsDriveWheel 0x801AB500).
bool carsim_is_drive_wheel(const CarSim* s, int i);

// How far apart the two cars' body boxes are seen from above, m; 0 when they overlap.
float carsim_plan_gap(const CarSim* a, const CarSim* b);

// A running average whose samples drop out once older than `length` seconds. Used by the
// steering here and the AI's steering controller (aidriver.h).
void carsim_window_init(CarSimWindow* a, int cap, float length);
void carsim_window_record(CarSimWindow* a, float v, float t);

// How long, in seconds, side `side` (CARSIM_TOUCH_*) has been in contact; -1 when nothing
// touches it.
static inline float carsim_touch_age(const CarSim* s, int side) {
	if (s->touchLast[side] < 0.0f || s->clock - s->touchLast[side] > CARSIM_TOUCH_GAP)
		return -1.0f;
	return s->clock - s->touchStart[side];
}

// Whether the two cars' plan boxes overlap, without pushing them apart. A car blinking after
// a reset passes through others, and asks this before turning solid again.
bool carsim_cars_overlap(const CarSim* a, const CarSim* b);

// Sets a just-placed car rolling forward at `speed` m/s with its wheels turning to match, as
// after a reset (Car::ResetCore 0x80220F60).
void carsim_set_rolling(CarSim* s, float speed);
// Debug: rolling at `speed` with `up` m/s upward, to test jumps (DbgJumpKick).
void carsim_dbg_launch(CarSim* s, float speed, float up);

// Speed in km/h, which is what the speedometer is marked in.
float carsim_speed_kmh(const CarSim* s);

// Poses a traffic car, which has no physics of its own (traffic.c works out its path): puts
// it at (`x`,`y`) facing `heading`, laid flat on the ground under its wheels, with the
// velocity, yaw rate and wheel spin to match. `roadZ` is the road's height there from the
// route: the ground is looked for from 1.5 m above it, and it stands in where the world is
// not loaded (PORT). Follows TrafficMover::Move (0x8002A080) and Car::PutFlatOnTrack
// (0x80220A90).
void carsim_traffic_pose(CarSim* s, const CarSimWorld* w, float x, float y, float roadZ,
	float heading, float speed, float dt);

// Refreshes the fields the renderer, HUD and camera read (pos, yaw / pitch / roll, origin,
// vel, speed, gear, rpm...) from the rigid body and drivetrain. carsim_update does this
// itself; the replay calls it after restoring a frame.
void carsim_publish(CarSim* s);
// What to draw each wheel by: its spin angle (rad, positive rolls the top forward), its
// suspension lift (m, positive up) and the front wheels' steering (rad, positive left).
// Traffic cars use only the spin.
void carsim_wheel_state(const CarSim* s, float spin[CARPHYS_WHEELS],
	float susp[CARPHYS_WHEELS], float* steer);

// The slide angle: from the direction of travel to the heading, rad, +-pi; 0 below 1 m/s
// forward (CarState::GetYaw 0x801AA320).
float carsim_yaw(const CarSim* s);
// The same without the speed floor (CarState::GetYawAlways 0x801AA360).
float carsim_yaw_always(const CarSim* s);

// Nitrous (CarState, Speed.elf 0x801AA248..0x801AB1C4). The bottle is a length of time: 0 on
// a stock car, set by the nitrous upgrade. It starts full; a reset does not top it up.
//   carsim_nos_start      opens the bottle; false if it is empty or already open
//   carsim_nos_stop       shuts it, taking off what burnt
//   carsim_nos_on         the level it burns at, 0 while shut; an empty one shuts itself here
//   carsim_nos_available  while shut, the level it would burn at
//   carsim_nos_fraction   what is left over the bottle's size, past 1 when overfilled
//   carsim_nos_fill       adds `amount` bottles (or drains, below 0), overfilling up to 2;
//                         style points call it (style.c)
// While it burns the engine gets extra torque.
bool  carsim_nos_start(CarSim* s);
void  carsim_nos_stop(CarSim* s);
int   carsim_nos_on(CarSim* s);
int   carsim_nos_available(const CarSim* s);
float carsim_nos_fraction(const CarSim* s);
void  carsim_nos_fill(CarSim* s, float amount);
// Seconds left in the bottle, less what is burning now. The AI's nitrous reads it.
float carsim_nos_remaining(const CarSim* s);
// Refills and shuts the bottle, re-reading its size. Needed after a tune that changes it
// (a drift's is 0), because the port keeps its CarSim between races.
void  carsim_nos_reset(CarSim* s);

// The most sideways force the tyres take per unit of load: the weaker axle's, less the
// stability control's cut. Leaves out the load downforce adds.
float carsim_tyre_grip(const CarSim* s);

// The hardest the car can slow at `speed`, m/s^2, negative.
float carsim_max_decel(const CarSim* s, float speed);
// How hard downforce presses the car down now, m/s^2, for the jump camera.
float carsim_air_downforce(const CarSim* s);

// What the engine alone gives through the gears, m/s^2: CARSIM_ACCEL_N samples over
// [0, top]. Returns `top`, the speed the gearing runs out at, m/s.
#define CARSIM_ACCEL_N 64
float carsim_accel_table(const CarSim* s, float out[CARSIM_ACCEL_N]);

// 0..1 sweep of the rev counter, idle at 0 and the limiter at 1.
float carsim_rev_fraction(const CarSim* s);

// The car's own steering scale, which the player's steering applies to its lock and rate. An
// AI driver steering by angle applies it itself, and only in drift and drag
// (PsychoDriver::Drive skips it for a normal racer, 0x80020AA4).
static inline float carsim_steer_scale(const CarSim* s) {
	float v = s->cpi[0x270 / 4];
	return v > 0.0f ? v : 1.0f;
}
