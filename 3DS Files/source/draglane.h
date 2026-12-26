#pragma once
#include <3ds.h>
#include <stdbool.h>

#include "trackroute.h"

// Drag race lanes. No car in a drag drives a racing line. The player's car is held in a
// traffic lane by its DragController and moved a lane at a time; the racers' cars
// (AIGoalWinDragRace) drive a traffic lane too and change only to get round a car
// (DrivingChoice::ChangeTrafficLane). Both read the road's traffic lanes, lines 2..5 the
// way the race drives (trackroute.h's TrackLanes).

// The lanes of the drag being run, and what the lane-change bans depend on.
typedef struct {
	const TrackLanes* lanes;   // NULL: not a drag, or a road with no lanes
	// TheRaceParameters' track (+0x8a), which picks an InvalidLaneChange
	// table, and the race's eTrackDirection (DAT_803fca44): 0 forward, 1
	// backward.
	int track;
	int dir;
} DragLanes;

// SetLanesToNotLockOnto's "none" (0xff either way).
#define DRAGLANE_NONE 0xff

// The lane at `dist` whose lateral is nearest `lat` (metres right of the line), or -1.
// Lanes exLo..exHi are left out; DRAGLANE_NONE in either leaves none out. Lanes at the
// car's height `z` are preferred (GetNearestTrafficLane, 0x80018650).
int draglane_nearest(const DragLanes* d, float dist, float lat, float z, int exLo, int exHi);

// Whether a car may change from one traffic lane to another at `dist`, `raceDist` metres
// into the race. Each lane on the way must be on the same road as the one before it.
// `ai` is an AI driver (DriverInfo type 2), which meets a flagged ban 80 m sooner; `drag`
// is the player's car under its DragController (control mode 2), for which any lane runs
// far enough. (FuturePoint::CanChangeDrivingLine, 0x8003AF48)
bool draglane_can_change(const DragLanes* d, float dist, float raceDist, int from, int to,
	bool ai, bool drag);

// How fast a car crosses lanes at `speed` (m/s), in metres across per metre along
// (DragController::GetDesiredLateralSpeed, 0x8001ECB0).
float draglane_lateral_speed(float speed);

// The player's car's lane keeping in a drag (DragController, 0x8001E918 on) and the lane
// buttons that steer it (DragDriver's JoyHandler_ChangeLane, 0x80022EBC).
typedef struct {
	int state;            // +0x7C0: 0 moving left, 1 moving right, 2 locked on
	int exLo, exHi;       // +0x7C4 / +0x7C8, the lanes not to lock onto
	bool changing;        // +0x7CC
	float changeAt;       // +0x7D8, the race distance the last change began at
	bool leftHeld, rightHeld;   // DragDriver +0x744 / +0x740
	// SetNeedToThrowOutDriveTarget: the caller's drive target starts afresh.
	bool rethrow;
	// The DrivingChoice: the lane the car makes for (-1 before the first) and
	// how fast across, metres a metre (SetChoice's L is 0: the lane itself).
	int lane;
	float rate;
} DragController;

void dragctl_init(DragController* c);

// One frame of the lane buttons: the change-lane events' held state, which
// the handler acts on as it changes.
void dragctl_input(DragController* c, bool left, bool right);

// Picks the lane to drive this frame (DragController::Think). The car is `dist` along the
// line, `lat` right of it and `z` high, at `speed` m/s and `raceDist` into the race.
void dragctl_think(DragController* c, const DragLanes* d, float dist, float lat, float z,
	float speed, float raceDist);

// After hitting a wall: drops the exclusion and chooses the nearest lane
// (AIActionHitWallDragRace).
void dragctl_hit_wall(DragController* c, const DragLanes* d, float dist, float lat, float z,
	float speed);

// After being hit by a car (opponent_player_drag_hit): drops the exclusion and any change
// under way, and chooses `lane` (-1 keeps the current one). From
// AIActionIJustGotHitDragRace's CalculatePointsToDrive.
void dragctl_hit_car(DragController* c, int lane);
