// EA Trax: the soundtrack player, which picks the songs for the menus and for
// driving, and times the now-playing popup.
//
// The song list comes from the manifest tools/eatrax_build.py writes (a copy of
// SPEED2.EXE's track table at 0x7ECD80); a song's number is its index there. The
// profile's song table (options.h, OptTraxSong) says which songs play where and
// in what order.
//
// There are two rotations, one for the frontend (FE) and one in game (IG). Each
// plays all its songs once before any repeats, in table order or at random. Each
// song is a .dspm stream played through audio.h.
//
// Retail's versions: InitEATRAX 0x479220, InitializeEATrax 0x46BAA0 and the next
// pick 0x46B6F0, on an object with FE all/left/position at +0x84/+0x88/+0xA8, IG
// at +0x8C/+0x90/+0xAC and the play order at +0x9C.
#pragma once

#include <stdbool.h>
#include "audio.h"
#include "options.h"

#define EATRAX_MAX_TRACKS OPTIONS_TRAX_SONGS

// Where a song belongs by default. It only sets a fresh profile's playability
// (retail Default__11UserProfile, 0x515B46).
typedef enum {
	EATRAX_BANK_FE = 0,  // frontend / menu music
	EATRAX_BANK_IG,      // in-race music
	EATRAX_BANK_AL       // both; no song in this build's table has it
} EatraxBank;

// Which rotation is playing.
typedef enum {
	EATRAX_CTX_FE = 0,
	EATRAX_CTX_IG,
} EatraxContext;

typedef struct {
	int        index;       // the song number
	EatraxBank bank;
	char       file[64];    // relative to the eatrax directory
	char       title[96];   // carries the game's own quote marks
	char       artist[64];
	char       album[80];
} EatraxTrack;

// Loads <dataDir>/eatrax/tracks.txt. Returns false if the manifest is missing
// or empty; every other entry point then no-ops safely.
bool eatraxInit(const char* dataDir);
void eatraxExit(void);

// How many songs the manifest has, and one by its song number (NULL for a
// song the manifest does not carry).
int  eatraxTrackCount(void);
const EatraxTrack* eatraxTrack(int song);

// Rebuilds both rotations from the profile's table and play order (0 sequential,
// 1 random). Call it after loading a profile and after every jukebox change; the
// song playing carries on (InitEATRAX).
void eatraxSetSongs(const OptTraxSong table[OPTIONS_TRAX_SONGS], u32 playOrder);

// Makes song 0 the next frontend pick whatever the order, for the title screen,
// provided the table's first entry plays in the frontend (0x47AEC4).
void eatraxTitleOpener(void);

// Plays the next pick in `ctx` on that context's bus. Returns false, with nothing
// playing, when the rotation is empty or the song could not be asked for.
bool eatraxPlayNext(EatraxContext ctx);

// The jukebox's preview: plays `song` now, on the frontend bus, and leaves both
// rotations as they are (PlayEATraxSong).
bool eatraxPreview(int song);

void eatraxStop(void);
bool eatraxIsPlaying(void);
// Holds the current track where it is, or lets it carry on, for the pause menu.
// Playing another track releases the hold.
void eatraxPause(bool paused);
int  eatraxCurrentSong(void);
const EatraxTrack* eatraxCurrentTrack(void);
EatraxContext eatraxCurrentContext(void);

// Call once a frame with the frame delta: moves on to the next song when one
// ends, and runs the popup's timer.
void eatraxUpdate(float dt);

// ------------------------------------------------- now-playing popup
// Shows the title, artist and album of a song as it starts (0x4AC950).
bool eatraxPopupActive(void);
float eatraxPopupAlpha(void);              // 0..1, includes fade in/out
const EatraxTrack* eatraxPopupTrack(void);
void eatraxDismissPopup(void);

// Call every frame to keep a raised popup from retracting, on screens that wait
// for the player rather than a timer (the title screen).
void eatraxHoldPopup(void);

// The popup is retail's "chyron" (Chyron_FE.fng, Chyron_IG.fng). These are the
// lengths of its authored entry and exit animations; main.c plays their keyframes
// across each window, so it needs the phase and the time inside it, not just an
// alpha.
#define EATRAX_POPUP_IN_MS   800.0f
#define EATRAX_POPUP_OUT_MS  600.0f

typedef enum {
	EATRAX_POPUP_PHASE_IN,
	EATRAX_POPUP_PHASE_HOLD,
	EATRAX_POPUP_PHASE_OUT,
} EatraxPopupPhase;

// Which of the three windows the popup is in, and how far into it, in ms.
// `outMs` may be NULL. Meaningless unless eatraxPopupActive().
EatraxPopupPhase eatraxPopupPhase(float* outMs);

// Total ms since the popup was raised. Drives the ring's idle pulse, which loops
// freely across the phases.
float eatraxPopupElapsedMs(void);
