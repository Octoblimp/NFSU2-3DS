#pragma once
#include <3ds.h>
#include <stdbool.h>

// The race options screen (UI_QRModeOptions): the settings object it edits, which rows
// each race type shows, what they read, and what LEFT/RIGHT does to them.
//
// The .fng only has eleven anonymous row slots (OPTION_NAME_n, OPTION_DATA_n, arrows);
// everything else is code in SPEED2.EXE: ctor 0x4EF3F0, and 0x4E2C70 "populate rows",
// which jumps by race type through table 0x4E2D68 (0x4E2D94 for LAN/Online) to a
// builder that appends the rows in a fixed order. Each row is a small C++ object
// (vtables at 0x791220 + n*0x48): slot 1 is its LEFT/RIGHT handler and slot 3 its
// refresh, which writes the label and value. The rows, their order, conditions,
// strings and limits here are transcribed from those.
//
// Race types: 0 Circuit, 1 Sprint, 2 Drag, 3 Drift, 4 and 5 URL, 6 unused, 7 (no
// name known), 8 Outrun, 9 Free Run, 10 Street X.

// The settings object (0x83AAB4 in the exe; accessors 0x5026F0..0x502A40): a race type
// and a 20-byte block of options for each one, so every mode remembers its own.
//
// Retail's race type 0xC, the online party playlist, is laid out differently and is not
// supported here: its block is an ordinary, unused 13th one.
typedef struct {
	u16 trackId;   // record +0x00
	u16 laps;      // record +0x02
	u32 direction; // record +0x04, 0 = forward, 1 = reverse
	u8 lapKO;      // record +0x08
	u8 pad[3];
} RaceRecord;

// One race type's options.
typedef struct {
	u8 minOpponents; // +0x00
	u8 opponents;    // +0x01
	u8 difficulty;   // +0x02  0 easy, 1 medium, 2 hard
	u8 unk03;        // +0x03  written 1 by 0x515800, never read by any accessor
	u8 trafficLevel; // +0x04  0 none .. 3 maximum
	u8 catchUp;      // +0x05  0 or 1
	u8 unk06;        // +0x06  written 0 by 0x515800, likewise unread
	u8 pad07;
	RaceRecord record; // +0x08
} RaceModeBlock;

#define RACESET_MODES 13

typedef struct {
	int raceType;                   // +0x00
	RaceModeBlock mode[RACESET_MODES]; // +0x10, stride 20
	int pointsToWinIdx;             // +0x108, index into 0x7992CC
	int timeLimitIdx;               // +0x10C, index into 0x7992D4
} RaceSettings;

// Fills in the shipped defaults (SPEED2.EXE:0x515800).
void raceset_init(RaceSettings* s);

// The current race type's options, with their exe addresses.
u8 raceset_min_opponents(const RaceSettings* s);  // 0x5026F0
u8 raceset_opponents(const RaceSettings* s);      // 0x502710
u8 raceset_difficulty(const RaceSettings* s);     // 0x502730
u8 raceset_traffic(const RaceSettings* s);        // 0x502750
u8 raceset_catch_up(const RaceSettings* s);       // 0x5028F0
RaceRecord* raceset_record(RaceSettings* s);      // 0x502910
const RaceRecord* raceset_record_const(const RaceSettings* s);

// Frontend context (exe global 0x850078), same values as TRACKDB_CTX_*. Repeated here
// because the row builders and the opponents handler branch on it.
#define MODEOPTS_CTX_QUICKRACE 0x2
#define MODEOPTS_CTX_SPLITSCREEN 0x4
#define MODEOPTS_CTX_LAN 0x200

// Which option a row is.
typedef enum {
	MODEOPT_TRACK_DIRECTION = 0,
	MODEOPT_LAP_KO,
	MODEOPT_LAPS,
	MODEOPT_TRAFFIC,
	MODEOPT_OPPONENTS,
	MODEOPT_DIFFICULTY,
	MODEOPT_CATCH_UP,
	MODEOPT_POINTS_TO_WIN,
	MODEOPT_TIME_LIMIT,
	// The LAN create-game rows, which edit a ModeOptsLan (below) instead of the
	// Quick Race object. Numbers are the row class's vtable or constructor.
	MODEOPT_LAN_PROTECTED,      // vtable 0x791220 "Password protected?"
	MODEOPT_LAN_PASSWORD,       // 0x791268 "Enter password" (text entry)
	MODEOPT_LAN_CONFIRM,        // 0x7912B0 "Confirm password" (text entry)
	MODEOPT_LAN_POINTS_TO_WIN,  // 0x7912F0, Outrun only
	MODEOPT_LAN_TIME_LIMIT,     // 0x791338, Outrun only
	MODEOPT_LAN_DIRECTION,      // 0x4B40B0
	MODEOPT_LAN_LAPS,           // 0x4B3E40
	MODEOPT_LAN_MAX_PLAYERS,    // 0x4B3110
	MODEOPT_LAN_COLLISION,      // 0x791100
	MODEOPT_LAN_RESTRICTION,    // 0x791148
	MODEOPT_LAN_RACE_BREAKER,   // 0x791190
} ModeOptKind;

#define MODEOPTS_MAX_ROWS 12

typedef struct {
	ModeOptKind kind;
	u32 labelHash; // English.bin key the row's refresh puts in OPTION_NAME_n
} ModeOptRow;

// A row's current value, as its refresh would format it into OPTION_DATA_n.
// Every row class produces one of three shapes: a bare language string, a bare
// number, or a number followed by a language string ("10 Minutes").
typedef struct {
	bool isNumber;
	int number;
	u32 valueHash;  // the string, when !isNumber
	u32 suffixHash; // the trailing string, when isNumber and non-zero
	char text[16];  // literal text, when non-empty (the password's stars)
} ModeOptValue;

// What the row builders need to know about the selected track (see TrackRec).
typedef struct {
	u16 trackId;
	bool allowsReverse; // record +0x86 == 1
	bool allowsTraffic; // record +0x80 == 1
		// The career has unlocked the track (eventdb_track_unlocked(), retail
		// 0x5156F0). Every builder but the circuit's shows Track Direction only then.
	bool unlocked;
} ModeOptTrack;

// Appends the rows for `s->raceType` in retail's order and returns how many were written
// (SPEED2.EXE:0x4E2C70). `ctx` is a MODEOPTS_CTX_*. `s` is not const because building
// also clears a stale Lap KO flag and trims a too-high opponent count.
int modeopts_build_rows(RaceSettings* s, int ctx, const ModeOptTrack* trk,
	ModeOptRow* rows, int maxRows);

// The value to show in a row.
void modeopts_row_value(const RaceSettings* s, ModeOptKind kind, ModeOptValue* out);

// True for a row that is shown but can't be changed: Laps, while Lap KO is on.
bool modeopts_row_disabled(const RaceSettings* s, ModeOptKind kind);

// LEFT or RIGHT on a row. On/off rows toggle either way; the rest step and wrap.
void modeopts_adjust(RaceSettings* s, int ctx, ModeOptKind kind, bool right);

// Every language string a row value can resolve to, so a caller can look them all up
// while the language table is still open and format values later without it.
#define MODEOPTS_VALUE_HASH_COUNT 19
const u32* modeopts_value_hashes(void);

// Index into modeopts_value_hashes() for `hash`, or -1. Used to look a value's
// pre-resolved string back up.
int modeopts_value_index(u32 hash);

// ---------------------------------------------------------------------------
// The LAN create-game rows (docs/formats/lan-lobby-pc-re.md s6)
//
// In LAN every race type shows the same list, retail's shared tail FUN_004b41c0:
// password, Outrun's points and time, Track Direction, Laps, Maximum Players,
// Collision, Car Performance Restrictions and Race Breaker. ModeOptsLan holds the
// values (retail keeps them in the session block at 0x850080, addresses below);
// main.c's create flow fills it and hands it to lanlobby_create().
typedef struct {
	u8 mode;            // 0x850088
	u16 track;          // 0x8500B8
	bool pointToPoint;  // the track's +0x80 == 1
	bool allowsReverse; // the track's +0x86 == 1 (and unlocked)
	u8 protect;         // 0x85009B, reset to 0 on entry (FUN_004b41c0)
	char password[13];  // 0x85009C, 3..12 typed
	char confirm[13];   // 0x8500A9
	u8 pointsIdx;       // 0x850090, into 0x7992CC
	u8 timeIdx;         // 0x850094, into 0x7992D4
	u8 reverse;         // 0x8500BC
	u8 laps;            // 0x8500BA
	u8 maxPlayers;      // 0x850080
	u8 collision;       // 0x85009A
	u8 restriction;     // 0x85008C: 1 Evenly Matched, 0 None
	u8 raceBreaker;     // 0x850099
} ModeOptsLan;

// Resets the block for a new game of `mode` on `track`.
void modeopts_lan_init(ModeOptsLan* l, u8 mode, u16 track, bool pointToPoint,
	bool allowsReverse);
// Appends the rows that apply and returns how many. Options without a row are forced
// here: no reverse, one lap, no Race Breaker (FUN_004b41c0 in context 0x200).
int modeopts_lan_build_rows(ModeOptsLan* l, ModeOptRow* rows, int maxRows);
void modeopts_lan_row_value(const ModeOptsLan* l, ModeOptKind kind, ModeOptValue* out);
// Enter password works only while protected; Confirm only once a password is typed
// (FUN_004982c0).
bool modeopts_lan_row_disabled(const ModeOptsLan* l, ModeOptKind kind);
void modeopts_lan_adjust(ModeOptsLan* l, ModeOptKind kind, bool right);
// Whether A opens the keyboard on this row: the two password rows.
bool modeopts_lan_row_is_text(ModeOptKind kind);
// Checks the passwords when the player accepts: 0 ok, 1 bad length (message 0xD29A1A18
// with 3 and 12), 2 the two differ (0xFF99D845). Retail 0x4EF620.
int modeopts_lan_accept_check(const ModeOptsLan* l);
