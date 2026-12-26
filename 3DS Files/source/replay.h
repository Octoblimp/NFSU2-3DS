// The race replay behind Pause > Replay and the post-race Replay (retail's ReplayMenu,
// UI_ReplayControl.fng).
//
// Retail (ReplayManager, Speed.elf 0x80199154) snapshots the whole world and replays the
// joystick log from there, which works because its world is deterministic. It only runs in
// a race, not in free roam or with two humans, and the same goes here.
// PORT: the port's world is not deterministic (variable step, collision streamed in on
// demand). So it records what is seen and heard instead, every car's pose, wheels and
// engine at REPLAY_HZ, and plays that back into the live cars with the simulation stopped.
// Retail's snapshot times survive as marks on the timeline, which are the menu's jump
// points: the instant replays (the older of the two is where Pause > Replay starts) and
// the lap snapshots.
//
// The recording is in REPLAY_BLOCK blocks of the malloc heap, up to REPLAY_BUDGET bytes and
// always leaving REPLAY_HEAP_FLOOR free. When it is full every other frame is dropped and
// the rate halves.
#ifndef REPLAY_H
#define REPLAY_H

#include <3ds.h>
#include <stdbool.h>
#include "carsim.h"
#include "traffic.h"

#define REPLAY_FULL_MAX     8     // the player and the field
#define REPLAY_TRAFFIC_MAX  16
#define REPLAY_MARKS_MAX    10    // the menu's REPLAY_TIME_1..10

// One car the recording follows: the player (slot 0) and the field. The
// pointers are the live car's; any but `sim` may be NULL.
typedef struct {
	CarSim* sim;
	bool*   simReady;   // Opponent: in the world at all
	bool*   inactive;   // Opponent: out of the race
	float*  blinkSec;   // the blink after a reset
	float*  lastThr;    // Opponent: the throttle its engine sound uses
} ReplayCarRef;

// What happened between two frames that only the world step sees, for the player's car:
// a backfire or a bottom-out (SFXMessage 9 / 5).
typedef struct {
	bool backfire;
	int  bottomOut;     // -1 none, else 0..127
} ReplayEvents;

// Per frame, from the race: the player's throttle and its lap (-1 before
// the start line).
typedef struct {
	float throttle;
	int   lap;
	s32   lapTicks;     // the lap clock (race_clock less the last start-line crossing)
	bool  backfire;
	int   bottomOut;
} ReplayFrameIn;

// Clears the recording and frees its memory, for a new race or none.
void  replay_reset(void);
// Picks what to record: the cars in `full` (copied) and the traffic, which may be NULL.
void  replay_bind(const ReplayCarRef* full, int nFull, Traffic* traffic);
bool  replay_bound(void);
// Call after each world step of `dt` seconds; records a frame when one is due.
void  replay_record(float dt, const ReplayFrameIn* in, void (*log)(const char*));

// Whether there is enough to play: at least a second of race.
bool  replay_has_data(void);
float replay_start(void);         // the first frame's time (0)
float replay_end(void);           // the last frame's
int   replay_frames(void);
u32   replay_bytes(void);
float replay_rate(void);          // frames a second now

// The jump points for the menu, sorted by time: the lap marks and the older instant
// replay. A lap mark within 20 s of the end is left out, except the first.
int   replay_marks(float* out, int max);

// Playback. capture_present saves every bound car as it is now, apply poses them as they
// were at `t`, and restore_present puts the saved ones back.
bool  replay_capture_present(void);
void  replay_restore_present(void);
void  replay_apply(float t);
// What happened in the frames in (t0, t1], and the player's throttle and lap at t.
void  replay_events(float t0, float t1, ReplayEvents* ev);
float replay_throttle_at(float t);
int   replay_lap_at(float t);
s32   replay_lap_ticks_at(float t);

#endif
