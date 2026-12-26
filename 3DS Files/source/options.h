#pragma once
#include <3ds.h>
#include <stdbool.h>

#include "display.h"

// The profile's options and the rows of the options pages (UI_Options.fng): which rows a
// page has, what each reads and writes, and what it shows. main.c does the drawing, as
// for modeopts.h.
//
// The structs below match the PC's UserProfile (0x83A9E0) byte for byte, because the
// save stores each block whole (docs/formats/savefile.md):
//
//   UP+0x28  VideoSettings     0x10   payload 0xC597
//   UP+0x38  GameplaySettings  0x10   payload 0xC537
//   UP+0x48  AudioSettings     0x3C   payload 0xC4FB
//   UP+0x84  PlayerSettings    2 x 0x28 (one per local player)  payload 0xC547
//
// The career difficulty (UP+0x250) and the two autosave bytes (UP+0xA0F8 / +0xA0F9) are
// not in these blocks; their rows go through OptTarget instead.
//
// Fields are named after the row that writes them. Those named by offset (f00, b0C,
// u34...) have no row here; they keep their default and are saved back untouched.
typedef struct {
	float f00, f04, f08; // the Display page's PC calibration values, 0.5/0/0
	u8 b0C;
	u8 pad[3];
} OptVideo;

typedef struct {
	u8 rearview;      // +0x0  Rearview Mirror, non-zero = On
	u8 b01;
	u8 speedoUnits;   // +0x2  0 = MPH, 1 = KM/H
	u8 raceMap;       // +0x3  Race Map Mode, 0 Off / 1 Static / 2 Rotate
	u8 exploreMap;    // +0x4  Explore Map Mode, the same three
	// +0x5 PORT: the GPS colour (the arrow over the road and the minimap's rings), an
	// index for options_gps_colour_rgb(), 0 = retail's blue. It uses the block's
	// padding, which retail leaves 0, so an older save reads as blue.
	u8 gpsColour;
	// +0x6 PORT: Bottom Screen, 0 Classic / 1 3DS (a full-screen map with zoom, panning,
	// a compass and the GPS bar in free roam; in a race, stats on the left and the map
	// on the right). Also in the padding, so an older save reads as Classic.
	u8 bottom3ds;
	u8 pad[1];
	float jumpCam;    // +0x8  Jump Camera, 0 = Off
	float f0C;
} OptGameplay;

// Volumes are 0..1.
typedef struct {
	float master;     // +0x00 Master Volume
	float speech;     // +0x04 Speech & Movie Volume
	float feMusic;    // +0x08 Menu Music Volume
	float igMusic;    // +0x0C Game Music Volume
	float sfx;        // +0x10 Sound Effects Volume
	float engine;     // +0x14 Engine Volume
	float tire;       // +0x18 Tire Volume
	float f1C, f20, f24;
	u32 audioMode;    // +0x28 Audio Mode, 0 = Mono, 1 = Stereo
	u32 u2C;
	u32 playOrder;    // +0x30 EA Trax play order, 0 Sequential / 1 Random
	u32 u34, u38;
} OptAudio;

// One local player's settings. The u8 fields without a note are 0 off / 1 on.
typedef struct {
	u8 gauges;        // +0x00
	u8 racePos;       // +0x01
	u8 lapInfo;       // +0x02
	u8 score;         // +0x03
	u8 feedback;      // +0x04 force feedback
	u8 leaderboard;   // +0x05
	u8 askTrans;      // +0x06 Ask for Transmission
	u8 b07;
	u32 u08;
	u8 b0C;
	u8 pad0D[3];
	u32 camera;       // +0x10 0 Bumper / 1 Hood / 2 Close / 3 Far
	u8 splitTime;     // +0x14 0 Leader / 1 Lap Record / 2 Best Lap / 3 Last Lap / 4 Off
	u8 transmission;  // +0x15 0 = Auto, 1 = Manual
	u8 stability;     // +0x16 0 = On, 1 = Off
	// +0x17 Drag steering. The automatic drag pilot steers only while this is 0, the
	// default (RaceStarter::SetupDragRace 0x8011B8F0, Player::UpdateDragPilot
	// 0x80217E44). No row edits it.
	u8 dragSteering;
	u8 b18, b19;
	u8 pad1A[2];
	float f1C, f20, f24;
} OptPlayer;

#define OPTIONS_PLAYERS 2

// The EA Trax song table (UserProfile +0x2D8, payload 0xC423): the playlist and where
// each song may play. Not part of retail's OptionsSettings, but the EA Trax options page
// edits it, so it travels with the four blocks. Table order is playlist order.
#define OPTIONS_TRAX_SONGS 27
#define OPTIONS_TRAX_OFF    0 // Off,    0x9CCE9F86 (English.bin key)
#define OPTIONS_TRAX_MENU   1 // Menu,   0x5278C50B -- the frontend rotation
#define OPTIONS_TRAX_RACING 2 // Racing, 0x5C1B351C -- the in-game rotation
#define OPTIONS_TRAX_ALL    3 // All,    0x9CCE64C4 -- both

typedef struct {
	u32 song;    // index into the exe's track table (VA 0x7ECD80)
	u8 play;     // OPTIONS_TRAX_*
	u8 pad[3];
} OptTraxSong;

// Everything above for one profile.
typedef struct {
	OptVideo video;
	OptGameplay gameplay;
	OptAudio audio;
	OptPlayer player[OPTIONS_PLAYERS];
	OptTraxSong trax[OPTIONS_TRAX_SONGS];
} ProfileOptions;

_Static_assert(sizeof(OptVideo) == 0x10, "VideoSettings is 0x10 bytes");
_Static_assert(sizeof(OptGameplay) == 0x10, "GameplaySettings is 0x10 bytes");
_Static_assert(sizeof(OptAudio) == 0x3C, "AudioSettings is 0x3C bytes");
_Static_assert(sizeof(OptPlayer) == 0x28, "PlayerSettings is 0x28 bytes");
_Static_assert(sizeof(OptTraxSong) * OPTIONS_TRAX_SONGS == 0xD8, "the EA Trax table is 0xD8 bytes");

// PORT: the colours the GPS Color row steps through. 0 is retail's blue; an index out of
// range reads as 0.
#define OPTIONS_GPS_COLOURS 10
u32 options_gps_colour_rgb(int index);        // 0xRRGGBB
const char* options_gps_colour_name(int index);

// Fills `o` with the defaults, the EA Trax table included (SPEED2.EXE:0x5025B0).
// `language` 0 is English; every other language starts the speedometer on KM/H.
void options_default(ProfileOptions* o, int language);

// The default playlist: songs in table order, the first six in the menus and the rest in
// races (0x515AA0).
void options_default_trax(OptTraxSong trax[OPTIONS_TRAX_SONGS]);

// PORT: true if the table holds each song once with a valid `play`. Early saves from this
// port carry zeros here, which this catches.
bool options_trax_valid(const OptTraxSong trax[OPTIONS_TRAX_SONGS]);

// The options pages, by the index the options menu writes (handlers
// 0x49A620..0x49A700).
typedef enum {
	OPTPAGE_AUDIO = 0,
	OPTPAGE_DISPLAY = 1,
	OPTPAGE_GAMEPLAY = 2,
	OPTPAGE_PLAYER = 3,
	OPTPAGE_CONTROLS = 4,
	OPTPAGE_EATRAX = 5,
	OPTPAGE_TRAILERS = 6,
	OPTPAGE_NETWORK = 7,
	OPTPAGE_CREDITS = 8,
	// PORT: Customize Display Settings, reached from the Display page. It is a screen
	// of its own in retail (UI_PC_Customize_Options.fng, ctor 0x4CF660), but a page
	// here so that the row code can serve it.
	OPTPAGE_CUSTOMIZE_DISPLAY = 9,
	// PORT: the hidden Debug Menu, whose rows main.c supplies.
	OPTPAGE_DEBUG = 10,
} OptPage;

// Every kind of row, page by page in the order it shows them. The address is the page's
// builder.
typedef enum {
	// Audio, 0x4B6E60
	OPT_VOL_MASTER = 0,
	OPT_VOL_FE_MUSIC,
	OPT_VOL_IG_MUSIC,
	OPT_VOL_SPEECH,
	OPT_VOL_SFX,
	OPT_VOL_TIRE,
	OPT_VOL_ENGINE,
	OPT_AUDIO_MODE,
	// Gameplay, 0x4B7310
	OPT_JUMP_CAMERA,
	OPT_REARVIEW,
	OPT_SPEEDO_UNITS,
	OPT_CAREER_DIFFICULTY,
	OPT_EXPLORE_MAP,
	OPT_RACE_MAP,
	OPT_SAVE_MODE,
	// Player, 0x4B7CD0
	OPT_TRANSMISSION,
	OPT_STABILITY,
	OPT_CAMERA,
	OPT_GAUGES,
	OPT_RACE_POSITION,
	OPT_LAP_INFO,
	OPT_SPLIT_TIME,
	OPT_SCORE,
	OPT_LEADERBOARD,
	OPT_WHEEL_OPTIONS,
	OPT_FEEDBACK,
	OPT_ASK_TRANSMISSION,
	// Speed.elf's Controls screen (0x800EF2F0). The port's page doesn't build these two;
	// it has the OPT_BIND_* rows instead.
	OPT_CONTROL_TYPE,
	OPT_VIBRATION,
	// Display, 0x4B7180
	OPT_RESOLUTION,
	OPT_LEVEL_OF_DETAIL,
	OPT_CUSTOMIZE_DISPLAY,
	OPT_DEFAULT_DISPLAY,
	// PORT: stereoscopic 3D, below the PC's four rows
	OPT_STEREO,
	OPT_STEREO_STYLE,  // Into Screen / Pop Out
	OPT_STEREO_DEPTH,
	OPT_STEREO_FOCUS,
	OPT_STEREO_HUD,
	// Customize Display Settings, 0x4B6510. Each edits one value of the display block
	// (display.h) and is built only if that value's cap is non-zero. VSync has no cap.
	OPT_CD_ENVMAP,
	OPT_CD_ENV_UPDATE,
	OPT_CD_SHADOW,
	OPT_CD_HEADLIGHT,
	OPT_CD_CAR_LOD,
	OPT_CD_CROWD,
	OPT_CD_WORLD_LOD,
	OPT_CD_ROAD_REFL,
	OPT_CD_LIGHT_STREAKS,
	OPT_CD_LIGHT_GLOW,
	OPT_CD_PARTICLES,
	OPT_CD_MOTION_BLUR,
	OPT_CD_FOG,
	OPT_CD_DOF,
	OPT_CD_TINTING,
	OPT_CD_HORIZON_FOG,
	OPT_CD_OVER_BRIGHT,
	OPT_CD_BLEACH,
	OPT_CD_RAIN,
	OPT_CD_TEX_FILTER,
	OPT_CD_VSYNC,
	// PORT: Car Damage, on the Gameplay page after the PC's seven. A row cut from
	// retail: English.bin still has its label (0x1582ADFF), and its value is the display
	// block's g_CarDamageEnable.
	OPT_CAR_DAMAGE,
	// PORT: GPS Color, on the Gameplay page.
	OPT_GPS_COLOUR,
	// PORT: Bottom Screen, Classic / 3DS, on the Gameplay page.
	OPT_BOTTOM_SCREEN,
	// PORT: the Controls page: one row per rebindable action in controls.h's order, then
	// Default Settings and Delete All Controls.
	OPT_BIND_FIRST,
	OPT_BIND_LAST = OPT_BIND_FIRST + 12,
	OPT_BIND_DEFAULT,
	OPT_BIND_CLEAR,
	// PORT: the Debug Menu's rows, in main.c's order.
	OPT_DBG_FIRST,
	OPT_DBG_LAST = OPT_DBG_FIRST + 15,
} OptKind;

#define OPT_IS_BIND(k) ((k) >= OPT_BIND_FIRST && (k) <= OPT_BIND_LAST)
#define OPT_IS_DBG(k) ((k) >= OPT_DBG_FIRST && (k) <= OPT_DBG_LAST)

// The most rows any page can have.
#define OPTIONS_MAX_ROWS 22
_Static_assert(OPT_BIND_CLEAR - OPT_BIND_FIRST + 1 <= OPTIONS_MAX_ROWS,
	"the Controls page's rows fit");

// One row as built for a page.
typedef struct {
	OptKind kind;
	u32 labelHash; // English.bin key of the row's label
	bool slider;   // a slider row (AddRow 0x54F410) rather than a text row
	bool button;   // a select-only row with no value (the Wheel Options button)
	// PORT: the label itself, for rows English.bin has no key for (labelHash is 0
	// then). NULL otherwise.
	const char* text;
} OptRow;

// Everything the rows read and write. Owned by the caller.
typedef struct {
	ProfileOptions* opt;
	unsigned int* careerSettings; // the career difficulty, 0 Easy / 1 Medium / 2 Hard
	bool* autosave;               // saving is on
	bool* autosaveNoPrompt;       // ...and doesn't ask first
	bool named; // the profile has a name; without one the Save row can't reach Autosave
	int ctx;    // the frontend context [0x850078], see cardb.h's CARDB_CTX_*
	int player; // [0x836364], the player the Player page edits
	DisplaySettings* display; // may be NULL, which leaves the display rows out
} OptTarget;

// PORT: the Debug Menu's rows. main.c owns the values; options.c only lays them out as a
// page. LEFT / RIGHT step a row, and A steps it as RIGHT does.
typedef struct {
	int (*count)(void);                 // rows, at most OPT_DBG_LAST - OPT_DBG_FIRST + 1
	const char* (*name)(int row);       // the row's label
	const char* (*value)(int row);      // the row's value, printed as is
	void (*adjust)(int row, bool right);
} OptDebugRows;
void options_set_debug_rows(const OptDebugRows* rows);

// Builds a page's rows and returns how many; 0 for pages without rows here (retail
// Setup's table 0x4B85FC).
int options_build_rows(OptPage page, const OptTarget* t, OptRow* rows, int maxRows);

// What a row shows. Only the member that suits the row is set.
typedef struct {
	float fraction;   // a slider's position, 0..1
	u32 valueHash;    // English.bin key of the value, 0 for none
	int number;       // a value printed as a number (Control Type only), else -1
	const char* text; // a value printed as it is, else NULL
} OptValue;
void options_row_value(const OptTarget* t, OptKind kind, OptValue* out);

// LEFT / RIGHT on a row. Returns true if it changed a volume, and the caller must then
// apply the volumes (retail's UpdateVolumes 0x469050).
bool options_adjust(const OptTarget* t, OptKind kind, bool right);

// A on a row: what happened, or what the screen has to do next. Most rows ignore it.
typedef enum {
	OPTACCEPT_NONE,      // the row takes no accept
	OPTACCEPT_CHANGED,   // the row's value changed
	OPTACCEPT_CUSTOMIZE, // 0x49B930: FORWARD to UI_PC_Customize_Options.fng
	OPTACCEPT_DEFAULT,   // 0x49B980: the "Reset to default settings?" dialog
} OptAccept;
OptAccept options_accept(const OptTarget* t, OptKind kind);

// Rows that show but can't be changed, as a 3DS has no hardware for them: Feedback,
// Rumble and Vsync.
bool options_row_disabled(OptKind kind);

// The page's title as an English.bin key, 0 for none.
u32 options_page_title(OptPage page, int ctx);

// Every English.bin key a row value can be, so a caller can look the strings up once, and
// the index of one in that list (-1 if not there).
#define OPTIONS_VALUE_HASH_COUNT 27
const u32* options_value_hashes(void);
int options_value_index(u32 hash);

// ---------------------------------------------------------------------------
// The Controls screen's button list
//
// The control schemes: which action each of the Controls screen's fourteen button labels
// (CButton_1..14 of UI_OptionsController.fng) performs. controls.c takes its default
// binding from here.
//
// The table is Speed.elf's 0x8035E2C8, fourteen slots by nine schemes
// (PreFindButtonNameHashForFEString 0x80152BF8). Schemes 0-4 steer with the stick and 5-8
// with the D-pad, for a pad without one. A 3DS always has a Circle Pad, so it only uses
// 0-3, retail's Control Type 1-4. Retail's separate wheel tables are not carried.
//
// PORT: retail shows the labels around a picture of its own pad. Which 3DS control stands
// for each slot is kSlot in controls.c.
#define OPTIONS_CONTROL_BUTTONS 14
#define OPTIONS_CONTROL_SCHEMES 9

// The actions, as English.bin keys. STEER_DIGITAL is the "Steer" of schemes 5-8.
#define OPT_ACT_CHANGE_CAMERA 0xD38DF194u // "Change Camera"
#define OPT_ACT_ACCELERATE    0x619B23B0u // "Accelerate"
#define OPT_ACT_BRAKE         0x6AB80AFAu // "Brake / Reverse"
#define OPT_ACT_STEER         0xECD20F7Fu // "Steer"
#define OPT_ACT_STEER_DIGITAL 0x63AA639Du // "Steer", schemes 5-8
#define OPT_ACT_ENTER_SHOP    0xAB1032FAu // "Enter Shop /^Challenge Opponent"
#define OPT_ACT_WORLD_MAP     0x6026C91Fu // "World Map"
#define OPT_ACT_CAREER_STATS  0x70A30056u // "Career Statistics"
#define OPT_ACT_DISPLAY_SMS   0x6EF09D0Du // "Display SMS"
#define OPT_ACT_SHIFT_UP      0xDC1CD97Du // "Shift Up"
#define OPT_ACT_SHIFT_DOWN    0x56AFE190u // "Shift Down"
#define OPT_ACT_HANDBRAKE     0xB70FF4A4u // "Handbrake"
#define OPT_ACT_NITROUS       0x5E5C5F2Eu // "Nitrous"
#define OPT_ACT_RESET_CAR     0x1CEDC132u // "Reset Car"
#define OPT_ACT_LOOK_BACK     0x13121940u // "Look Back"
#define OPT_ACT_PAUSE         0x6369F4B8u // "Pause", the wheel tables only

// Shown for a slot that has no action in the current mode.
#define OPTIONS_NOT_USED_HASH 0xF8B4303Bu // "Not Used"

// Name hash of label CButton_<slot + 1>, for slot 0..13.
u32 options_control_object(int slot);

// The action `slot` performs in `scheme`, 0 out of range. With `freeRoam` false the four
// actions only free roam has (Display SMS, World Map, Career Statistics, Enter Shop)
// answer "Not Used", as retail does online and on LAN.
u32 options_control_action(int slot, int scheme, bool freeRoam);

// The scheme a player has chosen. Not in the save, as in retail: it starts at 0 every run.
int options_control_scheme(int player);
void options_control_set_scheme(int player, int scheme);

// The schemes a pad with an analogue stick can pick.
#define OPTIONS_CONTROL_SCHEME_LO 0
#define OPTIONS_CONTROL_SCHEME_HI 3
