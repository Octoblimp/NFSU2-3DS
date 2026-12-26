#pragma once
#include <3ds.h>
#include <stdbool.h>

// DifficultyInfo: the table every AI driver's skill is read out of, plus the AI
// catch-up boost and traffic spacing that live in the same data. Loaded once from
// GLOBAL/GLOBALB.BUN's top-level 0x00034B00 chunk and shared by every driver
// (retail pTheDifficultyInfo, 0x8046FA28; LoaderDifficultyInfo, 0x800270A0).
//
// Layout, checked against the shipped PC GLOBALB.BUN and the Speed.elf code that
// indexes it. Offsets are from the chunk payload, the byte after the 8-byte bChunk
// header:
//
//   +0x000  a run of 11-point Graphs, each 0x58 bytes of (x, y) float pairs:
//           CalculateDistanceAndPositionBoost's distance curves (+0x000 ..
//           +0x318), then its place tables (+0x420 bytes, +0x424 / +0x464),
//           DecideBoostFactor's speed-ratio Tables (+0x49C / +0x4CC) and its
//           race-fraction Graph (+0x504). See difficulty_decide_boost.
//   +0x524  ten DIFFICULTY_FIELDS-float records, stride 0x68, indexed by the
//           driver's skill 0..9. See the field constants below.
//   +0x934  AIActionBlock's and the ChooseNewAction goals' scoring weights; all
//           0 in the PC data, so not ported.
//   +0x94C  float[skill * 4 + class], the class handicap (TheRaceParameters
//           +0x80); 1.0 in every entry of the PC data.
//   +0x97C  float[2][3][10], the cumulative probability table
//           RaceStarter::DecideAISkillLevel (0x8011AC00) draws a skill from.
//   +0xA6C  Car::CalculateNewCatchupMultipliers.
//   +0xA8C  TrafficTeleporter's min/max car spacing.
//   +0xAD4  the seconds between desired-speed lookahead re-rolls (5.0).
//   +0xADC  100000.0, CalculateDistanceAndPositionBoost's "no car there".
//   +0xAD8  the seconds between catch-up boost recomputes (0.3).
//
// A record is 26 floats. Those this port reads have constants below; the rest are
// listed with the retail function that reads them:
//
//   [0]  always 0.                [2]  always 1.
//   [1]  0.00 .. 0.90   How often the driver takes a shortcut sign (type 0 or 1,
//                       AIGoal::DecideSignpostAsRacer, 0x8000A914). No shipped
//                       race file has one, so it never fires on PC data. The
//                       racers' real forks are type 4.
//   [3]  always 1       RaceCarController::ShouldWeAvoidThisAvoidable.
//   [4]  0.80 .. 2.10   copied into AvoidAvoidable +0x210 and read by nothing.
//   [6]  0.76 .. 0.92   RaceCarController::DecideBoostFactor, with [8].
//   [8]  0.61 .. 0.79   ditto.
//   [11] always 0.      [12] always 0.01.
//   [15] [16]           copies of [13] [14].
//   [17] 10 .. 5        RaceCarController::CanUseNitrousRightNow, with [20].
//   [18] 5 .. 2         ditto.
//   [19] 0.5 .. 2.0     CanDisengageNitrousRightNow, ShortTermCanUseNitrous.
//   [20] 1.5 .. 4.0     CanUseNitrousRightNow.
//   [21] 0.025 .. 0.95  no direct reader found.
//   [22] 0.10 .. 1.10   reached through a copy.
//   [23] 3 .. 19        RaceCarController::DecideBoostFactor.
//   [25] always 0.
//
// Every column rises or falls steadily with the skill index: skill 0 is the slowest,
// clumsiest driver the game ships and skill 9 the quickest.

#define DIFFICULTY_SKILLS 10
#define DIFFICULTY_FIELDS 26
#define DIFFICULTY_STRENGTHS 3   // eOpponentStrength: weak, medium, strong

// The record fields this port reads (columns of DifficultyInfo.rec).
//
// RACER_SPEED_SCALE: how much of the driving line's speed limit the driver uses,
// 0.74 at skill 0 up to 1.00 at skill 9. The catch-up boost multiplies it further
// (SetDesiredSpeedAsRacer, 0x8000B7E0; the cop version reads it too).
#define DIFF_RACER_SPEED_SCALE 5

// STREETX_SPEED_SCALE: the same in a Street X race, 0.75 .. 0.93. Retail does not
// apply the lookahead jitter there.
#define DIFF_STREETX_SPEED_SCALE 7

// WAKE_LO / WAKE_HI: the range of when a driver starts reacting on the countdown, as
// negative seconds before GO: 4.3 to 5.0 s before it at skill 0, 0.8 to 1.5 s at
// skill 9 (RaceCarController::Think, 0x80027F88).
#define DIFF_WAKE_LO 9
#define DIFF_WAKE_HI 10

// LAUNCH_RPM_LO / LAUNCH_RPM_HI: how loosely the driver holds the revs on the start
// line, as a band of 2 * (hi - lo) RPM round the best shift-up RPM: 2400 at skill 0,
// 250 at skill 9 (PsychoDriver::Drive, 0x80020B80).
#define DIFF_LAUNCH_RPM_LO 13
#define DIFF_LAUNCH_RPM_HI 14

// LOOKAHEAD_JITTER: how wrongly the driver reads the road. Every
// lookaheadSwitchSec seconds it re-rolls how far up the road it takes its speed
// from, within +/- this many metres: 40 at skill 0, 20 at skill 9
// (SetDesiredSpeedAsRacer).
#define DIFF_LOOKAHEAD_JITTER 24

// How often, in seconds, that is re-rolled; the default for the payload's +0xAD4.
#define DIFFICULTY_LOOKAHEAD_SWITCH_SEC 5.0f

// Traffic spacing: nine (min, max) pairs of metres between traffic cars, picked by the
// TPZ_TRAFFIC_TYPE zone's +0x30 + (density - 1) * 4
// (TrafficTeleporter::GetAbsoluteMin/MaxDistanceBetweenCars, 0x8002FD00 / 0x8002FD24).
#define DIFFICULTY_TRAFFIC_SPACINGS 9

typedef struct {
	bool  loaded;
	float rec[DIFFICULTY_SKILLS][DIFFICULTY_FIELDS];
	// Cumulative odds of each skill: [block][strength][skill]. Retail only ever
	// reads block 1 (0x8011AC20).
	float pick[2][DIFFICULTY_STRENGTHS][DIFFICULTY_SKILLS];
	float lookaheadSwitchSec;
	float trafficSpacing[DIFFICULTY_TRAFFIC_SPACINGS][2];
} DifficultyInfo;

// Loads the table from `bunPath` (GLOBAL/GLOBALB.BUN). Returns false if the file or
// the chunk is missing, which is not fatal: the accessors below then answer with the
// shipped skill-9 figures, so the AI still races, just without the spread of skill.
bool difficulty_load(const char* bunPath, void (*log)(const char* msg));

// The one instance, never NULL. `loaded` says whether it holds real data.
const DifficultyInfo* difficulty_get(void);

// record[clamp(skill, 0, 9)][field], or a sane default when nothing is loaded.
float difficulty_field(int skill, int field);

// Draws a skill 0..9 for an opponent of the given strength (0 weak, 1 medium,
// 2 strong). Only for events with no skill byte of their own; the career roster
// always has one. `rng` is advanced (retail DecideAISkillLevel, 0x8011AC00).
int difficulty_pick_skill(int strength, u32* rng);

// The +0xA8C pair `idx` (clamped), min and max metres; the shipped figures
// when nothing is loaded.
void difficulty_traffic_spacing(int idx, float* minDist, float* maxDist);

// bRandom(float) (0x80059184) on an arbitrary state: uniform in [0, f).
float difficulty_random(u32* rng, float f);

// ---------------------------------------------------------------------------
// The AI catch-up boost: a factor on an AI racer's pace from how far it is from the
// player and the places between them (retail RaceCarController::DecideBoostFactor,
// 0x800292B0, and CalculateDistanceAndPositionBoost, 0x80029954; SpeedPS.elf).
//
// The answer goes to two places: it multiplies the speed the driver wants, and
// max(boost, 1) goes to the car's physics, where it raises the engine's torque, the
// aerodynamics' speed, the governor and the tyre grip (carsim.h `catchup`).

// What one car's decision reads. opponent.c fills it in for a race and encounter.c for
// free roam. Offsets are TheRaceParameters' unless noted.
typedef struct {
	int   gameMode;      // TheRaceParameters +0x14: 0 free roam, 7 the getaway
	bool  racer;         // the car has a RacingCar (Car +0x1C)
	bool  dragOrDrift;   // +0x40 / +0x44
	bool  streetX;       // +0x58 (DAT_803FCA98)
	bool  pointToPoint;  // +0x18
	int   laps;          // +0x20
	int   trafficLevel;  // +0x08
	bool  catchupOn;     // +0x7C, IsCatchUpOn (1 in every career race; Quick
	                     // Race's setting in a circuit or sprint)
	float handicap;      // +0x80[player], 1.0
	int   players;       // +0x24, the humans
	float lapLength;     // DAT_803F4480, metres
	float raceSec;       // Race +0x14, the race clock
	bool  actionAllows;  // the running AIAction's +0x1EC: 0 only in GetUnstuck
	int   skill;         // the driver's, 0..9
	// The car's own standing (RacingCar) and speed.
	float laps_done;     // RacingCar +0x14
	int   place;         // RacingCar +0x0A, 1 leading
	float gap;           // RacingCar +0x24 (the getaway's gap to its leader)
	float speed;         // Car +0x440, m/s
	// The target's, which is player 0, and its Player::GetSpeedRatio.
	float tLaps;
	int   tPlace;
	float tGap;
	float tSpeed;
	float tRatio;
} DiffBoostIn;

// The seconds between recomputes (DifficultyInfo +0xAD8, 0.3).
float difficulty_boost_interval(void);

// Works out the boost for one car. `since` is the seconds since its last recompute
// (the caller advances it, this zeroes it); between recomputes `prev`, the last
// answer, comes straight back.
float difficulty_decide_boost(const DiffBoostIn* in, float* since, float prev);

// Reads a graph of `n` (x, y) pairs at payload offset `off`. 0 when nothing is loaded.
float difficulty_graph(int off, int n, float x);
