#pragma once
#include <3ds.h>
#include <stdbool.h>
#include "carsim.h"
#include "race.h"

// Drift race scoring and its leaderboard (retail DriftManager, Speed.elf 0x8018EB10..
// 0x80190060, and RacingCar::UpdateDriftScore, 0x802279D4).
//
// A drift's score is the style accumulator's DRIFT moment (style.c). Each frame the
// manager rates the slide by speed and angle, multiplies it by the bonus zone, the traffic
// dodged and the car's level (x1..x5), and triggers the moment with it. A crash aborts the
// drift and drops the level to x1. The points the moment banks are the score, and each
// lap's share is kept.
//
// Every racer has its own manager and accumulator, the AI's too (style_ai_add). An AI's
// points are multiplied by a handicap for the race's AI skill. The board orders racers by
// points.

// One frame's view of a racer's car, for the scoring (from RacingCar::Update).
typedef struct {
	float dt;
	float lapExact;     // RacingCar +0x14
	int   maxLap;       // +0x09
	bool  newLap;       // +0x0D
	int   laps;         // the race's (Race +0xBE8)
	bool  wrongWay;     // Player +0x234, as the last frame left it; a human's only
	// The racer is home, by any finish. Needed besides maxLap because the Hurry! timer
	// can finish a car short of the laps.
	bool  finished;
	// The traffic (the World's cars past the racers): each one's position.
	const float (*traffic)[3];
	int   trafficCount;
} DriftFrame;

// The DriftManager's fields the HUD reads (HUD_Drift, UpdateDriftStunts).
typedef struct {
	bool  on;
	int   level;        // [10], the multiplier, 1..5
	int   nextPoints;   // [0xB], the drift points the next level needs; 0 at x5
	bool  losing;       // [7], LosingMult: too slow or the wrong way, the level dropping
	bool  tooSlow;      // [8], TooSlowToGain
	float bonusZone;    // [9], CalcBonusZoneMult
	float dodge;        // [0x12], CalcDodgeTrafficMult
	float intensity;    // [0x10], CalcDriftIntensity
	float wrongWaySec;  // [0xE], WrongWay_CountDown; < 0 when not shown
	int   kingLevel;    // [0x13], the King drift levels passed in this drift
	float peakYaw;      // [0x14], rad
	bool  drifting;     // the DRIFT moment is ACTIVE
	float points;       // its points, this drift's
	int   score;        // its banked points: the race score
} DriftView;

// Starts a drift race: clears every manager and the board, and sets up the player's.
// `carClass` is the ride's (ridephys_car_class), `topSpeed` its theoretical top speed in
// m/s (DriftManager::Initialize, 0x8018EB80).
void drift_begin(int carClass, float topSpeed);
// Sets up an AI racer's manager: `id` is its race_car() index (1..RACE_MAX_AI), `aiSkill`
// the race's (0..2), which picks the handicap. False outside a drift or with no style
// accumulator free for it.
bool drift_ai_add(int id, const CarSim* car, int carClass, float topSpeed, int aiSkill);
void drift_end(void);
// Whether a drift race is being scored.
bool drift_on(void);

// Scores the player's frame: the manager's update, then the moments forced to finish once
// the last lap is done, then the lap's share. Run it after style_update.
void drift_update(const CarSim* car, const DriftFrame* f);
// The same for AI racer `id`'s car, its accumulator stepped first
// (style_ai_update), as RacingCar::Update steps it.
void drift_ai_update(int id, const CarSim* car, const DriftFrame* f);

// Back to x1 with the current drift lost, after the player's car is reset
// (NotifyPlayerReset, 0x8018FC18).
void drift_player_reset(void);

// The player's banked points.
int   drift_score(void);
// The player's points in lap `lap` (1-based), 0 for none.
float drift_lap_score(int lap);
void  drift_view(DriftView* out);
// Name hash (English.bin) of the last King drift message, cleared once taken; 0 for none
// (ShowNiftyDriftyMessage).
u32   drift_take_nifty(void);

// The drift leaderboard: every racer's score, the highest first. An id is the race_car()
// index (0 the player). It is built on the first update of a drift and kept until the next
// drift begins, so the post-race screens can read it after drift_end.
// On the downhill tracks (4174..4179) it holds the player and three score-only opponents
// instead, ids 100..102, each on a fixed score for the player's car class and the AI skill.
#define DRIFT_BOARD_MAX 8
// What the board needs, set before the first drift_board_update: the track, the race's AI
// skill and names for the score-only opponents (the first three are used).
void drift_board_setup(int track, int aiSkill, const char* const* names, int nameCount);
// Refreshes the scores and re-sorts; call at the end of the race's update in a drift.
// `cars` is how many racers the race has, read when the board is first built.
void drift_board_update(int cars);
int  drift_board_count(void);
// The car's place on the board, from 1; 0 when it is not on it.
int  drift_board_pos(int id);
// The k-th node from the top: its car id, score and whether it is a human's.
bool drift_board_at(int k, int* id, float* score, bool* player);
// A score-only opponent's name (ids 100..102), NULL for any other id.
const char* drift_board_name(int id);
// Car `id`'s lap points, drift totals and board place for the finish stats. False (the
// place still set) for a car with no manager, or outside a drift.
bool drift_car_stats(int id, RaceDriftCar* out);
