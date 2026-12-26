#pragma once
#include <3ds.h>
#include <citro2d.h>
#include <stdbool.h>

#include "carsim.h"
#include "langbin.h"
#include "race.h"
#include "style.h"

// The in-game HUD: the tachometer / speed / nitrous cluster, the race widgets
// (laps, countdown, split time, race over), the style-point pop-ups, and the race
// stats on the bottom screen.
//
// These are retail's own widgets, not port-drawn gauges. Positions, sizes, colours
// and draw order come from HUD_SingleRace.fng (InGameFreeRoam.bun), the art is the
// car's HUD style out of HUD.nfsh (tools/hud_pack.py), and the runtime rules are
// ported from the GameCube build (Speed.elf):
//
//   Tachometer ctor   0x80108D1C  widget lookup, HUD style, tints, sweep
//   Tachometer Update 0x8010953C  speed, units, gear letter + colour, needle
//   CalcAngleForRPM   0x801094B0  needle angle
//   GetTachStyle      0x80241F3C  which plate and redline band
//   NitrousGauge      0x8010D210 / 0x8010D324
//   TurboMeter        0x801098B0 / 0x801099B4
//   CunningStuntSpread 0x8010F1E0..0x801105CC  the style moment's name and
//                     points over the cluster
//
// A drag race swaps in HUD_Drag.fng's package (hud_drag_open): DragTachometer
// 0x8010C080 / 0x8010C458, the tall tach down the left edge; EngineTempGauge
// 0x8010D0A4 / 0x8010D13C; and NitrousGauge's drag bars. A drift adds
// HUD_Drift.fng's (hud_drift_open).
//
// Not drawn: NitrousGauge's split-screen variants, and 3rdperson_Turbolight, which
// no code touches and whose texture ships nowhere.
//
// The 640x480 canvas maps to the 400x240 top screen at half scale, with its right
// and bottom edges on the screen's, so the cluster keeps its place in the
// bottom-right corner.

typedef struct Hud Hud;

// What the car's HUD parts say: RideInfo slots CarSlotId 0xA4..0xA7, i.e. a
// PresetCar's parts[0xA4..0xA7]. `stylePart` is the slot-0xA4 part (its
// HUDINDEX picks the art set), 0 when empty. `tint` is the RED/GREEN/BLUE of
// slots 0xA5 (fill), 0xA6 (needle) and 0xA7 (tick plate) as 0x00RRGGBB, or
// 0xFFFFFFFF for an empty slot, which the constructor draws white.
typedef struct {
	u32 stylePart;
	u32 tint[3];
} HudParts;

// The engine revs the cluster needs, from cardb's idle/redline/limiter.
typedef struct {
	float idleRpm, redlineRpm, limiterRpm;
} HudEngine;

// Builds the cluster. `nfshPath` is GLOBAL/HUD.nfsh; `fng`/`fngLen` the
// decompressed HUD_SingleRace.fng; `unitText` the translated speed-unit string
// (English.bin 0x8569AB44 "MPH" or 0x8569A25F "KPH"). NULL when the file or the
// screen is missing, which the caller treats as "no HUD" -- the game still
// runs. `lang` is English.bin for the race widgets' strings (GO!, LAP TIME,
// Your time: ...), NULL for the built-in English copies. Logs through `log`.
Hud* hud_open(const char* nfshPath, const u8* fng, u32 fngLen,
	const HudParts* parts, const HudEngine* eng, bool kph, const char* unitText,
	const LangTable* lang, void (*log)(const char*));

void hud_close(Hud* h);

// The rear-view mirror's art out of HUD.nfsh: RVM, the dark translucent glass,
// and RVM_MASK, the trapezoid's cut-out. Both 128x64 RGBA4 with t = 1 at the top.
// False when the pack has neither.
bool hud_rvm_art(const Hud* h, const C3D_Tex** frame, const C3D_Tex** mask);

// Changes the speed readout's units and their label. PORT: the world calls this
// each frame, so a change in the pause menu's Options shows at once. NULL
// `unitText` gives the built-in "KPH"/"MPH".
void hud_set_units(Hud* h, bool kph, const char* unitText);

// Changes the three tints (HudParts.tint) of an open cluster, for the specialties
// shop's Custom Gauges preview (retail SetColorAttribute, 0x8017BDA0).
void hud_set_tints(Hud* h, const u32 tint[3]);

// The box around the cluster as hud_draw() places it, in top-screen pixels. False
// with no art loaded. PORT: for the Custom Gauges preview, which draws the cluster
// enlarged on the bottom screen through a citro2d view transform.
bool hud_gauge_rect(const Hud* h, float* x0, float* y0, float* x1, float* y1);

// Swaps in the drag race's HUD: HUD_Drag.fng's widgets (InGameDrag.bun,
// decompressed in `fng`), with art from the same HUD.nfsh. angStart/angEnd are the
// needle's sweep in degrees (cardb's hudAngle[2] / [3]). False, having logged why,
// when the screen or the pack is missing; the race then keeps the cluster. Call as
// a drag starts; frames with HudFrame.drag set draw it.
bool hud_drag_open(Hud* h, const char* nfshPath, const u8* fng, u32 fngLen,
	const HudEngine* eng, float angStart, float angEnd, const LangTable* lang);

// Drops the drag package (none open is fine). Call once the drag is over,
// outside the frame.
void hud_drag_close(Hud* h);

// Adds the drift race's HUD over the open cluster: HUD_Drift.fng (InGameDrift.bun,
// decompressed in `fng`) and its art out of the same HUD.nfsh.
//   DriftGauge ctor 0x8010D6CC, Update 0x8010DABC   the angle meter, Too
//                Slow!, the wrong-way countdown, the King drift names
//   CunningStuntSpread's drift arm (0x8010FFD0, 0x8010F780, 0x8010F670)
//                the drift's points, the best drift, the multiplier and what
//                the next one needs, the total
// The cluster's own widgets move to HUD_Drift.fng's places for the race, and those
// the screen does not have (nitrous, lap title, stunt strings) are not drawn.
// `turbo`: the engine's boost curve is above 0 somewhere, which picks the angle
// meter's backing and where its strings go. False, having logged why, when the
// screen or the pack is missing; the race then keeps the cluster.
bool hud_drift_open(Hud* h, const char* nfshPath, const u8* fng, u32 fngLen, bool turbo,
	const LangTable* lang);

// Drops the drift package and puts the cluster's widgets back (none open is
// fine). Call once the drift is over, outside the frame.
void hud_drift_close(Hud* h);

// What the drift HUD reads each frame. Bracketed numbers are DriftManager's word
// indices (see drift.h's DriftView).
typedef struct {
	int   level;        // DriftManager [10], the multiplier, 1..5
	int   next;         // [0xB], the points the next level needs; 0 at the top
	bool  losing;       // [7] -> SlowMessage's LosingMult
	bool  tooSlow;      // [8] -> TooSlowToGain
	float bonus;        // [9], the bonus zone's multiplier
	float dodge;        // [0x12], the traffic dodged
	float wrongWaySec;  // WrongWay_CountDown's seconds; shown above 0
	// The car's yaw against its direction of travel (carsim_yaw), in degrees.
	float yawDeg;
	// StyleMoment DRIFT: its state (STYLE_STATE_*, -1 when not made), the
	// running drift's points (+0x24), the banked total (+0x2C) and the best
	// drift (+0x44).
	int   state;
	float points, banked, best;
	// ShowNiftyDriftyMessage this frame: the King level's name, else NULL.
	const char* nifty;
	// Seconds left on the "Hurry!" timer (race_hurry_left), below 0 while it has
	// not started.
	float hurryLeft;
} HudDriftFrame;

// The Outrun's share of a frame.
//   The meter (retail GetAwayMeter, Update 0x8011252C): a bar showing the gap as a
//   share of the winning distance, green ahead and red behind, the lead in metres
//   or feet, and a message when the challenge starts or the lead changes hands.
//   It sits at the canvas's top-left, as in retail.
//   The win / lose message (RaceOverMessage reasons 6 and 7, 0x8010E1B4), for 3 s
//   after the Outrun ends.
typedef struct {
	bool  on;          // race type 7: the meter shows
	bool  racing;      // the race in stage 4
	float gap;         // GetDistanceFromLeader: <= 0 ahead by that much, > 0 behind
	float dist;        // GetGetAwayDistance
	bool  playerFirst; // the player leads (picks the opening message)
	bool  metric;      // metres, else feet
	// The win / lose message.
	bool  overUp;
	float overSec;     // since the player's finish
	bool  won;
	float raceSec;     // the race time
	int   purse;       // the winner's money
} HudGetaway;

// One frame's inputs. `speedMs` is the car's speed in m/s (CarState+0x400),
// `gear` the port's (-1 reverse, 0 neutral, 1..n), `clutchOut` true while a
// shift has the clutch disengaged.
typedef struct {
	float rpm;
	float speedMs;
	int gear;
	bool clutchOut;
	// The race on, or NULL in free roam. With one, the race widgets draw. The lap
	// box sits top-right, where the canvas puts it; the countdown, the lap title
	// and the race-over message go on the top screen's centre line.
	const Race* race;
	// The player is driving the wrong way (retail DetectWrongWay): fades the
	// wrong-way sign in, and out again when it clears.
	bool wrongWay;
	// Two rows of the Player options page. `gauges` shows the cluster (tach, speed,
	// gear, nitrous), `lapInfo` the lap box and its titles. The countdown, the
	// race-over message and the wrong-way sign don't depend on either (retail
	// DetermineGauges 0x802160E8, DeterminRaceInfo 0x80216344).
	bool gauges;
	bool lapInfo;
	// Nitrous left (carsim_nos_fraction): 0 for an empty or missing bottle, 1
	// full, above 1 the GameBreaker overfill.
	float nos;
	// The style pop-ups. `score` is the options page's Score row. `stunts` lists the
	// moments since the last frame (style_take_up). `worldNow` is WorldTimer, in
	// ticks of 1/4000 s, which times how long a moment stays up.
	bool score;
	// A bottle is in the car. Without one the nitrous arc isn't drawn, and a style
	// moment shows only its name, not its points.
	bool nosFitted;
	// The engine has a turbo, so its gauge shows, and the boost that turns its dial
	// (carsim_turbo_boost, -1..1).
	bool turbo;
	float turboBoost;
	const StyleUp* stunts;
	int stuntCount;
	s32 worldNow;
	// A drag race is on and hud_drag_open() succeeded: draws that package instead
	// of the cluster. `sim` is the player's car, asked for its shift bonus, shift
	// window and engine heat; NULL leaves those parts still.
	bool drag;
	const CarSim* sim;
	// The options page's Position row, in a race of more than one car. On the top
	// screen it only shows the drag's race time and the drift's Hurry! timer; the
	// place itself is on the bottom screen (hud_draw_race_stats).
	bool racePos;
	// A drift race: the race-over message shows the banked points, `driftScore`,
	// instead of the time.
	bool drift;
	int driftScore;
	// The options page's Split Time row, what a lap or section is measured against:
	// 0 Leader, 1 Lap Record, 2 Best Lap, 3 Last Lap, 4 Off. Not shown in a drift
	// (retail SPEED2.EXE 0x5F33DD).
	u8 splitTime;
	// The drift HUD's inputs, used with `drift` and hud_drift_open()'s package.
	HudDriftFrame dr;
	// The Outrun, free roam's race (see HudGetaway).
	HudGetaway ga;
} HudFrame;

// Resets the lap, split-time, race-over and stunt state. Call when a race starts.
void hud_race_reset(Hud* h);

// Draws onto the current citro2d target (the top screen). `font` and
// `fontUnitPx` are the Conduit face the menus use and its measured line
// height.
void hud_draw(Hud* h, const HudFrame* f, C2D_Font font, float fontUnitPx);

// The race stats: the player's place and the leaderboard. Retail draws them on the
// main view; PORT: they are moved to the bottom screen.
//
//   RacePosition ctor 0x80108190, Update 0x801083F8   the place, "nd", "/4"
//   LeaderBoard  ctor 0x8010AC90, Update 0x8010AEA4   four rows: the leader and
//                the cars round the player, showing gaps and names in turn
typedef struct {
	const Race* race;
	// Each race_car() index's name, the player's at 0. NULL prints nothing.
	const char* names[1 + RACE_MAX_AI];
	bool racePos;      // the options page's Position row
	bool leaderboard;  // and its Leaderboard row
	bool drag;         // a drag, with hud_drag_open()'s package
	// A drift: the player's place on the drift leaderboard and its length.
	bool drift;
	int driftPos, driftCount;
	// The drift leaderboard's top rows, at most four: each one's car number
	// (names[] index), its score and whether it is the player's.
	int driftRows;
	int driftId[4];
	float driftPts[4];
	bool driftMe[4];
	// A name to use instead of names[], for the downhill's score-only opponents
	// (drift_board_name); NULL for a racer.
	const char* driftName[4];
} HudRaceStats;

// Draws them onto the current citro2d target in the column x..x+w from y down,
// scaled to the column's width.
void hud_draw_race_stats(Hud* h, const HudRaceStats* s, C2D_Font font, float fontUnitPx,
	float x, float y, float w);

// Queues the photo shoot's "Bank Reward for Magazine: 1,234" (magType 1 and 3; 2
// and 4 say DVD). It zooms in four frames after the HUD is next drawn (retail
// ShowShowcaseReward, SpeedPS.elf 0x80114DF0).
void hud_show_showcase_reward(Hud* h, int magType, int baseReward, int starReward);

// Debug (DbgHudNotice): plays the Outrun's "You have the Lead!" message.
void hud_debug_outrun(Hud* h);
// Debug: size of the pop-up notices, 0 = retail's, 1 = the port's bigger ones.
extern float g_hudNoticeScale;
