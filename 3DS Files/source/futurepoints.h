#pragma once
#include <3ds.h>
#include <stdbool.h>

#include "carsim.h"
#include "trackroute.h"

// FuturePoints: the racing line an AI racer actually drives, rebuilt as it goes from
// the TrackRoutes ahead of it. It gives the driver points to steer at and the speed
// to be doing.
//
// It walks the routes from the car's own route point, across Signposts where one
// route meets another, and lays down up to 40 points (Update, 0x80033FD0). Each has:
//   - a lateral fixup off the route's own racing line, which eases back to zero
//     between signs, cuts to an apex round corner signs, and is splined through the
//     8 m points between real ones
//   - a speed: the route point's own, capped at each corner by the curvature
//     through its apex and limited by braking and acceleration
//
// The drive target is then built from those points: from where the car is across the
// road, easing onto the wanted lateral, kept inside the road's edges
// (DrivingChoice::BuildDriveTarget, 0x8001CFBC; FillUpDriveTarget, 0x8001D500).
//
// tools/re/wip549fp/SPEC.md has the decode, fp_all_ps.c and fpoint_ps.c the
// functions themselves.
//
// PORT: racers only (driving line 0, or 1 up a route), not the four traffic lanes.
// Where retail reads a lane, lane 0's road edges are used.
//
// In these files D is metres along the walk and L metres right of the racing line.

typedef struct FuturePoints FuturePoints;

// What the car plans on: the friction a corner's speed is worked out with, its braking
// (m/s^2), and its acceleration table of CARSIM_ACCEL_N samples over [0, accelTop] m/s
// (accelTop 0 for none).
typedef struct {
	float friction, brake;
	float accel[CARSIM_ACCEL_N];
	float accelTop;
} FPCar;

// Asks whether to take a fork: sign `sign` of the set, leading onto route number
// `newRoute`, which retail takes with odds `p`. NULL means never.
typedef bool (*FPForkFn)(void* ctx, int sign, int newRoute, float p);

// `fork` may be NULL. The set must outlive the result.
FuturePoints* fp_new(const TrackRouteSet* s, FPForkFn fork, void* forkCtx);
void fp_free(FuturePoints* f);

// Tells the walk which way the race goes. It follows `hops` where the race changes
// route, and leaves the race's routes (`onRace[route]`, one per route in the set) for
// others only at a fork the callback accepts. Both arrays are the caller's and must
// outlive `f`; NULL for none.
// PORT: retail keeps racers on course by each sign's race posting, which is not
// decoded, and some of the signs in the race files are out of range anyway.
void fp_set_race(FuturePoints* f, const TrackRouteHop* hops, int nHops, const u8* onRace,
	bool loop);

// Forgets the points and the sign decisions; fp_seed is needed again after it.
void fp_clear(FuturePoints* f);

// Starts the walk at the racer route point nearest `pos` that heads the way `heading`
// does. False when there is none within reach. `nextHop` is the race hop to make next.
// `preferRoute` (an index into the set, -1 for none) is the race's own route at the
// car; without it a divided road's other carriageway can win.
// PORT: retail's controller always knows its route point, so it never searches.
bool fp_seed(FuturePoints* f, const float pos[3], const float heading[2], int preferRoute,
	int nextHop);

// Once a frame, for a car at `pos`: drops the points well behind it and walks on until
// `maxD` metres past the first one kept (at least 10 points, at most 40). False when
// there are none (not seeded, or the walk is lost).
bool fp_update(FuturePoints* f, const float pos[3], float maxD, const FPCar* car);

int fp_count(const FuturePoints* f);
// How far (m) `pos` is off the racing line; 1e30 when it is off either end or there is
// no line.
float fp_distance(const FuturePoints* f, const float pos[2]);

// Builds the points to steer at, starting from the one ahead of the car: up to `max`
// world (x, y) pairs that ease over to `targetL` metres right of the racing line at
// `rate` metres across per metre along, staying `margin` metres inside the road. The
// target is kept from frame to frame, as retail's is. Returns the count.
int fp_drive_target(FuturePoints* f, const float pos[3], float speed, float targetL,
	float rate, float margin, float out[][2], int max);
void fp_drive_target_clear(FuturePoints* f);
// PORT: moves the drive target's point `i` to `to`, for when the port's own road edges
// disagree, so that next frame's target carries on from there.
void fp_drive_target_move(FuturePoints* f, int i, const float to[2]);
// How far right of its drive target the car at `pos` is, in metres
// (DriveTarget::GetLateralOffset).
float fp_drive_target_offset(const FuturePoints* f, const float pos[2]);

// The racing line's speed (m/s) `ahead` metres past `pos`, or -1 when there is no line
// (retail InterpolateDrivingLineSpeed, 0x800386AC).
float fp_speed_ahead(const FuturePoints* f, const float pos[2], float ahead);

// How far right of the racing line `pos` is, in metres (negative is left).
float fp_lateral(const FuturePoints* f, const float pos[2]);
// The world point `L` right of the racing line `ahead` metres past `pos`.
bool fp_point_ahead(const FuturePoints* f, const float pos[2], float ahead, float L,
	float out[2]);
