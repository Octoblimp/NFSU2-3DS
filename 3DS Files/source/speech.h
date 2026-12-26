// Character speech, and the NIS module's streams (in-game movies, crash, thunder,
// blown engine).
//
// A line is asked for by its Csis parameters, as retail's UG2_SpeechParser does
// (Speed.elf 0x8008CA34). They are looked up in UG2_Speech.idx, one of the
// matching recordings is picked, and its file is streamed (audio.h,
// AUDIO_MUSIC_SPEECH). The mixer lowers the music by itself while a line plays.
//
// tools/speech_build.py converts UG2_Speech.big's recordings to
// <dataDir>/speech/g<group>_<record>.dspm, copies the idx beside them and
// documents its format. The index stores each parameter as a bit number, since
// Csis passes its enums as one-hot flags: Career(0x8000, 0x20) is 15 and 5 there.
#pragma once

#include <stdbool.h>
#include <stdint.h>

// The prologue's four lines (stage0.c), each a SpeechCmdCareer call.
typedef enum {
	SPEECH_STAGE0_INTRO = 0,  // CareerSpeech::Stage0Intro   CR_Event 0x8000
	SPEECH_STAGE0_SMS,        // CareerSpeech::Stage0SMS     CR_Event 0x800
	SPEECH_STAGE0_MINIMAP,    // CareerSpeech::Stage0Minimap CR_Event 0x2
	SPEECH_STAGE0_CARLOT,     // CareerSpeech::Stage0Carlot  CR_Event 0x10000000
	SPEECH_LINE_COUNT
} SpeechLine;

// Points the player at <dataDir>/speech and parses its UG2_Speech.idx. Returns
// false when the idx or the set's first file is missing; no line then plays and
// speechIsPlaying() stays false, so the prologue runs silently on its own timings.
bool speechInit(const char* dataDir);
void speechExit(void);

// True when speechInit found the idx and the recordings.
bool speechAvailable(void);

// Starts one of the prologue's lines, stopping whatever was speaking. Returns
// false when no record matches or the DSP is not up.
bool speechPlay(SpeechLine line);
void speechStop(void);

// The other calls, with the Csis values as retail passes them: one-hot flags, not
// bit numbers (UG2_SpeechParser::Play*, Speed.elf 0x8008CB30..0x8008CFFC).
// `purge` cuts off the line playing and drops the ones waiting; without it, the
// new line waits behind them (PORT: four at most, and nothing expires). Each
// returns false when there is no speech set, no record matches or the queue is
// full.
bool speechPlayCareerID(uint32_t crEvent, uint32_t charId, bool purge);
bool speechPlayCareerMag(uint32_t magName, uint32_t status, bool purge);
bool speechPlayCareerDVD(uint32_t dvdName, uint32_t status, bool purge);
bool speechPlayOutrun(uint32_t orParms, uint32_t charId, bool purge);
bool speechPlayTimed(uint32_t timeProgress, bool purge);
bool speechPlayFEScreen(uint32_t feScreen, uint32_t charId, bool purge);
bool speechPlayFEDynoshop(uint32_t dynoshop, uint32_t charId, bool purge);
bool speechPlayIntroArea(uint32_t locations, uint32_t charId, bool purge);
bool speechPlayIntroEvent(uint32_t locations, uint32_t charId, bool purge);

// Drops the line playing and the ones waiting (PurgeSpeech 0x8008D094).
void speechPurge(void);

// False once the last line has ended, and when none was ever started: a card
// without speech must not hold the prologue up (the opposite of retail's
// CareerSpeech::IsSpeechDone, 0x8018A9B8).
bool speechIsPlaying(void);

// Playback position and length of the current line, in seconds. Both 0 when idle.
float speechPosition(void);
float speechDuration(void);

// ------------------------------------------------------------ the NIS module
//
// Retail's second speech module, for the in-game movies' ("NIS") sound and a few
// streams the world asks for. It has a slot of its own (AUDIO_MUSIC_B), so it
// never cuts off a line of character speech; a new stream replaces the last. The
// files are made by tools/nisaudio_build.py, in the same speech directory.
//
// The next three pick one of the alternates on the card with `rng` (bRandom's
// state; PORT: SPCH has a random of its own). False, and silent, when there is
// none or the DSP is not up.

// The crash camera's stream, colstream0..5 (EAXCollision::QueueCollisionStream,
// Speed.elf 0x80080264).
bool speechCollisionStream(uint32_t* rng);
// Thunder, thunder0..8, for `variant` 1. Variant 2, which the heavy rain asks
// for, has no sound in the retail bank and so is silent there too
// (CARSFX_Rain::QueueWeatherStream).
bool speechThunderStream(int variant, uint32_t* rng);
// The player's engine blowing, blownengine0..3 (SFXCTL_Physics::UpdateParams
// 0x8009469C).
bool speechBlownEngineStream(uint32_t* rng);
// A NIS scene's own stream, played from the scene's start. `stem` is the file's
// name, built from the scene's Csis parameters: nisend_<p0>_<p1> for the race-end,
// shop, dyno and career scenes, nisstart_<p0>_<p1>_<p2> for the race-start crowd
// (p2 = 2 the button-through take). False, and silent, when the card has no such
// file, which includes the scenes retail's bank has no sound for
// (NIS_AudioParser::QueStream).
bool speechNisScene(const char* stem);
void speechNisStop(void);
bool speechNisPlaying(void);

// Call each world frame. `paused` holds both modules under the pause menu
// (SpeechManager::PauseSpeech, 0x800895E8). `nisQ15` is the NIS stream's level
// from the mix map (mixmap.h, SFXObj_Speech's output 3), 0..32767; below 0 (no
// mix map) the stream plays on the speech bus at full gain.
void speechUpdate(bool paused, int32_t nisQ15);
