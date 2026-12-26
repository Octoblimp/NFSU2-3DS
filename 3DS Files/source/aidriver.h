#pragma once
#include <3ds.h>
#include <stdbool.h>

#include "carsim.h"
#include "race.h"
#include "trackroute.h"

// The AI driver: turns a point to steer at and a speed to hold into a frame of
// car input. A port of retail's PsychoDriver, using the engine's own tables and
// weights (docs/retail_ai_driver.md; read out by tools/re/physics/tabinit.py and
// tools/re/graphinit.py). Also here: the speed profile racers brake for corners
// on, and DriftDriver, the AI of a drift event. opponent.c, traffic.c and
// encounter.c choose the targets; this module only drives to them.
//
// The retail functions:
//
//   PsychoDriver  Drive                  0x8001FBEC
//                 CalcSteerToPoint       0x80020F0C
//                 GetSteeringError       0x8001F7DC
//                 CalcThrottleAndBrake   0x80021114
//                 GetMovementIndex       0x8001FA8C
//                 RecordWheelSlip        0x8001FAF0
//   Average       Record / Reset         0x801A571C / 0x801A57C0
//   PidError      Record                 0x801A5C18
//   FuturePoints  ScrubSpeeds            0x80036CD8
//   (file scope)  GetSpeedLimitForCurvature 0x801FA2E4
//                 Curvature              0x801FA46C
//                 GetCarBraking          0x801F9650
//                 CalculateCarClass      0x801C9780
//
// PORT: retail's self-tuning steering and throttle controllers are ported but
// switched off (kSteerAdaptive and kThrottleAdaptive in aidriver.c say why), so
// every racer runs on retail's fixed weights.

// --------------------------------------------------------------------------
// A ring buffer of at most five samples that keeps its own running sum (retail
// Average, 0x28 bytes; nothing here needs its larger heap-allocated form).
#define AI_AVG_MAX 5

typedef struct {
	float d[AI_AVG_MAX];
	u8    cap, count, idx;   // slots in use, samples held, next slot to write
	float sum, avg;
} AiAverage;

// The memory behind one P/I/D error (retail PidError). The first average holds
// frame times, not an error, which makes the integral a true time integral.
typedef struct {
	AiAverage dt;     // +0x00
	AiAverage integ;  // +0x28, dt * trapezoid of the error
	AiAverage deriv;  // +0x50, d(error)/dt
	float k;          // +0x78
	float last;       // +0x7C
	float prev;       // +0x80
} AiPidError;

// A controller that tunes its own gains: the output is sum(coef[i] * term[i]) over
// the P, I and D terms, and every `window` seconds the next coefficient in turn is
// adjusted by how the error responds to it. Offsets are retail's (0x8003014C /
// 0x80030B74, UpdateBase 0x80030444).
#define AI_APID_TERMS 3
typedef struct {
	float termMin[AI_APID_TERMS], termMax[AI_APID_TERMS];   // +0x00, a pair each
	float window;                                         // +0x1C, seconds
	float coefMin[AI_APID_TERMS], coefMax[AI_APID_TERMS];   // +0x20, a pair each
	float threshold[AI_APID_TERMS];   // +0x38: a term this small is not tuned
	float rate[AI_APID_TERMS];        // +0x44, the learning rate
	float coef[AI_APID_TERMS];        // +0x54
	CarSimWindow coefRate[AI_APID_TERMS];   // +0x60, each coefficient's rate
	float lastErr;                    // +0x6C
	CarSimWindow errRate;             // +0x70, the error's rate of change
	float term[AI_APID_TERMS];        // +0xA8, the caller's P, I and D
} AiAdaptivePid;

// --------------------------------------------------------------------------
// One AI driver. The caller sets the target (steerTo, lateral_m, desired) and
// calls aidriver_drive once a frame.
typedef struct {
	// The error memories; slipSigned and slipAbs are the wheel slip's.
	// PsychoDriver +0x248 / +0x24C / +0x250 / +0x254 / +0x258 / +0x25C.
	AiPidError heading, lateral, blended, throttle, slipSigned, slipAbs;

	float steerTo[2];   // +0x204, the world XY point being steered at
	float lateral_m;    // DriveTarget::GetLateralOffset, metres right of line
	bool retailTarget;  // PORT: the target comes from FuturePoints (futurepoints.h)
	float desired;      // +0x210, the speed the goal wants, m/s; < 0 backs up
	float desiredPrev;  // +0x244

	u16   steerU16;     // CarDriver +0x1C4: the steering angle, 65536/turn
	float throttleMax;  // +0x20C, the most throttle it may use, 0..1
	float prevThrottle; // +0x1F0
	float prevBrake;    // +0x1F8

	// +0x224: 1 when the car is moving the way `desired` asks (reverse for a
	// negative speed), 0 while it is still rolling the other way and braking
	// first. Changes with 5 m/s of hysteresis.
	int   dirState;

	int   carClass;     // 0 (quickest) .. 3, picks the grip and braking figures
	bool  racing;       // false holds the car still on the grid

	AiAdaptivePid steer;  // +0x264, the circuit and sprint steering
	// +0x318, AdaptivePIDControllerSimple: the throttle above 30 m/s, and its
	// own PidError of the speed error (+0x3C0).
	AiAdaptivePid throttleAdaptive;
	AiPidError    throttleSpeed;
	float clock;          // WorldTimer, seconds: what `steer` tunes by
	float airSince;       // +0x23C: when the front wheels left the ground, < 0 on it
	// Set by the caller after aidriver_init; they pick the steering limits:
	// an SUV on the PhysicsMover, a Street X track on any other mover.
	bool  suv;
	bool  shortTrack;
	// Which traffic driving style to use; both false for a racer. Set after
	// aidriver_init. `trafficMover` while the car is on the TrafficMover,
	// `traffic` for a traffic car on the MellowMover.
	bool  trafficMover;
	bool  traffic;
} AiDriver;

// The car's class, 0 (quickest) to 3, from its 0..10 performance measure. `lo` and
// `hi` are the fleet's points range (cardb's Extrema pair) the measure is mapped
// back onto (retail CalculateCarClass, 0x801C9780).
int aidriver_car_class(float measure, float lo, float hi);
// The same from a raw points figure, not a 0..10 measure.
int aidriver_car_class_raw(float measure);

// A class's cornering grip (g) and braking (m/s^2), as the speed profile uses them.
float aidriver_class_grip(int carClass);
float aidriver_class_braking(int carClass);

void aidriver_init(AiDriver* d, int carClass);
// Forgets the steering and throttle history, for a car that has been moved or
// reset (retail ZeroSteeringMemory + ZeroThrottleMemory, 0x8001F8E8 / 0x8001FA28).
void aidriver_zero_memory(AiDriver* d);
// Restarts the steering errors from what they are right now at `steerTo`, so a
// change of target does not show up as a jump in the derivative (retail
// ClearSteeringMemory, 0x8001F9CC).
void aidriver_clear_steering(AiDriver* d, const CarSim* s);

// How far down the line the driver should aim, in metres. `speed` is in m/s
// (retail CalcSteerToPoint).
float aidriver_lookahead(const AiDriver* d, const CarSim* s, float speed);

// One frame of driving: fills `out` with steering, throttle and brake, ready to
// hand to carsim (steerIsAngle is set) (retail PsychoDriver::Drive).
void aidriver_drive(AiDriver* d, const CarSim* s, float dt, CarSimInput* out);

// --------------------------------------------------------------------------
// DriftDriver: drives an AI racer in a drift event, in place of a PsychoDriver. It
// does not race: it holds the car in a slide down the line at up to 70 mph and
// scores on its own DriftManager (drift.c). Drive is 0x80021E78; the field offsets
// are retail's.
//
//   * Each frame it is given two points down the line, at aidrift_ahead's
//     distances. It steers at the first; with none it runs straight ahead.
//   * Under 10 mph, with the point far off the nose, or with a negative speed
//     asked, it drives straight at the point, backing round if it is behind.
//   * Otherwise it picks a slip angle from how far the point is off the direction
//     of travel (more the faster, up to 45-70 degrees) and steers the slip onto
//     it. The e-brake helps when the slip falls short, and the throttle holds the
//     speed, easing off as the slip runs past 20 degrees.
//   * On the start line (`mode` not 0) both pedals are down in neutral.
typedef struct {
	u16   steerU16;     // CarDriver +0x1C4, 65536 to the turn
	int   gear;         // +0x1C8, GetDesiredGear: -1 the box's, 0 reverse, 1 neutral
	float throttle;     // +0x1F0
	float ebrake;       // +0x1F4
	float brake;        // +0x1F8
	float steerTo[2];   // +0x204
	float desired;      // +0x20C, m/s
	float lastYaw;      // +0x210, last frame's GetYawAlways
	float targetYaw;    // +0x218, the slip angle aimed for, rad
	int   mode;         // +0x21C, the start-line state; 0 once racing
} AiDriftDriver;

void aidrift_init(AiDriftDriver* d);
// Sets the speed to hold, capped at 31.29 m/s (70 mph) (SetDesiredSpeed).
void aidrift_set_desired(AiDriftDriver* d, float speed);
// The distances (m) down the line to take the two points at: the first 15 to 30 m
// by speed and by how far (`lateral`, m) the car is off the line, the second 8 to 12.
void aidrift_ahead(const CarSim* s, float lateral, float* d1, float* d2);
// One frame. `p1` / `p2` are the line's points at those distances (world XY, NULL
// for no target); `physicsMover` says the car is on the PhysicsMover, the only
// mover that gets the handbrake. Fills `out` as aidriver_drive does.
void aidrift_drive(AiDriftDriver* d, const CarSim* s, float dt, const float* p1,
	const float* p2, bool physicsMover, CarSimInput* out);

// --------------------------------------------------------------------------
// The speed profile: how fast each stretch of a route can be driven, every few
// metres along it.
//
// Retail bakes this into the Routes files (CurvaturePoint::CalculateSpeedLimits,
// 0x801FB694), but the shipped Bayview files carry 100 m/s everywhere, i.e. no
// limit. So it is computed here the way retail's tool did: the speed each bend can
// be taken at, then limited by what the car can brake and accelerate.
//
// It is measured along the racing line, not the race route's spline, which can cut
// across a median or bend where the road does not. Without a line it falls back to
// the spline.
//
// PORT: samples are indexed by distance along the race route, as the rest of the
// race is, not by arc length along the line. The two differ by a few per cent.
typedef struct AiSpeedProfile AiSpeedProfile;

// Builds the profile for `r`, along `line` where there is one. NULL when the route
// is missing or too short.
//   carClass    picks the grip and braking
//   topSpeed    caps the limits, m/s
//   accel       the car's acceleration table, CARSIM_ACCEL_N samples over
//               [0, accelTop] m/s (carsim_accel_table); NULL for a fixed figure
//   grip        caps the class's grip, 0 for no cap
//   log         may be NULL
//
// PORT: retail plans on the class's 2.8 to 3.7 g, but carsim's PhysicsMover tyres
// hold only 1.4 to 1.7, hence `grip`. Fields that stay on the PhysicsMover (drag and
// street drift) pass carsim_tyre_grip(); the rest pass the MellowMover's 4 g cap,
// which leaves the class's figure alone.
AiSpeedProfile* aispeed_build(const RaceRoute* r, const AiLine* line, int carClass,
	float topSpeed, const float* accel, float accelTop, float grip,
	void (*log)(const char* msg));
void  aispeed_free(AiSpeedProfile* p);

// The speed limit `dist` metres along the route, m/s, interpolated between
// samples. Wraps on a looped route.
float aispeed_at(const AiSpeedProfile* p, float dist);

// For a path the profile does not cover, such as a fork's branch: the speed a corner
// of curvature `curv` (1/m) can be taken at on the profile's grip, and the braking
// (m/s^2) it was planned with.
float aispeed_corner(const AiSpeedProfile* p, float curv);
// The building blocks: signed curvature (1/m) through three points, and the speed
// limit for a curvature.
float ai_curvature(const float a[2], const float b[2], const float c[2]);
float ai_speed_for_curvature(float friction, float curv, float maxSpeed);
float aispeed_braking(const AiSpeedProfile* p);
// The grip its corners are planned on, in g.
float aispeed_friction(const AiSpeedProfile* p);

// The slowest sample in the profile, for the load log.
float aispeed_min(const AiSpeedProfile* p);
int   aispeed_count(const AiSpeedProfile* p);
